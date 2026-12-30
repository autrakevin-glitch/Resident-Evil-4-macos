#include "input/remaster.h"

#include <algorithm>
#include <cmath>

#include "input/remaster_pose.h"
#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/env.h"
#include "runtime/game_version.h"
#include "runtime/log.h"

namespace nj::runtime::remaster {
namespace {

constexpr uint32_t kLocal = 0x3C;      // cCoord::worldMat: in fact from the parent, 3 x 4
constexpr uint32_t kPos = 0x94, kRotY = 0xA4;
constexpr GameAddr kPG{0x80314BC8};    // Global* pG
constexpr uint32_t kRoutine = 0xFD, kFrame = 0x1FC;   // 1 walks, 2 steps back, 3 runs; picture of the game's own animation
constexpr uint32_t kPartList = 0xF4, kParentPtr = 0x6C, kFloorNormal = 0x128;
constexpr float kPi = 3.14159265f, kDeg = kPi / 180.0f;
constexpr float kFullWalk = 42.0f;     // millimetres in a picture from which the walk is whole (the game's goes at 50 to 60)
constexpr float kRunFrom = 74.0f, kRunFull = 118.0f;   // and from which he runs (the game's goes at 145)
constexpr float kBreath = 1.0f / 105;  // a breath in three seconds and a half

bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }
float ease(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3 - 2 * x); }
float wrap(float a) { return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi)); }

// His steps fall with the ones of the game, which are heard and raise the dust: pictures of its cycles, and the one where the right foot lands.
bool game_phase(int routine, float frame, float& phase) {
    static constexpr float kLength[4] = {0, 28, 21, 21}, kRight[4] = {0, 14.2f, 20.2f, 9.7f};
    if (routine < 1 || routine > 3) return false;
    phase = (frame - kRight[routine]) / kLength[routine];
    return true;
}

// Handguns and magnums (pG->wep_no) go in the right hand, the arm down. The others are carried as the game does it.
bool one_handed(MMU& m) {
    const uint32_t g = m.read32(kPG);
    if (!heap_ptr(g)) return false;
    const int no = m.read8(g + pg(0x4FB0));
    return no >= 1 && no <= 6;
}

// A foot on the ground stays where it is in the world, whatever the curves and the body do; if they get too far from it, it steps.
struct Step {
    bool held = false;
    Vec at;                // in the world, x and z
    float yaw = 0;
    Vec off;               // what is left of the hold once in the air
    float off_yaw = 0;
    float t = -1;          // 0..1 while it steps by itself
    Vec from;
    float from_yaw = 0;
};

float s_weight = 0;        // 0: the game's pose, 1: ours
bool s_free = false;
float s_walk = 0;          // 0: stands, 1: walks
float s_vx = 0, s_vz = 0;  // his way, in his own frame, a little late
float s_ax = 0, s_az = 0;  // how it changes: he leans into it
float s_run = 0;           // 0: walks, 1: runs
float s_turning = 0;       // and it changes by this
float s_turn = 0;          // his body is turned by that much, towards where he goes
bool s_backs = false;      // he walks backwards
float s_way = 0, s_phase = 0, s_breath = 0;
float s_px = 0, s_pz = 0;
float s_arms = 0;
Step s_step[2];
Curves s_now;

Mat read_local(MMU& m, uint32_t part) {
    float f[12];
    for (int i = 0; i < 12; ++i) f[i] = m.read_f32(part + kLocal + 4 * i);
    return {{f[0], f[4], f[8]}, {f[1], f[5], f[9]}, {f[2], f[6], f[10]}, {f[3], f[7], f[11]}};
}
void write_local(MMU& m, uint32_t part, const Mat& p) {
    const Vec* c[4] = {&p.x, &p.y, &p.z, &p.at};
    for (int i = 0; i < 4; ++i) {
        m.write_f32(part + kLocal + 4 * i, c[i]->x);
        m.write_f32(part + kLocal + 16 + 4 * i, c[i]->y);
        m.write_f32(part + kLocal + 32 + 4 * i, c[i]->z);
    }
}

