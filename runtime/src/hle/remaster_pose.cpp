#include "input/remaster_pose.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace nj::runtime::remaster {

const int kParent[kParts] = {-1, 0, 1, 2, 3, 2, 5, 5, 7, 8, 9, 2, 11, 11, 13, 14, 15, 0, 17, 18, 19, 20, 17, 22, 23, 24};

Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

namespace {

#include "remaster_curves.inc"   // kSamples, kIdle, kWalk[8], kWalkCycle[8], kRun[8], kRunCycle[8]: written by tools/animation/export.py
static_assert(std::size(kIdle[0]) == kChannels);

constexpr float kPi = 3.14159265f, kDeg = kPi / 180.0f;
constexpr float kHipHeight = 1078.0f;

Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float length(Vec a) { return std::sqrt(dot(a, a)); }
Vec unit(Vec a) { return a * (1.0f / std::max(1e-6f, length(a))); }
Vec turn(const Mat& m, Vec v) { return m.x * v.x + m.y * v.y + m.z * v.z; }
Vec apply(const Mat& m, Vec v) { return turn(m, v) + m.at; }
Mat from(Vec x, Vec y, Vec z, Vec at) { return {x, y, z, at}; }
Mat rx(float a) { const float c = std::cos(a), s = std::sin(a); return {{1, 0, 0}, {0, c, s}, {0, -s, c}, {}}; }
Mat ry(float a) { const float c = std::cos(a), s = std::sin(a); return {{c, 0, -s}, {0, 1, 0}, {s, 0, c}, {}}; }
Mat rz(float a) { const float c = std::cos(a), s = std::sin(a); return {{c, s, 0}, {-s, c, 0}, {0, 0, 1}, {}}; }
Mat ypr(float yaw, float pitch, float roll) { return mul(mul(ry(yaw * kDeg), rx(pitch * kDeg)), rz(-roll * kDeg)); }
Mat placed(Mat m, Vec at) { m.at = at; return m; }
Vec around(Vec axis, float a, Vec v) {
    const float c = std::cos(a), s = std::sin(a);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1 - c));
}
Vec carried(Vec a, Vec b, Vec v) {   // by the shortest turn from a to b
    const Vec c = cross(a, b);
    const float s = length(c);
    return s < 1e-6f ? v : around(c * (1 / s), std::atan2(s, dot(a, b)), v);
}

// Two bones from `a` towards `c`; the knee or the elbow goes to `pole`. The limb is never quite straight.
void two_bones(Vec a, Vec c, float la, float lb, Vec pole, Vec& joint, Vec& end) {
    const Vec v = c - a, l = unit(v);
    const float full = la + lb, soft = 0.965f * full;
    float d = length(v);
    if (d > soft) d = soft + (full - soft) * (1 - std::exp(-(d - soft) / (full - soft)));
    d = std::max(d, std::fabs(la - lb) + 1);
    pole = unit(pole - l * dot(pole, l));
    const float k = std::clamp((la * la + d * d - lb * lb) / (2 * la * d), -1.0f, 1.0f);
    joint = a + l * (la * k) + pole * (la * std::sqrt(1 - k * k));
    end = a + l * d;
}

Curves sample(const float (&clip)[kSamples][kChannels], float t) {
    t = (t - std::floor(t)) * kSamples;
    const int i = std::min((int)t, kSamples - 1), j = (i + 1) % kSamples;
    Curves c;
    float* out = &c.px;
    for (int k = 0; k < kChannels; ++k) out[k] = clip[i][k] + (clip[j][k] - clip[i][k]) * (t - i);
    return c;
}
void sector(float direction, int& i, int& j, float& t) {
    float a = direction / (2 * kPi);
    a = (a - std::floor(a)) * 8;
    i = (int)a & 7;
    j = (i + 1) & 7;
    t = a - std::floor(a);
}

}  // namespace

Mat mul(const Mat& a, const Mat& b) { return {turn(a, b.x), turn(a, b.y), turn(a, b.z), apply(a, b.at)}; }
Mat inverse(const Mat& m) {
    Mat r{{m.x.x, m.y.x, m.z.x}, {m.x.y, m.y.y, m.z.y}, {m.x.z, m.y.z, m.z.z}, {}};
    r.at = turn(r, m.at) * -1.0f;
    return r;
}
Mat angles(float yaw, float pitch, float roll) { return ypr(yaw, pitch, roll); }
Mat blend(const Mat& a, const Mat& b, float t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    // The turn from a to b, a part of it.
    Mat ia = inverse(a);
    ia.at = {};
    Mat d = mul(placed(b, {}), ia);
    const Vec axis{d.y.z - d.z.y, d.z.x - d.x.z, d.x.y - d.y.x};
    const float s = length(axis), angle = std::atan2(s, d.x.x + d.y.y + d.z.z - 1);
    const Vec at = a.at + (b.at - a.at) * t;
    if (s < 1e-5f) return placed(t < 0.5f ? a : b, at);
    const Vec u = axis * (1 / s);
    return {around(u, angle * t, a.x), around(u, angle * t, a.y), around(u, angle * t, a.z), at};
}

