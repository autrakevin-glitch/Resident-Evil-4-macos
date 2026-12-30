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

// What he holds, and how he is.
struct Now {
    int weapon = 0;
    bool heavy = false;   // the game walks him with it as when he is hurt
    float hurt = 0;       // 0: well, from two thirds of his health down 0.8, from one third down 1
};
Now now_of(MMU& m) {
    const uint32_t g = m.read32(kPG);
    if (!heap_ptr(g)) return {};
    Now n;
    n.weapon = m.read8(g + pg(0x4FB0));
    n.heavy = n.weapon == 0xD && m.read8(g + pg(0x4FB1)) == 2;
    const int health = (int16_t)m.read16(g + pg(0x4FA4)), full = (int16_t)m.read16(g + pg(0x4FA6));
    if (full > 0 && health <= 2 * full / 3) n.hurt = health <= full / 3 ? 1.0f : 0.8f;   // the same limit as the game's own hurt walk
    return n;
}

// His steps fall with the ones of the game, which are heard and raise the dust: the pictures of its animation where each foot lands. They
// change with the weapon and when he is hurt; these are close, and the game's own feet correct them as he walks.
struct Beat {
    float right, left;
};
constexpr Beat kBeats[3][3] = {{{14.2f, 0.2f}, {20.2f, 9.7f}, {9.7f, 20.2f}},    // handguns: walks, steps back, runs
                               {{11.5f, 25.5f}, {18.5f, 8.2f}, {8.4f, 18.4f}},   // the rest
                               {{5.5f, 19.5f}, {17.0f, 5.0f}, {5.6f, 16.4f}}};   // hurt
struct Heard {
    int key = -1;
    Beat at[3];
    float frame = 0, toe[2][3] = {};   // the last pictures of its feet, ahead of him
    float last[3][2] = {{-99, -99}, {-99, -99}, {-99, -99}};
    int routine = 0, seen = 0;
};
Heard s_heard;
void listen(const Now& n) {
    const int kind = n.hurt > 0 || n.heavy ? 2 : n.weapon >= 1 && n.weapon <= 6 ? 0 : 1, key = kind * 256 + n.weapon;
    if (key == s_heard.key) return;
    s_heard = {};
    s_heard.key = key;
    for (int i = 0; i < 3; ++i) s_heard.at[i] = kBeats[kind][i];
}
bool game_phase(int routine, float frame, float& phase) {
    if (routine < 1 || routine > 3 || s_heard.key < 0) return false;
    const Beat& b = s_heard.at[routine - 1];
    phase = (frame - b.right) / (2 * std::fabs(b.left - b.right));
    return true;
}
// A foot lands where it stops going ahead (back, when he steps back).
void feet_of_game(int routine, float frame, const Vec toe[2]) {
    Heard& h = s_heard;
    if (routine < 1 || routine > 3 || h.key < 0) return;
    if (routine != h.routine || std::fabs(frame - h.frame - 1) > 0.05f) h.seen = 0;
    h.routine = routine;
    h.frame = frame;
    ++h.seen;
    for (int i = 0; i < 2; ++i) {
        float* t = h.toe[i];
        t[0] = t[1];
        t[1] = t[2];
        t[2] = routine == 2 ? -toe[i].z : toe[i].z;
        const float in = t[1] - t[0], out = t[2] - t[1];
        if (h.seen < 9 || in <= 0 || out > 0 || toe[i].y > 130) continue;   // the first ones still come from the pose before
        float& b = i ? h.at[routine - 1].left : h.at[routine - 1].right;
        const float to = frame - 1.5f + in / (in - out);
        float& last = h.last[routine - 1][i];
        if (std::fabs(to - last) < 0.8f && std::fabs(to - b) < 7) b = (to + last) * 0.5f;   // twice the same: not a step cut short
        last = to;
    }
}

// Handguns and magnums (pG->wep_no) go in the right hand, the arm down. Shotguns, rifles, machine guns, launchers: both hands stay on them.
// The rest is carried as the game does it.
enum class Carry { Game, OneHand, TwoHands };
// Hurt, he lets a long one hang from the right hand, as in the game.
Carry carry(const Now& n) {
    if (n.heavy) return Carry::Game;
    if (n.weapon >= 1 && n.weapon <= 6) return Carry::OneHand;
    return n.weapon < 7 || n.weapon > 0xE ? Carry::Game : n.hurt > 0 ? Carry::OneHand : Carry::TwoHands;
}

