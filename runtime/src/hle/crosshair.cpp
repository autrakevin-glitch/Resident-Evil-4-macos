#include "input/crosshair.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

#include "input/shoulder_camera.h"
#include "input/wii_pointer.h"
#include "runtime/config.h"
#include "runtime/env.h"
#include "runtime/game_version.h"
#include "runtime/log.h"

namespace nj::runtime::crosshair {
namespace {

constexpr GameAddr kPG{0x80314BC8};    // Global* pG
constexpr GameAddr kPPL{0x803159F4};   // cPlayer* pPL
bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

// ---- Game's thread -----------------------------------------------------------------------------------------
uint32_t s_obj = 0;          // the weapon whose laser was worked out since the last PADRead
uint32_t s_at = 0;           // the end of its line (a static of drawLaserSight)
bool s_wants_at = false;     // the next getMarkerPos is the one of drawLaserSight
bool s_drawn = false;        // the game wanted to show it: false with a scope or the rocket launcher, which have their own sight
bool s_scope = false;
bool s_held = false;         // a laser has been seen since the weapon was raised
float s_x = 0, s_y = 0;      // its last place on the picture
float s_mix = 0;             // 0: centre of the picture, 1: where the weapon points
int s_up = 0;                // pictures since the weapon was raised

std::mutex s_mtx;
View s_last;                 // state of the picture the game is about to draw
View s_ring[64];

// ---- Drawing thread ----------------------------------------------------------------------------------------
View s_a, s_b, s_view;

// World to picture, with the matrices the game draws with: Camera pG + 0x74, viewMat + 0x30, projMat + 0x64.
bool project(MMU& m, uint32_t g, const float p[3], float& x, float& y) {
    float v[4] = {0, 0, 0, 1}, c[4];
    for (int r = 0; r < 3; ++r) {
        const uint32_t a = g + 0xA4 + r * 16;
        v[r] = m.read_f32(a) * p[0] + m.read_f32(a + 4) * p[1] + m.read_f32(a + 8) * p[2] + m.read_f32(a + 12);
    }
    for (int r = 0; r < 4; ++r) {
        const uint32_t a = g + 0xD8 + r * 16;
        c[r] = m.read_f32(a) * v[0] + m.read_f32(a + 4) * v[1] + m.read_f32(a + 8) * v[2] + m.read_f32(a + 12);
    }
    if (!(c[3] > 1.0f)) return false;   // behind the camera
    x = c[0] / c[3];
    y = -c[1] / c[3];
    return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 1.5f && std::fabs(y) < 1.5f;
}

}  // namespace

bool enabled() { return Config::get().crosshair; }

void laser_begin(GuestCpu& cpu) {
    s_obj = cpu.gpr[3];
    s_drawn = cpu.gpr[4] != 0;
    s_wants_at = cpu.gpr[5] == 0;
    static const bool both = NJ_ENV("NJ_CROSSHAIR_LASER") != nullptr;   // tests: keep the laser, to compare
    if (enabled() && !both) cpu.gpr[4] = 0;
}

void laser_line(uint32_t at) {
    if (s_wants_at) s_at = at;
    s_wants_at = false;
}

// The line and the dot are two effects (cEsp, 0x150 bytes, in the array of the effect system) made again for each picture of the game, always
// before it reads the pad: +0x0C bit 0 in use, +0x0D kind (0x19: a line, to +0xF8), +0x2C place, +0x80 colour as bytes, +0x84 the same as
// floats (0..255), which is what is drawn. Enemies' lasers and the other red lights are not made by drawLaserSight: only what is on the line
// it has just worked out is touched.
static void laser_look(GuestCpu& cpu) {
    const auto& cf = Config::get();
    if (enabled() || (cf.laser_color == 0 && cf.laser_opacity >= 100) || game_version() != GameVersion::Usa) return;
    MMU& m = cpu.mmu;
    constexpr uint32_t kFrom = 0x802185E8, kTo = 0x802185F4;   // statics of drawLaserSight: both ends
    const uint32_t work = m.read32(cpu.gpr[13] - 0x6740);
    if (!heap_ptr(work)) return;
    const uint32_t list = m.read32(work + 0x10000 - 0x3AB4), n = m.read32(work + 0x10000 - 0x3AAC);
    if (!heap_ptr(list) || n > 4096) return;
    static const float rgb[5][3] = {{1, 0, 0}, {1, 1, 1}, {0.27f, 1, 0.35f}, {0.27f, 0.92f, 1}, {1, 0.88f, 0.24f}};
    const float op = cf.laser_opacity / 100.0f;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t e = list + i * 0x150;
        if (!(m.read8(e + 0x0C) & 1)) continue;
        const auto same = [&](uint32_t a, uint32_t b) { return m.read32(a) == m.read32(b) && m.read32(a + 4) == m.read32(b + 4) && m.read32(a + 8) == m.read32(b + 8); };
        const bool line = m.read8(e + 0x0D) == 0x19 && same(e + 0x2C, kFrom) && same(e + 0xF8, kTo), 
                   // Sparks where a bullet has just hit are in the same place: the dot is the plain one with these flags.
                   dot = m.read8(e + 0x0D) == 0 && m.read32(e) == 0x00010000 && m.read32(e + 4) == 0 && same(e + 0x2C, kTo);
        if (!line && !dot) continue;
        static struct { uint32_t at, bytes; } done[2];   // the same one again, if the game reads the pad twice for one picture
        if (done[dot].at == e && done[dot].bytes == m.read32(e + 0x80)) continue;
        float c[4];
        for (int k = 0; k < 4; ++k) c[k] = m.read_f32(e + 0x84 + k * 4);
        if (cf.laser_color) {
            const float top = std::max({c[0], c[1], c[2]});
            for (int k = 0; k < 3; ++k) c[k] = top * rgb[cf.laser_color][k];
        }
        c[3] *= op;
        uint32_t bytes = 0;
        for (int k = 0; k < 4; ++k) {
            m.write_f32(e + 0x84 + k * 4, c[k]);
            bytes = bytes << 8 | (uint32_t)std::clamp(c[k], 0.0f, 255.0f);
        }
        m.write32(e + 0x80, bytes);
        done[dot] = {e, bytes};
    }
}

