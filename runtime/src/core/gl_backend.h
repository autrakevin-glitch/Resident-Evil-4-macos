// Showing the picture in step with the display (metal_sync.cpp).
#pragma once
#include "common/gl.h"
#ifndef NJ_GLES
struct SDL_Window;
namespace nj::runtime {
// OpenGL: shows the picture; the two times are only for the report of NJ_TIRONES.
void gl_backend_swap(SDL_Window *window, double prepare_ms, double render_ms);
// Waits for the next refresh of the display (50 ms at most); refreshes since the previous call, 0 if it cannot tell.
unsigned display_wait_tick();
}
#endif
