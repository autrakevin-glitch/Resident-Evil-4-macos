// The looks of the menu and of the start screen. A theme only draws: where things go, fonts, colours, panels, background, progress bar.
// What a key, the mouse or the pad does is the same for all of them (menu_panes.cpp). Everything here is drawn by our own code.
#pragma once
#include <string>
#include <vector>

#include "rmenu.h"

namespace nj::rmenu {

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float w() const { return x1 - x0; }
    float h() const { return y1 - y0; }
    float cy() const { return (y0 + y1) * 0.5f; }
    bool has(ImVec2 p) const { return p.x >= x0 && p.x < x1 && p.y >= y0 && p.y < y1; }
};

struct Fonts { ImFont *title = nullptr, *text = nullptr, *strong = nullptr; };

struct Palette {
    ImU32 text, on, dim, off, accent, line, warn;   // on: what is chosen; off: not available now
    ImU32 panel = IM_COL32(24, 26, 27, 255), panel_hi = IM_COL32(52, 55, 56, 255), edge = IM_COL32(84, 88, 88, 255);   // boxes of the keys, questions
};

struct Pen {
    ImDrawList *dl;
    Fonts f;
    Palette c;
    Translate tr;
    ImVec2 size;
    float dp;     // a 450th of the height
    float t;      // seconds
    float open = 1.0f;   // 0 shut .. 1 open (Layout::shut)
    float width(ImFont *font, const char *s, float px) const { return font->CalcTextSizeA(px, 1e9f, 0.0f, s).x; }
    // Never cut off: smaller first, then on two lines. align: 0 left, 1 right, 2 centre. Centred on the height of the box.
    void fit(ImFont *font, float px, const Box &b, ImU32 col, const char *s, int align = 0) const;
    // Wrapped text; returns its height.
    float wrap(ImFont *font, float px, ImVec2 p, float w, ImU32 col, const char *s, bool paint = true) const;
};

struct Layout {
    std::vector<Box> section;
    bool tabs = false;          // the sections are above the settings: down goes into them
    bool shut = false;          // the settings are only seen once a section is chosen
    Box rows, hint, preview;
    float row_h = 0;
    float foot_x = 0, foot_y = 0;
};

struct Hit { Box b; int what; };   // what: kStepBack, kStepOn, or the place of the choice to take
constexpr int kStepBack = -2, kStepOn = -1;

struct StartScreen {
    const char *title = "", *sub = "", *notice = "";
    std::string line, detail, foot;   // state, explanation, what a key does
    float progress = -1.0f;           // 0..1; below 0: no bar
};

class Theme {
public:
    virtual ~Theme() = default;
    virtual Palette palette() const = 0;
    virtual Fonts fonts(ImGuiIO &io, float px) const = 0;                    // all null: this theme cannot be used here
    virtual Layout layout(const Pen &p, int sections) const = 0;
    virtual void background(const Pen &p, const Skin::Tex &shot) const = 0;  // shot: the game when the menu opened
    virtual void frame(const Pen &p, const Layout &l, const char *title, const char *section) const = 0;
    virtual void section(const Pen &p, const Box &b, int i, const char *label, bool open, bool focus, bool hover) const = 0;
    virtual void row(const Pen &p, const Box &b, bool chosen, bool hover) const = 0;
    virtual void label(const Pen &p, const Box &b, float px, ImU32 col, const char *text, bool /*value*/) const { p.fit(p.f.text, px, b, col, text); }   // value: something comes at its right
    virtual void heading(const Pen &p, const Box &b, const char *text) const = 0;
    // Where each setting goes, from the corner of Layout::rows; false: one under the other. The ones much taller than row_h are objects:
    // name on top, value at the bottom, picture() between them, and the arrows move from one to the next.
    virtual bool arrange(const Layout &, const std::vector<Option> &, std::vector<Box> &) const { return false; }
    virtual void picture(const Pen &, const Box &, const Option &, bool /*chosen*/) const {}
    virtual void over(const Pen &, const Layout &) const {}                  // after the settings
    // Value at the right of a row. `names` are already translated.
    virtual void choice(const Pen &p, const Box &b, const std::vector<const char *> &names, int now, bool toggle, bool chosen, bool enabled, std::vector<Hit> &hits) const;
    virtual void slider(const Pen &p, const Box &b, float f, int value, bool chosen, bool enabled, Box &track) const;
    virtual void start(const Pen &p, const StartScreen &s) const = 0;
    virtual Box start_column(const Pen &p) const = 0;                        // where the start screen asks for the discs
};

// The styles of F10 > Display > Menu style, in the order of the list. Classic (no theme) is the last one.
int style_count();
const char *style_name(int i);                  // to show (key of translation)
const char *style_id(int i);                    // to save
int style_of_id(const std::string &id);         // unknown: the first one
const Theme *theme(int style);                  // nullptr: Classic
Fonts theme_fonts(ImGuiIO &io, int style, float px);
const char *upper_case(const char *t);          // with accents; the last 16 results stay valid

enum class Foot { List, Classic, Grid, Held };
struct FootItem { const char *keys[4]; int pad; const char *text; };   // keys: name of the key, or "<" ">" "^" "v"; pad: 0 stick, 1 A, 2 B, 3 L/R
void footer(const Pen &p, const Skin &sk, float x, float y, bool keys, Foot what);
bool draw_panes(std::vector<Category> &sections, State &st, const Theme &th, const Fonts &f, const Skin &sk, Translate tr, ImVec2 size, float dp, bool keys, bool &quit);

}  // namespace nj::rmenu
