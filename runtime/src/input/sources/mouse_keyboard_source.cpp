#include "input/re4_context.h"
#include "runtime/gfx_settings.h"
#include "runtime/log.h"
#include "runtime/game_version.h"
#include <chrono>
#include <mutex>
#include "mouse_keyboard_source.h"

#include "../../core/metal_native.h"
#include "input/button_prompts.h"
#include "input/keymap_state.h"
#include "input/input_manager.h"
#include "input/mouse_turn.h"
#include "input/aim_raise.h"
#include "input/shoulder_camera.h"
#include "input/mouse_events.h"
#include "runtime/gx/fifo_record.h"
#include "input/wii_pointer.h"
#include "input/touch_overlay.h"
#include "runtime/cpu_context.h"
#include "runtime/config.h"
#include "runtime/env.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// Compteurs du runtime, hors namespace (src/hle/gx.cpp).
extern uint64_t g_st_frames;
extern uint64_t g_stat_draws;
void nj_knife_mouse(float dx, float dy);   // hle/wii_aim.cpp

namespace nj::runtime {
extern GuestCpu* g_guest;
}

namespace nj::runtime::input {

namespace {

// Pointeur Wii : ecrit par update() (fil de lecture des manettes), lu par l'incrustation.
std::atomic<bool> g_ptr_on{false};
std::atomic<float> g_ptr_x{0.0f}, g_ptr_y{0.0f};

// PADClamp (src/lib/Padclamp.c) : ClampRegion, stick gauche = min, max, xy aux octets 2..4.
constexpr nj::runtime::GameAddr kClampRegion {0x8024DC30};
constexpr uint8_t kClampGc[10] = {30, 180, 15, 72, 40, 15, 59, 31, 56, 44};

// Ouvre (Wii : pas de zone morte ici, plage 127, xy = max donc pas d'octogone) ou rend la table
// du GameCube. Ecrit seulement si la table est bien celle attendue a cette adresse.
void clamp_wide(bool wide) {
    static int state = -1;
    if (!g_guest || state == (int)wide)
        return;
    MMU& m = g_guest->mmu;
    for (int i = 0; i < 10; ++i) {
        if (i >= 2 && i <= 4)
            continue;
        if (m.read8(kClampRegion + i) != kClampGc[i]) {
            state = (int)wide;
            NJ_PRINTF("[Visee Wii] ClampRegion introuvable a %08X : plage du stick inchangee\n",
                        kClampRegion);
            return;
        }
    }
    m.write8(kClampRegion + 2, wide ? 0 : 15);
    m.write8(kClampRegion + 3, wide ? 127 : 72);
    m.write8(kClampRegion + 4, wide ? 127 : 40);
    state = (int)wide;
}

// Amplitude d'un stick GameCube : le jeu attend -128..127.
constexpr int kStickFull = 96;   // un peu en deca du maximum, comme un vrai stick

// PADClamp only lets 15..59 of the C stick through and the game ignores the first 10 of what is left. Without this, the first movement of the mouse did nothing and the view then went
// through its whole range in a few points.
// The first 2 % does nothing: the view must not leave Leon because the hand trembles.
float camera_stick(float v) {
    const float a = std::fabs(v);
    return a < 0.02f ? 0.0f : std::copysign((25.5f + 34.0f * (a - 0.02f) / 0.98f) / (float)kStickFull, v);
}

// What the game is showing, for the bindings. Quick-time events and texts are read in the game's memory (re4_context.cpp).
Situation situation() {
    Situation s;
    const Re4Context c = re4_context_read();
    if (!c.valid) return s;
    s.ask = re4_ask();
    s.qte = c.qte != Re4Qte::None || s.ask != AskNone;
    s.mash = c.qte == Re4Qte::Mash;
    s.ctx = c.mode == Re4Mode::Gameplay && c.player ? CtxScene : c.mode == Re4Mode::Event || c.mode == Re4Mode::Movie ? CtxCutscene : CtxMenu;
    // The label of an offered action (TAKE, CHECK) is a message too, but the player goes on walking.
    // So is the ZOOM of the binoculars and of the scope: taken for a menu, the wheel moved a cursor that is not there instead of zooming.
    s.text = c.text_wait && !c.prompt && !s.qte && !c.binoculars && !aim_raise::scoped();
    s.aiming = c.aiming;
    s.binoculars = c.binoculars;
    return s;
}

} // namespace

bool wii_aim_enabled() {
    static const bool forced_off = [] {
        const char* v = NJ_ENV("NJ_AIM_WII");
        return v && v[0] == '0';
    }();
    return !forced_off && nj::runtime::gfx::g_aim_mode == 0;   // menu F10 « Aiming »
}

void wii_pointer_set(bool on, float x, float y) {
    g_ptr_x = x;
    g_ptr_y = y;
    g_ptr_on = on;
}

WiiPointer wii_pointer_get() { return {g_ptr_on.load(), g_ptr_x.load(), g_ptr_y.load()}; }

bool pc_aim_enabled() { return nj::runtime::gfx::g_aim_mode == 2; }

namespace {
std::mutex g_pc_mtx;
float g_pc_dx = 0.0f, g_pc_dy = 0.0f;
}

void pc_mouse_add(float dx, float dy) {
    std::lock_guard<std::mutex> l(g_pc_mtx);
    g_pc_dx += dx;
    g_pc_dy += dy;
}

void pc_mouse_take(float& dx, float& dy) {
    std::lock_guard<std::mutex> l(g_pc_mtx);
    dx = g_pc_dx;
    dy = g_pc_dy;
    g_pc_dx = g_pc_dy = 0.0f;
}

namespace {
std::mutex g_over_mtx;
float g_over_x = 0.0f, g_over_y = 0.0f;
std::atomic<bool> g_on_target{false};
} // namespace

void wii_pointer_add_overflow(float ox, float oy) {
    std::lock_guard<std::mutex> lk(g_over_mtx);
    g_over_x += ox;
    g_over_y += oy;
}

void wii_pointer_take_overflow(float& ox, float& oy) {
    std::lock_guard<std::mutex> lk(g_over_mtx);
    ox = g_over_x;
    oy = g_over_y;
    g_over_x = g_over_y = 0.0f;
}

void wii_pointer_set_target(bool on) { g_on_target = on; }

// Visee au doigt (16/10, retour des testeurs : « la visee sent l'emulateur »). Le doigt qui glisse pendant la visee
// pousse le meme pointeur que la souris, en « unites de souris » : memes regles (vitesse, accroche sur un ennemi,
// tour au bord). La couche tactile cumule ici, la source souris consomme a son tour de lecture.
namespace {
std::mutex g_touch_mtx;
float g_touch_dx = 0.0f, g_touch_dy = 0.0f;
std::atomic<bool> g_touch_aiming{false};
} // namespace
void wii_touch_add(float dx, float dy) {
    std::lock_guard<std::mutex> lk(g_touch_mtx);
    g_touch_dx += dx;
    g_touch_dy += dy;
}
void wii_touch_set_aiming(bool on) { g_touch_aiming = on; }
static void wii_touch_take(float& dx, float& dy) {
    std::lock_guard<std::mutex> lk(g_touch_mtx);
    dx = g_touch_dx;
    dy = g_touch_dy;
    g_touch_dx = g_touch_dy = 0.0f;
}

namespace {
std::atomic<uint32_t> g_hit_ms{0};
}
void wii_pointer_set_hit(uint32_t ms) { g_hit_ms = ms ? ms : 1; }
uint32_t wii_pointer_hit() { return g_hit_ms.load(); }
uint32_t wii_now_ms() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
bool wii_pointer_target() { return g_on_target.load(); }

#ifdef NJ_DEVTOOLS
// NJ_QTETEST=new|old|oldpair|none|held|one (tests): answers the quick-time events with the keys of now, those of before (oldpair: only for
// the pairs), no key, keys held from before the event, or one key of the pair. In the rooms of the boulder it starts the boulder. Writes what the game asks and what happens.
static uint64_t g_last_keys = 0;
static void qte_test(KeyStates& ks, uint8_t room_ctx) {
    static const char* const mode = NJ_ENV("NJ_QTETEST");
    if (!mode || !g_guest) return;
    auto& m = g_guest->mmu;
    const std::string how = mode;
    static uint32_t scene_since = 0, n = 0, started = 0, started_room = 0;
    static uint8_t last = AskNone;
    static uint32_t asked = 0;
    static bool pictured = false;
    static bool dead = false;
    const uint32_t t = SDL_GetTicks();
    const Re4Context c = re4_context_read();
    const uint8_t ask = re4_ask();
    static uint32_t ask_seen = 0;
    if (ask) ask_seen = t;
    const uint8_t a = ask ? ask : t - ask_seen < 100 ? last : (uint8_t)AskNone;
    if (room_ctx != CtxScene) scene_since = t;
    if (c.room != started_room) { started = 0; started_room = c.room; scene_since = t; dead = false; }
    if ((c.room == 0x106 || c.room == 0x10a) && !started && t - scene_since > 500) started = t;
    static bool walking = false;
    const bool walk = started && !ask && (t - started) / 3000 % 2 == 0;
    if (walk != walking) { walking = walk; if (walk) ks.press(source_index(parse_source("W"))); else ks.release(source_index(parse_source("W"))); }
    if (static const char* const scene = NJ_ENV("NJ_QTEROOM"); scene && c.room == (int)std::strtol(scene, nullptr, 16)) {   // its scene is played, not skipped (room 104: bit 31 = the game took the dodge as good)
        static uint32_t was = ~0u;
        const uint32_t f = m.read32(m.read32(nj::runtime::ga(0x80314BC8)) + 0x174) & 0x84000000;
        if (f != was) NJ_LOG << "[QTE] scene: " << (f >> 31 ? "dodged" : "not dodged") << (f & 0x04000000 ? ", asks L+R" : ", asks A+B") << " ms " << t << std::endl;
        was = f;
    }
    if (NJ_ENV("NJ_QTEAB") && (c.room == 0x106 || c.room == 0x10a)) {   // the boulder offers A + B, not the pair that chance gives
        const uint32_t pl = m.read32(nj::runtime::ga(0x803159F4));
        if (pl && m.read8(pl + 0xFC) == 4 && m.read8(pl + 0xFE) == 5 && m.read32(pl + 0x3EC) != 1) {
            m.write32(pl + 0x3EC, 1);
            m.write8(nj::runtime::ga(0x802D7B04) + 0x42, 0);   // the game puts the new one in the next picture
        }
    }
    static uint32_t told = 0;
    if (started && t - told > 700 && t - started < 20000) {
        told = t;
        const uint32_t mgr = nj::runtime::ga(0x802DE700), arr = m.read32(mgr), count = m.read32(mgr + 4), size = m.read32(mgr + 8), pl = m.read32(nj::runtime::ga(0x803159F4));
        for (uint32_t i = 0; i < count && i < 1024; ++i)
            if (const uint32_t e = arr + i * size; (m.read32(e) & 1) && m.read8(e + 0x100) == 0x4a)
                NJ_LOG << "[QTE] rock " << i << std::hex << " fl " << m.read32(e) << " fc " << m.read32(e + 0xFC) << " 3c8 " << m.read32(e + 0x3C8) << std::dec << " pos " << m.read_f32(e + 0x94)
                       << " " << m.read_f32(e + 0x98) << " " << m.read_f32(e + 0x9C) << " Leon " << m.read_f32(pl + 0x94) << " " << m.read_f32(pl + 0x9C) << std::hex << " " << m.read32(pl + 0xFC) << std::dec << std::endl;
    }
    if (c.death && !dead) NJ_LOG << "[QTE] Leon is dead, room " << std::hex << c.room << std::dec << ", " << (t - started) << " ms after the start" << std::endl;
    dead = c.death;
    static const char* const names[] = {"-", "tap A", "tap B", "A+B", "L+R", "L", "R"};
    auto idx = [](const char* k) { return source_index(parse_source(k)); };
    // NJ_QTEREAL=1: the keys go through SDL's own queue, as those of a keyboard, and there is a picture of each prompt.
    static const bool real = NJ_ENV("NJ_QTEREAL") != nullptr;
    auto key = [&](int i, bool on) {
        static const char* const keys[] = {"A", "D", "E", "LSHIFT", "SPACE", "F", "MB_LEFT", "MB_RIGHT"};
        if (!real) { if (on) ks.press(i); else ks.release(i); return; }
        for (const char* k : keys) if (idx(k) == i) test_push(k, on);
    };
    if (real && a && t - asked > (a == AskTapA ? 700u : 200u) && !pictured) {
        static int shots = 0;
        pictured = true;
        nj::runtime::metal_native::request_shot("shots/qte-" + std::to_string(shots++) + ".bmp");
    }
    if (real && c.room == 0x101) {   // ordinary play: what each key gives to the game
        static const struct { uint32_t at; const char* what; bool on; } steps[] = {{500, "D", true}, {1200, "D", false}, {1700, "A", true}, {2400, "A", false}, {2900, "E", true},
            {3000, "E", false}, {3500, "MB_RIGHT", true}, {4300, "~150;0", true}, {4700, "MB_LEFT", true}, {4800, "MB_LEFT", false}, {5600, "MB_RIGHT", false}, {6300, "W", true}, {7300, "W", false}};
        static size_t step = 0;
        if (step < std::size(steps) && room_ctx == CtxScene && t - scene_since > steps[step].at) {
            const uint32_t pl = m.read32(nj::runtime::ga(0x803159F4));
            NJ_LOG << "[QTE] play " << steps[step].what << (steps[step].on ? " down" : " up") << " before: keys " << std::hex << g_last_keys << " state " << m.read32(pl + 0xFC) << std::dec << " aiming " << c.aiming
                   << " at " << m.read_f32(pl + 0x94) << " " << m.read_f32(pl + 0x9C) << " turned " << m.read_f32(pl + 0xA4) << std::endl;
            if (step == 8) nj::runtime::metal_native::request_shot("shots/qte-aim.bmp");
            test_push(steps[step].what, steps[step].on);
            ++step;
        }
    }
    static int down[2] = {-1, -1};
    auto set = [&](int j, int i, bool on) {
        if (down[j] >= 0 && (!on || down[j] != i)) { key(down[j], false); down[j] = -1; }
        if (on && down[j] < 0) { key(i, true); down[j] = i; }
    };
    if (a != last) {
        NJ_LOG << "[QTE] asks " << names[a] << " kind " << c.prompt_kind << " room " << std::hex << c.room << std::dec << " hp " << c.hp << " ms " << t;
        for (int b : {PbA, PbB, PbL, PbR}) { const PromptKeys k = prompt_now(b); NJ_LOG << " " << k.src[0]; }
        NJ_LOG << std::endl;
        last = a;
        n = 0;
        asked = t;
        if (a >= AskAB && NJ_ENV("NJ_QTEREC")) nj::runtime::gx::rec::request(8);
        pictured = false;
        if (how != "held") { set(0, 0, false); set(1, 0, false); }
    }
    if (how == "held" && started) { set(0, idx("A"), true); set(1, idx("D"), true); return; }
    if (a == AskNone) return;
    ++n;
    const bool tap = a == AskTapA || a == AskTapB, ab = a == AskAB, before = how == "old" || (how == "oldpair" && !tap);
    if (how == "none") return;
    if (tap) { set(0, idx(before ? (a == AskTapA ? "E" : "LSHIFT") : "D"), n / 4 % 2); return; }
    if (real && n < 24) return;   // the picture first
    if (n < 8) return;
    set(0, idx(before ? (ab ? "E" : "SPACE") : ab ? "A" : "MB_LEFT"), n < (real ? 40u : 20u) && a != AskR);
    set(1, idx(before ? (ab ? "LSHIFT" : "F") : ab ? "D" : "MB_RIGHT"), n >= (real ? 27u : 11u) && n < (real ? 40u : 20u) && a != AskL && how != "one");
}
// NJ_DOORTEST=x:y:z,... (tests, room 101): at each place it looks around for an action, then every way of firing in front of it, and Interact.
static void door_test(KeyStates& ks, uint8_t room_ctx) {
    static const char* const want = NJ_ENV("NJ_DOORTEST");
    if (!want || !g_guest) return;
    auto& m = g_guest->mmu;
    const Re4Context c = re4_context_read();
    static uint32_t since = 0, t0 = 0, room = 0, state = 0;
    static int st = 0, way = 0, look = 0;
    static const char* at = want;
    static const char* const names[] = {"clicks", "gun up, clicks", "knife up, clicks", "E"};
    const uint32_t t = SDL_GetTicks(), pl = m.read32(nj::runtime::ga(0x803159F4));
    auto hold = [&](int act, bool on) { const int i = source_index(keymap().slot[act][0]); if (on) ks.press(i); else ks.release(i); };
    auto let_go = [&] { for (int a : {ActAim, ActKnife, ActFire, ActInteract}) hold(a, false); };
    if (c.room != (int)room) {
        if (room == 0x101) { NJ_LOG << "[Door] ROOM CHANGED by: " << names[way] << std::endl; let_go(); st = 9; }
        room = c.room; since = t;
    }
    if (st == 9 || room != 0x101 || pl < 0x80000000u || !*at) return;
    if (t - since < 2500) return;
    const uint32_t mgr = nj::runtime::ga(0x802DE700), arr = m.read32(mgr), count = m.read32(mgr + 4), size = m.read32(mgr + 8);
    for (uint32_t i = 0; i < count && i < 1024; ++i)
        if (const uint32_t o = arr + i * size; (m.read32(o) & 1) && m.read8(o + 0x100) >= 0x10 && m.read8(o + 0x100) <= 0x20) m.write_f32(o + 0x98, -60000.f);
    float x = 0, y = 0, z = 0;
    std::sscanf(at, "%f:%f:%f", &x, &y, &z);
    const uint32_t d = t - t0;
    auto next = [&] { let_go(); at += std::strcspn(at, ","); at += *at == ','; st = 0; };
    if (st == 0) {
        m.write_f32(pl + 0x94, x); m.write_f32(pl + 0x98, y + 30.f); m.write_f32(pl + 0x9C, z);
        st = 1; look = 0; t0 = t;
        return;
    }
    if (st == 1) {   // eight ways of looking
        if (c.prompt && d > 150) { NJ_LOG << "[Door] at " << x << " " << z << ": prompt " << (int)c.prompt << " kind " << std::hex << c.prompt_kind << std::dec << std::endl; st = 2; way = 0; t0 = t; }
        else if (d > 300) { if (++look > 8) { NJ_LOG << "[Door] at " << x << " " << z << ": nothing offered" << std::endl; next(); } else { m.write_f32(pl + 0xA4, 0.785f * (float)look); t0 = t; } }
        return;
    }
    hold(ActAim, way == 1 && d < 1700);
    hold(ActKnife, way == 2 && d < 1700);
    const bool press = d > 700 && d < 1600 && d / 100 % 2;
    hold(way < 3 ? ActFire : ActInteract, press);
    const uint32_t now = (m.read32(pl + 0xFC) >> 8 << 8) | (uint32_t)c.prompt << 4 | room_ctx;
    if (now != state) { state = now; NJ_LOG << "[Door]   " << names[way] << " ms " << d << " prompt " << (int)c.prompt << " ctx " << (int)room_ctx << " Leon " << std::hex << (state >> 8) << std::dec << std::endl; }
    if (d > 2500) { NJ_LOG << "[Door]   " << names[way] << " done, prompt " << (int)c.prompt << " ctx " << (int)room_ctx << std::endl; if (way < 3) { ++way; t0 = t; } else next(); }
}

// NJ_MELEETEST=1[:first way] (tests, room 101): puts Leon in front of an enemy, shoots until the game offers the kick, and then answers it in
// another way each time. Writes what Leon does.
static void melee_test(KeyStates& ks, uint8_t room_ctx) {
    static const char* const mode = NJ_ENV("NJ_MELEETEST");
    if (!mode || !g_guest || room_ctx != CtxScene) return;
    auto& m = g_guest->mmu;
    const Re4Context c = re4_context_read();
    const uint32_t pl = m.read32(nj::runtime::ga(0x803159F4)), t = SDL_GetTicks();
    if (c.room != 0x101 || pl < 0x80000000u) return;
    static const int from = std::strchr(mode, ':') ? std::atoi(std::strchr(mode, ':') + 1) : 0;
    static const char* const names[] = {"click, no weapon up", "knife up, click", "gun up, click", "E", "aim let go and click at once", "knife and click at once", "knife up, E", "gun up, E", "aim let go, click 0.1 s later"};
    enum { Place, Aim, Shoot, Ready, Act, After };
    static int st = Place, turn = 0, shots = 0;
    static uint32_t t0 = 0, first = 0, e = 0, seen = ~0u, offered = 0;
    static std::string path;
    static float near = 900;
    auto hold = [&](int act, bool on) { const int i = source_index(keymap().slot[act][0]); if (on) ks.press(i); else ks.release(i); };
    const uint32_t mgr = nj::runtime::ga(0x802DE700), arr = m.read32(mgr), count = m.read32(mgr + 4), size = m.read32(mgr + 8);
    if (!first) { first = t; t0 = t; }
    if (t - first < 2500) return;
    const bool kick = c.prompt && (c.prompt_kind == 7 || (c.prompt_kind >= 0x38 && c.prompt_kind <= 0x3D));
    const uint32_t what = m.read32(pl + 0xFC);
    if (st >= Ready && (what >> 8) != seen) { char b[16]; std::snprintf(b, sizeof b, " %06x", what >> 8); path += b; seen = what >> 8; }
    auto go = [&](int to) { st = to; t0 = t; };
    const int n = (int)std::size(names), w = (turn + from) % n;
    for (uint32_t i = 0; i < count && i < 1024; ++i)   // the others stay away
        if (const uint32_t o = arr + i * size; o != e && e && (m.read32(o) & 1) && m.read8(o + 0x100) == m.read8(e + 0x100)) m.write_f32(o + 0x94, m.read_f32(e + 0x94) + 20000.f);
    if (e && st != Ready && st != Act) {   // and this one right in front, out of reach until it is dazed
        const float a = m.read_f32(pl + 0xA4), dist = st == Shoot ? near : 3500.f;
        m.write_f32(e + 0x94, m.read_f32(pl + 0x94) + std::sin(a) * dist);
        m.write_f32(e + 0x98, m.read_f32(pl + 0x98));
        m.write_f32(e + 0x9C, m.read_f32(pl + 0x9C) + std::cos(a) * dist);
    }
    switch (st) {
    case Place: {
        hold(ActAim, false); hold(ActKnife, false); hold(ActFire, false); hold(ActInteract, false);
        if (t - t0 < 1500) return;
        if (!e || !(m.read32(e) & 1) || (int16_t)m.read16(e + 0x320) <= 0) {
            float best = 1e9f;
            e = 0;
            for (uint32_t i = 0; i < count && i < 1024; ++i) {
                const uint32_t o = arr + i * size;
                if (!(m.read32(o) & 1) || o == pl || (int16_t)m.read16(o + 0x320) <= 0 || m.read8(o + 0x100) < 0x10 || m.read8(o + 0x100) > 0x20) continue;
                const float d = std::hypot(m.read_f32(o + 0x94) - m.read_f32(pl + 0x94), m.read_f32(o + 0x9C) - m.read_f32(pl + 0x9C));
                if (d < best) best = d, e = o;
            }
            if (!e) { t0 = t; return; }
            NJ_LOG << "[Melee] enemy " << std::hex << e << " id " << (int)m.read8(e + 0x100) << std::dec << " at " << best << std::endl;
        }
        near = 700.f + 300.f * (float)(turn / n % 3);
        hold(ActAim, true);
        go(Aim);
        break;
    }
    case Aim:
        m.write16(e + 0x320, 3000);
        if (static const char* const as = NJ_ENV("NJ_MELEESTATE"); as && t - t0 > 900 && what >> 8 == 0x000601) {   // dazed without a shot: the state seen after one
            m.write32(e + 0xFC, (uint32_t)std::strtoul(as, nullptr, 16));
            ++shots;
            go(Shoot);
            break;
        }
        if (t - t0 > 900) { ++shots; hold(ActFire, true); go(Shoot); }
        break;
    case Shoot:
        if (t - t0 > 80) hold(ActFire, false);
        if (kick) { offered = t; seen = ~0u; path.clear(); go(Ready); }
        else if (t - t0 > 1000) {
            NJ_LOG << "[Melee] shot " << shots << " enemy hp " << (int16_t)m.read16(e + 0x320) << " state " << std::hex << m.read32(e + 0xFC) << " Leon " << what << std::dec << " away " << m.read_f32(e + 0x94) - m.read_f32(pl + 0x94) << " " << m.read_f32(e + 0x98) - m.read_f32(pl + 0x98)
                   << " " << m.read_f32(e + 0x9C) - m.read_f32(pl + 0x9C) << " turned " << m.read_f32(pl + 0xA4) << " on him " << c.aim_target << " ms " << t << std::endl;
            go(shots % 3 ? Aim : Place);
        }
        break;
    case Ready: {   // what comes before the answer
        hold(ActFire, false);
        const bool knife = w == 1 || w == 6, gun = w == 2 || w == 7;
        if (w != 4 && w != 8) { hold(ActAim, gun); hold(ActKnife, knife); }
        const int r = what >> 16 & 0xff, sub = what >> 8 & 0xff;
        const bool up = knife ? r == 0x0B && sub == 1 : gun ? r == 6 && sub == 1 : w == 4 || w == 8 || r < 6;
        if (!kick) { if (t - t0 > 1500) { NJ_LOG << "[Melee] lost the offer before: " << names[w] << std::endl; ++turn; go(Place); } break; }
        if (!up || t - t0 < 250) break;
        NJ_LOG << "[Melee] now: " << names[w] << ", prompt " << (int)c.prompt << " kind " << std::hex << c.prompt_kind << " enemy " << m.read32(e + 0xFC) << std::dec << " at " << near << " ms after " << t - offered << std::endl;
        path += " |";
        if (w == 4 || w == 8) hold(ActAim, false);
        if (w == 5) hold(ActKnife, true);
        if (w != 8) hold(w == 3 || w == 6 || w == 7 ? ActInteract : ActFire, true);
        go(Act);
        break;
    }
    case Act:
        if (w == 8 && t - t0 > 100) hold(ActFire, true);
        if (t - t0 > 220) { hold(ActFire, false); hold(ActInteract, false); }
        if (t - t0 > 1100) { NJ_LOG << "[Melee] " << names[w] << ":" << path << " enemy " << std::hex << m.read32(e + 0xFC) << std::dec << std::endl; ++turn; go(Place); }
        break;
    }
}
#endif


void KbmSource::poll(PadState pads[4]) {
    // Menu F10 ouvert : la souris et le clavier sont a lui, le jeu recoit une manette au repos.
    if (nj::runtime::gfx::g_menu_open) {
        int ddx, ddy;
        mouse_take_motion(&ddx, &ddy);
        pads[0] = PadState{};
        return;
    }
    pads[0].err = 0;
    const uint32_t mb = mouse_buttons();

    // Which actions are on, for what the game is showing now (bindings.cpp: each action says when it listens).
    static Resolver resolver;
    InputHub& hub = InputHub::get();
    const uint32_t next_pub = hub.next_publication(), last_read = hub.last_read();
    KeyStates& ks = key_states();
    ks.step(next_pub, last_read, SDL_GetTicks());
    Situation sit = situation();
#ifdef NJ_DEVTOOLS
    qte_test(ks, sit.ctx);
    melee_test(ks, sit.ctx);
    door_test(ks, sit.ctx);
#endif
    const Resolved r = resolver.step(keymap(), ks, sit, next_pub, last_read);
    sit.ctx = r.ctx;
    sit.qte = sit.qte || r.ask != AskNone;
    if (r.any) nj::runtime::gfx::g_last_device = 0;   // comme LastUsedDevice de l'UHD
    pads[0].keys = r.keys;
#ifdef NJ_DEVTOOLS
    g_last_keys = r.keys;
#endif
    prompts_publish(keymap(), sit, r.ctx, SDL_GetTicks());
    // The title and the movies read the pad itself, not the logical keys.
    if (sit.ctx == CtxMenu && (r.keys & lk(LK_OK))) pads[0].buttons |= 0x0100;
    if (sit.ctx == CtxCutscene && (r.keys & lk(LK_EV_CANCEL))) pads[0].buttons |= 0x1000;

    // NJ_SKIPSCENES=<seconds> (tests): once Leon has been on the screen, whatever takes the game away from him is skipped or closed.
    static const char* const skip = NJ_ENV("NJ_SKIPSCENES");
    if (skip && SDL_GetTicks() < 1000u * (uint32_t)std::atoi(skip) && !(NJ_ENV("NJ_QTEROOM") && re4_context_read().room == (int)std::strtol(NJ_ENV("NJ_QTEROOM"), nullptr, 16))) {
        static bool played = false;
        static unsigned n = 0;
        if (sit.ctx == CtxScene) played = true;
        else if (played && ++n % 40 < 8) {
            const bool cut = sit.ctx == CtxCutscene, odd = n / 40 % 2;
            pads[0].keys |= cut || odd ? lk(LK_EV_CANCEL) | lk(LK_ST) : lk(LK_B) | lk(LK_CANCEL);
            pads[0].buttons |= cut || odd ? 0x1000 : 0x0200;
        }
    }

    float sx = r.x, sy = r.y, cx = r.cx, cy = r.cy;
    if (NJ_ENV("NJ_PROMPTFORCE")) re4_test_prompts();
    // NJ_PROMPTSHOT=1 (tests): a picture of the first times each prompt is on the screen (shots/p<prompt>-<n>.bmp).
    if (NJ_ENV("NJ_PROMPTSHOT")) {
        static int taken = 0;
        static uint32_t since = 0, seen = 0;
        const Re4Context c = re4_context_read();
        const uint32_t t = SDL_GetTicks();
        if (c.valid && c.prompt) {
            if (t - seen > 400) since = t;
            seen = t;
            if (since && t - since > 200 && taken < 40) {
                char name[64];
                std::snprintf(name, sizeof name, "shots/p%02d-%d.bmp", taken++, c.prompt & 31);
                nj::runtime::metal_native::request_shot(name);
                since = 0;
            }
        }
    }
    // NJ_SHAKETEST=1 (tests): each time somebody grabs Leon, another way of shaking him off, and how long it takes.
    if (NJ_ENV("NJ_SHAKETEST")) {
        static int way = -1, last = 0;
        static unsigned n = 0;
        static uint32_t t0 = 0;
        static const char* const names[] = {"nothing", "A", "stick", "B"};
        const Re4Context c = re4_context_read();
        const int p = c.valid && (c.prompt == 9 || c.prompt == 0xA || c.prompt == 0xB || c.prompt == 0xD) ? c.prompt : 0;
        if (p && !last) { way = (way + 1) % 4; t0 = SDL_GetTicks(); n = 0; }
        if (!p && last) NJ_PRINTF("[Shake] prompt %d, %s: %u ms\n", last, names[way], SDL_GetTicks() - t0);
        last = p;
        if (p) {
            const bool on = ++n / 5 % 2;
            pads[0].keys = way == 1 && on ? lk(LK_A) | lk(LK_CK) | lk(LK_OK) : way == 3 && on ? lk(LK_B) | lk(LK_CANCEL) : 0;
            sx = way == 2 ? (on ? 1.0f : -1.0f) : 0.0f;
            sy = 0.0f;
        }
    }
    bool aim_by_mouse = false;

    // NJ_FAKEAIM=1 (essais) : la visee est tenue des que le jeu dessine une scene, sans dependre du focus de la fenetre.
    const bool fake_aim = NJ_ENV("NJ_FAKEAIM") != nullptr && game_in_scene();
    if (fake_aim) pads[0].keys |= lk(LK_KAMAE);
    int tl = r.knife ? 255 : 0, tr = r.aim || fake_aim ? 255 : 0;
    if (sit.ctx != CtxScene) tl = tr = 0;

    // En joue (arme ou couteau), les touches de deplacement ne visent plus : c'est la souris.
    if (tr == 255 || tl == 255)
        sx = sy = 0.f;

    // --- Visee a la souris -------------------------------------------------
    //
    // Ce qui manquait vraiment. L'entree de mise en joue arrivait deja intacte
    // (mesure NJ_INPUTDBG : boutons=0020, la gachette R que
    // Key_type_tbl[0][4] attend), mais la **direction** de la visee se prenait
    // au stick, donc aux touches de deplacement. Sur un clavier c'est
    // injouable.
    //
    // RE4 deplace le reticule a une vitesse proportionnelle a l'inclinaison du
    // stick. Un deplacement de souris est deja une vitesse : on le convertit
    // donc en inclinaison, avec une remanence.
    //
    // La remanence n'est pas un effet de style. update() tourne a ~62 Hz et le
    // jeu lit sa manette a ~20 : sans elle, deux lectures sur trois tomberaient
    // entre deux mouvements et la visee avancerait par a-coups.
    {
        // NJ_MOUSE_SENS est un **multiplicateur**, le meme que pour la
        // rotation du corps (mouse_turn.cpp, 1.0 par defaut). Il etait lu
        // ici comme un gain par pixel, par defaut 0,020 : jouer.ps1 posant
        // toujours 1.0, la visee recevait un gain 50 fois trop fort. Un seul
        // pixel mettait le stick en butee, sur les deux axes a la fois -
        // mesure (visee_auto.ps1, 6 px en X et 2 en Y) : stick=(67,-67) puis
        // 49, 35, 25, et de nouveau 67. Le reticule avancait par a-coups et
        // toujours en diagonale : c'est « la visee saute ».
        constexpr float kAimGainPerPixel = 0.020f;
        static const float sens = [] {
            const char* e = NJ_ENV("NJ_MOUSE_SENS");
            const float v = e ? (float) std::atof(e) : 0.0f;
            return kAimGainPerPixel * (v > 0.0f ? v : 1.0f);
        }();
        const auto& conf = nj::runtime::Config::get();   // F10: speed and direction, changed at any time
        const float aim_speed = conf.mouse_sensitivity;
        static const bool inv_env = NJ_ENV("NJ_AIM_INV") != nullptr;
        const float inv = inv_env != conf.mouse_invert_y ? -1.0f : 1.0f;
        static float ax = 0.f, ay = 0.f;
        static bool grabbed = false;

        int dx = 0, dy = 0;
        mouse_take_motion(&dx, &dy);
        // NJ_FAKEPTR=<s> (essais) : apres s secondes, visee tenue et souris simulee qui promene le
        // curseur (cercle de 6 s, puis une poussee au-dela du bord droit), sans toucher a la vraie.
        static const char* fake_env = NJ_ENV("NJ_FAKEPTR");
        static const uint32_t fake_t0 = SDL_GetTicks();
        bool fake_ptr = false;
        if (fake_env && SDL_GetTicks() - fake_t0 > (uint32_t) std::atoi(fake_env) * 1000u) {
            fake_ptr = true;
            const float t = (float) (SDL_GetTicks() - fake_t0) / 1000.0f;
            dx = (int) std::lround(60.0f * std::cos(t * 1.047f));
            dy = (int) std::lround(40.0f * std::sin(t * 1.047f));
            if (std::fmod(t, 12.0f) > 9.0f)
                dx = 90;
        }

        // Neither the pointer nor the PC aiming reaches the camera of a scope: it takes the mouse for itself.
        if (aim_raise::scoped() && sit.ctx == CtxScene) {
            if (dx || dy) pc_mouse_add((float) dx * 0.75f * aim_speed, -(float) dy * 1.07f * aim_speed * inv);
            dx = dy = 0;
        }

        // The camera of the crosshair takes the mouse for itself, walking and aiming.
        if (shoulder::active() && sit.ctx == CtxScene && !sit.binoculars && !sit.qte) {
            if (dx || dy) shoulder::mouse(dx, (int) std::lround(-(float) dy * inv));
            dx = dy = 0;
        }

        // Rotation directe dans la structure du joueur, a la maniere de
        // re4_tweaks : la souris n'est plus bornee par l'amplitude du stick.
        // Quand elle est active, elle remplace le pilotage du stick en X.
        {
            mouse_turn_apply(dx, tr == 255 || tl == 255 || fake_ptr, sit.ctx == CtxScene && !sit.binoculars && !sit.qte);
        }

        // Visee au doigt : seulement avec le pointeur Wii (la visee GameCube garde le stick tactile).
        float touch_dx = 0.0f, touch_dy = 0.0f;
        wii_touch_take(touch_dx, touch_dy);
        const bool touch_aim = wii_aim_enabled() && g_touch_aiming.load();
        const bool aiming = (tr == 255) || fake_ptr || touch_aim;
        if (fake_ptr) {
            tr = 255;
            pads[0].keys |= lk(LK_KAMAE);
        }

        // La capture de souris ne doit **pas** suivre l'etat de visee.
        //
        // Premiere version : on basculait SDL_SetRelativeMouseMode a chaque
        // entree et sortie de visee. Cela creait une boucle qui s'entretenait
        // toute seule - le changement de mode perturbe la lecture du bouton,
        // le bouton parait relache, la visee tombe, on repasse en mode
        // absolu, le bouton est relu enfonce, et ainsi de suite. Mesure : sur
        // huit captures en six secondes, Leon immobile, arme levee deux fois
        // et baissee six. C'est le "il annule son tir", et il venait de moi.
        //
        // La capture est donc posee **une seule fois** et ne bouge plus.
        // --- Capture de la souris : la cause racine probable -------------
        //
        // Deux symptomes rapportes ensemble : "la souris dirige bien" mais
        // les boutons ne passent pas. Ils viennent de deux fonctions SDL qui
        // ne reagissent pas pareil quand le curseur sort de la fenetre -
        // le deplacement relatif continue d'etre rendu, l'etat des boutons
        // tombe a zero. Donc la capture echouait, le curseur partait, et les
        // clics atterrissaient sur le bureau.
        //
        // Mesure : clic droit reel maintenu 25 s, boutons=0000 sur 38 a 59
        // lectures par fenetre. Et l'ancienne version marquait la capture
        // comme acquise **meme quand SDL la refusait**, donc sans reprise :
        // la panne devenait definitive.
        //
        // On retente donc tant que ca echoue, avec un repli qui enferme au
        // moins le curseur dans la fenetre pour que les clics y tombent.
        // Mobile (13/10) : jamais de capture. Sous Android, le mode relatif demande la capture du
        // pointeur, qui cache le curseur (emulateur, souris branchee) et fausse les touchers que SDL
        // traduit en souris pour le menu des reglages. Le curseur du systeme reste donc visible quand
        // on utilise une souris, absent au doigt.
#ifdef NJ_MOBILE
        grabbed = true;
#endif
        if (!grabbed) {
            if (SDL_Window* w = SDL_GetKeyboardFocus()) {
                const bool rel = SDL_SetRelativeMouseMode(SDL_TRUE) == 0;
                if (!rel)
                    SDL_SetWindowGrab(w, SDL_TRUE);
                grabbed = true;
                ax = ay = 0.f;
                NJ_PRINTF("[Souris] capture %s%s\n",
                            rel ? "relative" : "confinee (mode relatif refuse : ",
                            rel ? "" : SDL_GetError());
                std::fflush(stdout);
            }
        }

        // Visee Wii : la souris est la Wiimote. Le pointeur est un point de l'image (-1..1),
        // deplace au pixel pres (un point de souris = un pixel de l'image affichee), remis au
        // centre a chaque mise en joue et borne en hauteur a la bande entre les bandes noires
        // (y 56..392 sur 448, 0x8012A290). Le jeu en tire la pose, le reticule et la ligne de
        // tir (src/hle/wii_aim.cpp) ; le stick reste au clavier, comme le Nunchuk.
        // NJ_WII_SENS multiplie la vitesse du pointeur (1 par defaut).
        static float px = 0.f, py = 0.f;
        static bool was_aiming = false;
        if (!wii_aim_enabled()) {
            // Visee GameCube (ou bascule dans F10 en pleine visee) : plus de pointeur, et la table
            // du stick du GameCube revient (clamp_wide ne reecrit qu'au changement).
            wii_pointer_set(false, px, py);
            // Visee GameCube « Fast » (14/10) : en joue, plage du stick ouverte (jusqu'a 2x plus vite).
            clamp_wide(nj::runtime::gfx::g_aim_mode == 1 && nj::runtime::gfx::g_stick_aim > 0 &&
                       nj::runtime::input::re4_aiming());
        }
        // Not aiming: the mouse looks around like the C stick. The view stays where the hand left it for a moment, then the game
        // brings it back behind Leon. With the binoculars it is the main stick that looks.
        {
            static float lx = 0.0f, ly = 0.0f;
            static Uint32 moved = 0, before = 0;
            const Uint32 t = SDL_GetTicks();
            const float dt = std::min(0.1f, (float)(t - before) / 1000.0f);
            before = t;
            const bool free_look = sit.ctx == CtxScene && !aiming && tl != 255;
            if (!free_look || (conf.mouse_look != 1 && !conf.side_steps && !sit.binoculars)) {
                lx = ly = 0.0f;
            } else {
                // The whole range of the view takes 950 points of mouse movement at speed 100: 3 cm with a mouse of 800 DPI.
                const float k = (sit.binoculars ? 0.006f : 1.0f / 950.0f) * conf.camera_sensitivity;
                if (dx || dy) moved = t;
                lx = std::clamp(lx + (float)dx * k, -1.0f, 1.0f);
                ly = std::clamp(ly - (float)dy * k * inv, -1.0f, 1.0f);
                if (t - moved > (sit.binoculars ? 60u : 450u)) {
                    const float keep = std::exp(-dt * (sit.binoculars ? 14.0f : 5.0f));
                    lx = std::fabs(lx) < 0.02f ? 0.0f : lx * keep;
                    ly = std::fabs(ly) < 0.02f ? 0.0f : ly * keep;
                }
                if (sit.binoculars) {
                    if (lx != 0.0f || ly != 0.0f) { sx = lx; sy = ly; }
                } else {
                    if (conf.side_steps) lx = 0.0f;   // sideways the mouse turns Leon (mouse_turn.cpp)
                    if (cx == 0.0f) cx = camera_stick(lx);
                    if (cy == 0.0f) cy = camera_stick(ly);
                }
                if (lx != 0.0f || ly != 0.0f) nj::runtime::gfx::g_last_device = 0;
            }
        }
        const bool knife_aim = tl == 255 && tr != 255;   // couteau : la souris passe par le stick
        if (knife_aim) {
            ::nj_knife_mouse((float) dx, -(float) dy * inv);   // NJ_KNIFE_DIRECT
        } else if (pc_aim_enabled()) {
            // Visee PC de l'UHD : en joue, le deplacement brut va a PlWepLockCtrl (wii_aim.cpp),
            // pas au stick. Echelle de re4_tweaks (UseRawMouseInput) : X = brut / 10 x MOUSE_SENS,
            // Y = -brut / 7 x MOUSE_SENS, a 60 i/s avec deltaTime 0,5 ; a nos 30 i/s de logique
            // (deltaTime 1) : X = brut x S / 20, Y = -brut x S / 14. S = 15 (MOUSE_SENS de
            // l'utilisateur, usr_input.ini) x [input] mouse_sensitivity.
            static bool pc_prev_aim = false;
            if (aiming) {
                const float S = 15.0f * nj::runtime::Config::get().mouse_sensitivity;
                pc_mouse_add((float) dx * S / 20.0f, -(float) dy * S / 14.0f * inv);
            } else if (pc_prev_aim) {
                float a, b;
                pc_mouse_take(a, b);                      // rien ne reste d'une visee precedente
            }
            pc_prev_aim = aiming;
        } else if (!knife_aim && wii_aim_enabled()) {
            static const float wsens = [] {
                const char* e = NJ_ENV("NJ_WII_SENS");
                const float v = e ? (float) std::atof(e) : 0.0f;
                return v > 0.0f ? v : 1.0f;
            }();
            // Comme la Wiimote, le pointeur bouge tout le temps (curseur gris hors visee) et ne
            // revient pas au centre a la mise en joue : il est deja la ou l'on pointe.
            {
                int ww = 1280, wh = 720;
                if (SDL_Window* win = SDL_GetKeyboardFocus())
                    SDL_GetWindowSize(win, &ww, &wh);
                const touch::Rect r = touch::game_rect(ww > 0 ? ww : 1, wh > 0 ? wh : 1);
                // Accroche (UHD Friction) : sur un ennemi, le curseur ralentit, il n'est jamais attire.
                const auto& cf = nj::runtime::Config::get();
                const float fr = (aiming && wii_pointer_target())
                                     ? std::max(0.0f, 1.0f - (float) cf.wii_friction / 100.0f) : 1.0f;
                const float k = wsens * cf.wii_sensitivity * aim_speed * fr;
                // Vitesse du mod UHD : 0,15 point de l'ecran Wii (512 x 448) par unite de JOY, et
                // (0,5 + MOUSE_SENS/10). Mais JOY n'est pas la souris brute : re4_tweaks y met
                // brut/10 x MOUSE_SENS x 0,5 / deltaTime (0,5 a 60 i/s), soit 1,5 x brut au reglage
                // 15 de l'utilisateur, et le facteur de sensibilite vaut alors 2 : 0,45 point par
                // unite brute. En 0,15 le curseur natif etait trois fois plus lent.
                (void) r;
                constexpr float kUhdPerCount = 0.15f * 1.5f * 2.0f;
                const float bx = px + ((float) dx + touch_dx) * k * kUhdPerCount / 256.0f;
                const float by = py + ((float) dy + touch_dy) * k * inv * kUhdPerCount / 224.0f;
                px = bx < -1.f ? -1.f : (bx > 1.f ? 1.f : bx);
                py = by < -0.75f ? -0.75f : (by > 0.75f ? 0.75f : by);
                // Au bord, ce qui depasse fait tourner Leon (UHD EdgeTurn) : wii_aim.cpp le consomme.
                if (aiming && cf.wii_edge_turn && (bx != px || by != py))
                    wii_pointer_add_overflow(bx - px, by - py);
            }
            was_aiming = aiming;
            wii_pointer_set(aiming, px, py);
            // Nunchuk : stick +-127 sans octogone (KPAD 0,05 / 0,95) pendant la visee.
            clamp_wide(aiming);
        } else if (aiming) {
            ax += (float) dx * sens * aim_speed;
            ay -= (float) dy * sens * aim_speed * inv;
            ax = ax < -1.f ? -1.f : (ax > 1.f ? 1.f : ax);
            ay = ay < -1.f ? -1.f : (ay > 1.f ? 1.f : ay);
            // La souris prend la main sur les touches : en visee, ZQSD ne doit
            // pas tirer le reticule en meme temps que le poignet.
            // En visee, la souris pilote le reticule par le stick : c'est
            // ainsi que le jeu attend cette commande. La rotation directe du
            // corps ne sert que hors visee.
            sx = ax;
            sy = ay;
            aim_by_mouse = true;
            ax *= 0.72f;
            ay *= 0.72f;
        }
    }

    // Deux touches opposees enfoncees s'annulent, et une diagonale garde la
    // meme amplitude qu'une direction seule - sinon on court plus vite en
    // biais, ce qui se sent tout de suite a la manette.
    auto apply = [](float x, float y, int8_t& ox, int8_t& oy) {
        const float len = std::sqrt(x * x + y * y);
        if (len > 1.0f) { x /= len; y /= len; }
        ox = (int8_t) (x * kStickFull);
        oy = (int8_t) (y * kStickFull);
    };
    apply(sx, sy, pads[0].stick_x, pads[0].stick_y);
    apply(cx, cy, pads[0].substick_x, pads[0].substick_y);

    // Zone morte du GameCube, compensee **par axe**. src/lib/Padclamp.c :
    // ClampStick(x, y, max=72, xy=40, min=15) met chaque axe a zero sous 15,
    // independamment de l'autre, puis retire 15. Une souris n'a pas de zone
    // morte : on envoie 15 + amplitude x 72, et le jeu recoit exactement
    // amplitude x 72 - lineaire, sans trou pour les gestes fins, direction
    // conservee. Sans cela, un petit deplacement vertical pendant un grand
    // horizontal etait efface par l'axe.
    if (aim_by_mouse) {
        float x = sx, y = sy;
        const float len = std::sqrt(x * x + y * y);
        if (len > 1.0f) { x /= len; y /= len; }
        auto past_deadzone = [](float a) -> int8_t {
            const float m = std::fabs(a) * 72.0f;
            if (m < 0.05f)
                return 0;
            int v = (int) std::lround(m);
            if (v < 1) v = 1;
            if (v > 72) v = 72;
            return (int8_t) (a < 0.0f ? -(15 + v) : (15 + v));
        };
        pads[0].stick_x = past_deadzone(x);
        pads[0].stick_y = past_deadzone(y);
    }

    // NJ_INPUTDBG=1 : dit ce que la manette presentee au jeu contient, des
    // qu'elle change. Sans ca, "on ne peut pas viser" est indiscernable de
    // "la touche n'arrive pas", "le bit est faux" ou "le jeu l'ignore" - et
    // on corrige au hasard. Le bit 0x20 est la gachette R, c'est-a-dire la
    // mise en joue : Key_type_tbl[0][4] = 0x00000020 dans src/game/pad.cpp
    // du decompile, et pl_wep.h fait keyKamae() = (Key.on >> 4) & 1.
    static const bool dbg = NJ_ENV("NJ_INPUTDBG") != nullptr;
    if (dbg) {
        static uint16_t last_b = 0xFFFF;
        static int8_t last_x = 127, last_y = 127;
        static uint64_t last_k = 0;
        if (pads[0].buttons != last_b || pads[0].keys != last_k || pads[0].stick_x != last_x ||
            pads[0].stick_y != last_y) {
            last_b = pads[0].buttons;
            last_k = pads[0].keys;
            last_x = pads[0].stick_x;
            last_y = pads[0].stick_y;
            NJ_PRINTF("[Input] ctx=%d boutons=%04X touches=%010llX stick=(%d,%d) c=(%d,%d) souris=%02X\n", sit.ctx, pads[0].buttons,
                      (unsigned long long) pads[0].keys, pads[0].stick_x, pads[0].stick_y, pads[0].substick_x, pads[0].substick_y, mb);
            fflush(stdout);
        }
    }
}

} // namespace nj::runtime::input
