// Native Metal output (macOS, in development): the window's CAMetalLayer, driven directly instead of through
// OpenGL. Chosen in the settings (graphics_api = "metal-native") or by NJ_GRAPHICS, which wins; if anything is missing the game starts with OpenGL.
// So far it clears, shows the menus and presents in step with the display; the game's picture comes with the renderer
// (docs/METAL_NATIVE.md). One thread (the host loop) calls everything here.
#pragma once
#include "runtime/gx/frame_renderer.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;
struct ImDrawData;

namespace nj::runtime::metal_native {

#if defined(__APPLE__) && !defined(NJ_MOBILE)
bool wanted();                    // graphics_api setting, or NJ_GRAPHICS
bool metal4_available();          // this computer has Metal 4
bool metal4_active();             // the open renderer sends its work with Metal 4
bool active();                    // open() succeeded: no OpenGL context exists, no gl* function may be called
bool open(SDL_Window *window);    // window made with SDL_WINDOW_METAL; false (reason logged): fall back
void close();
bool open_offscreen();             // no window and no layer: replays (FifoReplay)
const char *device_name();
void set_vsync(bool on);

// One picture: begin() waits for the display and clears, imgui() draws a menu over it, present() shows it.
// begin() is false when there is nothing to draw into (hidden window): imgui() and present() then do nothing.
bool begin(float r, float g, float b);
// The game's picture into the window: src = (x0, y0, x1, y1) in pixels of the EFB, dst = (x, y, w, h) in pixels of the window,
// both from the top left. Reduced by area in linear light, as present_area.cpp.
void draw_game(const float src[4], const float dst[4], float gain = 1);   // gain: the brightness of the game's options
void draw_movie(const uint8_t *rgba, int w, int h, const float src[4], const float dst[4], float gain = 1);
// The window without menus, in the texture `made` (created when 0), for the menu's background. First row at the bottom.
bool capture(uint64_t &made, int w, int h);
void imgui(ImDrawData *data);
void present();
// Write the next presented picture to `path` (BMP), as it is on the screen.
void request_shot(const std::string &path);

uint64_t make_texture(int w, int h, const uint8_t *rgba);   // ImTextureID
void drop_texture(uint64_t id);

// Stands in for the renderer until it exists: takes the game's pictures and draws nothing.
std::unique_ptr<gx::FrameRenderer> make_renderer();
// The shaders known before the game asks for them (renderer_metal.mm): made by several threads from prepare_start() on, then behind the
// game from prepare_quietly() on.
void prepare_start();
void prepare_progress(unsigned &done, unsigned &total);
void prepare_quietly();
// The game's picture (EFB): cleared from outside, and read back once the GPU is done (RGBA, first line at the top).
void efb_clear(const float rgba[4], float depth);
bool efb_read(std::vector<uint8_t> &rgba, int &w, int &h);
#else
inline bool wanted() { return false; }
inline bool active() { return false; }
inline bool metal4_available() { return false; }
inline bool metal4_active() { return false; }
inline bool open(SDL_Window *) { return false; }
inline void close() {}
inline bool open_offscreen() { return false; }
inline void prepare_start() {}
inline void prepare_progress(unsigned &done, unsigned &total) { done = total = 0; }
inline void prepare_quietly() {}
inline void efb_clear(const float *, float) {}
inline bool efb_read(std::vector<uint8_t> &, int &, int &) { return false; }
inline const char *device_name() { return ""; }
inline void set_vsync(bool) {}
inline bool begin(float, float, float) { return false; }
inline void draw_game(const float *, const float *, float = 1) {}
inline void draw_movie(const uint8_t *, int, int, const float *, const float *, float = 1) {}
inline bool capture(uint64_t &, int, int) { return false; }
inline void imgui(ImDrawData *) {}
inline void present() {}
inline void request_shot(const std::string &) {}
inline uint64_t make_texture(int, int, const uint8_t *) { return 0; }
inline void drop_texture(uint64_t) {}
inline std::unique_ptr<gx::FrameRenderer> make_renderer() { return nullptr; }
#endif

}  // namespace nj::runtime::metal_native
