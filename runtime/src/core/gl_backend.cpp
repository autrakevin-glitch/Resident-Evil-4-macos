// Choix du moteur graphique de l'ordinateur (gl_backend.h) : OpenGL du systeme, ou Metal a travers ANGLE,
// qui presente un contexte OpenGL ES 3.0 et le traduit en Metal. Un seul executable : GLAD charge les
// memes noms de fonctions depuis l'un ou l'autre.
#include "gl_backend.h"

#include "../launcher/host.h"
#include "runtime/config.h"
#include "runtime/env.h"
#include "runtime/log.h"

#ifndef NJ_GLES

#include <SDL.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

extern void *(*nj_imgui_gl_proc)(const char *);   // imgui_impl_opengl3.cpp

namespace nj::runtime {
namespace {

#if defined(__APPLE__)
constexpr const char *kEgl = "libEGL.dylib", *kGles = "libGLESv2.dylib";
#else
constexpr const char *kEgl = "libEGL.so", *kGles = "libGLESv2.so";
#endif

// Dossier des deux bibliotheques : NJ_ANGLE_DIR, « angle » a cote de l'executable, Frameworks d'un .app, ou « angle »
// dans le dossier de donnees.
std::string angle_dir() {
  std::vector<std::filesystem::path> where;
  if (const char *e = NJ_ENV("NJ_ANGLE_DIR")) where.emplace_back(e);
  if (char *base = SDL_GetBasePath()) {
    where.push_back(std::filesystem::path(base) / "angle");
    where.push_back(std::filesystem::path(base) / ".." / "Frameworks");
    SDL_free(base);
  }
  where.push_back(std::filesystem::path(nj::launcher::host::data_dir()) / "angle");
  std::error_code ec;
  for (const auto &d : where)
    if (std::filesystem::exists(d / kEgl, ec) && std::filesystem::exists(d / kGles, ec)) return d.string();
  return {};
}

// GLAD (3.3 core) lit la version pour savoir quoi charger. ES 3.0 contient les fonctions voulues de GL 3.1 a
// 3.3 (barrieres, copies de tampons, echantillonneurs) mais s'annonce « 3.0 » : on repond 3.3 pendant le
// chargement seulement. Une fonction que ES n'a pas reste nulle.
PFNGLGETSTRINGPROC s_real_get_string = nullptr;
const GLubyte *APIENTRY loading_get_string(GLenum name) {
  if (name == GL_VERSION) return (const GLubyte *)"3.3.0 ANGLE";
  return s_real_get_string(name);
}
void *angle_loader(const char *name) {
  void *p = SDL_GL_GetProcAddress(name);
  if (std::strcmp(name, "glGetString") == 0) {
    s_real_get_string = (PFNGLGETSTRINGPROC)p;
    return p ? (void *)loading_get_string : nullptr;
  }
  return p;
}
void *plain_loader(const char *name) { return SDL_GL_GetProcAddress(name); }

typedef void(APIENTRY *DepthRangef)(GLfloat, GLfloat);
typedef void(APIENTRY *ClearDepthf)(GLfloat);
DepthRangef s_depth_rangef = nullptr;
ClearDepthf s_clear_depthf = nullptr;
void APIENTRY es_depth_range(GLdouble n, GLdouble f) { s_depth_rangef((GLfloat)n, (GLfloat)f); }
void APIENTRY es_clear_depth(GLdouble d) { s_clear_depthf((GLfloat)d); }
void APIENTRY es_point_size(GLfloat) {}   // ES : la taille vient du nuanceur

}  // namespace

bool gl_backend_metal_available() {
#if defined(__APPLE__)
  static const bool have = !angle_dir().empty();
  return have;
#else
  return false;
#endif
}

bool gl_backend_want_metal() {
  static const bool want = [] {
    const char *e = NJ_ENV("NJ_GRAPHICS");
    if (e) return std::strcmp(e, "metal") == 0;
#if defined(__APPLE__)
    return Config::get().backend == Backend::Metal;
#else
    return false;
#endif
  }();
  return want;
}

bool gl_backend_prepare_metal() {
  const std::string dir = angle_dir();
  if (dir.empty()) {
    NJ_ERR << "[GL] Metal : bibliotheques ANGLE introuvables (NJ_ANGLE_DIR)" << std::endl;
    return false;
  }
  SDL_setenv("SDL_VIDEO_EGL_DRIVER", (std::filesystem::path(dir) / kEgl).string().c_str(), 1);
  SDL_setenv("SDL_VIDEO_GL_DRIVER", (std::filesystem::path(dir) / kGles).string().c_str(), 1);
#if defined(__APPLE__)
  SDL_setenv("ANGLE_DEFAULT_PLATFORM", "metal", 0);
#endif
  SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
  return true;
}

void gl_backend_forget_metal() {
#if !defined(_WIN32)
  unsetenv("SDL_VIDEO_EGL_DRIVER");
  unsetenv("SDL_VIDEO_GL_DRIVER");
#endif
  SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "0");
}

bool gl_backend_load(bool metal) {
  if (!gladLoadGLLoader(metal ? angle_loader : plain_loader)) return false;
  if (!metal) return true;
  glad_glGetString = s_real_get_string;
  s_depth_rangef = (DepthRangef)SDL_GL_GetProcAddress("glDepthRangef");
  s_clear_depthf = (ClearDepthf)SDL_GL_GetProcAddress("glClearDepthf");
  if (!s_depth_rangef || !s_clear_depthf || !glFenceSync || !glMapBufferRange || !glCopyBufferSubData) return false;
  glad_glDepthRange = es_depth_range;
  glad_glClearDepth = es_clear_depth;
  glad_glPointSize = es_point_size;
  nj_imgui_gl_proc = plain_loader;

  angle::on = true;
  GLint n = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &n);
  for (GLint i = 0; i < n; ++i) {
    const char *x = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
    if (!x) continue;
    if (!std::strcmp(x, "GL_EXT_clip_cull_distance")) angle::clip = "GL_EXT_clip_cull_distance";
    else if (!std::strcmp(x, "GL_APPLE_clip_distance") && !angle::clip) angle::clip = "GL_APPLE_clip_distance";
    else if (!std::strcmp(x, "GL_EXT_depth_clamp")) angle::clamp = true;
  }
  while (glGetError() != GL_NO_ERROR) {}
  NJ_LOG << "[GL] ANGLE : decoupe=" << (angle::clip ? angle::clip : "non") << " bornage=" << (angle::clamp ? "oui" : "non")
         << std::endl;
  return true;
}

}  // namespace nj::runtime
#endif
