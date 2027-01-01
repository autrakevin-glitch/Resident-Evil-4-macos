#include "input/bindings.h"
#include "runtime/brand.h"
#include "runtime/log.h"

#include <SDL.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace nj::runtime::input {

namespace {

#define N_(s) s   // translation keys (launcher/i18n_extra.inc)

constexpr uint8_t S = CtxScene, C = CtxCutscene, M = CtxMenu;
constexpr const char *GMove = N_("Movement"), *GFight = N_("Combat"), *GOther = N_("Inventory and commands"), *GCam = N_("Camera with keys"),
                     *GCut = N_("Cutscenes"), *GQte = N_("Quick-time actions"), *GMenu = N_("Game menus");

// What each logical key does was read in the game's own code (USA): RUN is not tested anywhere, running and the 180 turn look at
// CANCEL; reloading is KEY_B while KAMAE is held (0x8013F328); the knife is KAMAE_KNIFE alone. LB is left out of the knife on
// purpose, and L / R / A / B only join in during quick-time events (keymap_state.cpp).
const Action kActions[ActCount] = {
    {"MOVE_FORWARD", N_("Forward"), GMove, nullptr, S | C, true, 0, {"W", "UP"}},
    {"MOVE_BACK", N_("Backward"), GMove, nullptr, S | C, true, 0, {"S", "DOWN"}},
    {"MOVE_LEFT", N_("Turn left"), GMove, nullptr, S | C, true, 0, {"A", "LEFT"}},
    {"MOVE_RIGHT", N_("Turn right"), GMove, nullptr, S | C, true, 0, {"D", "RIGHT"}},
    {"RUN", N_("Run"), GMove, N_("Hold it while moving forward."), S | C, true, lk(LK_RUN) | lk(LK_CANCEL), {"LSHIFT", nullptr}},
    {"QUICK_TURN", N_("Quick turn"), GMove, N_("Turns around at once, without having to walk backward."), S, false, 0, {"Q", nullptr}},
    {"INTERACT", N_("Interact"), GMove, N_("Doors, items, kicks, talking."), S | C, false, lk(LK_CK) | lk(LK_A) | lk(LK_OK), {"E", nullptr}},
    {"AIM", N_("Aim"), GFight, N_("Hold it to aim."), S | C, true, lk(LK_KAMAE), {"MB_RIGHT", nullptr}},
    {"FIRE", N_("Fire"), GFight, N_("Shoots while aiming; slashes with the knife out."), S | C, false, lk(LK_FIRE), {"MB_LEFT", nullptr}},
    {"RELOAD", N_("Reload"), GFight, N_("Works while aiming, like in the original game."), S, false, lk(LK_B), {"R", nullptr}},
    {"KNIFE", N_("Knife"), GFight, N_("Hold it and slash with Fire."), S | C, true, lk(LK_KNIFE), {"SPACE", "MB_MIDDLE"}},
    {"ZOOM_IN", N_("Zoom in"), GFight, N_("Rifle scope and binoculars."), S, false, 0, {"MA_WU", nullptr}},
    {"ZOOM_OUT", N_("Zoom out"), GFight, N_("Rifle scope and binoculars."), S, false, 0, {"MA_WD", nullptr}},
    {"PARTNER", N_("Command Ashley"), GOther, N_("Wait, follow me or hide, depending on the moment."), S, false, lk(LK_ASHLEY), {"F", "MB_X1"}},
    {"INVENTORY", N_("Inventory"), GOther, nullptr, S | M, false, lk(LK_SSCRN), {"TAB", "I"}},
    {"MAP", N_("Map"), GOther, nullptr, S | M, false, lk(LK_MAP), {"M", nullptr}},
    {"PAUSE", N_("Options (pause)"), GOther, nullptr, S, false, lk(LK_OPTION), {"ESCAPE", "P"}},
    {"PERFORMANCE_COUNTER", N_("Performance counter"), GOther, N_("Shows or hides the counter of pictures per second."), S | C | M, false, 0, {"F9", nullptr}},
    {"LOOK_UP", N_("Look up"), GCam, N_("For looking around without the mouse."), S, true, 0, {nullptr, nullptr}},
    {"LOOK_DOWN", N_("Look down"), GCam, N_("For looking around without the mouse."), S, true, 0, {nullptr, nullptr}},
    {"LOOK_LEFT", N_("Look left"), GCam, N_("For looking around without the mouse."), S, true, 0, {nullptr, nullptr}},
    {"LOOK_RIGHT", N_("Look right"), GCam, N_("For looking around without the mouse."), S, true, 0, {nullptr, nullptr}},
    {"SKIP", N_("Skip cutscene"), GCut, N_("Only where the game allows it."), C, false, lk(LK_EV_CANCEL) | lk(LK_ST), {"ESCAPE", "RETURN"}},
    {"QTE_TAP", N_("Tap quickly"), GQte, N_("Running from the boulder and the like: press it again and again. Either of the two keys."), CtxAskTap, false, 0, {"D", nullptr}},
    {"QTE_AB", N_("Two keys together (A + B)"), GQte, N_("Dodging and other sudden moments: both keys at the same time."), CtxAskAB, false, 0, {"A", "D"}},
    {"QTE_LR", N_("Two keys together (L + R)"), GQte, N_("The other pair for dodging: both at the same time. When only L or R is asked for, the first or the second."), CtxAskLR, false, 0, {"MB_LEFT", "MB_RIGHT"}},
    {"MENU_UP", N_("Up"), GMenu, nullptr, M, false, lk(LK_FORWARD) | lk(LK_U) | lk(LK_LU), {"W", "MA_WU"}},
    {"MENU_DOWN", N_("Down"), GMenu, nullptr, M, false, lk(LK_BACK) | lk(LK_D) | lk(LK_LD), {"S", "MA_WD"}},
    {"MENU_LEFT", N_("Left"), GMenu, nullptr, M, false, lk(LK_LEFT) | lk(LK_L) | lk(LK_LL), {"A", nullptr}},
    {"MENU_RIGHT", N_("Right"), GMenu, nullptr, M, false, lk(LK_RIGHT) | lk(LK_R) | lk(LK_LR), {"D", nullptr}},
    {"MENU_ACCEPT", N_("Accept"), GMenu, N_("Enter always accepts in the menus unless you give it another use there."), M, false, lk(LK_A) | lk(LK_OK) | lk(LK_CK), {"E", "MB_LEFT"}},
    {"MENU_BACK", N_("Back"), GMenu, N_("Esc always goes back in the menus unless you give it another use there."), M, false, lk(LK_B) | lk(LK_CANCEL), {"MB_RIGHT", nullptr}},
    {"MENU_MOVE_ITEM", N_("Move item (X)"), GMenu, N_("Button X: picks up a piece in the case."), M, false, lk(LK_X), {"SPACE", nullptr}},
    {"MENU_EXAMINE", N_("Examine (Y)"), GMenu, N_("Button Y."), M, false, lk(LK_Y), {"F", nullptr}},
    {"MENU_PREV", N_("Rotate / page left (L)"), GMenu, N_("Button L: turns the piece in the case, zooms the map out."), M, false, lk(LK_LB), {"Q", nullptr}},
    {"MENU_NEXT", N_("Rotate / page right (R)"), GMenu, N_("Button R: turns the piece in the case, zooms the map in."), M, false, lk(LK_RB), {"R", nullptr}},
};

// Names of RE4 UHD and of the first versions of this port -> action. 'menus' says in which part of the file.
struct Old { const char* name; int act; bool menus; };
const Old kOld[] = {
    {"KEY_FORWARD", ActForward, false}, {"KEY_BACK", ActBack, false}, {"KEY_LEFT", ActLeft, false}, {"KEY_RIGHT", ActRight, false},
    {"KEY_KAMAE", ActAim, false}, {"KEY_RB", ActAim, false}, {"KEY_KAMAE_KNIFE", ActKnife, false}, {"KEY_FIRE", ActFire, false},
    {"KEY_CK", ActInteract, false}, {"KEY_A", ActInteract, false}, {"KEY_RUN", ActRun, false}, {"KEY_B", ActRun, false},
    {"KEY_180TURN", ActQuickTurn, false}, {"KEY_ASHLEY", ActAshley, false}, {"KEY_X", ActAshley, false}, {"KEY_SSCRN", ActInventory, false},
    {"KEY_Y", ActInventory, false}, {"KEY_MAP", ActMap, false}, {"KEY_Z", ActMap, false}, {"KEY_OPTION", ActPause, false},
    {"KEY_ST", ActPause, false}, {"KEY_EV_CANCEL", ActSkip, false}, {"KEY_C_U", ActZoomIn, false}, {"KEY_C_D", ActZoomOut, false},
    {"KEY_C_L", ActLookLeft, false}, {"KEY_C_R", ActLookRight, false},
    {"KEY_U", ActMenuUp, true}, {"KEY_D", ActMenuDown, true}, {"KEY_L", ActMenuLeft, true}, {"KEY_R", ActMenuRight, true},
    {"KEY_OK", ActMenuAccept, true}, {"KEY_A", ActMenuAccept, true}, {"KEY_CANCEL", ActMenuBack, true}, {"KEY_B", ActMenuBack, true},
    {"KEY_X", ActMenuMove, true}, {"KEY_Y", ActMenuExamine, true}, {"KEY_LB", ActMenuPrev, true}, {"KEY_RB", ActMenuNext, true},
};

// The UHD does not name keys like SDL ("LSHIFT", "Left Shift").
struct KeyAlias { const char* uhd; const char* sdl; };
const KeyAlias kAliases[] = {
    {"LSHIFT", "Left Shift"},   {"RSHIFT", "Right Shift"},
    {"LCONTROL", "Left Ctrl"},  {"RCONTROL", "Right Ctrl"},
    {"LALT", "Left Alt"},       {"RALT", "Right Alt"},
    {"RETURN", "Return"},       {"ESCAPE", "Escape"},
    {"SPACE", "Space"},         {"TAB", "Tab"},
    {"BACKSPACE", "Backspace"}, {"DELETE", "Delete"},
    {"INSERT", "Insert"},       {"HOME", "Home"},
    {"END", "End"},             {"PGUP", "PageUp"},
    {"PGDN", "PageDown"},       {"UP", "Up"},
    {"DOWN", "Down"},           {"LEFT", "Left"},
    {"RIGHT", "Right"},         {"CAPSLOCK", "CapsLock"},
    {"EQUALS", "="},            // '=' separates name and key in the file
};

struct MouseName { const char* name; int button; };
const MouseName kMouse[] = {{"MB_LEFT", SDL_BUTTON_LEFT}, {"MB_RIGHT", SDL_BUTTON_RIGHT}, {"MB_MIDDLE", SDL_BUTTON_MIDDLE},
                            {"MB_X1", SDL_BUTTON_X1}, {"MB_X2", SDL_BUTTON_X2}};

std::string trimmed(const std::string& t) {
    size_t a = 0, b = t.size();
    while (a < b && std::isspace((unsigned char)t[a])) ++a;
    while (b > a && std::isspace((unsigned char)t[b - 1])) --b;
    return t.substr(a, b - a);
}

Keymap g_map;
std::string g_path = "input.ini";

void saved() {
    if (!write_keymap(g_path, g_map))
        NJ_LOG << "[Input] could not write " << g_path << std::endl;
}

}  // namespace

