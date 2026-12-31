// The looks "Case file", "Gothic" and "Glass". Everything is drawn here with lines and shapes of our own.
#include <algorithm>
#include <cmath>

#include "menu_draw.h"
#include "runtime/brand.h"

namespace nj::rmenu {
namespace {

using namespace ink;

ImVec2 v(float x, float y) { return ImVec2(x, y); }
void fill(ImDrawList *dl, const Box &b, ImU32 c, float r = 0, ImDrawFlags f = 0) { dl->AddRectFilled(v(b.x0, b.y0), v(b.x1, b.y1), c, r, f); }
void edge(ImDrawList *dl, const Box &b, ImU32 c, float r, float w) { dl->AddRect(v(b.x0, b.y0), v(b.x1, b.y1), c, r, 0, w); }
void across(ImDrawList *dl, const Box &b, ImU32 l, ImU32 r) { dl->AddRectFilledMultiColor(v(b.x0, b.y0), v(b.x1, b.y1), l, r, r, l); }
void downward(ImDrawList *dl, const Box &b, ImU32 t, ImU32 u) { dl->AddRectFilledMultiColor(v(b.x0, b.y0), v(b.x1, b.y1), t, t, u, u); }

// What has been drawn since `from` turns around c.
void turn(ImDrawList *dl, int from, ImVec2 c, float a) {
    const float s = std::sin(a), k = std::cos(a);
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        ImVec2 &p = dl->VtxBuffer[i].pos;
        const float x = p.x - c.x, y = p.y - c.y;
        p = v(c.x + x * k - y * s, c.y + x * s + y * k);
    }
}

// ---- Case file ----------------------------------------------------------------------------------------------------------------
constexpr ImU32 kPaper = IM_COL32(217, 205, 176, 255), kPaperLo = IM_COL32(188, 172, 138, 255), kInk = IM_COL32(44, 36, 28, 255), kRed = IM_COL32(155, 28, 20, 255);

class CaseFile final : public Theme {
public:
    Palette palette() const override {
        return {kInk, kRed, IM_COL32(92, 78, 60, 255), IM_COL32(150, 136, 110, 255), kRed, IM_COL32(80, 62, 40, 70), kRed, IM_COL32(232, 223, 198, 255), IM_COL32(246, 238, 216, 255), IM_COL32(120, 98, 68, 255)};
    }
    Fonts fonts(ImGuiIO &io, float px) const override {
        return {system_font(io, "Supplemental/AmericanTypewriter.ttc", 2, px), system_font(io, "Supplemental/AmericanTypewriter.ttc", 0, px), system_font(io, "Supplemental/AmericanTypewriter.ttc", 2, px)};
    }
    Layout layout(const Pen &p, int n) const override {
        Layout l;
        l.tabs = true;
        const float dp = p.dp, W = p.size.x, H = p.size.y, x0 = 34 * dp, w = (W - 2 * x0) / (float)std::max(1, n), side = photo(p).x0 - 18 * dp;
        for (int i = 0; i < n; ++i) l.section.push_back({x0 + i * w, 16 * dp, x0 + (i + 1) * w - 3 * dp, 42 * dp});
        l.rows = {44 * dp, 88 * dp, side, H - 82 * dp};
        l.row_h = 20.5f * dp;
        l.hint = {53 * dp, H - 74 * dp, side, H - 42 * dp};
        l.preview = {photo(p).x0, photo(p).y1 + 24 * dp, W - 44 * dp, H - 44 * dp};
        l.foot_x = 53 * dp;
        l.foot_y = H - 34 * dp;
        return l;
    }
    void background(const Pen &p, const Skin::Tex &shot) const override {
        const float dp = p.dp;
        desk(p);
        sheet(p, {24 * dp, 42 * dp, p.size.x - 24 * dp, p.size.y - 14 * dp});
        const Box b = photo(p);   // a photo of the game, with its clip
        const int from = p.dl->VtxBuffer.Size;
        fill(p.dl, {b.x0 + 2 * dp, b.y0 + 3 * dp, b.x1 + 3 * dp, b.y1 + 4 * dp}, IM_COL32(0, 0, 0, 70));
        fill(p.dl, b, IM_COL32(242, 238, 226, 255));
        const Box in{b.x0 + 5 * dp, b.y0 + 5 * dp, b.x1 - 5 * dp, b.y1 - 13 * dp};
        fill(p.dl, in, IM_COL32(52, 48, 42, 255));
        if (shot.id) p.dl->AddImage(shot.id, v(in.x0, in.y0), v(in.x1, in.y1), v(0, 1), v(1, 0), IM_COL32(236, 222, 196, 255));
        const float cx = b.x0 + b.w() * 0.24f;
        p.dl->AddRect(v(cx, b.y0 - 11 * dp), v(cx + 8 * dp, b.y0 + 17 * dp), IM_COL32(104, 106, 108, 255), 4 * dp, 0, 1.4f * dp);
        p.dl->AddRect(v(cx + 2 * dp, b.y0 - 6 * dp), v(cx + 6 * dp, b.y0 + 12 * dp), IM_COL32(150, 152, 154, 255), 2 * dp, 0, 1.2f * dp);
        turn(p.dl, from, v((b.x0 + b.x1) * 0.5f, b.cy()), 0.035f);
    }
    void frame(const Pen &p, const Layout &l, const char *title, const char *section) const override {
        const float dp = p.dp;
        p.fit(p.f.title, 15 * dp, {l.rows.x0 + 9 * dp, 54 * dp, l.rows.x1, 76 * dp}, kInk, section);
        p.fit(p.f.text, 8 * dp, {l.rows.x0 + l.rows.w() * 0.6f, 58 * dp, l.rows.x1 - 9 * dp, 74 * dp}, p.c.dim, title, 1);
        for (float y : {79.0f, 81.0f}) p.dl->AddLine(v(l.rows.x0, y * dp), v(l.rows.x1, y * dp), fade(kInk, 0.6f), 0.7f * dp);
    }
    void section(const Pen &p, const Box &b, int, const char *label, bool open, bool focus, bool hover) const override {
        const float dp = p.dp, up = open ? 3 * dp : 0;
        const ImU32 c = open ? kPaper : hover ? IM_COL32(204, 188, 152, 255) : IM_COL32(176, 156, 118, 255);
        const ImVec2 q[] = {v(b.x0, b.y1 + (open ? 1.5f * dp : 0)), v(b.x0 + 5 * dp, b.y0 - up + 2 * dp), v(b.x0 + 8 * dp, b.y0 - up), v(b.x1 - 8 * dp, b.y0 - up), v(b.x1 - 5 * dp, b.y0 - up + 2 * dp), v(b.x1, b.y1 + (open ? 1.5f * dp : 0))};
        p.dl->AddConvexPolyFilled(q, 6, c);
        p.dl->AddPolyline(q, 6, IM_COL32(84, 64, 40, 160), 0, 0.8f * dp);
        p.fit(p.f.strong, 8.8f * dp, {b.x0 + 9 * dp, b.y0 - up, b.x1 - 9 * dp, b.y1}, open ? kRed : kInk, label, 2);
        if (open && focus) p.dl->AddLine(v(b.x0 + 14 * dp, b.y1 - 4 * dp), v(b.x1 - 14 * dp, b.y1 - 4 * dp), kRed, 1.4f * dp);
    }
    void row(const Pen &p, const Box &b, bool chosen, bool hover) const override {
        if (chosen) fill(p.dl, b, IM_COL32(155, 28, 20, 30));
        else if (hover) fill(p.dl, b, IM_COL32(90, 70, 44, 24));
        if (chosen) triangle(p.dl, v(b.x0 + 4 * p.dp, b.cy()), 2.4f * p.dp, '>', kRed);
    }
    void label(const Pen &p, const Box &b, float px, ImU32 col, const char *text, bool value) const override {
        Theme::label(p, b, px, col, text, value);
        if (value) dots(p, b.x0 + std::min(b.w(), p.width(p.f.text, text, px)) + 5 * p.dp, b.x1 + 4 * p.dp, b.cy() + px * 0.3f);
    }
    void choice(const Pen &p, const Box &b, const std::vector<const char *> &names, int now, bool toggle, bool chosen, bool en, std::vector<Hit> &hits) const override {
        const float w = p.width(p.f.text, names[(size_t)std::clamp(now, 0, (int)names.size() - 1)], 9 * p.dp);
        dots(p, b.x0, b.x1 - w - 29 * p.dp, b.cy() + 2.7f * p.dp);
        Theme::choice(p, b, names, now, toggle, chosen, en, hits);
    }
    void heading(const Pen &p, const Box &b, const char *text) const override {
        p.fit(p.f.strong, 9 * p.dp, {b.x0 + 9 * p.dp, b.y0 + 4 * p.dp, b.x1 - 9 * p.dp, b.y1}, p.c.dim, upper_case(text));
        p.dl->AddLine(v(b.x0 + 9 * p.dp, b.y1 - 1), v(b.x1, b.y1 - 1), fade(kInk, 0.5f), 0.7f * p.dp);
    }
    void start(const Pen &p, const StartScreen &s) const override {
        const float dp = p.dp, H = p.size.y;
        desk(p);
        const Box b = folder(p);
        const ImVec2 tab[] = {v(b.x0 + 18 * dp, b.y0 + 1), v(b.x0 + 26 * dp, b.y0 - 17 * dp), v(b.x0 + 142 * dp, b.y0 - 17 * dp), v(b.x0 + 150 * dp, b.y0 + 1)};
        p.dl->AddConvexPolyFilled(tab, 4, IM_COL32(176, 156, 118, 255));
        p.fit(p.f.text, 8 * dp, {b.x0 + 30 * dp, b.y0 - 16 * dp, b.x0 + 138 * dp, b.y0}, kInk, NJ_APP_NAME, 2);
        sheet(p, b);
        const float x0 = b.x0 + 34 * dp, x1 = b.x1 - 34 * dp, y = b.y0;
        if (*s.title) {
            p.fit(p.f.title, 37 * dp, {x0, y + 26 * dp, x1, y + 70 * dp}, kInk, s.title);
            p.fit(p.f.text, 10 * dp, {x0, y + 72 * dp, x1 - 130 * dp, y + 88 * dp}, p.c.dim, s.sub);
            p.dl->AddLine(v(x0, y + 94 * dp), v(x1, y + 94 * dp), fade(kInk, 0.6f), 0.8f * dp);
        }
        const bool bar = s.progress >= 0.0f;
        {   // the stamp, always clear of the title
            const float w = 108 * dp, h = 27 * dp;
            const ImVec2 c(x1 - w * 0.5f, bar ? y + 142 * dp : b.y1 - 52 * dp);
            const int from = p.dl->VtxBuffer.Size;
            const Box q{c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f};
            edge(p.dl, q, fade(kRed, 0.75f), 3 * dp, 2 * dp);
            p.fit(p.f.title, 15 * dp, {q.x0 + 7 * dp, q.y0, q.x1 - 7 * dp, q.y1}, fade(kRed, 0.8f), p.tr("UNOFFICIAL"), 2);
            turn(p.dl, from, c, -0.13f);
        }
        if (bar) {
            p.fit(p.f.text, 10 * dp, {x0, b.y1 - 104 * dp, x1, b.y1 - 88 * dp}, kInk, s.line.c_str());
            const Box q{x0, b.y1 - 82 * dp, x1, b.y1 - 70 * dp};
            edge(p.dl, q, kInk, 0, 1.0f * dp);
            const float in = q.w() - 5 * dp;
            for (float x = 0; x < in * std::clamp(s.progress, 0.0f, 1.0f); x += 6 * dp) fill(p.dl, {q.x0 + 2.5f * dp + x, q.y0 + 2.5f * dp, q.x0 + 2.5f * dp + std::min(in, x + 4.4f * dp), q.y1 - 2.5f * dp}, kRed);
            p.wrap(p.f.text, 8.2f * dp, v(x0, b.y1 - 60 * dp), x1 - x0, p.c.dim, s.detail.c_str());
        }
        p.fit(p.f.text, 7.8f * dp, {x0, b.y1 - 24 * dp, x1, b.y1 - 10 * dp}, p.c.dim, s.foot.empty() ? s.notice : s.foot.c_str());
        (void)H;
    }
    Box start_column(const Pen &p) const override {
        const Box b = folder(p);
        return {b.x0 + 34 * p.dp, b.y0 + 108 * p.dp, b.x1 - 34 * p.dp, b.y1 - 30 * p.dp};
    }

private:
    static Box photo(const Pen &p) {
        const float w = std::min(p.size.x * 0.25f, 190 * p.dp);
        return {p.size.x - 48 * p.dp - w, 68 * p.dp, p.size.x - 48 * p.dp, 68 * p.dp + w * 0.66f + 18 * p.dp};
    }
    static Box folder(const Pen &p) {
        const float w = std::min(p.size.x - 80 * p.dp, 480 * p.dp), x = (p.size.x - w) * 0.5f;
        return {x, 52 * p.dp, x + w, p.size.y - 36 * p.dp};
    }
    static void dots(const Pen &p, float a, float b, float y) {
        for (float x = std::ceil(a / (4 * p.dp)) * 4 * p.dp; x < b; x += 4 * p.dp) p.dl->AddCircleFilled(v(x, y), 0.55f * p.dp, fade(p.c.dim, 0.7f), 6);
    }
    static void desk(const Pen &p) {
        const float dp = p.dp, W = p.size.x, H = p.size.y, plank = 58 * dp;
        fill(p.dl, {0, 0, W, H}, IM_COL32(52, 33, 21, 255));
        int k = 0;
        for (float y = 0; y < H; y += plank, ++k) {
            fill(p.dl, {0, y, W, y + plank}, k % 3 == 1 ? IM_COL32(58, 37, 23, 255) : k % 3 ? IM_COL32(47, 29, 18, 255) : IM_COL32(54, 34, 21, 255));
            for (int i = 1; i < 7; ++i) {   // the grain
                const float g = y + plank * i / 7.0f, a = std::sin(k * 2.3f + i) * 4 * dp;
                p.dl->AddBezierCubic(v(0, g), v(W * 0.3f, g + a), v(W * 0.6f, g - a), v(W, g + a * 0.4f), IM_COL32(24, 13, 7, 60), 0.9f * dp);
            }
            p.dl->AddLine(v(0, y), v(W, y), IM_COL32(18, 10, 6, 220), 1.4f * dp);
        }
        downward(p.dl, {0, 0, W, H}, IM_COL32(0, 0, 0, 40), IM_COL32(0, 0, 0, 130));
    }
    static void sheet(const Pen &p, const Box &b) {
        const float dp = p.dp, m = 26 * dp;
        fill(p.dl, {b.x0 + 4 * dp, b.y0 + 5 * dp, b.x1 + 5 * dp, b.y1 + 6 * dp}, IM_COL32(0, 0, 0, 90), 2 * dp);
        fill(p.dl, b, kPaper, 1.5f * dp);
        const ImU32 none = fade(kPaperLo, 0), old = fade(kPaperLo, 0.75f);
        across(p.dl, {b.x0, b.y0, b.x0 + m, b.y1}, old, none);
        across(p.dl, {b.x1 - m, b.y0, b.x1, b.y1}, none, old);
        downward(p.dl, {b.x0, b.y1 - m, b.x1, b.y1}, none, old);
        edge(p.dl, b, IM_COL32(120, 98, 66, 150), 1.5f * dp, 0.8f * dp);
    }
};

// ---- Gothic -------------------------------------------------------------------------------------------------------------------
constexpr ImU32 kGold = IM_COL32(206, 166, 92, 255), kAmber = IM_COL32(178, 116, 34, 255);

class Gothic final : public Theme {
public:
    Palette palette() const override {
        return {IM_COL32(226, 212, 182, 255), IM_COL32(255, 245, 220, 255), IM_COL32(178, 160, 126, 255), IM_COL32(120, 108, 86, 255), IM_COL32(240, 192, 96, 255), IM_COL32(206, 166, 92, 60), IM_COL32(255, 146, 96, 255),
                IM_COL32(28, 21, 14, 255), IM_COL32(74, 52, 26, 255), IM_COL32(120, 94, 54, 255)};
    }
    Fonts fonts(ImGuiIO &io, float px) const override {
        return {system_font(io, "Supplemental/Cochin.ttc", 1, px), system_font(io, "Supplemental/Cochin.ttc", 0, px), system_font(io, "Supplemental/Cochin.ttc", 1, px)};
    }
    Layout layout(const Pen &p, int n) const override {
        Layout l;
        l.tabs = true;
        const float dp = p.dp, W = p.size.x, H = p.size.y, w = std::min(W - 60 * dp, 700 * dp), x0 = (W - w) * 0.5f, step = w / (float)std::max(1, n);
        for (int i = 0; i < n; ++i) l.section.push_back({x0 + i * step, 62 * dp, x0 + (i + 1) * step, 86 * dp});
        const float rw = std::min(W - 90 * dp, 600 * dp);
        l.rows = {(W - rw) * 0.5f, 102 * dp, (W + rw) * 0.5f, H - 98 * dp};
        l.row_h = 20.5f * dp;
        l.hint = {l.rows.x0 + 9 * dp, H - 84 * dp, l.rows.x1 - 116 * dp, H - 40 * dp};
        l.preview = {l.rows.x1 - 104 * dp, H - 92 * dp, l.rows.x1 + 2 * dp, H - 36 * dp};
        l.foot_x = l.rows.x0 + 9 * dp;
        l.foot_y = H - 25 * dp;
        return l;
    }
    void background(const Pen &p, const Skin::Tex &shot) const override {
        if (shot.id) blurred(p.dl, p.size, shot, 14 * p.dp, 0);
        else night(p);
        downward(p.dl, {0, 0, p.size.x, p.size.y}, IM_COL32(30, 20, 10, 190), IM_COL32(12, 8, 4, 235));
    }
    void frame(const Pen &p, const Layout &l, const char *title, const char *) const override {
        const float dp = p.dp, cx = p.size.x * 0.5f;
        p.fit(p.f.title, 25 * dp, {30 * dp, 18 * dp, p.size.x - 30 * dp, 48 * dp}, kGold, title, 2);
        ornament(p, cx, 54 * dp, std::min(p.size.x * 0.36f, 210 * dp));
        fill(p.dl, {l.rows.x0 - 8 * dp, l.rows.y0 - 8 * dp, l.rows.x1 + 12 * dp, l.hint.y1 + 6 * dp}, IM_COL32(12, 8, 5, 130));
        edge(p.dl, {l.rows.x0 - 8 * dp, l.rows.y0 - 8 * dp, l.rows.x1 + 12 * dp, l.hint.y1 + 6 * dp}, fade(kGold, 0.35f), 0, 0.7f * dp);
        for (float x : {l.rows.x0 - 8 * dp, l.rows.x1 + 12 * dp})
            for (float y : {l.rows.y0 - 8 * dp, l.hint.y1 + 6 * dp}) diamond(p, x, y, 2.6f * dp, kGold);
    }
    void section(const Pen &p, const Box &b, int, const char *label, bool open, bool focus, bool hover) const override {
        const float dp = p.dp;
        if (open) {
            const float cx = (b.x0 + b.x1) * 0.5f;
            across(p.dl, {b.x0, b.y0, cx, b.y1}, fade(kAmber, 0), fade(kAmber, focus ? 0.6f : 0.32f));
            across(p.dl, {cx, b.y0, b.x1, b.y1}, fade(kAmber, focus ? 0.6f : 0.32f), fade(kAmber, 0));
            p.dl->AddLine(v(b.x0 + 8 * dp, b.y1), v(b.x1 - 8 * dp, b.y1), kGold, 0.9f * dp);
            diamond(p, cx, b.y1, 2.4f * dp, kGold);
        }
        p.fit(p.f.strong, 11 * dp, {b.x0 + 4 * dp, b.y0, b.x1 - 4 * dp, b.y1}, open || hover ? p.c.on : p.c.dim, label, 2);
    }
    void row(const Pen &p, const Box &b, bool chosen, bool hover) const override {
        if (chosen) across(p.dl, b, fade(kAmber, 0.85f), fade(kAmber, 0.18f));
        else if (hover) across(p.dl, b, fade(kAmber, 0.25f), fade(kAmber, 0));
        p.dl->AddLine(v(b.x0, b.y1 - 0.5f), v(b.x1, b.y1 - 0.5f), fade(kGold, 0.18f), 0.6f * p.dp);
        if (chosen) diamond(p, b.x0 + 4 * p.dp, b.cy(), 2.2f * p.dp, p.c.on);
    }
    void label(const Pen &p, const Box &b, float px, ImU32 col, const char *text, bool) const override { p.fit(p.f.text, px * 1.1f, b, col, text); }
    void heading(const Pen &p, const Box &b, const char *text) const override {
        p.fit(p.f.title, 11 * p.dp, {b.x0 + 9 * p.dp, b.y0 + 3 * p.dp, b.x1 - 9 * p.dp, b.y1}, kGold, text);
        across(p.dl, {b.x0 + 9 * p.dp, b.y1 - 1.0f * p.dp, b.x1, b.y1}, fade(kGold, 0.8f), fade(kGold, 0));
    }
    void start(const Pen &p, const StartScreen &s) const override {
        const float dp = p.dp, W = p.size.x, H = p.size.y, cx = W * 0.5f, x0 = 30 * dp, x1 = W - x0;
        night(p);
        downward(p.dl, {0, H * 0.35f, W, H}, IM_COL32(10, 6, 3, 0), IM_COL32(10, 6, 3, 225));
        const bool bar = s.progress >= 0.0f;
        const float y = bar ? H * 0.26f : 38 * dp;
        if (*s.title) {
            p.fit(p.f.title, 46 * dp, {x0 + 2 * dp, y + 2 * dp, x1 + 2 * dp, y + 58 * dp}, IM_COL32(0, 0, 0, 170), s.title, 2);
            p.fit(p.f.title, 46 * dp, {x0, y, x1, y + 56 * dp}, IM_COL32(238, 206, 140, 255), s.title, 2);
            ornament(p, cx, y + 64 * dp, std::min(W * 0.4f, 240 * dp));
            p.fit(p.f.text, 12.5f * dp, {x0, y + 72 * dp, x1, y + 90 * dp}, p.c.text, s.sub, 2);
        }
        if (bar) {
            const float w = std::min(W - 80 * dp, 380 * dp), by = H - 88 * dp;
            p.fit(p.f.text, 11 * dp, {x0, by - 24 * dp, x1, by - 8 * dp}, p.c.on, s.line.c_str(), 2);
            const Box q{cx - w * 0.5f, by, cx + w * 0.5f, by + 5 * dp};
            fill(p.dl, q, IM_COL32(10, 6, 3, 200));
            across(p.dl, {q.x0, q.y0, q.x0 + w * std::clamp(s.progress, 0.0f, 1.0f), q.y1}, kAmber, IM_COL32(246, 204, 116, 255));
            edge(p.dl, q, fade(kGold, 0.8f), 0, 0.8f * dp);
            for (float x : {q.x0, q.x1}) diamond(p, x, q.cy(), 5 * dp, kGold);
            p.fit(p.f.text, 9.5f * dp, {x0, by + 12 * dp, x1, by + 27 * dp}, p.c.text, s.detail.c_str(), 2);
        } else {
            const Box c = start_column(p), b{c.x0 - 18 * dp, c.y0 - 14 * dp, c.x1 + 18 * dp, c.y1 + 8 * dp};
            fill(p.dl, b, IM_COL32(12, 8, 5, 190));
            edge(p.dl, b, fade(kGold, 0.6f), 0, 0.8f * dp);
            for (float x : {b.x0, b.x1})
                for (float yy : {b.y0, b.y1}) diamond(p, x, yy, 3 * dp, kGold);
        }
        p.fit(p.f.text, 9.2f * dp, {x0, H - 30 * dp, x1, H - 14 * dp}, p.c.text, s.foot.empty() ? s.notice : s.foot.c_str(), 2);
    }
    Box start_column(const Pen &p) const override {
        const float w = std::min(p.size.x - 110 * p.dp, 360 * p.dp), x = (p.size.x - w) * 0.5f;
        return {x, 172 * p.dp, x + w, p.size.y - 58 * p.dp};
    }

private:
    static void night(const Pen &p) { forest(p.dl, p.size, p.t, IM_COL32(48, 32, 17, 255), IM_COL32(150, 106, 52, 255), IM_COL32(20, 12, 6, 255)); }
    static void diamond(const Pen &p, float x, float y, float r, ImU32 c) { p.dl->AddQuadFilled(v(x - r, y), v(x, y - r), v(x + r, y), v(x, y + r), c); }
    static void ornament(const Pen &p, float cx, float y, float half) {
        const float dp = p.dp;
        across(p.dl, {cx - half, y - 0.5f * dp, cx - 12 * dp, y + 0.5f * dp}, fade(kGold, 0), kGold);
        across(p.dl, {cx + 12 * dp, y - 0.5f * dp, cx + half, y + 0.5f * dp}, kGold, fade(kGold, 0));
        for (float d : {-1.0f, 1.0f}) {
            p.dl->AddBezierCubic(v(cx + d * 5 * dp, y), v(cx + d * 10 * dp, y - 7 * dp), v(cx + d * 20 * dp, y - 6 * dp), v(cx + d * 24 * dp, y), kGold, 0.9f * dp);
            p.dl->AddBezierCubic(v(cx + d * 5 * dp, y), v(cx + d * 10 * dp, y + 7 * dp), v(cx + d * 20 * dp, y + 6 * dp), v(cx + d * 24 * dp, y), kGold, 0.9f * dp);
        }
        diamond(p, cx, y, 3.6f * dp, kGold);
    }
};

// ---- Glass --------------------------------------------------------------------------------------------------------------------
constexpr ImU32 kGreen = IM_COL32(79, 174, 134, 255);

class Glass final : public Theme {
public:
    Palette palette() const override {
        return {IM_COL32(232, 238, 236, 255), IM_COL32(255, 255, 255, 255), IM_COL32(184, 196, 192, 255), IM_COL32(124, 134, 131, 255), IM_COL32(112, 212, 170, 255), IM_COL32(255, 255, 255, 38), IM_COL32(255, 170, 120, 255),
                IM_COL32(34, 44, 42, 255), IM_COL32(58, 84, 76, 255), IM_COL32(120, 136, 130, 255)};
    }
    Fonts fonts(ImGuiIO &io, float px) const override { return {system_font(io, "Avenir Next.ttc", 2, px), system_font(io, "Avenir Next.ttc", 5, px), system_font(io, "Avenir Next.ttc", 2, px)}; }
    Layout layout(const Pen &p, int n) const override {
        Layout l;
        const float dp = p.dp;
        const Box b = card(p);
        const float side = std::min(136 * dp, b.w() * 0.26f), top = b.y0 + 46 * dp, h = std::min(28 * dp, (b.y1 - 40 * dp - top) / (float)std::max(1, n));
        for (int i = 0; i < n; ++i) l.section.push_back({b.x0 + 12 * dp, top + i * h, b.x0 + side, top + (i + 1) * h - 3 * dp});
        l.rows = {b.x0 + side + 16 * dp, b.y0 + 46 * dp, b.x1 - 18 * dp, b.y1 - 72 * dp};
        l.row_h = 23 * dp;
        l.hint = {l.rows.x0 + 9 * dp, b.y1 - 62 * dp, l.rows.x1 - 120 * dp, b.y1 - 32 * dp};
        l.preview = {l.rows.x1 - 104 * dp, b.y1 - 70 * dp, l.rows.x1, b.y1 - 6 * dp};
        l.foot_x = b.x0 + 18 * dp;
        l.foot_y = b.y1 - 22 * dp;
        return l;
    }
    void background(const Pen &p, const Skin::Tex &shot) const override {
        if (shot.id) blurred(p.dl, p.size, shot, 18 * p.dp, 0);
        else woods(p);
        fill(p.dl, {0, 0, p.size.x, p.size.y}, IM_COL32(6, 12, 11, 105));
    }
    void frame(const Pen &p, const Layout &l, const char *title, const char *section) const override {
        const float dp = p.dp;
        const Box b = card(p);
        pane(p, b, 16 * dp);
        fill(p.dl, {b.x0 + 1, b.y0 + 1, l.rows.x0 - 8 * dp, b.y1 - 1}, IM_COL32(255, 255, 255, 10), 16 * dp, ImDrawFlags_RoundCornersLeft);
        p.fit(p.f.title, 14 * dp, {b.x0 + 20 * dp, b.y0 + 14 * dp, l.rows.x0 - 12 * dp, b.y0 + 36 * dp}, p.c.on, title);
        p.fit(p.f.title, 14 * dp, {l.rows.x0 + 9 * dp, b.y0 + 14 * dp, l.rows.x1, b.y0 + 36 * dp}, p.c.on, section);
    }
    void section(const Pen &p, const Box &b, int i, const char *label, bool open, bool focus, bool hover) const override {
        const float dp = p.dp;
        if (open || hover) fill(p.dl, b, open ? fade(kGreen, focus ? 0.95f : 0.6f) : IM_COL32(255, 255, 255, 22), 8 * dp);
        icon(p, i, v(b.x0 + 15 * dp, b.cy()), 6 * dp, open ? p.c.on : p.c.dim);
        p.fit(p.f.text, 9.4f * dp, {b.x0 + 29 * dp, b.y0, b.x1 - 6 * dp, b.y1}, open || hover ? p.c.on : p.c.text, label);
    }
    void row(const Pen &p, const Box &b, bool chosen, bool hover) const override {
        const Box q{b.x0 + 1 * p.dp, b.y0 + 1 * p.dp, b.x1 - 1 * p.dp, b.y1 - 1 * p.dp};
        fill(p.dl, q, IM_COL32(255, 255, 255, chosen ? 40 : hover ? 24 : 11), 7 * p.dp);
        if (chosen) edge(p.dl, q, fade(kGreen, 0.95f), 7 * p.dp, 1.0f * p.dp);
    }
    void heading(const Pen &p, const Box &b, const char *text) const override { p.fit(p.f.strong, 9 * p.dp, {b.x0 + 9 * p.dp, b.y0 + 5 * p.dp, b.x1, b.y1}, p.c.accent, text); }
    void choice(const Pen &p, const Box &b, const std::vector<const char *> &names, int now, bool toggle, bool chosen, bool en, std::vector<Hit> &hits) const override {
        const float dp = p.dp, px = 8.6f * dp;
        if (toggle) {
            const Box s{b.x1 - 25 * dp, b.cy() - 6.5f * dp, b.x1, b.cy() + 6.5f * dp};
            fill(p.dl, s, !en ? IM_COL32(255, 255, 255, 24) : now ? kGreen : IM_COL32(255, 255, 255, 56), 6.5f * dp);
            p.dl->AddCircleFilled(v(now ? s.x1 - 6.5f * dp : s.x0 + 6.5f * dp, s.cy()), 5 * dp, en ? p.c.on : p.c.off);
            hits.push_back({{b.x0, b.y0, b.x1 + 9 * dp, b.y1}, now ? 0 : 1});
            return;
        }
        float w = 0;
        for (const char *t : names) w += p.width(p.f.text, t, px) + 14 * dp;
        const int n = (int)names.size();
        if (n <= 5 && w <= b.w()) {   // every choice in sight
            float x = b.x1 - w;
            fill(p.dl, {x, b.cy() - 7.5f * dp, b.x1, b.cy() + 7.5f * dp}, IM_COL32(0, 0, 0, 80), 6 * dp);
            for (int i = 0; i < n; ++i) {
                const Box s{x, b.cy() - 7.5f * dp, x + p.width(p.f.text, names[(size_t)i], px) + 14 * dp, b.cy() + 7.5f * dp};
                if (i == now) fill(p.dl, {s.x0 + 1 * dp, s.y0 + 1 * dp, s.x1 - 1 * dp, s.y1 - 1 * dp}, en ? kGreen : IM_COL32(255, 255, 255, 40), 5 * dp);
                p.fit(p.f.text, px, {s.x0, s.y0, s.x1 + 1, s.y1}, !en ? p.c.off : i == now ? p.c.on : p.c.dim, names[(size_t)i], 2);
                hits.push_back({{s.x0, b.y0, s.x1, b.y1}, i});
                x = s.x1;
            }
            return;
        }
        if (n > 5 && names.back()[0] >= '0' && names.back()[0] <= '9') {   // sizes: a slider with a stop for each
            const Box t{b.x1 - 96 * dp, b.cy() - 1.2f * dp, b.x1 - 5 * dp, b.cy() + 1.2f * dp};
            const float step = t.w() / (float)(n - 1);
            const ImU32 a = !en ? p.c.off : kGreen;
            fill(p.dl, t, IM_COL32(255, 255, 255, 60), 1.2f * dp);
            fill(p.dl, {t.x0, t.y0, t.x0 + step * now, t.y1}, a, 1.2f * dp);
            p.dl->AddCircleFilled(v(t.x0 + step * now, t.cy()), 4.4f * dp, en ? p.c.on : p.c.off);
            p.fit(p.f.text, 9 * dp, {b.x0, b.y0, t.x0 - 10 * dp, b.y1}, !en ? p.c.off : chosen ? p.c.on : p.c.text, names[(size_t)std::clamp(now, 0, n - 1)], 1);
            for (int i = 0; i < n; ++i) hits.push_back({{t.x0 + step * (i - 0.5f), b.y0, t.x0 + step * (i + 0.5f), b.y1}, i});
            return;
        }
        Theme::choice(p, b, names, now, toggle, chosen, en, hits);
    }
    void start(const Pen &p, const StartScreen &s) const override {
        const float dp = p.dp, W = p.size.x, H = p.size.y;
        woods(p);
        const bool bar = s.progress >= 0.0f;
        const float w = std::min(W - 60 * dp, 430 * dp), h = bar ? 190 * dp : 330 * dp;
        const Box b{(W - w) * 0.5f, (H - h) * 0.5f, (W + w) * 0.5f, (H + h) * 0.5f};
        pane(p, b, 18 * dp);
        const float x0 = b.x0 + 28 * dp, x1 = b.x1 - 28 * dp, y = b.y0;
        if (*s.title) {
            p.fit(p.f.title, 32 * dp, {x0, y + 22 * dp, x1, y + 60 * dp}, p.c.on, NJ_APP_NAME, 2);
            p.fit(p.f.text, 10 * dp, {x0, y + 64 * dp, x1, y + 79 * dp}, p.c.dim, s.sub, 2);
        }
        if (bar) {
            p.fit(p.f.text, 9.4f * dp, {x0, b.y1 - 88 * dp, x1, b.y1 - 74 * dp}, p.c.on, s.line.c_str(), 2);
            const Box q{x0, b.y1 - 66 * dp, x1, b.y1 - 59 * dp};
            fill(p.dl, q, IM_COL32(255, 255, 255, 46), 3.5f * dp);
            fill(p.dl, {q.x0, q.y0, q.x0 + std::max(7 * dp, q.w() * std::clamp(s.progress, 0.0f, 1.0f)), q.y1}, kGreen, 3.5f * dp);
            p.fit(p.f.text, 8 * dp, {x0, b.y1 - 48 * dp, x1, b.y1 - 24 * dp}, p.c.dim, s.detail.c_str(), 2);
        }
        p.fit(p.f.text, 8 * dp, {20 * dp, H - 30 * dp, W - 20 * dp, H - 16 * dp}, p.c.text, s.foot.empty() ? s.notice : s.foot.c_str(), 2);
    }
    Box start_column(const Pen &p) const override {
        const float w = std::min(p.size.x - 60 * p.dp, 430 * p.dp), y = (p.size.y - 330 * p.dp) * 0.5f;
        return {(p.size.x - w) * 0.5f + 34 * p.dp, y + 100 * p.dp, (p.size.x + w) * 0.5f - 34 * p.dp, y + 316 * p.dp};
    }

private:
    static Box card(const Pen &p) {
        const float w = std::min(p.size.x - 40 * p.dp, 680 * p.dp);
        return {(p.size.x - w) * 0.5f, 22 * p.dp, (p.size.x + w) * 0.5f, p.size.y - 22 * p.dp};
    }
    static void woods(const Pen &p) { forest(p.dl, p.size, p.t, IM_COL32(30, 58, 56, 255), IM_COL32(112, 158, 146, 255), IM_COL32(9, 24, 23, 255)); }
    static void pane(const Pen &p, const Box &b, float r) {
        const float dp = p.dp;
        for (int i = 3; i > 0; --i) edge(p.dl, {b.x0 - i * 2 * dp, b.y0 - i * 1.4f * dp, b.x1 + i * 2 * dp, b.y1 + i * 2.6f * dp}, IM_COL32(0, 0, 0, 26), r + i * 2 * dp, 3 * dp);
        fill(p.dl, b, IM_COL32(20, 32, 30, 168), r);
        edge(p.dl, b, IM_COL32(255, 255, 255, 70), r, 0.8f * dp);
    }
    // Icons of the sections, with one line: game, display, graphics, controls, aim, mods, textures, saves.
    static void icon(const Pen &p, int i, ImVec2 c, float s, ImU32 col) {
        const float w = 1.2f * p.dp;
        const auto at = [&](float x, float y) { return v(c.x + x * s, c.y + y * s); };
        const auto line = [&](float x0, float y0, float x1, float y1) { p.dl->AddLine(at(x0, y0), at(x1, y1), col, w); };
        const auto rect = [&](float x0, float y0, float x1, float y1, float r) { p.dl->AddRect(at(x0, y0), at(x1, y1), col, r * s, 0, w); };
        switch (i & 7) {
        case 0: p.dl->AddTriangle(at(-0.6f, -0.8f), at(-0.6f, 0.8f), at(0.85f, 0), col, w); break;
        case 1: rect(-1, -0.8f, 1, 0.45f, 0.2f); line(0, 0.45f, 0, 0.85f); line(-0.5f, 0.9f, 0.5f, 0.9f); break;
        case 2: p.dl->AddCircle(c, 0.9f * s, col, 0, w); p.dl->AddCircle(c, 0.4f * s, col, 0, w); break;
        case 3: rect(-1.05f, -0.6f, 1.05f, 0.65f, 0.25f); for (float x : {-0.6f, 0.0f, 0.6f}) p.dl->AddCircleFilled(at(x, -0.2f), 0.13f * s, col); line(-0.5f, 0.25f, 0.5f, 0.25f); break;
        case 4: p.dl->AddCircle(c, 0.65f * s, col, 0, w); line(-1, 0, -0.35f, 0); line(0.35f, 0, 1, 0); line(0, -1, 0, -0.35f); line(0, 0.35f, 0, 1); break;
        case 5: for (float x : {-0.85f, 0.1f}) for (float y : {-0.85f, 0.1f}) if (x < 0 || y > 0) rect(x, y, x + 0.75f, y + 0.75f, 0.12f); line(0.48f, -0.9f, 0.48f, -0.1f); line(0.08f, -0.5f, 0.88f, -0.5f); break;
        case 6: rect(-0.95f, -0.75f, 0.95f, 0.75f, 0.2f); line(-0.8f, 0.5f, -0.2f, -0.15f); line(-0.2f, -0.15f, 0.25f, 0.35f); line(0.25f, 0.35f, 0.5f, 0.1f); line(0.5f, 0.1f, 0.85f, 0.5f); p.dl->AddCircleFilled(at(0.45f, -0.35f), 0.15f * s, col); break;
        default: rect(-0.85f, -0.85f, 0.85f, 0.85f, 0.15f); rect(-0.4f, -0.85f, 0.4f, -0.3f, 0); rect(-0.5f, 0.15f, 0.5f, 0.85f, 0); break;
        }
    }
};

const CaseFile g_case_file;
const Gothic g_gothic;
const Glass g_glass;

}  // namespace

const Theme &kCaseFile = g_case_file, &kGothic = g_gothic, &kGlass = g_glass;

}  // namespace nj::rmenu
