#include "menu_draw.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "ui_fonts.h"

namespace nj::rmenu {

// ---- text ---------------------------------------------------------------------------------------------------------------
void Pen::fit(ImFont *font, float px, const Box &b, ImU32 col, const char *s, int align) const {
    if (!s || !*s || b.w() <= 0) return;
    float z = px;
    while (z > px * 0.72f && width(font, s, z) > b.w()) z *= 0.96f;
    ImVec2 e = font->CalcTextSizeA(z, 1e9f, 0.0f, s);
    if (e.x <= b.w()) {
        const float x = align == 1 ? b.x1 - e.x : align == 2 ? (b.x0 + b.x1 - e.x) * 0.5f : b.x0;
        dl->AddText(font, z, ImVec2(x, b.cy() - e.y * 0.5f), col, s);
        return;
    }
    // on several lines, as large as the height allows
    while (z > px * 0.4f && (e = font->CalcTextSizeA(z, 1e9f, b.w(), s)).y > std::max(b.h(), px)) z *= 0.96f;
    float y = b.cy() - e.y * 0.5f;
    for (const char *q = s, *end = s + std::strlen(s); q < end;) {
        const char *cut = font->CalcWordWrapPosition(z, q, end, b.w());
        if (cut == q) ++cut;
        const float w = font->CalcTextSizeA(z, 1e9f, 0.0f, q, cut).x;
        dl->AddText(font, z, ImVec2(align == 1 ? b.x1 - w : align == 2 ? (b.x0 + b.x1 - w) * 0.5f : b.x0, y), col, q, cut);
        y += z;
        q = cut;
        while (q < end && (*q == ' ' || *q == '\n')) ++q;
    }
}

float Pen::wrap(ImFont *font, float px, ImVec2 at, float w, ImU32 col, const char *s, bool paint) const {
    if (!s || !*s) return 0.0f;
    if (paint) dl->AddText(font, px, at, col, s, nullptr, w);
    return font->CalcTextSizeA(px, 1e9f, w, s).y;
}

const char *upper_case(const char *t) {
    static std::string keep[16];
    static int k = 0;
    std::string &o = keep[k = (k + 1) & 15];
    o = t;
    for (size_t i = 0; i < o.size(); ++i) {
        const unsigned char c = (unsigned char)o[i], d = i + 1 < o.size() ? (unsigned char)o[i + 1] : 0;
        if (c < 0x80) o[i] = (char)std::toupper(c);
        else if (c == 0xC3 && d >= 0xA0 && d <= 0xBE && d != 0xB7) o[++i] = (char)(d - 0x20);                       // à..þ
        else if (c == 0xD0 && d >= 0xB0 && d <= 0xBF) o[++i] = (char)(d - 0x20);                                    // Cyrillic
        else if (c == 0xD1 && d >= 0x80 && d <= 0x8F) { o[i] = (char)0xD0; o[++i] = (char)(d + 0x20); }
        else if (c == 0xD1 && d == 0x91) { o[i] = (char)0xD0; o[++i] = (char)0x81; }   // ё
        else if (c >= 0xC4 && c <= 0xC5 && d) {   // Latin extended A, in pairs: capital even up to U+0137 and from U+014A, odd between
            const unsigned u = (unsigned)(c & 0x1F) << 6 | (d & 0x3F);
            const bool odd = (u >= 0x139 && u <= 0x148) || u >= 0x179;
            if (u != 0x131 && u != 0x138 && u != 0x149 && u != 0x17F && (u & 1) == (odd ? 0u : 1u)) o[i + 1] = (char)(0x80 | ((u - 1) & 0x3F)), o[i] = (char)(0xC0 | (u - 1) >> 6);
            ++i;
        }
    }
    return o.c_str();
}

// ---- keys at the foot of the menu -------------------------------------------------------------------------------------------
namespace ink {

ImU32 mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t));
}
ImU32 fade(ImU32 c, float a) { return (c & 0x00FFFFFFu) | (ImU32)(std::clamp(a, 0.0f, 1.0f) * 255.0f) << 24; }