const Action& action(int a) { return kActions[a]; }

Source parse_source(std::string v) {
    Source s;
    for (char& c : v) c = (char)std::toupper((unsigned char)c);
    if (v.empty() || v == "00000") return s;
    for (const auto& m : kMouse)
        if (v == m.name) { s.kind = Source::MouseButton; s.code = m.button; return s; }
    if (v.rfind("MB_", 0) == 0) {   // MB_6 and later: mice with more buttons
        const int n = std::atoi(v.c_str() + 3);
        if (n > 5 && n <= 16) { s.kind = Source::MouseButton; s.code = n; }
        return s;
    }
    if (v == "MA_WU") { s.kind = Source::WheelUp; return s; }
    if (v == "MA_WD") { s.kind = Source::WheelDown; return s; }
    if (v.rfind("MA_", 0) == 0) return s;   // mouse axes of the UHD: aiming reads them directly
    if (v.rfind("SC_", 0) == 0) {           // keys that SDL has no name for
        const int n = std::atoi(v.c_str() + 3);
        if (n > 0 && n < SDL_NUM_SCANCODES) { s.kind = Source::Key; s.code = n; }
        return s;
    }
    const char* sdl = v.c_str();
    for (const auto& a : kAliases)
        if (v == a.uhd) { sdl = a.sdl; break; }
    const SDL_Scancode sc = SDL_GetScancodeFromName(sdl);
    if (sc == SDL_SCANCODE_UNKNOWN) return s;
    s.kind = Source::Key;
    s.code = (int)sc;
    return s;
}

