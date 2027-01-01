// The look "Briefcase": the sections on top; choosing one opens a leather case where every setting is an object on the grid of the lining.
// Everything is drawn here with lines and shapes of our own.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "menu_draw.h"
#include "runtime/brand.h"

namespace nj::rmenu {
namespace {

using namespace ink;

constexpr int kCols = 13, kRows = 10;   // the grid seen at once, in half cells of height
constexpr ImU32 kLeather = IM_COL32(84, 50, 29, 255), kLeatherHi = IM_COL32(122, 77, 45, 255), kLeatherLo = IM_COL32(44, 25, 15, 255);
constexpr ImU32 kBrass = IM_COL32(201, 160, 88, 255), kBrassHi = IM_COL32(244, 215, 150, 255), kBrassLo = IM_COL32(112, 80, 36, 255);
constexpr ImU32 kLining = IM_COL32(66, 77, 69, 255), kLiningLo = IM_COL32(38, 45, 41, 255), kGrid = IM_COL32(128, 142, 130, 70);

// ---- the case ---------------------------------------------------------------------------------------------------------------
void rivet(ImDrawList *dl, ImVec2 c, float r) {
    dl->AddCircleFilled(c, r, kBrassLo);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.12f, c.y - r * 0.12f), r * 0.8f, kBrass);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.3f, c.y - r * 0.3f), r * 0.3f, kBrassHi);
}

void corner(ImDrawList *dl, ImVec2 c, float sx, float sy, float s, float dp) {
    const auto at = [&](float x, float y) { return ImVec2(c.x + sx * x * s, c.y + sy * y * s); };
    const ImVec2 shape[] = {at(0.16f, 0), at(1, 0), at(0.78f, 0.34f), at(0.34f, 0.78f), at(0, 1), at(0, 0.16f)};
    dl->AddConvexPolyFilled(shape, 6, kBrass);
    dl->AddPolyline(shape, 6, kBrassLo, ImDrawFlags_Closed, 0.8f * dp);
    dl->AddLine(at(0.24f, 0.07f), at(0.82f, 0.07f), kBrassHi, 0.6f * dp);
    rivet(dl, at(0.3f, 0.3f), s * 0.11f);
}

void leather(ImDrawList *dl, const Box &b, float r, float dp) {
    const ImVec2 a(b.x0, b.y0), e(b.x1, b.y1);
    dl->AddRectFilled(ImVec2(a.x + 4 * dp, a.y + 6 * dp), ImVec2(e.x + 4 * dp, e.y + 7 * dp), IM_COL32(0, 0, 0, 90), r);
    dl->AddRectFilled(a, e, kLeather, r);
    dl->AddRectFilledMultiColor(ImVec2(a.x + r, a.y + 1), ImVec2(e.x - r, a.y + b.h() * 0.5f), fade(kLeatherHi, 0.55f), fade(kLeatherHi, 0.35f), fade(kLeatherHi, 0), fade(kLeatherHi, 0));
    dl->AddRectFilledMultiColor(ImVec2(a.x + r, a.y + b.h() * 0.5f), ImVec2(e.x - r, e.y - 1), fade(kLeatherLo, 0), fade(kLeatherLo, 0), fade(kLeatherLo, 0.7f), fade(kLeatherLo, 0.7f));
    dl->AddRect(a, e, kLeatherLo, r, 0, 1.4f * dp);
}

void stitches(ImDrawList *dl, const Box &b, float dp) {
    const ImU32 c = IM_COL32(206, 166, 112, 150);
    for (float x = b.x0; x < b.x1; x += 7 * dp)
        for (float y : {b.y0, b.y1}) dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 4 * dp, b.x1), y), c, 0.8f * dp);
    for (float y = b.y0; y < b.y1; y += 7 * dp)
        for (float x : {b.x0, b.x1}) dl->AddLine(ImVec2(x, y), ImVec2(x, std::min(y + 4 * dp, b.y1)), c, 0.8f * dp);
}

void corners(ImDrawList *dl, const Box &b, float s, float dp) {
    corner(dl, ImVec2(b.x0, b.y0), 1, 1, s, dp);
    corner(dl, ImVec2(b.x1, b.y0), -1, 1, s, dp);
    corner(dl, ImVec2(b.x0, b.y1), 1, -1, s, dp);
    corner(dl, ImVec2(b.x1, b.y1), -1, -1, s, dp);
}

void handle(ImDrawList *dl, float cx, float y, float w, float h, float dp) {
    const ImVec2 a(cx - w * 0.5f, y + 2 * dp), b(cx - w * 0.42f, y - h), c(cx + w * 0.42f, y - h), d(cx + w * 0.5f, y + 2 * dp);
    dl->AddBezierCubic(a, b, c, d, kLeatherLo, 11 * dp);
    dl->AddBezierCubic(a, b, c, d, kLeather, 8 * dp);
    dl->AddBezierCubic(ImVec2(a.x, a.y - 2 * dp), ImVec2(b.x, b.y - 2 * dp), ImVec2(c.x, c.y - 2 * dp), ImVec2(d.x, d.y - 2 * dp), kLeatherHi, 1.6f * dp);
    for (const ImVec2 &e : {a, d}) {
        dl->AddRectFilled(ImVec2(e.x - 8 * dp, y - 4 * dp), ImVec2(e.x + 8 * dp, y + 4 * dp), kBrass, 2 * dp);
        dl->AddRect(ImVec2(e.x - 8 * dp, y - 4 * dp), ImVec2(e.x + 8 * dp, y + 4 * dp), kBrassLo, 2 * dp, 0, 0.8f * dp);
    }
}

void clasp(ImDrawList *dl, ImVec2 c, float dp) {
    dl->AddRectFilled(ImVec2(c.x - 13 * dp, c.y), ImVec2(c.x + 13 * dp, c.y + 20 * dp), kBrass, 2.5f * dp);
    dl->AddRect(ImVec2(c.x - 13 * dp, c.y), ImVec2(c.x + 13 * dp, c.y + 20 * dp), kBrassLo, 2.5f * dp, 0, 0.9f * dp);
    dl->AddRectFilled(ImVec2(c.x - 8 * dp, c.y + 3 * dp), ImVec2(c.x + 8 * dp, c.y + 12 * dp), kBrassHi, 1.5f * dp);
    dl->AddCircleFilled(ImVec2(c.x, c.y + 15.5f * dp), 1.8f * dp, kBrassLo);
}

