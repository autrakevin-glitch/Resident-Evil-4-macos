#pragma once
// F10 > Crosshair: before it is turned on, a question, because it brings a camera of its own (input/shoulder_camera.h).
#include "rmenu.h"

union SDL_Event;

namespace nj::runtime::gfx::crosshair_notice {

void ask();                      // the player turns the crosshair on
void menu_opened();              // it was already on before this camera existed: said once
bool event(const SDL_Event &e);  // true: the event was for the question, the menu must not see it
bool busy();                     // the menu below must not read the pad
void draw(const nj::rmenu::Skin &sk, ImVec2 size, float dp);
void cancel();                   // the menu closes

}  // namespace nj::runtime::gfx::crosshair_notice
