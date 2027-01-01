#include "keys_page.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "i18n.h"
#include "input/bindings.h"
#include "input/shoulder_camera.h"
#include "runtime/config.h"

namespace nj::runtime::gfx::keys_page {
namespace {

namespace in = nj::runtime::input;
namespace rm = nj::rmenu;

// Waiting for a key (act >= 0), then, if that key already does something at the same moment, for an answer (other >= 0).
struct Wait {
    int act = -1, slot = 0, other = -1;
    in::Source src;
    bool refused = false;      // a reserved key was pressed
    int pick = 0;              // answer under the cursor
    bool click = false;        // a click to be looked at when the question is drawn
    int swallow = 0;           // mouse button whose release still belongs to us
} g;

enum { AnsSwap, AnsBoth, AnsCancel, AnsCount };

// Name for people: the letter printed on the player's own keyboard.
std::string shown(const in::Source &s) {
    switch (s.kind) {
    case in::Source::Key: {
        const char *n = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)s.code));
        return n && *n ? std::string(TXT(n)) : in::source_name(s);
    }
    case in::Source::MouseButton: {
        static const char *const names[] = {N_("Left click"), N_("Wheel click"), N_("Right click"), N_("Side button 1"), N_("Side button 2")};
        if (s.code >= 1 && s.code <= 5) return TXT(names[s.code - 1]);
        char b[64];
        std::snprintf(b, sizeof b, TXT("Mouse button %d"), s.code);
        return b;
    }
    case in::Source::WheelUp: return TXT("Wheel up");
    case in::Source::WheelDown: return TXT("Wheel down");
    default: return {};
    }
}

void answer(int a) {
    if (a == AnsSwap) in::keymap_swap(g.act, g.slot, g.src, g.other);
    if (a == AnsBoth) in::keymap_assign(g.act, g.slot, g.src);
    g.act = g.other = -1;
}

void chosen(const in::Source &s) {
    if (in::source_index_ok(s) && !in::source_reserved(s)) {
        g.src = s;
        g.other = in::find_conflict(in::keymap(), g.act, s);
        g.pick = AnsSwap;
        g.click = false;
        if (g.other < 0) {
            in::keymap_assign(g.act, g.slot, s);
            g.act = -1;
        }
    } else {
        g.refused = true;
    }
}

int g_aim = 100, g_cam = 100, g_inv = 0;

}  // namespace

void cancel() { g.act = g.other = -1; g.refused = false; }

bool event(const SDL_Event &e) {
    if (e.type == SDL_MOUSEBUTTONUP && g.swallow == e.button.button) {
        g.swallow = 0;
        return true;
    }
    if (g.act < 0) return false;
    const bool key = e.type == SDL_KEYDOWN, button = e.type == SDL_MOUSEBUTTONDOWN, wheel = e.type == SDL_MOUSEWHEEL;
    if (!key && !button && !wheel && e.type != SDL_TEXTINPUT && e.type != SDL_CONTROLLERBUTTONDOWN) return false;   // releases and movements go on
    if (button) g.swallow = e.button.button;
    if (key && e.key.repeat) return true;
    const int sc = key ? (int)e.key.keysym.scancode : 0;
    if (g.other >= 0) {   // the question
        if (key) {
            if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F10) cancel();
            else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) answer(g.pick);
            else if (sc == SDL_SCANCODE_UP) g.pick = (g.pick + AnsCount - 1) % AnsCount;
            else if (sc == SDL_SCANCODE_DOWN) g.pick = (g.pick + 1) % AnsCount;
        } else if (button && e.button.button == SDL_BUTTON_LEFT) {
            g.click = true;
        }
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN) { cancel(); return true; }
    if (key) {
        if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F10) cancel();
        else chosen({in::Source::Key, sc});
    } else if (button) {
        chosen({in::Source::MouseButton, (int)e.button.button});
    } else if (wheel && e.wheel.y != 0) {
        const int y = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
        chosen({y > 0 ? in::Source::WheelUp : in::Source::WheelDown, 0});
    }
    return true;
}

