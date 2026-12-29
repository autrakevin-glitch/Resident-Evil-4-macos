// Shared between the Objective-C++ files of the native Metal renderer only.
#pragma once
#import <Metal/Metal.h>
#include <cstdint>

namespace nj::runtime::metal_native {
id<MTLDevice> device();
id<MTLCommandQueue> queue();
id<MTLTexture> efb_color();   // the game's picture, first line at the top; nil before the first one

// The texture cache (hle/texture_cache_gl.cpp) decodes, recognises, replaces and forgets the game's textures through a few
// OpenGL calls. Without an OpenGL context those few functions are ours: the cache stays one piece of code for all renderers.
void textures_install();
id<MTLTexture> texture_named(uint32_t name);   // nil: unknown or never filled
}