std::string source_name(const Source& s) {
    switch (s.kind) {
    case Source::Key: {
        std::string out = SDL_GetScancodeName((SDL_Scancode)s.code);
        for (const auto& a : kAliases)
            if (out == a.sdl && parse_source(a.uhd) == s) return a.uhd;   // SDL has two keys called "Return"
        for (char& c : out) c = (char)std::toupper((unsigned char)c);
        if (out.empty() || !(parse_source(out) == s)) return "SC_" + std::to_string(s.code);
        return out;
    }
    case Source::MouseButton:
        for (const auto& m : kMouse)
            if (s.code == m.button) return m.name;
        return "MB_" + std::to_string(s.code);
    case Source::WheelUp: return "MA_WU";
    case Source::WheelDown: return "MA_WD";
    default: return "00000";
    }
}

bool source_reserved(const Source& s) {
    if (s.kind != Source::Key) return false;
    return s.code == SDL_SCANCODE_F10 || s.code == SDL_SCANCODE_F11 || s.code == SDL_SCANCODE_F12 || s.code == SDL_SCANCODE_LGUI ||
           s.code == SDL_SCANCODE_RGUI;
}

Keymap default_keymap() {
    Keymap m;
    for (int a = 0; a < ActCount; ++a)
        for (int k = 0; k < kSlots; ++k)
            if (kActions[a].def[k]) m.slot[a][k] = parse_source(kActions[a].def[k]);
    return m;
}

