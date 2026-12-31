// Small drawing helpers shared by the looks of the menu (menu_theme.cpp, menu_briefcase.cpp...).
#pragma once
#include "menu_theme.h"

namespace nj::rmenu::ink {

ImU32 mix(ImU32 a, ImU32 b, float t);
ImU32 fade(ImU32 c, float a);
void triangle(ImDrawList *dl, ImVec2 c, float r, char way, ImU32 col);   // way: < > ^ v
void forest(ImDrawList *dl, ImVec2 size, float t, ImU32 sky, ImU32 far, ImU32 near);
void blurred(ImDrawList *dl, ImVec2 size, const Skin::Tex &shot, float radius, ImU32 without);
ImFont *system_font(ImGuiIO &io, const char *file, int index, float px);   // file: inside /System/Library/Fonts

}  // namespace nj::rmenu::ink

namespace nj::rmenu {
extern const Theme &kBriefcase, &kCaseFile, &kGothic, &kGlass;
}