// Follows late and goes a little too far: weight.
struct Spring {
    float at = 0, speed = 0;
    void go(float to, float pull, float brake) {
        speed += (to - at) * pull - speed * brake;
        at += speed;
    }
};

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

float s_weight = 0;        // 0: the game's pose, 1: ours; the back, the head and the arms, which aim
float s_low = 0;           // the same for the legs, which take their time
bool s_free = false;
float s_walk = 0;          // 0: stands, 1: walks
float s_vx = 0, s_vz = 0;  // his way, in his own frame, a little late
float s_ax = 0, s_az = 0;  // how it changes: he leans into it
float s_run = 0;           // 0: walks, 1: runs
float s_turning = 0;       // and it changes by this
float s_turn = 0;          // his body is turned by that much, towards where he goes
bool s_backs = false;      // he walks backwards
float s_way = 0, s_phase = 0, s_breath = 0;
float s_px = 0, s_pz = 0, s_rot = 0;
Spring s_lean, s_side, s_dip, s_hand_z, s_hand_x;   // what his speed does to him
float s_behind = 0;        // degrees his body has still to turn after his place
float s_rate = 0;          // degrees he turns in a picture, a little late
float s_effort = 0;        // 0: rested, 1: he has run for long
float s_hurt = 0;          // 0: well, 1: badly hurt
float s_rest = 0;          // pictures he has been standing
int s_glance = 0;          // pictures until he looks somewhere else
float s_look_to = 0, s_nod_to = 0;
Spring s_look, s_nod;
uint32_t s_dice = 1;
float s_arms = 0;
Carry s_carry = Carry::Game;   // what the arms are doing now
bool s_grip_known = false;
Mat s_grip;                // the right hand from the chest, as the game holds this weapon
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

float dice() {   // -1..1
    s_dice = s_dice * 1664525u + 1013904223u;
    return (float)(int32_t)s_dice / 2147483648.0f;
}

// He breathes, moves his weight from one leg to the other, and looks around.
void alive(Curves& c, float standing) {
    s_rest = standing > 0.9f ? s_rest + 1 : 0;
    if (s_rest == 0) {
        s_look_to = s_nod_to = 0;
        s_glance = 50;
    } else if (--s_glance <= 0) {
        const float a = dice(), b = dice();
        const bool ahead = s_look_to != 0 && b > -0.2f;
        s_look_to = ahead ? 0 : (a < 0 ? -1.0f : 1.0f) * (12 + 20 * std::fabs(b));
        s_nod_to = ahead ? 0 : 5 * dice();
        s_glance = (int)(ahead ? 90 + 70 * a : 55 + 30 * a);
    }
    s_look.go(s_look_to, 0.045f, 0.40f);
    s_nod.go(s_nod_to, 0.045f, 0.40f);
    c.hyaw += s_look.at;
    c.hpitch += s_nod.at;
    c.cyaw += s_look.at * 0.22f;
    c.pyaw += s_look.at * 0.06f;
    const float calm = ease((s_rest - 40) / 60) * standing;
    const float leg = std::tanh(2.4f * std::sin(2 * kPi * s_rest / 290 - 0.5f)) * calm;   // -1: on the right one, longer than on the way
    c.px += 26 * leg;
    c.py -= 5 * (1 - leg * leg) * calm;
    c.proll += 2.4f * leg;
    c.croll -= 1.7f * leg;
    c.pyaw += 3.5f * leg;
    c.hroll -= 0.8f * leg;
    const float air = std::sin(2 * kPi * s_breath) * s_effort;
    c.cpitch += (3.0f - 1.8f * air) * s_effort * standing;
    for (Hand& h : c.hand) h.y += 7 * air;
}