void triangle(ImDrawList *dl, ImVec2 c, float r, char way, ImU32 col) {
    const float x = way == '<' ? -1.0f : way == '>' ? 1.0f : 0.0f, y = way == '^' ? -1.0f : way == 'v' ? 1.0f : 0.0f;
    dl->AddTriangleFilled(ImVec2(c.x + x * r, c.y + y * r), ImVec2(c.x - x * r * 0.6f - y * r, c.y - y * r * 0.6f + x * r), ImVec2(c.x - x * r * 0.6f + y * r, c.y - y * r * 0.6f - x * r), col);
}

}  // namespace ink
using namespace ink;

void footer(const Pen &p, const Skin &sk, float x, float y, bool keys, Foot what) {
    static const FootItem kList[] = {{{"^", "v"}, 0, "Navigate"}, {{"<", ">"}, -1, "Change"}, {{"ENTER"}, 1, "Select"}, {{"Q", "E"}, 3, "Section"}, {{"ESC"}, 2, "Back"}};
    static const FootItem kClassic[] = {{{"^", "v"}, 0, "Navigate"}, {{"<", ">"}, -1, "Change"}, {{"ENTER"}, 1, "Select"}, {{"ESC"}, 2, "Back"}};
    static const FootItem kGrid[] = {{{"<", "^", "v", ">"}, 0, "Navigate"}, {{"ENTER"}, 1, "Select"}, {{"Q", "E"}, 3, "Section"}, {{"ESC"}, 2, "Back"}};
    static const FootItem kHeld[] = {{{"<", ">"}, 0, "Change"}, {{"ENTER"}, 1, "Done"}, {{"ESC"}, 2, "Back"}};
    const std::pair<const FootItem *, size_t> sets[] = {{kList, std::size(kList)}, {kClassic, std::size(kClassic)}, {kGrid, std::size(kGrid)}, {kHeld, std::size(kHeld)}};
    const auto [items, count] = sets[(size_t)what];
    const float h = 11.0f * p.dp, px = 8.0f * p.dp, g = 3.0f * p.dp;
    for (size_t n = 0; n < count; ++n) {
        const FootItem &it = items[n];
        if (keys) {
            for (const char *k : it.keys) {
                if (!k) continue;
                const bool arrow = std::strchr("<>^v", k[0]) != nullptr;
                const char *t = arrow || !k[1] ? k : p.tr(k);
                const float w = !k[1] ? h : p.width(p.f.text, t, px * 0.86f) + 7.0f * p.dp;
                p.dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), p.c.dim, 2.0f * p.dp, 0, 0.6f * p.dp);
                if (arrow) triangle(p.dl, ImVec2(x + w * 0.5f, y + h * 0.5f), 2.4f * p.dp, k[0], p.c.text);
                else p.fit(p.f.text, px * 0.86f, {x, y, x + w, y + h}, p.c.text, t, 2);
                x += w + g;
            }
        } else {
            if (it.pad < 0) continue;   // the stick does both
            const Skin::Tex &tex = it.pad == 0 ? sk.g_stick : it.pad == 1 ? sk.g_a : it.pad == 2 ? sk.g_b : sk.g_lr;
            const ImVec2 c(x + h * 0.5f, y + h * 0.5f);
            if (tex.id) p.dl->AddImage(tex.id, ImVec2(x, y), ImVec2(x + h, y + h));
            else {
                p.dl->AddCircle(c, h * 0.5f, p.c.dim, 0, 0.8f * p.dp);
                p.fit(p.f.text, px * 0.86f, {x, y, x + h, y + h}, p.c.text, it.pad == 0 ? "+" : it.pad == 1 ? "A" : it.pad == 2 ? "B" : "LR", 2);
            }
            x += h + g;
        }
        const char *t = p.tr(it.text);
        const float w = p.width(p.f.text, t, px);
        p.fit(p.f.text, px, {x, y, x + w + 1.0f, y + h}, p.c.dim, t);
        x += w + 11.0f * p.dp;
    }
}