Source ask_source(const Keymap& m, int act, int slot) {
    if (m.slot[act][slot].kind != Source::None) return m.slot[act][slot];
    if (act != ActQteTap && m.slot[act][1 - slot].kind != Source::None) return m.slot[act][1 - slot];
    if (act == ActQteTap && m.slot[act][1 - slot].kind != Source::None) return {};
    return kActions[act].def[slot] ? parse_source(kActions[act].def[slot]) : Source{};
}

int find_conflict(const Keymap& m, int a, const Source& s) {
    if (s.kind == Source::None) return -1;
    for (int b = 0; b < ActCount; ++b) {
        if (b == a || !(kActions[b].ctx & kActions[a].ctx)) continue;
        for (const Source& o : m.slot[b])
            if (o == s) return b;
    }
    return -1;
}

bool read_keymap(const std::string& path, Keymap& m, int* lines) {
    m = default_keymap();
    int n = 0;
    bool seen_counter = false;
    std::ifstream f(path, std::ios::binary);
    if (f) {
        bool in_kb = false, menus = false, known_part = false;
        bool seen[ActCount] = {};
        int used[ActCount] = {};
        std::string line;
        int total = 0;
        while (std::getline(f, line) && ++total < 4000) {
            if (line.size() > 200) continue;
            line = trimmed(line);
            if (line.rfind("###", 0) == 0) {
                const std::string sec = line.substr(3);
                if (sec == "GAMEPLAY") { menus = false; known_part = true; in_kb = false; }
                else if (sec == "MENUS") { menus = true; known_part = true; in_kb = false; }
                else in_kb = known_part && sec == "KEYBOARD";
                continue;
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos || !in_kb) continue;
            const std::string k = trimmed(line.substr(0, eq)), v = trimmed(line.substr(eq + 1));
            int act = -1;
            for (int a = 0; a < ActCount && act < 0; ++a)
                if (k == kActions[a].id) act = a;
            const bool ours = act >= 0;
            for (const Old& o : kOld)
                if (act < 0 && o.menus == menus && k == o.name) act = o.act;
            if (act < 0) continue;
            const Source s = parse_source(v);
            const bool none = v == "00000";
            if ((s.kind == Source::None && !(none && ours)) || source_reserved(s)) continue;   // unreadable: the default stays
            if (!seen[act]) {
                seen[act] = true;
                seen_counter = seen_counter || act == ActCounter;
                for (Source& o : m.slot[act]) o = Source{};
            }
            ++n;
            if (none) { if (used[act] < kSlots) ++used[act]; continue; }
            bool have = false;
            for (const Source& o : m.slot[act]) have = have || o == s;
            if (!have && used[act] < kSlots) m.slot[act][used[act]++] = s;
        }
    }
    for (Source& s : m.slot[ActCounter])   // a file older than this action: its key may already do something else
        if (!seen_counter && find_conflict(m, ActCounter, s) >= 0) s = Source{};
    if (lines) *lines = n;
    if (n == 0) m = default_keymap();
    return n > 0;
}