// Hurt: bent over his side, a hand on it if it is free, and the left leg carries as little as it can. His steps still fall with the game's.
void hurts(Curves& c, float walks, float run) {
    if (s_hurt < 0.01f) return;
    const float h = s_hurt, w = 2 * kPi * s_phase;
    const float bad = ease(0.5f - 0.75f * std::cos(w - 2 * kPi * 0.31f)) * walks;   // on the left leg
    const float air = std::sin(2 * kPi * s_breath);
    c.py -= h * (26 + 26 * bad);
    c.pz += h * 10;
    c.px -= h * (10 * bad + 12 * (1 - walks));   // he keeps to the right leg
    c.ppitch += h * 5;
    c.proll += h * (2.5f + 3.5f * bad);
    c.cpitch += h * (17 + 4 * bad - 4 * run + (1 - walks) * 1.8f * air);
    c.croll -= h * (4 + 2 * bad);
    c.cyaw += h * 5;
    c.hpitch += h * (3 + 4 * bad);
    c.hyaw -= h * 3;
    Foot& f = c.foot[1];   // hardly lifted, put down flat
    const float ground = 141;
    f.y = ground + (f.y - ground) * (1 - 0.30f * h * walks);
    f.pitch *= 1 - 0.35f * h * walks;
    f.toe *= 1 - 0.35f * h * walks;
    const float held = h > 0.75f ? 1 : h / 0.75f, k = ease(held) * (1 - 0.35f * run);
    Hand& l = c.hand[1];
    const Hand side{42, -205 - 5 * air, 172, 6};
    l.x += (side.x - l.x) * k;
    l.y += (side.y - l.y) * k;
    l.z += (side.z - l.z) * k;
    l.wrist += (side.wrist - l.wrist) * k;
    Hand& g = c.hand[0];
    // The weapon hangs, also when he runs.
    const Hand hangs{-228, -306, 62 - 58 * std::cos(w), 12};
    const float low = h * (0.4f + 0.55f * run);
    g.x += (hangs.x - g.x) * low;
    g.y += (hangs.y - g.y) * low;
    g.z += (hangs.z - g.z) * low;
    g.wrist += (hangs.wrist - g.wrist) * low;
}

// A weapon for two hands, from how the game holds it: lowered when he walks, across the chest when he runs, always moved by his steps. Both
// hands turn with it as one.
bool grip(const Mat game[kParts], Hold& h) {
    const Mat chest = inverse(game[2]), right = mul(chest, game[10]), left = mul(chest, game[16]);
    const Vec apart = right.at - left.at;
    if (dot(apart, apart) > 700.0f * 700.0f) return false;   // only one on it
    const Mat both = mul(inverse(right), left);
    s_grip = s_grip_known ? blend(s_grip, right, 0.12f) : right;
    s_grip_known = true;
    const float on = ease(s_walk), w = 2 * kPi * s_phase;
    const float walks = on * (1 - s_run), runs = on * s_run;
    const float pitch = 9 + 3 * walks - 21 * runs + walks * 1.6f * std::cos(2 * (w - 0.9f)) + runs * 3.2f * std::cos(2 * (w - 1.2f)) + s_lean.at * 0.5f +
                        (1.2f + 1.8f * s_effort) * std::sin(2 * kPi * s_breath) * (1 - on);
    const float yaw = 4 * walks + 13 * runs + walks * 3.4f * std::cos(w - 0.35f) + runs * 7.5f * std::cos(w - 0.2f) + s_behind * 0.12f;
    const float roll = runs * 5 * std::cos(w - 0.2f) + walks * 1.5f * std::cos(w - 0.6f);
    const Vec move{12 * walks * std::cos(w - 0.35f) + 26 * runs * std::cos(w - 0.2f) + s_hand_x.at * 0.4f,
                   -34 + 24 * runs - 7 * walks * std::cos(2 * (w - 0.7f)) - 15 * runs * std::cos(2 * (w - 0.9f)) + s_dip.at * 0.35f,
                   -8 * walks - 22 * runs + s_hand_z.at * 0.4f};
    const Mat turn = angles(yaw, pitch, roll);
    // Turned around a place between the hands, closer to the right one: the stock stays near the shoulder.
    const Mat l = mul(s_grip, both);
    const Vec around = s_grip.at + (l.at - s_grip.at) * 0.3f;
    const auto placed = [&](const Mat& m) {
        Mat r = mul(turn, {m.x, m.y, m.z, m.at - around});
        r.at = r.at + around + move;
        return r;
    };
    h.hand[0] = placed(s_grip);
    h.hand[1] = placed(l);
    for (int side = 0; side < 2; ++side) {
        const int a = side ? 13 : 7;
        const Mat shoulder = mul(chest, game[a]), elbow = mul(chest, game[a + 1]);
        h.pole[side] = elbow.at - shoulder.at;
    }
    return true;
}

}  // namespace