rm::Option row(int a) {
    const in::Action &d = in::action(a);
    rm::Option o;
    o.label = d.label;
    o.kind = rm::Kind::Keys;
    const bool waiting = g.act == a && g.other < 0;
    o.hint = waiting ? (g.refused ? "That key belongs to the port or to the system. Choose another one, or Esc to cancel." : "Press the new key, mouse button or wheel. Esc cancels.")
                     : (d.hint ? d.hint : "Click a box (or Enter) to change it. Right click (or Delete) empties it.");
    o.cell_fn = [a, waiting](int k) -> std::string {
        if (waiting && g.slot == k) return std::fmod(ImGui::GetTime(), 0.8) < 0.5 ? std::string("...") : std::string(" ");
        return shown(in::keymap().slot[a][k]);
    };
    o.cell_act = [a](int k, bool clear) {
        if (clear) { in::keymap_assign(a, k, {}); return; }
        g = Wait{};
        g.act = a;
        g.slot = k;
    };
    return o;
}

rm::Category category() {
    rm::Category c;
    c.label = "Keyboard and mouse";
    c.glyph = rm::kGlyphPad;
    c.column = 1;
    auto title = [&](const char *t) {
        rm::Option o;
        o.label = t;
        o.kind = rm::Kind::Title;
        c.options.push_back(o);
    };
    auto &cf = Config::get();
    g_aim = (int)std::lround(cf.mouse_sensitivity * 100.0f);
    g_cam = (int)std::lround(cf.camera_sensitivity * 100.0f);
    g_inv = cf.mouse_invert_y;

    title("How Leon moves");
    {
        enum { Original, Turn, Side };
        static const char *const names[] = {N_("Original"), N_("Turn Leon"), N_("Side steps (test)")};
        static const int values[] = {Original, Turn, Side};
        static const char *const hints[] = {
            "The camera stays behind Leon. Left and right turn him; the mouse only looks around, and then the view goes back behind him.",
            "Leon turns with the mouse, and the camera with him. Left and right turn him too.",
            "Side steps: Leon walks sideways and looks where the camera looks; the mouse or the right stick turns both."};
        static const char *const with_crosshair[] = {
            "The mouse looks around Leon, and he turns there when he walks or aims. Left and right turn him. With the crosshair on, the camera stays where you leave it, beside his shoulder.",
            "Leon turns with the mouse, and left and right turn him too. With the crosshair on, the camera stays beside his shoulder.",
            "Leon walks sideways and looks where the camera looks. With the crosshair on, the camera stays beside his shoulder."};
        static int moves = 0;
        moves = cf.side_steps ? Side : cf.mouse_look == 2 ? Turn : Original;
        rm::Option o;
        o.label = "Movement"; o.kind = rm::Kind::Choice; o.value = &moves; o.names = names; o.values = values; o.n = 3;
        o.hint = (shoulder::enabled() ? with_crosshair : hints)[moves];
        o.on_change = [](int v) {
            auto &c = Config::get();
            c.side_steps = v == Side;
            if (v != Side) c.mouse_look = v == Turn ? 2 : 1;
        };
        c.options.push_back(o);
        if (moves == Original && !shoulder::enabled()) {
            static int look = 1;
            look = cf.mouse_look != 0;
            rm::Option m;
            m.label = "The mouse moves the camera"; m.kind = rm::Kind::Toggle; m.value = &look;
            m.hint = "Off: the mouse only works while aiming.";
            m.on_change = [](int v) { Config::get().mouse_look = v ? 1 : 0; };
            c.options.push_back(m);
        }
    }
    if (cf.side_steps) {
        static const char *const names[] = {N_("Original"), N_("Remaster (test)")};
        static const int values[] = {0, 1};
        static int animations = 0;
        animations = cf.remaster_animations ? 1 : 0;
        rm::Option o;
        o.label = "Animations"; o.kind = rm::Kind::Choice; o.value = &animations; o.names = names; o.values = values; o.n = 2;
        o.hint = "Remaster: new standing, walking and running, also when he is hurt; pistols in one hand, long weapons in two. Aiming is still the original one.";
        o.on_change = [](int v) { Config::get().remaster_animations = v == 1; };
        c.options.push_back(o);
    }
    title("Mouse");
    auto slider = [&](const char *label, int *v, const char *hint, void (*fn)(int), int lo) {
        rm::Option o;
        o.label = label; o.kind = rm::Kind::Slider; o.value = v; o.lo = lo; o.hi = lo == 5 ? 300 : 400; o.step = lo; o.hint = hint; o.on_change = fn;
        c.options.push_back(o);
    };
    slider("Aiming speed", &g_aim, "Speed of the mouse while aiming or with the knife. 100 is the usual one.", [](int v) { Config::get().mouse_sensitivity = (float)v / 100.0f; }, 10);
    slider("Camera speed", &g_cam, "Speed of the mouse while not aiming, and with the binoculars.", [](int v) { Config::get().camera_sensitivity = (float)v / 100.0f; }, 5);
    {
        rm::Option i;
        i.label = "Invert vertical"; i.kind = rm::Kind::Toggle; i.value = &g_inv;
        i.hint = "Moving the mouse up looks down.";
        i.on_change = [](int v) { Config::get().mouse_invert_y = v != 0; };
        c.options.push_back(i);
    }

    const char *group = nullptr;
    for (int a = 0; a < in::ActCount; ++a) {
        const in::Action &d = in::action(a);
        if (d.group != group) title(group = d.group);
        c.options.push_back(row(a));
    }
    title("Reset");
    rm::Option r;
    r.label = "All the keys"; r.kind = rm::Kind::Action;
    r.text = [] { return "Default keys"; };
    r.run = [] { in::keymap_reset(-1); };
    r.hint = "Puts back every key of this page. The speed of the mouse stays.";
    c.options.push_back(r);
    return c;
}