void plate(const Pen &p, const Box &b, const char *title) {
    p.dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), kBrass, 2.5f * p.dp);
    p.dl->AddRectFilledMultiColor(ImVec2(b.x0 + 2 * p.dp, b.y0 + 2 * p.dp), ImVec2(b.x1 - 2 * p.dp, b.cy()), fade(kBrassHi, 0.8f), fade(kBrassHi, 0.5f), fade(kBrassHi, 0), fade(kBrassHi, 0));
    p.dl->AddRect(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), kBrassLo, 2.5f * p.dp, 0, 1.0f * p.dp);
    p.dl->AddRect(ImVec2(b.x0 + 3 * p.dp, b.y0 + 3 * p.dp), ImVec2(b.x1 - 3 * p.dp, b.y1 - 3 * p.dp), fade(kBrassLo, 0.7f), 1.5f * p.dp, 0, 0.6f * p.dp);
    for (float x : {b.x0 + 9 * p.dp, b.x1 - 9 * p.dp}) rivet(p.dl, ImVec2(x, b.cy()), 2.2f * p.dp);
    const Box t{b.x0 + 17 * p.dp, b.y0, b.x1 - 17 * p.dp, b.y1};
    p.fit(p.f.title, b.h() * 0.62f, {t.x0, t.y0 + p.dp, t.x1, t.y1 + p.dp}, IM_COL32(255, 236, 190, 150), title, 2);
    p.fit(p.f.title, b.h() * 0.62f, t, IM_COL32(52, 32, 12, 255), title, 2);
}

void lining(ImDrawList *dl, const Box &b, int cols, int rows, float dp) {
    dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), kLining);
    const ImU32 none = fade(kLiningLo, 0);
    const float s = 16 * dp;
    dl->AddRectFilledMultiColor(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y0 + s), kLiningLo, kLiningLo, none, none);
    dl->AddRectFilledMultiColor(ImVec2(b.x0, b.y1 - s), ImVec2(b.x1, b.y1), none, none, kLiningLo, kLiningLo);
    dl->AddRectFilledMultiColor(ImVec2(b.x0, b.y0), ImVec2(b.x0 + s, b.y1), kLiningLo, none, none, kLiningLo);
    dl->AddRectFilledMultiColor(ImVec2(b.x1 - s, b.y0), ImVec2(b.x1, b.y1), none, kLiningLo, kLiningLo, none);
    for (int i = 0; i <= cols; ++i) dl->AddLine(ImVec2(b.x0 + b.w() * i / cols, b.y0), ImVec2(b.x0 + b.w() * i / cols, b.y1), kGrid, 0.6f * dp);
    for (int i = 0; i <= rows; ++i) dl->AddLine(ImVec2(b.x0, b.y0 + b.h() * i / rows), ImVec2(b.x1, b.y0 + b.h() * i / rows), kGrid, 0.6f * dp);
    dl->AddRect(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), IM_COL32(18, 14, 10, 255), 0, 0, 1.6f * dp);
}

// ---- the objects ------------------------------------------------------------------------------------------------------------
enum class Thing { Crate, Chip, Stopwatch, Magnifier, Monitor, Scopes, Counter, Globe, Palette, Folder, Lens, Keyboard, Gear, Photo, Scope, Cassette, Person, Shirt, Sun, Speaker, Retry, Cross, Laser, Pad, Mouse, Fog, Knife, Download, Note, Boots, Camera };

// Pencil on a square of side 2 around the middle of a box.
struct Pencil {
    ImDrawList *dl;
    ImVec2 c;
    float s, dp;
    ImU32 body, light, dark, tint;
    ImVec2 at(float x, float y) const { return ImVec2(c.x + x * s, c.y + y * s); }
    void rect(float x0, float y0, float x1, float y1, ImU32 col, float r = 0, bool edge = true) const {
        dl->AddRectFilled(at(x0, y0), at(x1, y1), col, r * s);
        if (edge) dl->AddRect(at(x0, y0), at(x1, y1), dark, r * s, 0, dp);
    }
    void disc(float x, float y, float r, ImU32 col, bool edge = true) const {
        dl->AddCircleFilled(at(x, y), r * s, col, 40);
        if (edge) dl->AddCircle(at(x, y), r * s, dark, 40, dp);
    }
    void ring(float x, float y, float r, ImU32 col, float w) const { dl->AddCircle(at(x, y), r * s, col, 40, w * s); }
    void line(float x0, float y0, float x1, float y1, ImU32 col, float w) const { dl->AddLine(at(x0, y0), at(x1, y1), col, std::max(1.0f, w * s)); }
    void tri(float x0, float y0, float x1, float y1, float x2, float y2, ImU32 col) const { dl->AddTriangleFilled(at(x0, y0), at(x1, y1), at(x2, y2), col); }
};

