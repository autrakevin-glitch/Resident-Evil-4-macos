#include "input/side_steps.h"

#include <algorithm>
#include <cmath>

#include "input/bindings.h"
#include "input/input_source.h"
#include "input/mouse_turn.h"
#include "input/re4_context.h"
#include "input/remaster.h"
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
constexpr GameAddr kCamOffset{0x80270604, 0x278 + 0x15C};   // CamCtrl.qfps.pos_ofs: moves the camera once, from the player, before its walls
bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

constexpr float kPi = 3.14159265f;
constexpr uint32_t kNextPart = 0xF4, kParent = 0x6C, kWorldPos = 0x70, kFloorNormal = 0x128;
constexpr int kThigh[2] = {18, 22};    // thigh, shin, foot, toes: four parts in a row for each leg of Leon
// How far the hips and the chest turn when he goes straight to the side: to the left, to the right. With the gun in hand his hips already
// look some 45 degrees to the right, so he has further to go to the left.
struct Turn {
    float hips[2], chest[2];
};
constexpr Turn kWalk{{1.10f, -0.50f}, {0.45f, -0.05f}}, kRun{{1.40f, -0.90f}, {0.80f, -0.40f}};
constexpr float kLook = 0.25f;         // the head, compared to the hips: a glance at where he goes
constexpr float kTurnPerRead = 0.085f; // right stick pushed all the way: 2.5 radians a second

float s_x = 0, s_y = 0;    // direction asked for: right, forward; length 1, or 0
float s_vx = 0, s_vy = 0;  // direction walked: follows the one asked for in a few pictures
bool s_back = false;       // the game is told to step back
bool s_took = false;       // the last reading of the pad was changed
float s_legs = 0;          // the hips are turned by that much
float s_chest = 0;         // and the chest
float s_feet = 0;          // 0: the feet as the game puts them; 1: their stride is sent where he walks
float s_way_x = 0, s_way_y = 0;   // where the walk of the game is sent: right, forward, for the turned animation
float s_toes = 0;          // the feet point there
bool s_due = false;        // his routine has run: the picture has to be settled
int s_routine = 0;
bool s_walks = false;
float s_legs_to = 0, s_chest_to = 0;
int s_reads = 0;           // readings of the pad since his own routines last ran
float s_px = 0, s_pz = 0;  // where he was at the previous picture
float s_lead = 0;          // the camera is ahead by that much, to the left

float wrap(float a) { return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi)); }

// The player walks around by himself: nothing else reads the stick at that moment.
bool free_to_walk(MMU& m, uint32_t pl) {
    if (m.read8(pl + kRoutine) != 0 || m.read8(pl + kRoutine + 1) > 4) return false;
    const uint32_t g = m.read32(kPG);
    if (!heap_ptr(g) || m.read8(g + pg(0x4FB8)) == 1) return false;   // Ashley is played: as the game does it
    const input::Re4Context c = input::re4_context_read();
    return c.valid && c.mode == input::Re4Mode::Gameplay && c.player && !c.binoculars && !(c.text_wait && !c.prompt) && !c.death &&
           !c.title_menu && c.qte == input::Re4Qte::None && c.choice_count == 0 && !c.changing_room;
}

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 unit(Vec3 a) { return a * (1.0f / std::max(1e-6f, std::sqrt(dot(a, a)))); }
Vec3 yaw(Vec3 a, float r) { return {a.x * std::cos(r) + a.z * std::sin(r), a.y, a.z * std::cos(r) - a.x * std::sin(r)}; }

