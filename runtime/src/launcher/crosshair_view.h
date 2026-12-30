#pragma once
#include "imgui.h"

namespace nj::runtime::gfx {

// The crosshair of the settings around c; h: height of the 4:3 picture it is drawn over.
void crosshair_draw(ImDrawList *dl, ImVec2 c, float h, bool enemy);
// Whether the game shows something the crosshair belongs to, and where, in ImGui units. Drawn by the overlay of the game (settings_menu.cpp).
bool crosshair_place(int draw_w, int draw_h, ImVec2 display, ImVec2 &at, float &h, bool &enemy);

}  // namespace nj::runtime::gfx