void draw_thing(ImDrawList *dl, Thing what, const Box &b, float dp, bool lit) {
    const float s = std::min(b.w() * 0.36f, b.h() * 0.5f);
    if (s < 2.0f) return;
    const Pencil k{dl, ImVec2((b.x0 + b.x1) * 0.5f, b.cy()), s, 0.8f * dp, lit ? IM_COL32(236, 222, 190, 255) : IM_COL32(176, 178, 168, 255), lit ? IM_COL32(255, 248, 226, 255) : IM_COL32(220, 222, 212, 255),
                   IM_COL32(24, 24, 22, 255), IM_COL32(140, 58, 44, 255)};
    const ImU32 iron = IM_COL32(64, 68, 66, 255), glass = IM_COL32(104, 146, 156, 255), green = IM_COL32(70, 104, 76, 255);
    switch (what) {
    case Thing::Crate:
        k.rect(-0.9f, -0.6f, 0.9f, 0.7f, IM_COL32(126, 106, 78, 255), 0.06f);
        k.rect(-0.9f, -0.6f, 0.9f, -0.25f, IM_COL32(150, 128, 96, 255), 0.06f);
        k.rect(-0.3f, -0.05f, 0.3f, 0.35f, k.light, 0.04f);
        break;
    case Thing::Chip:
        for (int i = 0; i < 5; ++i) {
            const float x = -0.52f + 0.26f * i;
            k.line(x, -0.98f, x, 0.98f, kBrass, 0.08f);
            k.line(-0.98f, x, 0.98f, x, kBrass, 0.08f);
        }
        k.rect(-0.78f, -0.78f, 0.78f, 0.78f, green, 0.06f);
        k.rect(-0.46f, -0.46f, 0.46f, 0.46f, iron, 0.04f);
        k.rect(-0.3f, -0.3f, 0.3f, 0.3f, k.body, 0.03f);
        k.disc(-0.62f, -0.62f, 0.05f, kBrassHi, false);
        break;
    case Thing::Stopwatch:
        k.rect(-0.12f, -1.0f, 0.12f, -0.72f, kBrass, 0.03f);
        k.line(0.55f, -0.62f, 0.72f, -0.78f, kBrass, 0.14f);
        k.disc(0, 0.14f, 0.84f, kBrass);
        k.disc(0, 0.14f, 0.66f, k.light);
        for (int i = 0; i < 12; ++i) {
            const float a = i * 0.5236f, r = i % 3 ? 0.54f : 0.46f;
            k.line(std::cos(a) * r, 0.14f + std::sin(a) * r, std::cos(a) * 0.6f, 0.14f + std::sin(a) * 0.6f, k.dark, 0.05f);
        }
        k.line(0, 0.14f, 0.3f, -0.22f, k.tint, 0.07f);
        k.disc(0, 0.14f, 0.07f, k.dark, false);
        break;
    case Thing::Magnifier:
    case Thing::Lens:
        if (what == Thing::Magnifier) k.line(0.28f, 0.28f, 0.92f, 0.92f, kLeatherLo, 0.3f), k.line(0.32f, 0.32f, 0.88f, 0.88f, kLeatherHi, 0.18f);
        k.disc(what == Thing::Lens ? 0 : -0.2f, what == Thing::Lens ? 0 : -0.2f, what == Thing::Lens ? 0.92f : 0.72f, what == Thing::Lens ? iron : kBrass);
        k.disc(what == Thing::Lens ? 0 : -0.2f, what == Thing::Lens ? 0 : -0.2f, what == Thing::Lens ? 0.62f : 0.56f, glass);
        if (what == Thing::Lens) k.ring(0, 0, 0.78f, kBrass, 0.05f), k.disc(0, 0, 0.3f, IM_COL32(40, 60, 72, 255));
        dl->PathArcTo(k.at(what == Thing::Lens ? 0 : -0.2f, what == Thing::Lens ? 0 : -0.2f), 0.44f * s, 3.4f, 4.6f, 16);
        dl->PathStroke(IM_COL32(230, 244, 246, 210), 0, 0.08f * s);
        break;
    case Thing::Monitor:
        k.rect(-0.16f, 0.5f, 0.16f, 0.8f, iron);
        k.rect(-0.5f, 0.76f, 0.5f, 0.9f, iron, 0.04f);
        k.rect(-1.1f, -0.8f, 1.1f, 0.56f, iron, 0.08f);
        k.rect(-0.96f, -0.66f, 0.96f, 0.42f, glass, 0.03f);
        for (float x : {-1.0f, 1.0f})
            for (float y : {-1.0f, 1.0f}) {
                k.line(x * 0.78f, -0.12f + y * 0.38f, x * 0.5f, -0.12f + y * 0.38f, k.light, 0.07f);
                k.line(x * 0.78f, -0.12f + y * 0.38f, x * 0.78f, -0.12f + y * 0.16f, k.light, 0.07f);
            }
        break;
    case Thing::Scopes:
    case Thing::Scope:
        for (int i = 0; i < (what == Thing::Scopes ? 2 : 1); ++i) {
            const float y = what == Thing::Scope ? 0 : i ? 0.42f : -0.42f, x = what == Thing::Scope ? 0 : i ? 0.25f : -0.25f;
            k.rect(x - 1.0f, y - 0.17f, x + 1.0f, y + 0.17f, iron, 0.04f);
            k.rect(x - 1.25f, y - 0.3f, x - 0.7f, y + 0.3f, iron, 0.06f);
            k.rect(x + 0.8f, y - 0.25f, x + 1.2f, y + 0.25f, iron, 0.06f);
            k.rect(x - 0.18f, y - 0.36f, x + 0.18f, y + 0.24f, k.body, 0.04f);
            k.line(x - 1.22f, y - 0.2f, x - 1.22f, y + 0.2f, glass, 0.09f);
            k.line(x - 0.9f, y - 0.1f, x + 0.9f, y - 0.1f, fade(k.light, 0.5f), 0.04f);
        }
        if (what == Thing::Scopes) k.rect(-0.62f, -0.5f, -0.42f, 0.5f, kBrass, 0.03f), k.rect(0.42f, -0.5f, 0.62f, 0.5f, kBrass, 0.03f);
        break;
    case Thing::Counter:
        k.rect(-1.2f, -0.6f, 1.2f, 0.6f, iron, 0.1f);
        k.rect(-1.0f, -0.42f, 1.0f, 0.42f, IM_COL32(20, 30, 22, 255), 0.04f);
        for (float x : {-0.42f, 0.42f}) {   // "60" in segments
            const ImU32 on = IM_COL32(148, 224, 130, 255);
            for (float y : {-0.3f, 0.0f, 0.3f})
                if (y != 0.0f || x < 0) k.line(x - 0.22f, y, x + 0.22f, y, on, 0.08f);
            k.line(x - 0.25f, -0.28f, x - 0.25f, 0.28f, on, 0.08f);
            k.line(x + 0.25f, x < 0 ? 0.02f : -0.28f, x + 0.25f, 0.28f, on, 0.08f);
        }
        break;
    case Thing::Globe:
        k.disc(0, -0.08f, 0.76f, glass);
        for (float w : {0.3f, 0.6f}) dl->AddEllipse(k.at(0, -0.08f), ImVec2(w * s, 0.76f * s), k.light, 0, 32, 0.05f * s);
        k.line(-0.76f, -0.08f, 0.76f, -0.08f, k.light, 0.05f);
        k.line(-0.66f, -0.42f, 0.66f, -0.42f, k.light, 0.04f);
        k.line(-0.66f, 0.26f, 0.66f, 0.26f, k.light, 0.04f);
        k.rect(-0.45f, 0.8f, 0.45f, 0.94f, kBrass, 0.05f);
        break;
    case Thing::Palette:
        dl->AddEllipseFilled(k.at(0, 0), ImVec2(1.0f * s, 0.74f * s), IM_COL32(150, 108, 66, 255), 0, 40);
        dl->AddEllipse(k.at(0, 0), ImVec2(1.0f * s, 0.74f * s), k.dark, 0, 40, dp);
        k.disc(0.42f, 0.3f, 0.15f, kLining);
        k.disc(-0.55f, 0.1f, 0.15f, IM_COL32(190, 60, 48, 255));
        k.disc(-0.3f, -0.34f, 0.15f, IM_COL32(222, 178, 66, 255));
        k.disc(0.2f, -0.42f, 0.15f, IM_COL32(86, 142, 98, 255));
        k.disc(0.62f, -0.14f, 0.15f, IM_COL32(74, 114, 160, 255));
        break;
    case Thing::Folder:
        k.rect(-0.95f, -0.7f, -0.1f, -0.2f, IM_COL32(168, 134, 80, 255), 0.08f);
        k.rect(-0.8f, -0.52f, 0.85f, 0.5f, k.light, 0.02f);
        k.rect(-0.95f, -0.34f, 0.95f, 0.72f, IM_COL32(196, 158, 98, 255), 0.06f);
        break;
    case Thing::Keyboard:
        k.rect(-1.25f, -0.55f, 1.25f, 0.55f, iron, 0.08f);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 9; ++c) k.rect(-1.13f + c * 0.253f, -0.43f + r * 0.2f, -0.93f + c * 0.253f, -0.28f + r * 0.2f, r == 1 && c == 3 ? k.tint : k.body, 0.02f, false);
        k.rect(-0.6f, 0.2f, 0.6f, 0.4f, k.body, 0.02f, false);
        break;
    case Thing::Gear:
        for (int i = 0; i < 10; ++i) {
            const float a = i * 0.62832f, x = std::cos(a), y = std::sin(a), u = -y * 0.13f, v = x * 0.13f;
            dl->AddQuadFilled(k.at(x * 0.6f + u, y * 0.6f + v), k.at(x * 0.95f + u * 0.8f, y * 0.95f + v * 0.8f), k.at(x * 0.95f - u * 0.8f, y * 0.95f - v * 0.8f), k.at(x * 0.6f - u, y * 0.6f - v), kBrass);
        }
        k.disc(0, 0, 0.72f, kBrass, false);
        k.ring(0, 0, 0.55f, kBrassLo, 0.05f);
        k.disc(0, 0, 0.26f, kLiningLo);
        break;
    case Thing::Photo:
        k.rect(-0.8f, -0.85f, 0.8f, 0.85f, k.light, 0.03f);
        k.rect(-0.66f, -0.7f, 0.66f, 0.42f, glass);
        k.tri(-0.66f, 0.42f, -0.2f, -0.24f, 0.24f, 0.42f, green);
        k.tri(-0.06f, 0.42f, 0.32f, -0.04f, 0.66f, 0.42f, IM_COL32(48, 76, 56, 255));
        k.disc(0.36f, -0.42f, 0.13f, kBrassHi, false);
        break;
    case Thing::Cassette:
        k.rect(-1.0f, -0.66f, 1.0f, 0.66f, iron, 0.08f);
        k.rect(-0.82f, -0.52f, 0.82f, 0.22f, k.light, 0.04f);
        k.rect(-0.82f, -0.52f, 0.82f, -0.34f, k.tint, 0.04f, false);
        k.rect(-0.55f, -0.22f, 0.55f, 0.12f, k.dark, 0.1f);
        k.disc(-0.36f, -0.05f, 0.14f, k.body);
        k.disc(0.36f, -0.05f, 0.14f, k.body);
        k.rect(-0.5f, 0.4f, 0.5f, 0.66f, k.body, 0.02f);
        break;
    case Thing::Person:
        k.rect(-0.72f, -0.9f, 0.72f, 0.9f, k.light, 0.05f);
        k.disc(0, -0.28f, 0.28f, iron, false);
        dl->PathArcTo(k.at(0, 0.62f), 0.52f * s, 3.1416f, 6.2832f, 24);
        dl->PathFillConvex(iron);
        break;
    case Thing::Shirt:
        k.tri(-0.45f, -0.7f, -1.0f, -0.2f, -0.45f, 0.05f, kLeatherHi);
        k.tri(0.45f, -0.7f, 1.0f, -0.2f, 0.45f, 0.05f, kLeatherHi);
        k.rect(-0.5f, -0.72f, 0.5f, 0.85f, kLeatherHi, 0.05f);
        k.tri(-0.22f, -0.72f, 0.22f, -0.72f, 0, -0.3f, k.light);
        k.line(0, -0.3f, 0, 0.85f, k.dark, 0.04f);
        break;
    case Thing::Sun:
        for (int i = 0; i < 8; ++i) k.line(std::cos(i * 0.7854f) * 0.62f, std::sin(i * 0.7854f) * 0.62f, std::cos(i * 0.7854f) * 0.95f, std::sin(i * 0.7854f) * 0.95f, kBrassHi, 0.11f);
        k.disc(0, 0, 0.45f, kBrassHi);
        break;
    case Thing::Speaker:
        k.rect(-0.6f, -0.95f, 0.6f, 0.95f, kLeather, 0.06f);
        k.disc(0, 0.32f, 0.44f, iron);
        k.disc(0, 0.32f, 0.17f, k.body);
        k.disc(0, -0.52f, 0.24f, iron);
        k.disc(0, -0.52f, 0.08f, k.body);
        break;
    case Thing::Retry:
        dl->PathArcTo(k.at(0, 0), 0.66f * s, -0.6f, 4.3f, 40);
        dl->PathStroke(k.body, 0, 0.2f * s);
        k.tri(0.18f, -0.52f, 0.88f, -0.52f, 0.56f, -1.0f, k.body);
        break;
    case Thing::Cross:
        k.ring(0, 0, 0.66f, k.body, 0.09f);
        for (float d : {-1.0f, 1.0f}) k.line(d * 0.3f, 0, d * 0.98f, 0, k.body, 0.09f), k.line(0, d * 0.3f, 0, d * 0.98f, k.body, 0.09f);
        k.disc(0, 0, 0.09f, IM_COL32(212, 60, 46, 255), false);
        break;
    case Thing::Laser:
        k.line(0, 0, 1.3f, 0, IM_COL32(226, 48, 40, 110), 0.18f);
        k.line(0, 0, 1.3f, 0, IM_COL32(255, 116, 98, 255), 0.06f);
        k.rect(-1.2f, -0.26f, 0.1f, 0.26f, iron, 0.06f);
        k.rect(-0.8f, -0.4f, -0.4f, -0.26f, k.tint, 0.03f);
        break;
    case Thing::Pad:
        k.disc(-0.66f, 0.22f, 0.42f, iron);
        k.disc(0.66f, 0.22f, 0.42f, iron);
        k.rect(-0.8f, -0.45f, 0.8f, 0.35f, iron, 0.25f, false);
        k.disc(-0.5f, -0.08f, 0.2f, k.body);
        k.disc(0.52f, -0.08f, 0.17f, IM_COL32(74, 140, 116, 255));
        k.disc(0.24f, 0.12f, 0.1f, IM_COL32(184, 62, 52, 255));
        break;
    case Thing::Mouse:
        dl->AddBezierCubic(k.at(0, -0.8f), k.at(0.1f, -1.2f), k.at(0.6f, -0.7f), k.at(0.8f, -1.1f), k.dark, 0.07f * s);
        k.rect(-0.5f, -0.75f, 0.5f, 0.9f, k.body, 0.48f);
        k.line(0, -0.74f, 0, -0.05f, k.dark, 0.05f);
        k.line(-0.49f, -0.05f, 0.49f, -0.05f, k.dark, 0.05f);
        k.rect(-0.08f, -0.5f, 0.08f, -0.2f, iron, 0.07f);
        break;
    case Thing::Fog:
        for (int i = 0; i < 4; ++i) dl->AddBezierCubic(k.at(-1.0f, -0.6f + i * 0.4f), k.at(-0.35f, -1.0f + i * 0.4f), k.at(0.35f, -0.2f + i * 0.4f), k.at(1.0f, -0.6f + i * 0.4f), i & 1 ? k.body : k.light, 0.13f * s);
        break;
    case Thing::Knife:
        dl->AddQuadFilled(k.at(-0.2f, -0.17f), k.at(1.15f, -0.17f), k.at(0.8f, 0.17f), k.at(-0.2f, 0.17f), k.light);
        k.line(-0.2f, 0.02f, 0.95f, 0.02f, k.dark, 0.02f);
        k.rect(-0.3f, -0.34f, -0.18f, 0.34f, kBrass, 0.02f);
        k.rect(-1.15f, -0.17f, -0.3f, 0.17f, kLeatherHi, 0.08f);
        break;
    case Thing::Download:
        k.rect(-0.14f, -0.9f, 0.14f, 0.0f, k.body, 0, false);
        k.tri(-0.45f, -0.05f, 0.45f, -0.05f, 0, 0.45f, k.body);
        k.line(-0.8f, 0.75f, 0.8f, 0.75f, k.body, 0.14f);
        break;
    case Thing::Boots:
        for (float x : {-0.62f, 0.34f}) {
            k.rect(x - 0.2f, -0.85f, x + 0.22f, 0.5f, kLeatherHi, 0.05f);
            k.rect(x - 0.2f, 0.18f, x + 0.62f, 0.66f, kLeatherHi, 0.14f);
            k.rect(x - 0.24f, 0.62f, x + 0.66f, 0.8f, k.dark, 0.05f, false);
            for (int i = 0; i < 3; ++i) k.line(x - 0.02f, -0.5f + i * 0.26f, x + 0.2f, -0.44f + i * 0.26f, k.light, 0.05f);
        }
        break;
    case Thing::Camera:
        k.rect(-0.45f, -0.78f, 0.25f, -0.4f, iron, 0.06f);
        k.rect(-1.0f, -0.55f, 1.0f, 0.68f, iron, 0.12f);
        k.rect(-1.0f, -0.28f, 1.0f, 0.36f, kLeather, 0, false);
        k.disc(0, 0.05f, 0.5f, k.body);
        k.disc(0, 0.05f, 0.36f, glass);
        k.disc(0.72f, -0.4f, 0.08f, IM_COL32(212, 60, 46, 255), false);
        break;
    case Thing::Note:
        k.rect(-0.66f, -0.9f, 0.66f, 0.9f, k.light, 0.03f);
        for (int i = 0; i < 5; ++i) k.line(-0.46f, -0.55f + i * 0.28f, i == 4 ? 0.1f : 0.46f, -0.55f + i * 0.28f, iron, 0.05f);
        break;
    }
}

