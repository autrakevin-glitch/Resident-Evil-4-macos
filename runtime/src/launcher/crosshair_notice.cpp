#include "crosshair_notice.h"

#include <SDL.h>

#include <algorithm>

#include "i18n.h"
#include "input/shoulder_camera.h"
#include "runtime/config.h"

namespace nj::runtime::gfx::crosshair_notice {
namespace {

struct Question {
    bool open = false;
    bool was_on = false;       // asked about a crosshair that is already on
    int pick = 0;
    bool click = false;        // a click to be looked at when the question is drawn
} g;
// What answered it is still held down: its release, and its repeats, are ours too.
int g_mouse = 0, g_key = 0, g_pad = -1;

void answer(bool accept) {
    auto &cf = Config::get();
    cf.crosshair = accept;
    cf.crosshair_notice = true;
    g = {};
}

}  // namespace

void ask() {
    if (!shoulder::supported()) {
        Config::get().crosshair = true;
        return;
    }
    g = {};
    g.open = true;
}

void menu_opened() {
    const auto &cf = Config::get();
    if (!cf.crosshair || cf.crosshair_notice || !shoulder::supported()) return;
    g = {};
    g.open = g.was_on = true;
}

void cancel() {
    g = {};
    g_mouse = g_key = 0;
    g_pad = -1;
}

bool busy() { return g.open || g_pad >= 0; }

bool event(const SDL_Event &e) {
    switch (e.type) {
    case SDL_MOUSEBUTTONUP:
        if (g_mouse != e.button.button) return false;
        g_mouse = 0;
        return true;
    case SDL_KEYUP:
        if (g_key == e.key.keysym.scancode) g_key = 0;
        return false;
    case SDL_CONTROLLERBUTTONUP:
        if (g_pad == e.cbutton.button) g_pad = -1;
        return false;
    case SDL_KEYDOWN: {
        const int sc = e.key.keysym.scancode;
        if (e.key.repeat) return g.open || g_key == sc;
        if (!g.open) return false;
        g_key = sc;
        if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F10) answer(g.was_on);   // nothing changes
        else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) answer(g.pick == 0);
        else if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_DOWN) g.pick ^= 1;
        return true;
    }
    case SDL_MOUSEBUTTONDOWN:
        if (!g.open) return false;
        g_mouse = e.button.button;
        g.click = e.button.button == SDL_BUTTON_LEFT;
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
        if (!g.open) return false;
        g_pad = e.cbutton.button;
        if (g_pad == SDL_CONTROLLER_BUTTON_B) answer(g.was_on);
        else if (g_pad == SDL_CONTROLLER_BUTTON_A) answer(g.pick == 0);
        else if (g_pad == SDL_CONTROLLER_BUTTON_DPAD_UP || g_pad == SDL_CONTROLLER_BUTTON_DPAD_DOWN) g.pick ^= 1;
        return true;
    case SDL_MOUSEWHEEL:
    case SDL_TEXTINPUT:
        return g.open;
    default:
        return false;
    }
}

void draw(const rmenu::Skin &sk, ImVec2 size, float dp) {
    if (!g.open) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = sk.font ? sk.font : ImGui::GetFont();
    const float ts = 15.0f * dp, w = std::min(size.x * 0.86f, 470.0f * dp), pad = 20.0f * dp;
    const char *const text[] = {TXT("The camera is going to change"),
                                TXT("With the crosshair on, the camera always stays fixed beside Leon's shoulder."),
                                TXT("You can turn it with the mouse or the right stick, but it does not go back by itself."),
                                TXT("Turn the crosshair off to have the original camera again.")};
    float y = 16.0f * dp, top[4];
    for (int i = 0; i < 4; ++i) {
        top[i] = y;
        y += i == 0 ? ts * 1.2f + 12.0f * dp : f->CalcTextSizeA(ts, 1e9f, w - 2 * pad, text[i]).y + 7.0f * dp;
    }
    y += 7.0f * dp;
    const float h = y + 2 * 36.0f * dp + 8.0f * dp;
    const ImVec2 a((size.x - w) * 0.5f, (size.y - h) * 0.5f), b(a.x + w, a.y + h);
    dl->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, 150));
    dl->AddRectFilled(a, b, sk.panel_col, 4.0f * dp);
    dl->AddRect(a, b, sk.red, 4.0f * dp, 0, 2.0f * dp);
    auto centered = [&](const char *t, float at, float s, ImU32 col) {
        while (s > ts * 0.5f && f->CalcTextSizeA(s, 1e9f, 0.0f, t).x > w - 2 * pad) s *= 0.94f;
        dl->AddText(f, s, ImVec2(a.x + (w - f->CalcTextSizeA(s, 1e9f, 0.0f, t).x) * 0.5f, at), col, t);
    };
    centered(text[0], a.y + top[0], ts * 1.2f, sk.cream_hi);
    for (int i = 1; i < 4; ++i) dl->AddText(f, ts, ImVec2(a.x + pad, a.y + top[i]), sk.cream, text[i], nullptr, w - 2 * pad);
    const char *const names[2] = {TXT("Accept"), g.was_on ? TXT("Turn the crosshair off") : TXT("Cancel")};
    const ImGuiIO &io = ImGui::GetIO();
    int hit = -1;
    for (int i = 0; i < 2; ++i) {
        const float at = a.y + y + 36.0f * i * dp;
        const ImVec2 ra(a.x + 30.0f * dp, at), rb(b.x - 30.0f * dp, at + 29.0f * dp);
        const bool over = io.MousePos.x >= ra.x && io.MousePos.x <= rb.x && io.MousePos.y >= ra.y && io.MousePos.y <= rb.y;
        if (over && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) g.pick = i;
        if (over && g.click) hit = i;
        dl->AddRectFilled(ra, rb, g.pick == i ? sk.panel_hi : sk.bg_col, 3.0f * dp);
        dl->AddRect(ra, rb, g.pick == i ? sk.red : sk.line, 3.0f * dp);
        centered(names[i], at + 6.0f * dp, ts, g.pick == i ? sk.cream_hi : sk.cream);
    }
    g.click = false;
    if (hit >= 0) answer(hit == 0);
}

}  // namespace nj::runtime::gfx::crosshair_notice