// ---- values, as most themes show them -------------------------------------------------------------------------------------------
void Theme::choice(const Pen &p, const Box &b, const std::vector<const char *> &names, int now, bool, bool chosen, bool en, std::vector<Hit> &hits) const {
    const float px = 9.0f * p.dp, r = 2.8f * p.dp, arrow = 11.0f * p.dp;
    const char *t = names[(size_t)std::clamp(now, 0, (int)names.size() - 1)];
    const float w = std::min(p.width(p.f.text, t, px), b.w() - 2.0f * arrow);
    const Box v{b.x1 - arrow - w, b.y0, b.x1 - arrow, b.y1};
    const ImU32 a = !en ? p.c.off : chosen ? p.c.accent : p.c.dim;
    p.fit(p.f.text, px, v, !en ? p.c.off : chosen ? p.c.on : p.c.text, t, 1);
    triangle(p.dl, ImVec2(v.x0 - arrow + r, b.cy()), r, '<', a);
    triangle(p.dl, ImVec2(b.x1 - r, b.cy()), r, '>', a);
    hits.push_back({{v.x0 - arrow - r, b.y0, v.x0, b.y1}, kStepBack});
    hits.push_back({{v.x0, b.y0, b.x1 + 9.0f * p.dp, b.y1}, kStepOn});
}

void Theme::slider(const Pen &p, const Box &b, float f, int value, bool chosen, bool en, Box &track) const {
    const float px = 9.0f * p.dp, num = 20.0f * p.dp, w = std::min(b.w() - num, 120.0f * p.dp), y = b.cy();
    track = {b.x1 - num - w, y - 1.2f * p.dp, b.x1 - num, y + 1.2f * p.dp};
    const float x = track.x0 + track.w() * f;
    const ImU32 a = !en ? p.c.off : chosen ? p.c.accent : p.c.text;
    p.dl->AddRectFilled(ImVec2(track.x0, track.y0), ImVec2(track.x1, track.y1), p.c.line, 1.2f * p.dp);
    p.dl->AddRectFilled(ImVec2(track.x0, track.y0), ImVec2(x, track.y1), a, 1.2f * p.dp);
    p.dl->AddCircleFilled(ImVec2(x, y), 3.4f * p.dp, a);
    char n[16];
    std::snprintf(n, sizeof n, "%d", value);
    p.fit(p.f.text, px, {track.x1 + 6.0f * p.dp, b.y0, b.x1, b.y1}, !en ? p.c.off : chosen ? p.c.on : p.c.text, n, 1);
}

// ---- scenery ----------------------------------------------------------------------------------------------------------------
namespace {

struct Dice {   // the same trees every time
    uint32_t s;
    float operator()(float lo, float hi) { s = s * 1664525u + 1013904223u; return lo + (hi - lo) * (float)(s >> 8 & 0xFFFF) / 65535.0f; }
};

void branch(ImDrawList *dl, Dice &d, ImVec2 a, float ang, float len, float wide, int depth, ImU32 col) {
    const ImVec2 b(a.x + std::cos(ang) * len, a.y - std::sin(ang) * len);
    dl->AddLine(a, b, col, std::max(1.0f, wide));
    if (depth <= 0) return;
    const int n = depth > 2 ? 3 : 2;
    for (int i = 0; i < n; ++i) {
        const float at = d(0.45f, 1.0f), side = (i & 1 ? 1.0f : -1.0f) * d(0.25f, 0.85f);
        branch(dl, d, ImVec2(a.x + (b.x - a.x) * at, a.y + (b.y - a.y) * at), ang + side, len * d(0.45f, 0.72f), wide * 0.55f, depth - 1, col);
    }
}

}  // namespace