struct Shape { const char *label; Thing thing; int w, h; };   // cells; height in whole cells
const Shape kShapes[] = {
    {"Graphics API", Thing::Chip, 4, 3}, {"Framerate", Thing::Stopwatch, 3, 3}, {"Resolution", Thing::Magnifier, 3, 3}, {"Display mode", Thing::Monitor, 3, 3},
    {"V-Sync", Thing::Scopes, 5, 2}, {"Show the counter", Thing::Counter, 4, 2}, {"Counter style", Thing::Counter, 4, 2}, {"Counter position", Thing::Monitor, 4, 2}, {"Counter size", Thing::Magnifier, 5, 2}, {"Counter opacity", Thing::Counter, 5, 2},
    {"Counter color", Thing::Palette, 3, 2}, {"When to show it", Thing::Stopwatch, 4, 2}, {"Refresh rate", Thing::Monitor, 3, 2}, {"Graph of the times", Thing::Counter, 4, 2}, {"Picture time", Thing::Stopwatch, 3, 2}, {"Graphics engine", Thing::Chip, 4, 2},
    {"Pictures on time", Thing::Stopwatch, 4, 2}, {"Graphics card time (GPU)", Thing::Chip, 4, 2}, {"Processor time (CPU)", Thing::Chip, 4, 2}, {"Memory in use", Thing::Chip, 3, 2}, {"Language", Thing::Globe, 3, 2}, {"Menu style", Thing::Palette, 3, 2},
    {"Internal resolution", Thing::Lens, 4, 2}, {"Title menu", Thing::Note, 4, 2}, {"Title background", Thing::Photo, 3, 2}, {"In use now", Thing::Chip, 3, 2},
    {"Field of view", Thing::Lens, 4, 2}, {"Camera distance", Thing::Scopes, 5, 2}, {"Original camera", Thing::Photo, 3, 2},
    {"Character", Thing::Person, 5, 2}, {"Leon's outfit", Thing::Shirt, 4, 2}, {"Brightness", Thing::Sun, 5, 2}, {"Sound", Thing::Speaker, 5, 2},
    {"Retry from a continue point", Thing::Retry, 5, 2}, {"Load game", Thing::Cassette, 4, 2}, {"Game reset", Thing::Retry, 4, 2},
    {"Downscaling", Thing::Photo, 3, 2}, {"Anisotropic filtering", Thing::Lens, 4, 2}, {"Disable fog", Thing::Fog, 3, 2}, {"Aspect ratio", Thing::Monitor, 4, 2},
    {"Screen fit", Thing::Monitor, 3, 2}, {"Picture ratio", Thing::Monitor, 4, 2}, {"Rendering mode", Thing::Chip, 3, 2},
    {"Crosshair", Thing::Cross, 3, 2}, {"Show crosshair", Thing::Cross, 4, 2}, {"Crosshair shape", Thing::Cross, 3, 2}, {"Crosshair color", Thing::Palette, 3, 2},
    {"Laser color", Thing::Laser, 4, 2}, {"Laser opacity", Thing::Laser, 5, 2}, {"Aim with", Thing::Scope, 5, 2}, {"Quick knife", Thing::Knife, 4, 2}, {"Vibration", Thing::Pad, 4, 2},
    {"Button prompts", Thing::Keyboard, 5, 2}, {"Movement", Thing::Boots, 4, 2}, {"The mouse moves the camera", Thing::Mouse, 4, 2}, {"Animations", Thing::Boots, 4, 2},
    {"Aiming speed", Thing::Mouse, 5, 2}, {"Camera speed", Thing::Camera, 5, 2}, {"Invert vertical", Thing::Mouse, 3, 2}, {"Inverted aim", Thing::Pad, 4, 2}, {"Stick aim speed", Thing::Pad, 5, 2},
    {"Aim speed-up", Thing::Knife, 4, 2}, {"Leon and characters", Thing::Person, 5, 2}, {"All the keys", Thing::Keyboard, 5, 2}, {"Button icons", Thing::Pad, 4, 2}, {"Button mapping", Thing::Pad, 5, 2},
    {"Crosshair size", Thing::Cross, 5, 2}, {"Crosshair opacity", Thing::Cross, 5, 2}, {"Crosshair sway", Thing::Cross, 4, 2}, {"Debug mode", Thing::Counter, 4, 2}, {"Download", Thing::Download, 4, 2}, {"Install", Thing::Folder, 5, 2}, {"About the pack", Thing::Note, 4, 2}, {"Open folder", Thing::Folder, 4, 2}};

