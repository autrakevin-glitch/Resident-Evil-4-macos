#include "input/side_steps.h"

#include <algorithm>
#include <cmath>

#include "input/bindings.h"
#include "input/input_source.h"
#include "input/mouse_turn.h"
#include "input/re4_context.h"
#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/env.h"
#include "runtime/game_version.h"
#include "runtime/gfx_settings.h"
#include "runtime/log.h"

namespace nj::runtime::side_steps {
namespace {

constexpr GameAddr kPG{0x80314BC8};    // Global* pG
constexpr GameAddr kPPL{0x803159F4};   // cPlayer* pPL
constexpr uint32_t kMat = 0x0C;        // cCoord::mat, 3 x 4
constexpr uint32_t kPos = 0x94, kRotY = 0xA4;
constexpr uint32_t kRoutine = 0xFC;    // cModel::xFC, xFD: 0/0 stands, 0/1 walks, 0/2 steps back, 0/3 runs, 0/4 turns
constexpr uint32_t kParts = 0xF4;      // cModel::pParts, first part: the hips, parent of the legs and of the waist
constexpr uint32_t kAddRot = 0x128;    // cParts::addRot, applied by partsWorldCalc when bit 30 of the flags is set
constexpr uint32_t kPartFlags = 0x1C0;
constexpr uint32_t kWaist = 0x790;     // cEm::pWaist; cPlWaist::cur +4, given to the parts 1 and 2 at every move
constexpr GameAddr kCamOffset{0x80270604, 0x278 + 0x15C};   // CamCtrl.qfps.pos_ofs: moves the camera once, from the player, before its walls
bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

constexpr float kPi = 3.14159265f;
constexpr float kMaxLegs = 1.22f;      // 70 degrees: past that the waist looks broken
constexpr float kTurnPerRead = 0.085f; // right stick pushed all the way: 2.5 radians a second

float s_x = 0, s_y = 0;    // direction asked for: right, forward; length 1, or 0
float s_vx = 0, s_vy = 0;  // direction walked: follows the one asked for in a few pictures
bool s_back = false;       // the game is told to step back
bool s_took = false;       // the last reading of the pad was changed
float s_legs = 0;          // the legs are turned by that much
float s_px = 0, s_pz = 0;  // where he was at the previous picture
float s_lead = 0;          // the camera is ahead by that much, to the left
uint32_t s_waist = 0;      // address of the waist's angle while it holds ours
float s_waist_was = 0;

float wrap(float a) { return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi)); }

// The waist as the game left it: it reads this angle back.
void give_waist_back(MMU& m) {
    if (s_waist) m.write_f32(s_waist, s_waist_was);
    s_waist = 0;
}

// The player walks around by himself: nothing else reads the stick at that moment.
bool free_to_walk(MMU& m, uint32_t pl) {
    if (m.read8(pl + kRoutine) != 0 || m.read8(pl + kRoutine + 1) > 4) return false;
    const uint32_t g = m.read32(kPG);
    if (!heap_ptr(g) || m.read8(g + pg(0x4FB8)) == 1) return false;   // Ashley is played: as the game does it
    const input::Re4Context c = input::re4_context_read();
    return c.valid && c.mode == input::Re4Mode::Gameplay && c.player && !c.binoculars && !(c.text_wait && !c.prompt) && !c.death &&
           !c.title_menu && c.qte == input::Re4Qte::None && c.choice_count == 0 && !c.changing_room;
}

}  // namespace

bool enabled() { return Config::get().side_steps; }

void pad_read(GuestCpu& cpu, input::PadState& p) {
    MMU& m = cpu.mmu;
    give_waist_back(m);
    s_x = s_y = 0;
    s_took = false;
    if (!enabled()) return;
    const uint32_t pl = m.read32(kPPL);
    const uint64_t aim = (1ull << input::LK_KAMAE) | (1ull << input::LK_KNIFE);
    if (!heap_ptr(pl) || !free_to_walk(m, pl) || (p.keys & aim)) return;

    float x = 0, y = 0;
    if (std::hypot((float)p.stick_x, (float)p.stick_y) > 28.0f) {
        x = p.stick_x;
        y = p.stick_y;
    }
    const auto key = [&](int k) { return (float)((p.keys >> k) & 1); };
    const bool cross = gfx::g_controller_layout < 1 || gfx::g_controller_layout > 3;   // GameCube buttons: the cross walks too
    const auto button = [&](int b) { return cross && (p.buttons & b) ? 1.0f : 0.0f; };
    if (x == 0 && y == 0) {
        x = std::clamp(key(input::LK_RIGHT) + button(2), 0.0f, 1.0f) - std::clamp(key(input::LK_LEFT) + button(1), 0.0f, 1.0f);
        y = std::clamp(key(input::LK_FORWARD) + button(8), 0.0f, 1.0f) - std::clamp(key(input::LK_BACK) + button(4), 0.0f, 1.0f);
    }
    s_took = true;
    p.keys &= ~0xFull;
    if (cross) p.buttons &= ~0xFu;
    p.stick_x = p.stick_y = 0;
    if (const float n = std::hypot(x, y); n > 0) {
        s_x = x / n;
        s_y = y / n;
        s_back = s_y < (s_back ? -0.25f : -0.40f);   // straight to the side is a walk forward, turned
        p.stick_y = s_back ? -100 : 100;
    } else {
        s_back = false;
    }
    // The right stick turns Leon, and the view with him.
    if (p.substick_x) {
        input::mouse_turn_by(-kTurnPerRead * std::clamp(p.substick_x / 90.0f, -1.0f, 1.0f));
        p.substick_x = 0;
    }
}

}  // namespace nj::runtime::side_steps