void pad_read(GuestCpu& cpu) {
    laser_look(cpu);
    const uint32_t obj = s_obj;
    s_obj = 0;
    s_wants_at = false;
    View out;
    shoulder::hand_step(cpu);
    if (enabled()) {
        MMU& m = cpu.mmu;
        const uint32_t g = m.read32(kPG), pl = m.read32(kPPL);
        if (heap_ptr(g) && heap_ptr(pl)) {
            const bool aiming = m.read8(pl + 0xFC) == 0 && m.read8(pl + 0xFD) == 6;
            if (!aiming) s_held = s_scope = false;
            s_up = aiming ? s_up + 1 : 0;
            const bool aim_only = Config::get().crosshair_aim_only;
            bool fresh = false;
            if (aiming && heap_ptr(obj) && heap_ptr(s_at)) {
                float p[3], x, y;
                for (int i = 0; i < 3; ++i) p[i] = m.read_f32(s_at + i * 4);
                s_scope = !s_drawn;
                if (project(m, g, p, x, y)) {
                    s_x = x;
                    s_y = y;
                    fresh = s_held = true;
                }
                out.enemy = heap_ptr(m.read32(obj + 0x364));   // cObjWep wep.target
            }
            // Raising or lowering the weapon: a tenth of a second between the centre and the line of the weapon.
            const bool to_line = aiming && s_held;
            s_mix = std::clamp(s_mix + (to_line ? 0.34f : -0.34f), 0.0f, 1.0f);
            if (aim_only) s_mix = to_line ? 1.0f : 0.0f;   // it was not on screen: it appears in its place
            const float k = s_mix * s_mix * (3.0f - 2.0f * s_mix);
            float cx = 0, cy = 0;
            if (input::wii_aim_enabled()) {   // Wii aiming: the free cursor, also with the weapon down
                const input::WiiPointer w = input::wii_pointer_get();
                cx = w.x;
                cy = w.y;
            }
            // Only when aiming: from the first line of the weapon, or shortly after for what has none (grenades).
            const bool shown = !aim_only || s_held || s_up > 8;
            out.on = shown && !s_scope && m.read8(g + pg(0x4FB8)) != 1;   // 1: Ashley is played, she has no weapon
            out.x = cx + (s_x - cx) * k;
            out.y = cy + (s_y - cy) * k;
            if (shoulder::enabled()) {   // its own camera: one place for it, and nothing to show where the game has another camera
                if (shoulder::active()) {
                    shoulder::crosshair_at(out.x, out.y);
                    out.on = m.read8(g + pg(0x4FB8)) != 1 && (!aim_only || aiming);
                } else if (!aiming) {
                    out.on = false;
                }
            }
            static const bool log = NJ_ENV("NJ_CROSSHAIR_LOG") != nullptr;
            if (log && aiming)
                NJ_LOG << "[CROSSHAIR] fresh=" << fresh << " mix=" << s_mix << " at=" << s_x << ',' << s_y << " enemy=" << out.enemy
                       << " scope=" << s_scope << " wep=" << (int)m.read8(g + pg(0x4FB0)) << std::endl;
        }
    }
    std::lock_guard<std::mutex> lk(s_mtx);
    s_last = out;
}

void picture_read(uint64_t n) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_ring[n % 64] = s_last;
}

void picture_taken(uint64_t n) {
    std::lock_guard<std::mutex> lk(s_mtx);
    s_a = s_b;
    s_b = s_ring[n % 64];
}

void picture_shown(float t) {
    s_view = s_b;
    if (s_a.on && s_b.on) {
        s_view.x = s_a.x + (s_b.x - s_a.x) * t;
        s_view.y = s_a.y + (s_b.y - s_a.y) * t;
    }
}

View view() { return s_view; }

}  // namespace nj::runtime::crosshair