namespace ink {

// A bare forest in the fog, layer by layer from the back. `far` is the colour of the fog, `near` the one of the closest trunks.
void forest(ImDrawList *dl, ImVec2 size, float t, ImU32 sky, ImU32 far, ImU32 near) {
    const float W = size.x, H = size.y;
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H * 0.75f), sky, sky, far, far);
    dl->AddRectFilledMultiColor(ImVec2(0, H * 0.75f), size, far, far, near, near);
    for (int layer = 0; layer < 4; ++layer) {
        const float k = (float)layer / 3.0f, ground = H * (0.74f + 0.10f * k), tall = H * (0.34f + 0.42f * k);
        const ImU32 col = mix(far, near, 0.22f + 0.78f * k);
        Dice d{0x51ED27u * (uint32_t)(layer + 3)};
        const int trees = 17 - layer * 4;
        const float drift = std::sin(t * 0.05f) * W * 0.004f * (float)layer;
        for (int i = 0; i < trees; ++i) {
            const float x = W * ((float)i + d(0.1f, 0.9f)) / (float)trees + drift, h = tall * d(0.75f, 1.2f), w = H * (0.004f + 0.014f * k) * d(0.7f, 1.3f), lean = d(-0.03f, 0.03f);
            const ImVec2 foot(x, ground + H * 0.03f * d(0.0f, 1.0f));
            const float bend = d(-0.022f, 0.022f) * h, wave = d(1.5f, 3.5f);
            const auto along = [&](float s) { return ImVec2(foot.x + lean * h * s + bend * std::sin(s * wave * 1.6f), foot.y - h * s); };
            for (int s = 0; s < 8; ++s) {   // the trunk, a little crooked, wider at the roots
                const float a = s / 8.0f, b = (s + 1) / 8.0f, wa = w * (1.0f - 0.85f * a + (s ? 0.0f : 0.5f)), wb = w * (1.0f - 0.85f * b);
                const ImVec2 p = along(a), q = along(b);
                dl->AddQuadFilled(ImVec2(p.x - wa, p.y), ImVec2(q.x - wb, q.y), ImVec2(q.x + wb, q.y), ImVec2(p.x + wa, p.y), col);
            }
            const int arms = 5 + layer;
            for (int j = 0; j < arms; ++j) {
                const float at = d(0.38f, 0.98f);
                branch(dl, d, along(at), 1.5708f + (j & 1 ? 1.0f : -1.0f) * d(0.45f, 1.15f), h * d(0.14f, 0.26f) * (1.25f - at * 0.6f), w * (1.15f - at) * 0.9f, 2, col);
            }
        }
        // ground of the layer and the fog in front of it
        for (int i = 0; i < 48; ++i) {   // uneven ground
            const auto hill = [&](int n) { const float u = n / 48.0f * 6.2832f; return ground + H * 0.012f * (std::sin(u * (2.0f + layer) + layer * 2.1f) + 0.5f * std::sin(u * 5.3f + layer)); };
            const float x0 = W * i / 48.0f, x1 = W * (i + 1) / 48.0f + 0.5f;
            dl->AddQuadFilled(ImVec2(x0, hill(i)), ImVec2(x1, hill(i + 1)), ImVec2(x1, H), ImVec2(x0, H), col);
        }
        const float a = 0.50f - 0.13f * layer, y0 = ground - H * 0.26f, y1 = ground + H * 0.05f, sway = 0.5f + 0.5f * std::sin(t * 0.11f + layer * 1.7f);
        const ImU32 none = fade(far, 0), l = fade(far, a * (0.6f + 0.4f * sway)), r = fade(far, a * (1.0f - 0.4f * sway));
        dl->AddRectFilledMultiColor(ImVec2(0, y0), ImVec2(W, y1), none, none, r, l);
        dl->AddRectFilledMultiColor(ImVec2(0, y1), ImVec2(W, y1 + H * 0.10f), l, r, none, none);
    }
}