void hold_feet(Curves& c, float x, float z, float rot) {
    const float cr = std::cos(rot), sr = std::sin(rot);
    for (int i = 0; i < 2; ++i) {
        Foot& f = c.foot[i];
        Step &s = s_step[i], &other = s_step[1 - i];
        const Vec want{x + f.x * cr + f.z * sr, 0, z + f.z * cr - f.x * sr};
        const float yaw = rot + f.yaw * kDeg;
        Vec at = want;
        float to = yaw;
        if (f.down > 0.5f) {
            if (!s.held) {
                s.held = true;
                s.t = -1;
                s.at = want + s.off;
                s.yaw = yaw + s.off_yaw;
            }
            const Vec away = want - s.at;
            const float far = std::sqrt(dot(away, away)), turned = std::fabs(wrap(yaw - s.yaw));
            if (far > 600) {   // moved by the game, not by his legs
                s.at = want;
                s.yaw = yaw;
                s.t = -1;
            } else if (s.t < 0 && other.t < 0 && (far > (s_walk < 0.3f ? 70 : 240 + 60 * s_run) || turned > 0.5f)) {
                s.t = 0;
                s.from = s.at;
                s.from_yaw = s.yaw;
            }
            if (s.t >= 0) {
                s.t = std::min(1.0f, s.t + 1.0f / 8);
                const float e = ease(s.t);
                s.at = s.from + (want - s.from) * e;
                s.yaw = s.from_yaw + wrap(yaw - s.from_yaw) * e;
                f.y += 42 * std::sin(kPi * s.t);
                f.pitch += 14 * std::sin(kPi * s.t);
                if (s.t >= 1) s.t = -1;
            }
            at = s.at;
            to = s.yaw;
            s.off = at - want;
            s.off_yaw = wrap(to - yaw);
        } else {
            s.held = false;
            s.t = -1;
            s.off = s.off * 0.72f;
            s.off_yaw *= 0.72f;
            at = want + s.off;
            to = yaw + s.off_yaw;
        }
        const float dx = at.x - x, dz = at.z - z;
        f.x = dx * cr - dz * sr;
        f.z = dx * sr + dz * cr;
        f.yaw += wrap(to - yaw) / kDeg;
    }
}

}  // namespace

bool active() { return s_free; }

void lost() {
    s_free = false;
    s_weight = std::max(0.0f, s_weight - 0.25f);
}