bool active() { return s_free; }

void lost() {
    s_free = false;
    s_weight = std::max(0.0f, s_weight - 0.25f);
    s_low = std::max(0.0f, s_low - 0.25f);
}

void picture(MMU& m, uint32_t pl, bool free) {
    const Config& cf = Config::get();
    s_free = free && cf.side_steps && cf.remaster_animations;
    const Now state = now_of(m);
    listen(state);
    const float x = m.read_f32(pl + kPos), z = m.read_f32(pl + kPos + 8), rot = m.read_f32(pl + kRotY);
    float mx = x - s_px, mz = z - s_pz;
    s_px = x;
    s_pz = z;
    const float spun = wrap(rot - s_rot) / kDeg;
    s_rot = rot;
    if (!s_free && s_weight == 0 && s_low == 0) return;
    if (s_weight == 0 && s_low == 0) {
        s_lean = s_side = s_dip = s_hand_z = s_hand_x = s_look = s_nod = {};
        s_behind = s_rate = s_rest = 0;
        s_hurt = state.hurt;
        s_walk = s_run = s_turn = s_turning = s_vx = s_vz = s_ax = s_az = 0;
        s_backs = false;
        s_step[0] = s_step[1] = {};
    }
    // The arms are where the game wants them as soon as before when he takes aim; his legs get there after them.
    s_weight = std::clamp(s_weight + (s_free ? 0.085f : -0.17f), 0.0f, 1.0f);
    s_low = std::clamp(s_low + (s_free ? 0.12f : -0.075f), 0.0f, 1.0f);
    s_hurt += std::clamp(state.hurt - s_hurt, -0.03f, 0.05f);   // healed, he straightens up in a second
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
    s_effort = std::clamp(s_effort + (s_run > 0.5f && s_walk > 0.5f ? 0.0045f : -0.0035f), 0.0f, 1.0f);
    s_breath += kBreath * (1 + 1.1f * std::max(s_effort, 0.45f * s_hurt));
    s_breath -= std::floor(s_breath);

    s_now = turned(mix(idle(s_breath), walk(legs, s_phase, s_run), ease(s_walk)), s_turn);
    const float ct = std::cos(s_turn), st = std::sin(s_turn), ax = s_ax * ct - s_az * st, az = s_ax * st + s_az * ct;
    // He leans where he pushes, and back when he stops.
    s_lean.go(std::clamp(az * 1.0f, -8.0f, 9.0f), 0.16f, 0.48f);
    s_side.go(std::clamp(-ax * 0.9f, -7.0f, 7.0f), 0.16f, 0.48f);
    s_dip.go(-std::min(30.0f, std::hypot(ax, az) * 3.0f), 0.17f, 0.50f);
    s_hand_z.go(std::clamp(-az * 6.5f, -60.0f, 60.0f), 0.10f, 0.36f);
    s_hand_x.go(std::clamp(-ax * 5.0f, -45.0f, 45.0f), 0.10f, 0.36f);
    s_now.cpitch += s_lean.at;
    s_now.ppitch += s_lean.at * 0.35f;
    s_now.hpitch -= s_lean.at * 0.3f;   // his eyes stay where he goes
    s_now.croll += s_side.at;
    s_now.proll += s_side.at * 0.3f;
    s_now.py += s_dip.at;
    s_now.pz -= std::clamp(s_az * 2.6f, -20.0f, 20.0f);
    s_now.px -= std::clamp(s_ax * 2.6f, -20.0f, 20.0f);
    for (Hand& h : s_now.hand) {
        h.z += s_hand_z.at;
        h.x += s_hand_x.at * 0.5f;
    }
    // Turning: the head goes first, then the chest, the hips last; running, he leans into the bend.
    s_behind = std::clamp((s_behind - (std::fabs(spun) < 25 ? spun : 0)) * 0.80f, -32.0f, 32.0f);
    s_rate += ((std::fabs(spun) < 25 ? spun : 0) - s_rate) * 0.25f;
    const float stands = 1 - ease(s_walk), late = 0.3f + 0.7f * stands;
    s_now.pyaw += s_behind * late;
    s_now.cyaw += s_behind * late * 0.55f;
    s_now.hyaw += std::clamp(s_rate * 1.3f, -11.0f, 11.0f);
    s_now.croll -= std::clamp(s_rate * speed * 0.014f, -8.0f, 8.0f);
    s_now.proll -= std::clamp(s_rate * speed * 0.007f, -4.0f, 4.0f);
    alive(s_now, stands);
    hurts(s_now, 1 - stands, s_run);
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
    if (s_weight <= 0 && s_low <= 0) return;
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
    // Another weapon: the arms go back to the game's, and from there to the new way.
    const int routine = m.read8(pl + kRoutine);
    const Vec toes_of_game[2] = {game[21].at, game[25].at};
    feet_of_game(routine, m.read_f32(pl + kFrame), toes_of_game);
    const Carry wants = carry(now_of(m));
    if (wants != s_carry) {
        s_arms = std::max(0.0f, s_arms - 0.2f);
        if (s_arms == 0) {
            s_carry = wants;
            s_grip_known = false;
        }
    }
    Hold hold;
    const bool two = s_carry == Carry::TwoHands && grip(game, hold);
    const bool known = s_carry == Carry::OneHand || two;
    if (wants == s_carry) s_arms = std::clamp(s_arms + (known ? 0.12f : -0.15f), 0.0f, 1.0f);
    solve(s_now, rig, ours, two ? &hold : nullptr);

    Mat now[kParts];
    const auto place = [&](int i, float w) {
        Mat to = i ? mul(inverse(ours[kParent[i]]), ours[i]) : ours[i];
        if (i) to.at = local[i].at;
        to = blend(local[i], to, w);
        now[i] = i ? mul(now[kParent[i]], to) : to;
        write_local(m, part[i], to);
    };
    const float w = ease(s_weight), arms = w * (known ? ease(s_arms) : 0);
    for (int i = 0; i < 17; ++i)
        if (i != 6 && i != 12) place(i, i >= 5 ? arms : w);
        else now[i] = mul(now[kParent[i]], local[i]);
    place(17, ease(s_low));
    // One foot after the other, from where ours are to where the game has them, or back.
    for (int side = 0; side < 2; ++side) {
        const int t = side ? 22 : 18;
        const float x = std::clamp(s_low * 1.6f - (side ? 0.6f : 0.0f), 0.0f, 1.0f), k = ease(x);
        Mat foot = blend(game[t + 2], ours[t + 2], k);
        const Vec far = ours[t + 2].at - game[t + 2].at;
        foot.at.y += std::min(45.0f, 0.22f * std::sqrt(dot(far, far))) * std::sin(kPi * k);
        const auto toes = [&](const Mat* from) { return mul(inverse(from[t + 2]), from[t + 3]); };
        const auto knee = [&](const Mat* from) { return from[t + 1].at - (from[t].at + from[t + 2].at) * 0.5f; };
        const Vec a = knee(game), b = knee(ours);
        const auto one = [](Vec v) { return v * (1 / std::max(1.0f, std::sqrt(dot(v, v)))); };
        set_leg(now, rig, side, foot, blend(toes(game), toes(ours), k), one(a) * (1 - k) + one(b) * k);
        for (int i = t; i < t + 4; ++i) {
            Mat to = mul(inverse(now[kParent[i]]), now[i]);
            to.at = local[i].at;
            write_local(m, part[i], to);
        }
    }
    static const bool log = NJ_ENV("NJ_SIDE_LOG") != nullptr;
    if (log)
        NJ_PRINTF("[RM] w=%.2f low=%.2f walk=%.2f way=%.2f phase=%.2f run=%.2f turn=%.2f arms=%.2f steps=%.2f,%.2f hurt=%.2f beat=%.1f,%.1f\n", s_weight, s_low, s_walk, s_way, s_phase, s_run, s_turn,
                  s_arms, s_step[0].t, s_step[1].t, s_hurt, s_heard.at[std::clamp(routine, 1, 3) - 1].right, s_heard.at[std::clamp(routine, 1, 3) - 1].left);
}

}  // namespace nj::runtime::remaster
