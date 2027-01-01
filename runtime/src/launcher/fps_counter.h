// The performance counter: pictures per second and the other figures of core/perf_figures.h, in the style of F10 > Display > Performance counter.
// Drawn by our own code with the fonts of the system; the settings are Config::counter_*.
#pragma once
#include "imgui.h"
#include "menu_theme.h"

namespace nj::runtime::perf { struct Figures; }

namespace nj::runtime::gfx::fps_counter {

// The large digits of each style, `px`: size of the text of the menus. Before the picture of the letters is made.
void add_fonts(ImGuiIO &io, float px);

struct Look {
    nj::rmenu::Fonts text;                       // small letters of the styles that do not follow the menu
    nj::rmenu::Fonts menu;                       // of the menu style in use; empty: Classic
    const nj::rmenu::Theme *theme = nullptr;     // nullptr: Classic
    int menu_style = 0;
    const char *engine = "";
    bool small = false;                          // the case, the map, the merchant: the other corners hold tabs, money and life
    int hz = 0;                                  // of the display; 0: not known
};
// In the area a..b (the window, or the picture of the menu). unit: a 390th of the height of the window at 100 %.
// keep_off: what it must not cover (the gauge of the game), or nullptr.
void draw(ImDrawList *dl, ImVec2 a, ImVec2 b, float unit, const perf::Figures &f, const Look &look, const ImVec4 *keep_off = nullptr);
// With "only when it drops": whether it is on the screen now, 0..1.
float seen(const perf::Figures &f, double now);
perf::Figures sample(double t);                  // made-up figures, only for the picture of the menu

}  // namespace nj::runtime::gfx::fps_counter