void picture(MMU& m, uint32_t pl, bool free) {
    const Config& cf = Config::get();
    s_free = free && cf.side_steps && cf.remaster_animations;
    const float x = m.read_f32(pl + kPos), z = m.read_f32(pl + kPos + 8), rot = m.read_f32(pl + kRotY);
    float mx = x - s_px, mz = z - s_pz;
    s_px = x;
    s_pz = z;
    if (!s_free && s_weight == 0) return;
    if (s_weight == 0) {
        s_walk = s_run = s_turn = s_turning = s_vx = s_vz = s_ax = s_az = 0;
        s_backs = false;
        s_step[0] = s_step[1] = {};
    }
    s_weight = std::clamp(s_weight + (s_free ? 0.13f : -0.17f), 0.0f, 1.0f);
    if (mx * mx + mz * mz > 300.0f * 300.0f) mx = mz = 0;

    const float cr = std::cos(rot), sr = std::sin(rot);
    const float vx = mx * cr - mz * sr, vz = mx * sr + mz * cr;   // left, ahead
    const float ox = s_vx, oz = s_vz;
    s_vx += (vx - s_vx) * 0.38f;
    s_vz += (vz - s_vz) * 0.38f;
    s_ax += (s_vx - ox - s_ax) * 0.3f;
    s_az += (s_vz - oz - s_az) * 0.3f;
    const float speed = std::hypot(s_vx, s_vz);
    float steps = 0;
    const int routine = m.read8(pl + kRoutine);
    const bool heard = game_phase(routine, m.read_f32(pl + kFrame), steps);
    float to_walk = std::clamp(speed / kFullWalk, 0.0f, 1.0f);
    if (speed > 3) {
        float way = std::atan2(s_vx, s_vz);
        if (routine != 2) way = std::clamp(way, -1.8f, 1.8f);   // along a wall he may be pushed back a little
        // From one side to the other by the front, as one does.
        const bool front = std::fabs(way) < 1.9f && std::fabs(s_way) < 1.9f;
        const float change = front ? way - s_way : wrap(way - s_way);
        if (s_walk < 0.35f) {
            s_way = way;
            if (s_walk < 0.06f) s_phase = heard ? steps : 0.5f;
        } else if (!front && std::fabs(change) > 1.7f) {
            to_walk = 0;   // the other way round: he gathers his feet first
        } else {
            s_way = wrap(s_way + std::clamp(change, -0.45f, 0.45f));
        }
    }
    s_walk += (to_walk - s_walk) * 0.45f;
    if (s_walk < 0.01f) s_walk = 0;
    s_run += std::clamp(ease((speed - kRunFrom) / (kRunFull - kRunFrom)) - s_run, -0.16f, 0.16f);
    // His whole body goes there; backwards he keeps his face to the front and only turns away by what is left.
    if (routine >= 1 && routine <= 3) s_backs = routine == 2;
    const float to = s_walk < 0.3f ? 0 : s_backs ? wrap(s_way - kPi) * 0.8f : std::clamp(s_way, -1.8f, 1.8f) * (0.86f + 0.07f * s_run);
    s_turning += std::clamp(std::clamp((to - s_turn) * 0.3f, -0.19f, 0.19f) - s_turning, -0.07f, 0.07f);
    s_turn += s_turning;
    const float legs = wrap(s_way - s_turn);
    s_phase += std::hypot(vx, vz) / walk_cycle(legs, s_run);
    if (s_walk > 0.1f && heard) {
        const float late = steps - s_phase;
        s_phase += std::clamp((late - std::round(late)) * 0.15f, -0.02f, 0.02f);
    }
    s_phase -= std::floor(s_phase);
    s_breath += kBreath;
    s_breath -= std::floor(s_breath);

    s_now = turned(mix(idle(s_breath), walk(legs, s_phase, s_run), ease(s_walk)), s_turn);
    const float ct = std::cos(s_turn), st = std::sin(s_turn), ax = s_ax * ct - s_az * st, az = s_ax * st + s_az * ct;
    // He leans where he pushes, and back when he stops.
    s_now.cpitch += std::clamp(az * 0.6f, -5.0f, 6.0f);
    s_now.croll += std::clamp(-ax * 0.6f, -5.0f, 5.0f);
    s_now.pz -= std::clamp(s_az * 2.2f, -16.0f, 16.0f);
    s_now.px -= std::clamp(s_ax * 2.2f, -16.0f, 16.0f);
    hold_feet(s_now, x, z, rot);
    if (const uint32_t p = m.read32(pl + kFloorNormal); heap_ptr(p)) {
        const Vec n{m.read_f32(p), m.read_f32(p + 4), m.read_f32(p + 8)};
        if (n.y > 0.5f)
            for (Foot& f : s_now.foot) {
                const float wx = f.x * cr + f.z * sr, wz = f.z * cr - f.x * sr;
                f.y += std::clamp(-(n.x * wx + n.z * wz) / n.y, -200.0f, 200.0f);
            }
    }
}

void put(MMU& m, uint32_t pl) {
    if (s_weight <= 0) return;
    uint32_t part[kParts], p = m.read32(pl + kPartList);
    Mat local[kParts], game[kParts], ours[kParts];
    Rig rig;
    for (int i = 0; i < kParts; ++i, p = m.read32(p + kPartList)) {
        if (!heap_ptr(p) || (i && m.read32(p + kParentPtr) != part[kParent[i]])) return;   // not Leon's skeleton
        part[i] = p;
        local[i] = read_local(m, p);
        rig.offset[i] = local[i].at;
        game[i] = i ? mul(game[kParent[i]], local[i]) : local[i];
    }
    s_arms = std::clamp(s_arms + (one_handed(m) ? 0.15f : -0.15f), 0.0f, 1.0f);
    solve(s_now, rig, ours);

    const float w = ease(s_weight);
    for (int i = 0; i < kParts; ++i) {
        if (i == 6 || i == 12) continue;
        Mat to = i ? mul(inverse(ours[kParent[i]]), ours[i]) : ours[i];
        if (i) to.at = local[i].at;
        write_local(m, part[i], blend(local[i], to, i >= 5 && i <= 16 ? w * ease(s_arms) : w));
    }
    static const bool log = NJ_ENV("NJ_SIDE_LOG") != nullptr;
    if (log)
        NJ_PRINTF("[RM] w=%.2f walk=%.2f way=%.2f phase=%.2f run=%.2f turn=%.2f arms=%.2f steps=%.2f,%.2f\n", s_weight, s_walk, s_way, s_phase, s_run, s_turn,
                  s_arms, s_step[0].t, s_step[1].t);
}

}  // namespace nj::runtime::remaster