// A part's matrix in the world: its three axes and its place.
struct Pose {
    Vec3 x, y, z, at;
};
Pose read_pose(MMU& m, uint32_t part) {
    float f[12];
    for (int i = 0; i < 12; ++i) f[i] = m.read_f32(part + kMat + 4 * i);
    return {{f[0], f[4], f[8]}, {f[1], f[5], f[9]}, {f[2], f[6], f[10]}, {f[3], f[7], f[11]}};
}
void write_pose(MMU& m, uint32_t part, const Pose& p) {
    const Vec3* c[4] = {&p.x, &p.y, &p.z, &p.at};
    for (int i = 0; i < 4; ++i) {
        m.write_f32(part + kMat + 4 * i, c[i]->x);
        m.write_f32(part + kMat + 16 + 4 * i, c[i]->y);
        m.write_f32(part + kMat + 32 + 4 * i, c[i]->z);
    }
    m.write_f32(part + kWorldPos, p.at.x);
    m.write_f32(part + kWorldPos + 4, p.at.y);
    m.write_f32(part + kWorldPos + 8, p.at.z);
}
// `p` carried along by its parent, which went from `a` to `b`. The axes have length one.
Pose carried(const Pose& p, const Pose& a, const Pose& b) {
    const auto turn = [&](Vec3 v) { return b.x * dot(a.x, v) + b.y * dot(a.y, v) + b.z * dot(a.z, v); };
    return {turn(p.x), turn(p.y), turn(p.z), b.at + turn(p.at - a.at)};
}

// The walk of the game goes straight ahead of the hips, and its feet do not slide in that direction. Each foot keeps its place across the
// hips and its height; its stride is laid along the way he really goes, and the knee is bent again to reach it. So the feet still hold the
// ground while the hips hardly turn.
void lay_feet(MMU& m, uint32_t pl) {
    uint32_t part[96];
    int n = 0;
    for (uint32_t p = m.read32(pl + kParts); heap_ptr(p) && n < 96; p = m.read32(p + kNextPart)) part[n++] = p;
    if (n < 26) return;
    Pose was[96], now[96];
    bool moved[96] = {};

    const float rot = m.read_f32(pl + kRotY);
    const Vec3 at{m.read_f32(pl + kPos), m.read_f32(pl + kPos + 4), m.read_f32(pl + kPos + 8)};
    const auto ahead = [](float a) { return Vec3{std::sin(a), 0, std::cos(a)}; };
    const Vec3 hips = ahead(rot + s_legs), right = ahead(rot - kPi / 2);
    const Vec3 way = ahead(rot) * s_way_y + right * s_way_x;
    const float feet = std::clamp(s_toes - s_legs, -0.6f, 0.6f) * s_feet;
    Vec3 floor{0, 1, 0};
    if (const uint32_t p = m.read32(pl + kFloorNormal); heap_ptr(p)) floor = {m.read_f32(p), m.read_f32(p + 4), m.read_f32(p + 8)};

    for (const int t : kThigh) {
        for (int i = 0; i < 4; ++i) {
            if (i && m.read32(part[t + i] + kParent) != part[t + i - 1]) return;   // not Leon's skeleton
            was[t + i] = read_pose(m, part[t + i]);
        }
        const Vec3 hip = was[t].at, knee = was[t + 1].at, foot = was[t + 2].at;
        Vec3 to = foot + (way - hips) * (dot(foot - at, hips) * s_feet);
        if (floor.y > 0.5f) to.y -= (floor.x * (to.x - foot.x) + floor.z * (to.z - foot.z)) / floor.y;

        const float a = std::sqrt(dot(knee - hip, knee - hip)), b = std::sqrt(dot(foot - knee, foot - knee));
        const Vec3 line = unit(to - hip);
        const float d = std::clamp(std::sqrt(dot(to - hip, to - hip)), std::fabs(a - b) + 1.0f, (a + b) * 0.9995f);
        to = hip + line * d;
        // The knee is a hinge, around the x axis of the thigh.
        Vec3 hinge = yaw(was[t].x, feet);
        hinge = unit(hinge - line * dot(hinge, line));
        const Vec3 front = cross(hinge, line * -1.0f);
        const float c = std::clamp((a * a + d * d - b * b) / (2 * a * d), -1.0f, 1.0f);
        const Vec3 bent = hip + line * (a * c) + front * (a * std::sqrt(1 - c * c));
        const auto bone = [&](Vec3 from, Vec3 end) {
            const Vec3 up = unit(from - end);
            return Pose{hinge, up, cross(hinge, up), from};
        };
        now[t] = bone(hip, bent);
        now[t + 1] = bone(bent, to);
        now[t + 2] = {yaw(was[t + 2].x, feet), yaw(was[t + 2].y, feet), yaw(was[t + 2].z, feet), to};
        now[t + 3] = carried(was[t + 3], was[t + 2], now[t + 2]);
        for (int i = 0; i < 4; ++i) moved[t + i] = true;
    }
    // What hangs from the legs follows.
    for (int i = 0; i < n; ++i) {
        if (!moved[i]) {
            const uint32_t parent = m.read32(part[i] + kParent);
            int j = 0;
            while (j < i && part[j] != parent) ++j;
            if (j == i || !moved[j]) continue;
            was[i] = read_pose(m, part[i]);
            now[i] = carried(was[i], was[j], now[j]);
            moved[i] = true;
        }
        write_pose(m, part[i], now[i]);
    }
}

