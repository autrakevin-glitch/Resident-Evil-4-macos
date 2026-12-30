// The OpenGL texture calls of the texture cache, carried out by Metal (metal_internal.h). Compiled with ARC.
#include "common/gl.h"

#include "../../core/metal_internal.h"
#include "runtime/hd_image.h"
#include "runtime/log.h"
#include "runtime/texture_cache_gl.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace nj::runtime::metal_native {
namespace {

struct Level {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
};
struct Tex {
  id<MTLTexture> tex = nil;
  std::vector<Level> levels;   // received since the last use, not on the GPU yet
  bool make_mips = false;
};
std::unordered_map<GLuint, Tex> s_tex;
GLuint s_next = 1, s_bound[32] = {};
GLint s_unit = 0;

Tex *bound() {
  const auto it = s_tex.find(s_bound[s_unit]);
  return it == s_tex.end() ? nullptr : &it->second;
}

void APIENTRY gen_textures(GLsizei n, GLuint *names) {
  for (GLsizei i = 0; i < n; ++i) s_tex[names[i] = s_next++] = {};
}
void APIENTRY delete_textures(GLsizei n, const GLuint *names) {
  for (GLsizei i = 0; i < n; ++i) s_tex.erase(names[i]);   // command buffers keep the textures they use
}
void APIENTRY bind_texture(GLenum, GLuint name) { s_bound[s_unit] = name; }
void APIENTRY active_texture(GLenum unit) { s_unit = (GLint)std::min<GLenum>(unit - GL_TEXTURE0, 31); }
void APIENTRY get_integer(GLenum what, GLint *v) { *v = what == GL_ACTIVE_TEXTURE ? GL_TEXTURE0 + s_unit : 0; }
void APIENTRY tex_parameter(GLenum, GLenum, GLint) {}   // filters, wrapping and level ranges are in the renderer's samplers
GLenum APIENTRY get_error() { return GL_NO_ERROR; }

void APIENTRY tex_image(GLenum, GLint level, GLint, GLsizei w, GLsizei h, GLint, GLenum format, GLenum type, const void *px) {
  Tex *t = bound();
  if (!t || !px || level < 0 || level > 15 || w <= 0 || h <= 0) return;
  if (format != GL_RGBA || type != GL_UNSIGNED_BYTE) {
    NJ_ERR << "[METAL-N] texture format not expected: " << format << "/" << type << std::endl;
    return;
  }
  if (level == 0) {
    t->levels.clear();
    t->make_mips = false;
  }
  if ((size_t)level >= t->levels.size()) t->levels.resize((size_t)level + 1);
  Level &l = t->levels[(size_t)level];
  l.w = w;
  l.h = h;
  l.px.assign((const uint8_t *)px, (const uint8_t *)px + (size_t)w * h * 4);
}
void APIENTRY generate_mipmap(GLenum) {
  if (Tex *t = bound()) t->make_mips = true;
}

struct Made { id<MTLTexture> tex = nil; };

std::shared_ptr<void> hd_make(const nj::hd::Image &im) {   // any thread
  if (im.levels.empty()) return nullptr;
  @autoreleasepool {
    const MTLPixelFormat f = im.format == nj::hd::Format::BC1   ? MTLPixelFormatBC1_RGBA
                             : im.format == nj::hd::Format::BC3 ? MTLPixelFormatBC3_RGBA
                                                                : MTLPixelFormatRGBA8Unorm;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f
                                                                                 width:(NSUInteger)im.levels[0].w
                                                                                height:(NSUInteger)im.levels[0].h
                                                                             mipmapped:NO];
    d.mipmapLevelCount = im.levels.size();
    d.usage = MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModeShared;
    auto made = std::make_shared<Made>();
    made->tex = [device() newTextureWithDescriptor:d];
    if (!made->tex) return nullptr;
    for (size_t i = 0; i < im.levels.size(); ++i) {
      const nj::hd::Level &l = im.levels[i];
      const size_t row = im.format == nj::hd::Format::RGBA8 ? (size_t)l.w * 4 : nj::hd::level_bytes(im.format, l.w, 4);
      [made->tex replaceRegion:MTLRegionMake2D(0, 0, l.w, l.h) mipmapLevel:i withBytes:&im.data[l.at] bytesPerRow:row];
    }
    return made;
  }
}
void hd_attach(GLuint name, const std::shared_ptr<void> &made) {
  const auto it = s_tex.find(name);
  if (it == s_tex.end() || !made) return;
  it->second.tex = static_cast<Made *>(made.get())->tex;
  it->second.levels.clear();
}

}  // namespace

void textures_install() {
  if ([device() supportsBCTextureCompression]) {
    hle::g_hd_make = hd_make;
    hle::g_hd_attach = hd_attach;
  }
  glad_glGenTextures = gen_textures;
  glad_glDeleteTextures = delete_textures;
  glad_glBindTexture = bind_texture;
  glad_glActiveTexture = active_texture;
  glad_glGetIntegerv = get_integer;
  glad_glTexParameteri = tex_parameter;
  glad_glGetError = get_error;
  glad_glTexImage2D = tex_image;
  glad_glGenerateMipmap = generate_mipmap;
}

id<MTLTexture> texture_named(uint32_t name) {
  const auto it = s_tex.find(name);
  if (it == s_tex.end()) return nil;
  Tex &t = it->second;
  if (t.levels.empty()) return t.tex;
  const Level &base = t.levels[0];
  if (base.px.empty()) return t.tex;
  NSUInteger count = 0;
  if (t.make_mips) {
    for (int m = std::max(base.w, base.h); m; m >>= 1) ++count;
  } else {   // the chain ends at the first level that does not follow the previous one
    for (const Level &l : t.levels) {
      if (l.px.empty() || l.w != std::max(1, base.w >> count) || l.h != std::max(1, base.h >> count)) break;
      ++count;
    }
  }
  MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                               width:(NSUInteger)base.w
                                                                              height:(NSUInteger)base.h
                                                                           mipmapped:NO];
  d.mipmapLevelCount = count;
  d.usage = MTLTextureUsageShaderRead;
  d.storageMode = MTLStorageModeShared;
  id<MTLTexture> made = [device() newTextureWithDescriptor:d];
  if (!made) return t.tex;
  for (NSUInteger i = 0; i < (t.make_mips ? 1 : count); ++i) {
    const Level &l = t.levels[i];
    [made replaceRegion:MTLRegionMake2D(0, 0, l.w, l.h) mipmapLevel:i withBytes:l.px.data() bytesPerRow:(NSUInteger)l.w * 4];
  }
  if (t.make_mips && count > 1) {   // committed now, so before the picture that will read it
    id<MTLCommandBuffer> c = [queue() commandBuffer];
    id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
    [b generateMipmapsForTexture:made];
    [b endEncoding];
    [c commit];
  }
  t.tex = made;
  t.levels.clear();
  t.levels.shrink_to_fit();
  return made;
}

}  // namespace nj::runtime::metal_native
