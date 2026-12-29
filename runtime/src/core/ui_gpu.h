// What the launcher and the menus need from the graphics API, so that they do not care which one is running:
// OpenGL (or OpenGL through ANGLE) or native Metal.
#pragma once
#include "imgui.h"

struct SDL_Window;

namespace nj::ui_gpu {

// Texture for ImDrawList::AddImage: linear filter, clamped edges. `channels` is 3 or 4 (rows packed). 0 if it failed.
ImTextureID make_texture(int w, int h, int channels, const void *pixels);
void drop_texture(ImTextureID id);

// The current ImGui context.
void imgui_init(SDL_Window *window);
void imgui_shutdown();
void imgui_new_frame();                                   // graphics and SDL backends; ImGui::NewFrame() is the caller's
void imgui_render(ImDrawData *data, int draw_w, int draw_h);   // over the window's picture

void set_vsync(bool on);

}  // namespace nj::ui_gpu