// The game behind the menu, out of focus: the same picture many times, a little apart. Only drawn while the menu is open.
void blurred(ImDrawList *dl, ImVec2 size, const Skin::Tex &shot, float radius, ImU32 without) {
    if (!shot.id) { dl->AddRectFilled(ImVec2(0, 0), size, without); return; }
    constexpr int n = 36;
    for (int i = 0; i < n; ++i) {
        const float a = i * 2.39996f, r = radius * std::sqrt((i + 0.5f) / n), u = std::cos(a) * r / size.x, v = std::sin(a) * r / size.y;
        dl->AddImage(shot.id, ImVec2(0, 0), size, ImVec2(u, 1.0f + v), ImVec2(1.0f + u, v), IM_COL32(255, 255, 255, 255 / (i + 1)));
    }
}

// Fonts of macOS, read where the system keeps them: none is delivered with the port.
ImFont *system_font(ImGuiIO &io, const char *file, int index, float px) {
    const std::string path = std::string("/System/Library/Fonts/") + file;
    ImFont *f = nj::runtime::ui::add_font(io, path.c_str(), px, index);
    if (f && !std::strstr(file, "Avenir")) {   // the letters it does not have (Cyrillic, some accents)
        ImFontConfig more;
        more.MergeMode = true;
        more.FontNo = 5;
        io.Fonts->AddFontFromFileTTF("/System/Library/Fonts/Avenir Next.ttc", px, &more);
    }
    return f;
}

}  // namespace ink