// Something else took over: a blow, an action, a weapon. He is straight again in three or four pictures.
void straighten() {
    s_legs = std::fabs(s_legs) < 0.05f ? 0 : s_legs * 0.45f;
    s_chest = std::fabs(s_chest) < 0.05f ? 0 : s_chest * 0.45f;
    s_feet = std::max(0.0f, s_feet - 0.34f);
}

// Once in a picture, when he has moved and before his bones are placed. Not at the end of his routine: the game may change threads in the
// middle of it, and what follows the call is then never reached.
void settle(MMU& m, uint32_t pl) {
    s_due = false;
    s_reads = 0;
    const int after = m.read8(pl + kRoutine + 1);
    remaster::picture(m, pl, s_took && (after <= 2 || after == 4));
    if (remaster::active()) {   // it has steps of its own for every direction
        s_legs_to = s_chest_to = 0;
        s_feet = std::max(0.0f, s_feet - 0.45f);
    }
    if (s_routine > 5) straighten();   // he takes aim: the arms point where the back does
    s_legs += std::clamp((s_legs_to - s_legs) * 0.3f, -0.22f, 0.22f);
    if (s_legs_to == 0 && std::fabs(s_legs) < 0.02f) s_legs = 0;
    s_chest += (s_chest_to - s_chest) * 0.2f;
    if (s_chest_to == 0 && std::fabs(s_chest) < 0.01f) s_chest = 0;
    s_feet = std::clamp(s_feet + (s_walks ? 0.25f : -0.2f), 0.0f, 1.0f);
    // The camera follows four pictures behind (CamSmth, 0.8). Behind him one does not see it; sideways he would run out of the picture, so
    // it is sent ahead by most of that. By what he really walked: against a wall it stays.
    const float px = m.read_f32(pl + kPos), pz = m.read_f32(pl + kPos + 8), rot = m.read_f32(pl + kRotY);
    const float left = std::clamp((px - s_px) * std::cos(rot) - (pz - s_pz) * std::sin(rot), -200.0f, 200.0f);
    s_px = px;
    s_pz = pz;
    s_lead = s_walks ? s_lead + (left * 2.7f - s_lead) * 0.5f : 0.0f;
    if (s_lead != 0) m.write_f32(kCamOffset, s_lead);
    static const bool log = NJ_ENV("NJ_SIDE_LOG") != nullptr;
    if (log) {
        NJ_LOG << "[SIDE] routine=" << s_routine << " ask=" << s_x << ',' << s_y << " pos=" << m.read_f32(pl + 0x94) << ',' << m.read_f32(pl + 0x98)
               << ',' << m.read_f32(pl + 0x9C) << " rot=" << m.read_f32(pl + 0xA4) << " legs=" << s_legs << " lead=" << s_lead << std::endl;
    }
}

}  // namespace