Curves idle(float t) { return sample(kIdle, t); }
Curves walk(float direction, float phase, float run) {
    int i, j;
    float t;
    sector(direction, i, j, t);
    const auto of = [&](const auto& clips) { return mix(sample(clips[i], phase), sample(clips[j], phase), t); };
    if (run <= 0) return of(kWalk);
    return run >= 1 ? of(kRun) : mix(of(kWalk), of(kRun), run);
}
float walk_cycle(float direction, float run) {
    int i, j;
    float t;
    sector(direction, i, j, t);
    const float walks = kWalkCycle[i] + (kWalkCycle[j] - kWalkCycle[i]) * t, runs = kRunCycle[i] + (kRunCycle[j] - kRunCycle[i]) * t;
    return walks + (runs - walks) * run;
}
Curves turned(Curves c, float angle) {
    const float co = std::cos(angle), si = std::sin(angle), deg = angle / kDeg;
    const auto go = [&](float& x, float& z) {
        const float was = x;
        x = was * co + z * si;
        z = z * co - was * si;
    };
    go(c.px, c.pz);
    c.pyaw += deg;
    c.cyaw += deg * 0.9f;
    c.hyaw += deg * 0.45f;
    for (Foot& f : c.foot) {
        go(f.x, f.z);
        f.yaw += deg;
    }
    return c;
}
Curves mix(const Curves& a, const Curves& b, float t) {
    Curves c;
    const float *pa = &a.px, *pb = &b.px;
    float* pc = &c.px;
    for (int k = 0; k < kChannels; ++k) pc[k] = pa[k] + (pb[k] - pa[k]) * t;
    return c;
}

void set_leg(Mat w[kParts], const Rig& rig, int side, const Mat& foot, const Mat& toes, Vec pole) {
    const int t = side ? 22 : 18;
    const Vec* o = rig.offset;
    const Vec hip = apply(w[17], o[t]);
    Vec knee, end;
    two_bones(hip, foot.at, std::fabs(o[t + 1].y), std::fabs(o[t + 2].y), pole, knee, end);
    const Vec hinge = cross({0, 1, 0}, unit({pole.x, 0, pole.z}));
    const auto bone = [&](Vec a, Vec b) {
        const Vec y = unit(a - b), x = unit(hinge - y * dot(hinge, y));
        return from(x, y, cross(x, y), a);
    };
    w[t] = bone(hip, knee);
    w[t + 1] = bone(knee, end);
    w[t + 2] = placed(foot, end);
    w[t + 3] = placed(mul(placed(foot, {}), placed(toes, {})), apply(w[t + 2], o[t + 3]));
}

void solve(const Curves& c, const Rig& rig, Mat w[kParts], const Hold* hold) {
    const Vec* o = rig.offset;
    const auto on = [&](int parent, int part) { return apply(w[parent], o[part]); };
    const Mat hips = ypr(c.pyaw, c.ppitch, c.proll), chest = ypr(c.cyaw, c.cpitch, c.croll);
    w[0] = placed({}, {c.px, kHipHeight + c.py, c.pz});
    w[17] = placed(hips, on(0, 17));
    w[1] = placed(ypr((c.pyaw + c.cyaw) / 2, (c.ppitch + c.cpitch) / 2, (c.proll + c.croll) / 2), on(0, 1));
    w[2] = placed(chest, on(1, 2));
    w[3] = placed(ypr((c.cyaw + c.hyaw) / 2, (c.cpitch + c.hpitch) / 2 + 6, 0), on(2, 3));
    w[4] = placed(ypr(c.hyaw, c.hpitch, c.hroll), on(3, 4));

    for (int side = 0; side < 2; ++side) {
        const Foot& f = c.foot[side];
        const Mat foot = mul(ry(f.yaw * kDeg), rx(f.pitch * kDeg));
        const float out = (0.55f * f.yaw + 0.45f * c.pyaw + (side ? 5 : -5)) * kDeg;
        set_leg(w, rig, side, placed(foot, {f.x, f.y, f.z}), rx(-f.toe * kDeg), {std::sin(out), 0, std::cos(out)});
    }

    // The hands go on from their forearm. The barrel is the right one's -x, the top of the weapon its z.
    for (int side = 0; side < 2; ++side) {
        const int a = side ? 11 : 5, h = a + 2;
        const float s = side ? 1.0f : -1.0f;
        const Hand& to = c.hand[side];
        w[a] = placed(chest, on(2, a));
        const Vec shoulder = on(a, h);
        const Mat grip = hold ? mul(w[2], hold->hand[side]) : Mat{};
        Vec elbow, end;
        two_bones(shoulder, hold ? grip.at : w[2].at + turn(ry(c.cyaw * kDeg), {to.x, to.y, to.z}), std::fabs(o[h + 1].x),
                  std::fabs(o[h + 2].x) + std::fabs(o[h + 3].x), turn(chest, hold ? hold->pole[side] : Vec{s * 0.28f, -0.35f, -1.0f}), elbow, end);
        const auto bone = [&](Vec p, Vec q, Vec z) {
            const Vec x = unit(q - p) * s;
            z = unit(z - x * dot(z, x));
            return from(x, cross(z, x), z, p);
        };
        w[h] = bone(shoulder, elbow, chest.z);
        const Vec line = unit(end - elbow), up = unit(cross(line, chest.x)), along = line * s;
        const Vec hx = hold ? grip.x : (line * std::cos(to.wrist * kDeg) - up * std::sin(to.wrist * kDeg)) * s;
        const Vec hz = hold ? grip.z : unit(up - hx * dot(hx, up));
        const Mat fore = bone(elbow, end, carried(w[h].x, along, w[h].z)), held = bone(elbow, end, hz);
        // The wrist's turn is shared along the forearm.
        const float twist = std::atan2(dot(cross(fore.z, held.z), along), dot(fore.z, held.z)) * 0.6f;
        w[h + 1] = fore;
        w[h + 2] = from(along, around(along, twist, fore.y), around(along, twist, fore.z), elbow + line * std::fabs(o[h + 2].x));
        w[h + 3] = from(hx, cross(hz, hx), hz, end);
    }
    w[6] = placed(w[5], on(5, 6));
    w[12] = placed(w[11], on(11, 12));
}

}  // namespace nj::runtime::remaster