namespace {

// ---- Modern ---------------------------------------------------------------------------------------------------------------
class Modern final : public Theme {
public:
    Palette palette() const override {
        return {IM_COL32(214, 211, 204, 255), IM_COL32(255, 255, 255, 255), IM_COL32(160, 157, 150, 255), IM_COL32(98, 97, 94, 255),
                IM_COL32(216, 68, 58, 255), IM_COL32(255, 255, 255, 34), IM_COL32(255, 128, 116, 255)};
    }
    Fonts fonts(ImGuiIO &io, float px) const override {
        return {system_font(io, "Avenir Next Condensed.ttc", 2, px), system_font(io, "Avenir Next.ttc", 5, px), system_font(io, "Avenir Next.ttc", 2, px)};
    }
    Layout layout(const Pen &p, int n) const override {
        Layout l;
        const float dp = p.dp, side = side_of(p), top = 62.0f * dp, H = p.size.y;
        const float h = std::min(25.0f * dp, (H * 0.60f - top) / (float)std::max(1, n));
        for (int i = 0; i < n; ++i) l.section.push_back({28.0f * dp, top + i * h, side, top + (i + 1) * h});
        const float x0 = side + 30.0f * dp, x1 = p.size.x - 36.0f * dp;
        l.rows = {x0, top + 22.0f * dp, x1, H - 78.0f * dp};
        l.hint = {x0 + 9.0f * dp, H - 70.0f * dp, x1 - 9.0f * dp, H - 34.0f * dp};
        l.preview = {28.0f * dp, top + n * h + 14.0f * dp, side - 14.0f * dp, H - 36.0f * dp};
        l.row_h = 22.0f * dp;
        l.foot_x = 28.0f * dp;
        l.foot_y = H - 24.0f * dp;
        return l;
    }
    void background(const Pen &p, const Skin::Tex &shot) const override {
        const float side = side_of(p), H = p.size.y, W = p.size.x;
        if (shot.id) blurred(p.dl, p.size, shot, 14.0f * p.dp, 0);
        else forest(p.dl, p.size, p.t, IM_COL32(46, 56, 56, 255), IM_COL32(92, 106, 104, 255), IM_COL32(12, 16, 16, 255));
        p.dl->AddRectFilled(ImVec2(0, 0), p.size, IM_COL32(8, 9, 10, 176));
        const ImU32 k = IM_COL32(9, 10, 11, 236), none = IM_COL32(9, 10, 11, 0);
        p.dl->AddRectFilled(ImVec2(0, 0), ImVec2(side * 0.75f, H), k);
        p.dl->AddRectFilledMultiColor(ImVec2(side * 0.75f, 0), ImVec2(std::min(W, side * 1.7f), H), k, none, none, k);
    }
    void frame(const Pen &p, const Layout &l, const char *title, const char *section) const override {
        const float dp = p.dp;
        spaced(p, p.f.title, 17.0f * dp, ImVec2(28.0f * dp, 24.0f * dp), p.c.on, upper_case(title), 3.0f * dp, side_of(p) - 30.0f * dp);
        p.fit(p.f.strong, 13.0f * dp, {l.rows.x0 + 9.0f * dp, l.rows.y0 - 24.0f * dp, l.rows.x1, l.rows.y0 - 6.0f * dp}, p.c.on, section);
    }
    void section(const Pen &p, const Box &b, int, const char *label, bool open, bool focus, bool hover) const override {
        const float dp = p.dp;
        p.dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x0 + 0.5f * dp, b.y1), p.c.line);
        if (open) {
            const ImU32 a = fade(p.c.accent, focus ? 0.42f : 0.20f);
            p.dl->AddRectFilledMultiColor(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), a, fade(a, 0), fade(a, 0), a);
            p.dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x0 + 1.5f * dp, b.y1), p.c.accent);
        }
        spaced(p, p.f.title, 11.0f * dp, ImVec2(b.x0 + 10.0f * dp, b.cy()), open || hover ? p.c.on : p.c.dim, upper_case(label), 0.8f * dp, b.w() - 14.0f * dp, true);
    }
    void row(const Pen &p, const Box &b, bool chosen, bool hover) const override {
        if (chosen || hover) p.dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), IM_COL32(255, 255, 255, chosen ? 30 : 12));
        p.dl->AddLine(ImVec2(b.x0, b.y1 - 0.5f), ImVec2(b.x1, b.y1 - 0.5f), p.c.line, 0.5f * p.dp);
    }
    void heading(const Pen &p, const Box &b, const char *text) const override {
        spaced(p, p.f.title, 9.0f * p.dp, ImVec2(b.x0 + 9.0f * p.dp, b.y1 - 7.0f * p.dp), p.c.accent, upper_case(text), 0.8f * p.dp, b.w() - 18.0f * p.dp, true);
        p.dl->AddLine(ImVec2(b.x0, b.y1 - 0.5f), ImVec2(b.x1, b.y1 - 0.5f), p.c.line, 0.5f * p.dp);
    }
    void start(const Pen &p, const StartScreen &s) const override {
        const float dp = p.dp, H = p.size.y, W = p.size.x, x = 38.0f * dp, w = W - 2.0f * x;
        forest(p.dl, p.size, p.t, IM_COL32(58, 70, 70, 255), IM_COL32(120, 134, 131, 255), IM_COL32(9, 12, 12, 255));
        p.dl->AddRectFilledMultiColor(ImVec2(0, H * 0.35f), p.size, IM_COL32(6, 8, 8, 0), IM_COL32(6, 8, 8, 0), IM_COL32(6, 8, 8, 235), IM_COL32(6, 8, 8, 235));
        p.dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W * 0.6f, H), IM_COL32(6, 8, 8, 150), IM_COL32(6, 8, 8, 0), IM_COL32(6, 8, 8, 0), IM_COL32(6, 8, 8, 150));
        const bool bar = s.progress >= 0.0f;
        if (s.line.empty() && !bar) {   // discs asked for above the title: dark behind those texts
            const float to = start_column(p).x1;
            const ImU32 k = IM_COL32(6, 8, 8, 200), none = IM_COL32(6, 8, 8, 0);
            p.dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(to + 60.0f * dp, H), k, none, none, k);
        }
        if (*s.title) {
            spaced(p, p.f.title, 44.0f * dp, ImVec2(x, H - 172.0f * dp), p.c.on, s.title, 5.0f * dp, w);
            p.fit(p.f.text, 10.0f * dp, {x + dp, H - 122.0f * dp, x + w, H - 108.0f * dp}, p.c.text, s.sub);
        }
        if (!s.line.empty()) p.fit(p.f.text, 9.0f * dp, {x + dp, H - 96.0f * dp, x + w, H - 82.0f * dp}, p.c.on, s.line.c_str());
        if (bar) {
            const float y = H - 74.0f * dp, bw = std::min(w, 250.0f * dp);
            p.dl->AddRectFilled(ImVec2(x + dp, y), ImVec2(x + bw, y + 1.6f * dp), IM_COL32(255, 255, 255, 48));
            p.dl->AddRectFilled(ImVec2(x + dp, y), ImVec2(x + dp + (bw - dp) * std::clamp(s.progress, 0.0f, 1.0f), y + 1.6f * dp), p.c.accent);
        }
        if (!s.detail.empty()) p.fit(p.f.text, 8.0f * dp, {x + dp, H - 66.0f * dp, x + w, H - 52.0f * dp}, p.c.dim, s.detail.c_str());
        const char *foot = s.foot.empty() ? s.notice : s.foot.c_str();
        p.fit(p.f.text, 7.8f * dp, {x + dp, H - 32.0f * dp, x + w, H - 18.0f * dp}, p.c.dim, foot);
    }
    Box start_column(const Pen &p) const override { return {38.0f * p.dp, p.size.y * 0.12f, 38.0f * p.dp + std::min(p.size.x * 0.6f, 330.0f * p.dp), p.size.y - 185.0f * p.dp}; }