bool enabled() { return Config::get().side_steps; }

void pad_read(GuestCpu& cpu, input::PadState& p) {
    MMU& m = cpu.mmu;
    if (++s_reads > 4) {
        straighten();
        remaster::lost();
    }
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
    if (!heap_ptr(pl) || pl != m.read32(kPPL)) return orig(cpu);

    const int routine = m.read8(pl + kRoutine + 1);
    const bool walks = s_took && (s_x != 0 || s_y != 0) && routine >= 1 && routine <= 3;
    float legs = 0, chest = 0;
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
        const float sign = routine == 2 ? -1.0f : 1.0f;
        // Slower than he does: a foot in the air has to get across, also between the walk and the step back.
        s_way_x += std::clamp(sign * s_vx - s_way_x, -0.2f, 0.2f);
        s_way_y += std::clamp(sign * s_vy - s_way_y, -0.2f, 0.2f);
        const float side = -sign * s_x;   // to the left
        const Turn& t = routine == 3 ? kRun : kWalk;
        legs = std::fabs(side) * t.hips[side < 0];
        chest = std::fabs(side) * t.chest[side < 0];
        s_toes = s_legs + (side * 1.4f - s_legs) * 0.35f;
    } else {
        s_vx = s_vy = 0;
    }
    if (s_feet == 0) {   // a start: nothing to come from
        s_way_x = routine == 2 ? -s_vx : s_vx;
        s_way_y = routine == 2 ? -s_vy : s_vy;
    }
    s_due = true;
    s_routine = routine;
    s_walks = walks;
    s_legs_to = legs;
    s_chest_to = chest;
    orig(cpu);
}

// cPlayer::moveMatCalcBefore: the matrices of the parts are made right after. The turn of a part is used once and forgotten, and some
// pictures make them twice: asked for any earlier, the legs would flash back to where they were.
void nj_side_hips(nj::runtime::GuestCpu& cpu, void (*orig)(nj::runtime::GuestCpu&)) {
    using namespace nj::runtime;
    using namespace nj::runtime::side_steps;
    auto& m = cpu.mmu;
    const uint32_t pl = cpu.gpr[3];
    orig(cpu);   // empty in the game
    if (!heap_ptr(pl) || pl != m.read32(kPPL)) return;
    if (s_due) settle(m, pl);
    remaster::put(m, pl);
    if (s_legs == 0 && s_chest == 0) return;
    // The hips with the legs, two bones for the back, the neck; each one carries the next. What the game asked for the back is kept.
    const float back = (s_chest - s_legs) * 0.5f;
    const float turn[4] = {s_legs, back, back, s_legs * kLook - s_chest};
    uint32_t part = m.read32(pl + kParts);
    for (int i = 0; i < 4 && heap_ptr(part); ++i, part = m.read32(part + kNextPart)) {
        const uint32_t flags = m.read32(part + kPartFlags);
        const bool asked = (flags & 0x40000000u) != 0;
        for (int k = 0; k < 3; ++k) {
            const float was = asked ? m.read_f32(part + kAddRot + 4 * k) : 0.0f;
            m.write_f32(part + kAddRot + 4 * k, was + (k == 1 ? turn[i] : 0.0f));
        }
        m.write32(part + kPartFlags, flags | 0x40000000u);
    }
}

// cPlLeon::moveCloth: his pose is final, pushed out of the walls; what is worn comes after.
void nj_side_cloth(nj::runtime::GuestCpu& cpu, void (*orig)(nj::runtime::GuestCpu&)) {
    using namespace nj::runtime;
    using namespace nj::runtime::side_steps;
    auto& m = cpu.mmu;
    const uint32_t pl = cpu.gpr[3];
    if (s_feet > 0 && heap_ptr(pl) && pl == m.read32(kPPL)) lay_feet(m, pl);
    orig(cpu);
}