// pl_R0_Move: the player's own routines (standing, walking, aiming, ladders...), called by cPlayer::move before the collisions.
void nj_side_move(nj::runtime::GuestCpu& cpu, void (*orig)(nj::runtime::GuestCpu&)) {
    using namespace nj::runtime;
    using namespace nj::runtime::side_steps;
    auto& m = cpu.mmu;
    const uint32_t pl = cpu.gpr[3];
    if (!heap_ptr(pl) || pl != m.read32(kPPL) || (!s_took && s_legs == 0)) return orig(cpu);
    give_waist_back(m);

    const int routine = m.read8(pl + kRoutine + 1);
    const bool walks = s_took && (s_x != 0 || s_y != 0) && routine >= 1 && routine <= 3;
    float legs = 0;
    if (walks) {
        if (s_vx == 0 && s_vy == 0) {
            s_vx = s_x;
            s_vy = s_y;
        }
        // Through zero and not around when the direction is reversed, as one does.
        s_vx += (s_x - s_vx) * 0.4f;
        s_vy += (s_y - s_vy) * 0.4f;
        const float len = std::min(1.0f, std::hypot(s_vx, s_vy));
        const float to = std::atan2(-s_vx, s_vy);                     // from where he faces, left is positive as for rot.y
        const float turn = routine == 2 ? wrap(to - kPi) : to;        // the step back already goes backwards
        const float c = std::cos(turn) * len, s = std::sin(turn) * len;
        for (int i = 0; i < 3; ++i) {   // rot.y first, in the world: rebuilt by the game right after the distance is added
            const uint32_t a = pl + kMat + 4 * i;
            const float x = m.read_f32(a), z = m.read_f32(a + 32);
            m.write_f32(a, c * x + s * z);
            m.write_f32(a + 32, c * z - s * x);
        }
        const float legs_to = std::atan2(-s_x, s_y);
        legs = std::clamp(routine == 2 ? wrap(legs_to - kPi) : legs_to, -kMaxLegs, kMaxLegs);
    } else {
        s_vx = s_vy = 0;
    }
    orig(cpu);

    s_legs += std::clamp((legs - s_legs) * 0.35f, -0.35f, 0.35f);
    if (legs == 0 && std::fabs(s_legs) < 0.02f) s_legs = 0;
    const uint32_t hips = m.read32(pl + kParts), waist = m.read32(pl + kWaist);
    if (s_legs != 0 && heap_ptr(hips) && heap_ptr(waist)) {
        m.write_f32(hips + kAddRot, 0);
        m.write_f32(hips + kAddRot + 4, s_legs);
        m.write_f32(hips + kAddRot + 8, 0);
        m.write32(hips + kPartFlags, m.read32(hips + kPartFlags) | 0x40000000u);
        s_waist = waist + 4;
        s_waist_was = m.read_f32(s_waist);
        m.write_f32(s_waist, s_waist_was - s_legs);
    }
    // The camera follows four pictures behind (CamSmth, 0.8). Behind him one does not see it; sideways he would run out of the picture, so
    // it is sent ahead by most of that. By what he really walked: against a wall it stays.
    const float px = m.read_f32(pl + kPos), pz = m.read_f32(pl + kPos + 8), rot = m.read_f32(pl + kRotY);
    const float left = std::clamp((px - s_px) * std::cos(rot) - (pz - s_pz) * std::sin(rot), -200.0f, 200.0f);
    s_px = px;
    s_pz = pz;
    s_lead = walks ? s_lead + (left * 2.7f - s_lead) * 0.5f : 0.0f;
    if (s_lead != 0) m.write_f32(kCamOffset, s_lead);
    static const bool log = NJ_ENV("NJ_SIDE_LOG") != nullptr;
    if (log)
        NJ_LOG << "[SIDE] routine=" << routine << " ask=" << s_x << ',' << s_y << " pos=" << m.read_f32(pl + 0x94) << ',' << m.read_f32(pl + 0x98)
               << ',' << m.read_f32(pl + 0x9C) << " rot=" << m.read_f32(pl + 0xA4) << " legs=" << s_legs << " lead=" << s_lead << std::endl;
}