bool write_keymap(const std::string& path, const Keymap& m) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        f << "; " NJ_APP_NAME ": keyboard and mouse. Change it in the game (F10 > Keyboard and mouse) or here, with the game closed.\n"
             "; MB_LEFT, MB_RIGHT, MB_MIDDLE, MB_X1, MB_X2: mouse buttons. MA_WU, MA_WD: wheel. 00000: no key.\n";
        for (int part = 0; part < 2; ++part) {
            f << (part ? "\n###MENUS\n" : "\n###GAMEPLAY\n") << "###KEYBOARD\n";
            for (int a = 0; a < ActCount; ++a)
                if ((kActions[a].ctx == CtxMenu) == (part == 1))
                    for (const Source& s : m.slot[a]) f << kActions[a].id << " = " << source_name(s) << "\n";
        }
        f.flush();
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

void bindings_load(const std::string& path) {
    g_path = path;
    int n = 0;
    std::error_code ec;
    if (read_keymap(path, g_map, &n))
        NJ_LOG << "[Input] " << n << " key lines read from " << path << std::endl;
    else if (std::filesystem::exists(path, ec))
        NJ_LOG << "[Input] " << path << " has no usable line: default keys" << std::endl;
    else
        NJ_LOG << "[Input] default keys" << std::endl;
}

const Keymap& keymap() { return g_map; }

void keymap_assign(int a, int slot, const Source& s) {
    if (a < 0 || a >= ActCount || slot < 0 || slot >= kSlots || source_reserved(s)) return;
    for (Source& o : g_map.slot[a])
        if (o == s) o = Source{};   // the same key twice in one action is useless
    g_map.slot[a][slot] = s;
    saved();
}

void keymap_swap(int a, int slot, const Source& s, int other) {
    if (a < 0 || a >= ActCount || other < 0 || other >= ActCount || slot < 0 || slot >= kSlots || source_reserved(s)) return;
    const Source old = g_map.slot[a][slot];
    // The key goes away from every action that shares a moment with `a`; the first one gets the old key, if it is free there.
    for (int b = 0; b < ActCount; ++b) {
        if (b == a || !(kActions[b].ctx & kActions[a].ctx)) continue;
        for (Source& o : g_map.slot[b])
            if (o == s) o = Source{};
    }
    keymap_assign(a, slot, s);
    if (old.kind != Source::None && !(old == s) && find_conflict(g_map, other, old) < 0) {
        for (Source& o : g_map.slot[other])
            if (o.kind == Source::None) { o = old; break; }
    }
    saved();
}

void keymap_reset(int a) {
    const Keymap d = default_keymap();
    if (a < 0) g_map = d;
    else if (a < ActCount)
        for (int k = 0; k < kSlots; ++k) g_map.slot[a][k] = d.slot[a][k];
    saved();
}

}  // namespace nj::runtime::input