void draw_dialog(const rm::Skin &sk, ImVec2 size, float dp) {
    if (g.act < 0 || g.other < 0) return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *f = sk.font ? sk.font : ImGui::GetFont();
    const float ts = 15.0f * dp, w = std::min(size.x * 0.8f, 420.0f * dp), h = 176.0f * dp;
    const ImVec2 a((size.x - w) * 0.5f, (size.y - h) * 0.5f), b(a.x + w, a.y + h);
    dl->AddRectFilled(ImVec2(0, 0), size, IM_COL32(0, 0, 0, 150));
    dl->AddRectFilled(a, b, sk.panel_col, 4.0f * dp);
    dl->AddRect(a, b, sk.red, 4.0f * dp, 0, 2.0f * dp);
    auto centered = [&](const char *t, float y, ImU32 col) {
        float s = ts;
        while (s > ts * 0.5f && f->CalcTextSizeA(s, 1e9f, 0.0f, t).x > w - 24.0f * dp) s *= 0.94f;
        dl->AddText(f, s, ImVec2(a.x + (w - f->CalcTextSizeA(s, 1e9f, 0.0f, t).x) * 0.5f, y), col, t);
    };
    char line[256];
    std::snprintf(line, sizeof line, TXT("\"%s\" is already used by: %s"), shown(g.src).c_str(), TXT(in::action(g.other).label));
    centered(line, a.y + 16.0f * dp, sk.cream_hi);
    const char *const names[AnsCount] = {TXT("Swap the keys"), TXT("Use it for both"), TXT("Cancel")};
    const ImVec2 m = ImGui::GetIO().MousePos;
    int hit = -1;
    for (int i = 0; i < AnsCount; ++i) {
        const float y = a.y + (56.0f + 36.0f * i) * dp;
        const ImVec2 ra(a.x + 30.0f * dp, y), rb(b.x - 30.0f * dp, y + 29.0f * dp);
        const bool over = m.x >= ra.x && m.x <= rb.x && m.y >= ra.y && m.y <= rb.y;
        const ImVec2 md = ImGui::GetIO().MouseDelta;
        if (over && (md.x != 0.0f || md.y != 0.0f)) g.pick = i;
        if (over && g.click) hit = i;
        dl->AddRectFilled(ra, rb, g.pick == i ? sk.panel_hi : sk.bg_col, 3.0f * dp);
        dl->AddRect(ra, rb, g.pick == i ? sk.red : sk.line, 3.0f * dp);
        centered(names[i], y + 6.0f * dp, g.pick == i ? sk.cream_hi : sk.cream);
    }
    g.click = false;
    if (hit >= 0) answer(hit);
}

}  // namespace nj::runtime::gfx::keys_page