const Shape &shape_of(const Option &o) {
    for (const Shape &s : kShapes)
        if (o.label && !std::strcmp(o.label, s.label)) return s;
    static const Shape slider{"", Thing::Crate, 5, 2}, other{"", Thing::Crate, 4, 2}, note{"", Thing::Note, 4, 2};
    return o.kind == Kind::Slider ? slider : o.kind == Kind::Action ? note : other;
}
bool flat(const Option &o) { return o.kind == Kind::Title || o.kind == Kind::Keys || !o.links.empty() || (o.kind == Kind::Info && std::strcmp(o.label ? o.label : "", "In use now")); }

class Briefcase final : public Theme {
public:
    Palette palette() const override {
        return {IM_COL32(232, 226, 208, 255), IM_COL32(255, 252, 240, 255), IM_COL32(190, 182, 160, 255), IM_COL32(136, 138, 124, 255), IM_COL32(236, 196, 110, 255), IM_COL32(206, 176, 120, 70), IM_COL32(255, 158, 120, 255)};
    }
    Fonts fonts(ImGuiIO &io, float px) const override {
        return {system_font(io, "Supplemental/Copperplate.ttc", 0, px), system_font(io, "Avenir Next.ttc", 5, px), system_font(io, "Avenir Next.ttc", 2, px)};
    }
    Layout layout(const Pen &p, int n) const override {
        Layout l;
        l.tabs = l.shut = true;
        const float dp = p.dp, W = p.size.x, H = p.size.y, x0 = 24 * dp, w = (W - 2 * x0) / (float)std::max(1, n);
        for (int i = 0; i < n; ++i) l.section.push_back({x0 + i * w + 2 * dp, 12 * dp, x0 + (i + 1) * w - 2 * dp, 56 * dp});
        l.rows = {x0 + 20 * dp, 84 * dp, W - x0 - 20 * dp, H - 104 * dp};
        l.hint = {x0 + 12 * dp, H - 68 * dp, W - x0 - 12 * dp, H - 34 * dp};
        l.row_h = l.rows.h() / kRows;
        l.foot_x = x0;
        l.foot_y = H - 22 * dp;
        return l;
    }
    bool arrange(const Layout &l, const std::vector<Option> &opts, std::vector<Box> &at) const override {
        const float cw = l.rows.w() / kCols, ch = l.row_h;
        std::vector<char> used;
        int floor = 0;
        const auto taken = [&](int x, int y) { return (size_t)(y * kCols + x) < used.size() && used[(size_t)(y * kCols + x)]; };
        for (const Option &o : opts) {
            const bool line = flat(o);
            const Shape &s = shape_of(o);
            const int w = line ? kCols : s.w, h = line ? 1 : s.h * 2;
            int x = 0, y = floor;
            for (bool ok = false; !ok;) {
                ok = x + w <= kCols;
                for (int j = 0; ok && j < h; ++j)
                    for (int i = 0; ok && i < w; ++i) ok = !taken(x + i, y + j);
                if (!ok && ++x + w > kCols) { x = 0; ++y; }
            }
            if (used.size() < (size_t)(y + h) * kCols) used.resize((size_t)(y + h) * kCols);
            for (int j = 0; j < h; ++j)
                for (int i = 0; i < w; ++i) used[(size_t)((y + j) * kCols + x + i)] = 1;
            if (line) floor = y + h;   // what comes after a heading stays under it
            at.push_back({x * cw, y * ch, (x + w) * cw, (y + h) * ch});
        }
        return true;
    }
    void background(const Pen &p, const Skin::Tex &shot) const override {
        blurred(p.dl, p.size, shot, 14 * p.dp, IM_COL32(24, 19, 15, 255));
        p.dl->AddRectFilledMultiColor(ImVec2(0, 0), p.size, IM_COL32(22, 14, 9, 215), IM_COL32(22, 14, 9, 215), IM_COL32(10, 7, 5, 240), IM_COL32(10, 7, 5, 240));
    }
    void frame(const Pen &p, const Layout &l, const char *, const char *) const override {
        const float dp = p.dp;
        const Box b = body(p, l);
        if (p.open <= 0.0f) return;
        leather(p.dl, b, 9 * dp, dp);
        const float k = b.w() / body_open(p, l).w();
        lining(p.dl, {b.x0 + 20 * dp * k, b.y0 + 18 * dp * k, b.x1 - 20 * dp * k, b.y1 - 18 * dp * k}, kCols, kRows / 2, dp);
        stitches(p.dl, {b.x0 + 9 * dp * k, b.y0 + 8 * dp * k, b.x1 - 9 * dp * k, b.y1 - 8 * dp * k}, dp);
        corners(p.dl, b, 22 * dp, dp);
        if (p.open >= 1.0f) {
            const Box s{l.hint.x0 - 12 * dp, l.hint.y0 - 5 * dp, l.hint.x1 + 12 * dp, l.hint.y1 + 3 * dp};
            p.dl->AddRectFilled(ImVec2(s.x0, s.y0), ImVec2(s.x1, s.y1), IM_COL32(18, 13, 9, 225), 2 * dp);
            p.dl->AddRect(ImVec2(s.x0, s.y0), ImVec2(s.x1, s.y1), fade(kBrass, 0.55f), 2 * dp, 0, 0.7f * dp);
        }
    }
    void over(const Pen &p, const Layout &l) const override {   // the lid, turning on its lower edge
        if (p.open >= 1.0f) return;
        const float dp = p.dp, turn = std::cos(p.open * 1.5708f);
        Box b = body(p, l);
        b.y0 = b.y1 - b.h() * turn;
        if (p.open <= 0.0f) handle(p.dl, (b.x0 + b.x1) * 0.5f, b.y0, 92 * dp, 30 * dp, dp);
        if (b.h() < 30 * dp) return;
        leather(p.dl, b, 9 * dp, dp);
        stitches(p.dl, {b.x0 + 10 * dp, b.y0 + 9 * dp * turn, b.x1 - 10 * dp, b.y1 - 9 * dp * turn}, dp);
        corners(p.dl, b, 26 * dp * turn, dp);
        if (turn > 0.7f) {
            for (float x : {0.22f, 0.78f}) clasp(p.dl, ImVec2(b.x0 + b.w() * x, b.y0 - 5 * dp), dp);
            const float w = std::min(b.w() * 0.62f, 210 * dp), h = 34 * dp * turn, cx = (b.x0 + b.x1) * 0.5f;
            plate(p, {cx - w * 0.5f, b.cy() - h * 0.5f, cx + w * 0.5f, b.cy() + h * 0.5f}, NJ_APP_NAME_CAPS);
        }
    }
    void section(const Pen &p, const Box &b, int i, const char *label, bool open, bool focus, bool hover) const override {
        static const Thing kIcon[] = {Thing::Folder, Thing::Monitor, Thing::Lens, Thing::Keyboard, Thing::Scope, Thing::Gear, Thing::Photo, Thing::Cassette};
        const float dp = p.dp;
        const ImVec2 a(b.x0, b.y0), e(b.x1, b.y1);
        p.dl->AddRectFilled(a, e, open ? IM_COL32(132, 94, 34, 255) : hover ? IM_COL32(70, 48, 30, 235) : IM_COL32(34, 24, 17, 225), 3 * dp);
        if (open) p.dl->AddRectFilledMultiColor(ImVec2(a.x + 3 * dp, a.y), ImVec2(e.x - 3 * dp, b.cy()), fade(kBrassHi, 0.35f), fade(kBrassHi, 0.35f), fade(kBrassHi, 0), fade(kBrassHi, 0));
        p.dl->AddRect(a, e, open ? (focus ? kBrassHi : kBrass) : fade(kBrass, 0.35f), 3 * dp, 0, (focus ? 1.5f : 0.8f) * dp);
        draw_thing(p.dl, kIcon[i & 7], {b.x0, b.y0 + 3 * dp, b.x1, b.y0 + 28 * dp}, dp, open);
        p.fit(p.f.strong, 8.2f * dp, {b.x0 + 3 * dp, b.y1 - 15 * dp, b.x1 - 3 * dp, b.y1 - 2 * dp}, open || hover ? p.c.on : p.c.dim, label, 2);
    }
    void row(const Pen &p, const Box &b, bool chosen, bool hover) const override {
        const float g = 1.2f * p.dp;
        const ImVec2 a(b.x0 + g, b.y0 + g), e(b.x1 - g, b.y1 - g);
        p.dl->AddRectFilled(a, e, chosen ? IM_COL32(138, 99, 36, 245) : hover ? IM_COL32(52, 60, 53, 240) : IM_COL32(32, 38, 34, 225), 2 * p.dp);
        if (chosen) p.dl->AddRectFilledMultiColor(a, ImVec2(e.x, b.cy()), fade(kBrassHi, 0.22f), fade(kBrassHi, 0.22f), fade(kBrassHi, 0), fade(kBrassHi, 0));
        p.dl->AddRect(a, e, chosen ? kBrassHi : IM_COL32(124, 134, 122, 120), 2 * p.dp, 0, (chosen ? 1.3f : 0.7f) * p.dp);
    }
    void picture(const Pen &p, const Box &b, const Option &o, bool chosen) const override { draw_thing(p.dl, shape_of(o).thing, b, p.dp, chosen); }
    void heading(const Pen &p, const Box &b, const char *text) const override {
        p.fit(p.f.title, 10.5f * p.dp, {b.x0 + 6 * p.dp, b.y0, b.x1 - 6 * p.dp, b.y1}, kBrassHi, text);
        p.dl->AddLine(ImVec2(b.x0 + 4 * p.dp, b.y1 - 2 * p.dp), ImVec2(b.x1 - 4 * p.dp, b.y1 - 2 * p.dp), fade(kBrass, 0.7f), 0.7f * p.dp);
    }
    void choice(const Pen &p, const Box &b, const std::vector<const char *> &names, int now, bool toggle, bool chosen, bool en, std::vector<Hit> &hits) const override {
        const char *t = names[(size_t)std::clamp(now, 0, (int)names.size() - 1)];
        const float w = std::min(b.w(), p.width(p.f.text, t, 9 * p.dp) + 29 * p.dp), h = std::min(b.h(), 14 * p.dp);
        p.dl->AddRectFilled(ImVec2(b.x1 - w, b.cy() - h * 0.5f), ImVec2(b.x1, b.cy() + h * 0.5f), IM_COL32(16, 14, 11, chosen ? 210 : 170), 2 * p.dp);
        Theme::choice(p, {b.x1 - w + 2 * p.dp, b.y0, b.x1 - 2 * p.dp, b.y1}, names, now, toggle, chosen, en, hits);
    }
    void start(const Pen &p, const StartScreen &s) const override {
        const float dp = p.dp, W = p.size.x, H = p.size.y;
        p.dl->AddRectFilledMultiColor(ImVec2(0, 0), p.size, IM_COL32(40, 28, 19, 255), IM_COL32(40, 28, 19, 255), IM_COL32(11, 8, 6, 255), IM_COL32(11, 8, 6, 255));
        const Box tray = tray_of(p), lid{tray.x0 + 14 * dp, 24 * dp, tray.x1 - 14 * dp, tray.y0 - 5 * dp};
        leather(p.dl, lid, 9 * dp, dp);
        const Box in{lid.x0 + 12 * dp, lid.y0 + 11 * dp, lid.x1 - 12 * dp, lid.y1 - 4 * dp};
        p.dl->AddRectFilled(ImVec2(in.x0, in.y0), ImVec2(in.x1, in.y1), kLiningLo);
        p.dl->PushClipRect(ImVec2(in.x0, in.y0), ImVec2(in.x1, in.y1), true);
        const float q = 26 * dp;
        for (float x = in.x0 - in.h(); x < in.x1 + in.h(); x += q) {   // quilted
            p.dl->AddLine(ImVec2(x, in.y0), ImVec2(x + in.h(), in.y1), IM_COL32(92, 106, 95, 150), 1.0f * dp);
            p.dl->AddLine(ImVec2(x, in.y1), ImVec2(x + in.h(), in.y0), IM_COL32(20, 25, 22, 170), 1.0f * dp);
        }
        p.dl->PopClipRect();
        corner(p.dl, ImVec2(lid.x0, lid.y0), 1, 1, 24 * dp, dp);
        corner(p.dl, ImVec2(lid.x1, lid.y0), -1, 1, 24 * dp, dp);
        const float cx = W * 0.5f, pw = std::min(lid.w() * 0.7f, 300 * dp), py = in.y0 + in.h() * 0.42f;
        plate(p, {cx - pw * 0.5f, py - 24 * dp, cx + pw * 0.5f, py + 24 * dp}, *s.title ? s.title : NJ_APP_NAME_CAPS);
        p.fit(p.f.text, 9 * dp, {in.x0 + 8 * dp, py + 28 * dp, in.x1 - 8 * dp, py + 42 * dp}, p.c.text, s.sub, 2);
        for (float x : {0.2f, 0.8f}) p.dl->AddRectFilled(ImVec2(tray.x0 + tray.w() * x - 16 * dp, tray.y0 - 9 * dp), ImVec2(tray.x0 + tray.w() * x + 16 * dp, tray.y0 + 5 * dp), kBrassLo, 2 * dp);
        leather(p.dl, tray, 9 * dp, dp);
        const Box g{tray.x0 + 15 * dp, tray.y0 + 13 * dp, tray.x1 - 15 * dp, tray.y1 - 13 * dp};
        lining(p.dl, g, kCols, 5, dp);
        corners(p.dl, tray, 20 * dp, dp);
        if (s.progress >= 0.0f) {
            const float full = std::clamp(s.progress, 0.0f, 1.0f) * kCols * 5, cw = g.w() / kCols, ch = g.h() / 5;
            for (int i = 0; i < kCols * 5 && i < full; ++i) {
                const float a = std::min(1.0f, full - i), x = g.x0 + i % kCols * cw, y = g.y0 + i / kCols * ch;
                p.dl->AddRectFilled(ImVec2(x + 1.5f * dp, y + 1.5f * dp), ImVec2(x + cw - 1.5f * dp, y + ch - 1.5f * dp), fade(IM_COL32(150, 108, 40, 255), a * 0.95f), 2 * dp);
                p.dl->AddRect(ImVec2(x + 1.5f * dp, y + 1.5f * dp), ImVec2(x + cw - 1.5f * dp, y + ch - 1.5f * dp), fade(kBrassHi, a * 0.6f), 2 * dp, 0, 0.7f * dp);
            }
        } else if (s.line.empty()) p.dl->AddRectFilled(ImVec2(g.x0, g.y0), ImVec2(g.x1, g.y1), IM_COL32(16, 14, 11, 170));   // the texts about the discs go on it
        const float y = tray.y1 + 7 * dp, x0 = 24 * dp, x1 = W - x0;
        p.fit(p.f.text, 9.2f * dp, {x0, y, x1, y + 13 * dp}, p.c.on, s.line.c_str(), 2);
        p.fit(p.f.text, 8.0f * dp, {x0, y + 14 * dp, x1, y + 27 * dp}, p.c.dim, s.detail.c_str(), 2);
        p.fit(p.f.text, 7.8f * dp, {x0, H - 20 * dp, x1, H - 7 * dp}, p.c.dim, s.foot.empty() ? s.notice : s.foot.c_str(), 2);
    }
    Box start_column(const Pen &p) const override {
        const Box t = tray_of(p);
        return {t.x0 + 34 * p.dp, t.y0 + 24 * p.dp, t.x1 - 34 * p.dp, t.y1 - 16 * p.dp};
    }

private:
    static Box tray_of(const Pen &p) {
        const float w = std::min(p.size.x - 48 * p.dp, 520 * p.dp);
        return {(p.size.x - w) * 0.5f, 186 * p.dp, (p.size.x + w) * 0.5f, p.size.y - 62 * p.dp};
    }
    static Box body_open(const Pen &p, const Layout &l) { return {l.rows.x0 - 20 * p.dp, l.rows.y0 - 18 * p.dp, l.rows.x1 + 20 * p.dp, l.rows.y1 + 18 * p.dp}; }
    static Box body(const Pen &p, const Layout &l) {   // shut: smaller, in the middle
        const Box o = body_open(p, l);
        const float k = p.open, w = std::min(o.w() * 0.72f, 400 * p.dp), cx = (o.x0 + o.x1) * 0.5f, e = k * k * (3 - 2 * k);
        const auto to = [&](float a, float b) { return a + (b - a) * e; };
        return {to(cx - w * 0.5f, o.x0), to(o.y0 + 42 * p.dp, o.y0), to(cx + w * 0.5f, o.x1), to(o.y1 + 6 * p.dp, o.y1)};
    }
};

const Briefcase g_briefcase;

}  // namespace

const Theme &kBriefcase = g_briefcase;

}  // namespace nj::rmenu