private:
    static float side_of(const Pen &p) { return std::min(170.0f * p.dp, p.size.x * 0.32f); }
    // Letters apart from each other; smaller when they do not fit. Accents and all: one character at a time.
    static void spaced(const Pen &p, ImFont *f, float px, ImVec2 at, ImU32 col, const char *s, float gap, float room, bool middle = false) {
        const auto next = [](const char *q) { do ++q; while (((unsigned char)*q & 0xC0) == 0x80); return q; };
        const auto width = [&](float z) {
            float w = 0;
            for (const char *q = s; *q; q = next(q)) w += f->CalcTextSizeA(z, 1e9f, 0, q, next(q)).x + gap * z / px;
            return w;
        };
        float z = px;
        while (z > px * 0.3f && width(z) > room) z *= 0.96f;
        float x = at.x;
        const float y = middle ? at.y - f->CalcTextSizeA(z, 1e9f, 0, s).y * 0.5f : at.y;
        for (const char *q = s; *q; q = next(q)) {
            p.dl->AddText(f, z, ImVec2(x, y), col, q, next(q));
            x += f->CalcTextSizeA(z, 1e9f, 0, q, next(q)).x + gap * z / px;
        }
    }
};

const Modern g_modern;
struct Entry { const char *id, *name; const Theme *theme; };
const Entry kStyles[] = {{"modern", "Modern", &g_modern}, {"briefcase", "Briefcase", &kBriefcase}, {"casefile", "Case file", &kCaseFile}, {"gothic", "Gothic", &kGothic}, {"glass", "Glass", &kGlass}, {"classic", "Classic", nullptr}};

}  // namespace

int style_count() { return (int)(sizeof kStyles / sizeof *kStyles); }
const char *style_name(int i) { return kStyles[std::clamp(i, 0, style_count() - 1)].name; }
const char *style_id(int i) { return kStyles[std::clamp(i, 0, style_count() - 1)].id; }
const Theme *theme(int i) { return kStyles[std::clamp(i, 0, style_count() - 1)].theme; }
int style_of_id(const std::string &id) {
    for (int i = 0; i < style_count(); ++i)
        if (id == kStyles[i].id) return i;
    return 0;
}
Fonts theme_fonts(ImGuiIO &io, int style, float px) {
    const Theme *t = theme(style);
    const Fonts f = t ? t->fonts(io, px) : Fonts{};
    return f.title && f.text && f.strong ? f : Fonts{};
}

}  // namespace nj::rmenu
