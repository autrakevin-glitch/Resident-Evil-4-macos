#pragma once
// F10 > Keyboard and mouse: one line per action with its two keys, and the speed of the mouse.
#include "rmenu.h"

union SDL_Event;

namespace nj::runtime::gfx::keys_page {

nj::rmenu::Option row(int act);                        // the line of one action (input::Act), also for other pages
nj::rmenu::Category category();                       // rebuilt every picture, like the other pages
bool event(const SDL_Event &e);                       // true: the event chose a key or answered the question, the menu must not see it
void draw_dialog(const nj::rmenu::Skin &sk, ImVec2 size, float dp);   // the question about a key already in use, over the menu
void cancel();                                        // the menu closes

}  // namespace nj::runtime::gfx::keys_page
