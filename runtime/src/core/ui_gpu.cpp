#include "ui_gpu.h"

#include "metal_native.h"

#include "backends/imgui_impl_opengl3.h"
#include "backends/imgui_impl_sdl2.h"
#include "common/gl.h"

#include <SDL.h>

#include <cstdint>
#include <vector>
#include "runtime/obf.h"

using namespace nj::obf_litteraux;   // "texte"_g : chiffre dans le binaire
namespace metal = nj::runtime::metal_native;

namespace nj::ui_gpu {

ImTextureID make_texture(int w, int h, int channels, const void *pixels) {
  if (w <= 0 || h <= 0 || !pixels) return 0;
  if (metal::active()) {
    const auto *p = static_cast<const uint8_t *>(pixels);
    if (channels == 4) return (ImTextureID)metal::make_texture(w, h, p);
    std::vector<uint8_t> rgba((size_t)w * h * 4);
    for (size_t i = 0, n = (size_t)w * h; i < n; ++i) {
      rgba[4 * i] = p[3 * i];
      rgba[4 * i + 1] = p[3 * i + 1];
      rgba[4 * i + 2] = p[3 * i + 2];
      rgba[4 * i + 3] = 255;
    }
    return (ImTextureID)metal::make_texture(w, h, rgba.data());
  }
  const GLenum format = channels == 3 ? GL_RGB : GL_RGBA;
  GLuint id = 0;
  glGenTextures(1, &id);
  glBindTexture(GL_TEXTURE_2D, id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, (GLint)format, w, h, 0, format, GL_UNSIGNED_BYTE, pixels);
  return (ImTextureID)(intptr_t)id;
}

void drop_texture(ImTextureID id) {
  if (!id) return;
  if (metal::active()) {
    metal::drop_texture((uint64_t)id);
    return;
  }
  const GLuint name = (GLuint)(intptr_t)id;
  glDeleteTextures(1, &name);
}

void imgui_init(SDL_Window *window) {
  if (metal::active()) {
    ImGui_ImplSDL2_InitForMetal(window);
    ImGuiIO &io = ImGui::GetIO();
    io.BackendRendererName = "nightjar_metal";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
    return;
  }
  ImGui_ImplSDL2_InitForOpenGL(window, SDL_GL_GetCurrentContext());
#ifdef NJ_GLES
  ImGui_ImplOpenGL3_Init("#version 300 es"_g);
#else
  if (nj::angle::on) ImGui_ImplOpenGL3_Init("#version 300 es"_g);
  else ImGui_ImplOpenGL3_Init("#version 150"_g);
#endif
}

void imgui_shutdown() {
  if (metal::active()) {
    for (ImTextureData *tex : ImGui::GetPlatformIO().Textures)
      if (tex->RefCount == 1 && tex->TexID != ImTextureID_Invalid) {
        metal::drop_texture((uint64_t)tex->TexID);
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
      }
    ImGuiIO &io = ImGui::GetIO();
    io.BackendRendererName = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
  } else {
    ImGui_ImplOpenGL3_Shutdown();
  }
  ImGui_ImplSDL2_Shutdown();
}

void imgui_new_frame() {
  if (!metal::active()) ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplSDL2_NewFrame();
}

void imgui_render(ImDrawData *data, int draw_w, int draw_h) {
  if (metal::active()) {
    metal::imgui(data);
    return;
  }
  nj_fbo(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, draw_w, draw_h);
  ImGui_ImplOpenGL3_RenderDrawData(data);
}

void set_vsync(bool on) {
  if (metal::active()) metal::set_vsync(on);
  else SDL_GL_SetSwapInterval(on ? 1 : 0);
}

}  // namespace nj::ui_gpu
