#include "input/shoulder_camera.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "input/input_source.h"
#include "input/mouse_turn.h"
#include "input/re4_context.h"
#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/env.h"
#include "runtime/game_version.h"
#include "runtime/gx/fifo_record.h"
#include "runtime/log.h"

extern "C" void nj_dispatch_one(nj::runtime::GuestCpu& cpu);

namespace nj::runtime::shoulder {
namespace {

constexpr GameAddr kPG{0x80314BC8};    // Global* pG
constexpr GameAddr kPPL{0x803159F4};   // cPlayer* pPL
constexpr GameAddr kCamCtrl{0x80270604};
constexpr GameAddr kFnCameraHit{0x80003CC0};   // cameraHitCheck(hit, normal, from, to): what stops the cameras of the game
constexpr uint32_t kMode = 0x34;       // CameraControl: which camera; 10 is the one behind the shoulder (CameraQuasiFPS)
constexpr uint8_t kBehind = 10, kToScope = 17;   // 17: a scoped rifle on its way up, before its own camera
constexpr uint32_t kSmooth = 0x60;     // CameraControl: its Camera, once smoothed; copied to pG + 0x74
constexpr uint32_t kCam = 0x74, kProj = 0x64, kPos = 0xA4, kAt = 0xB0, kFovy = 0xC0, kUp = 0xC4, kBack = 0xD0, kRight = 0xDC;   // Camera
constexpr uint32_t kPlace = 0x94, kRotY = 0xA4, kRoutine = 0xFC;
constexpr float kPi = 3.14159265f;
bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }
float wrap(float a) { return a - 2 * kPi * std::floor((a + kPi) / (2 * kPi)); }
float ease(float t) { return t * t * (3 - 2 * t); }

struct Vec {
    float x = 0, y = 0, z = 0;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float length(Vec a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
Vec unit(Vec a) { return a * (1.0f / std::max(1e-6f, length(a))); }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec read(MMU& m, uint32_t a) { return {m.read_f32(a), m.read_f32(a + 4), m.read_f32(a + 8)}; }
void write(MMU& m, uint32_t a, Vec v) {
    m.write_f32(a, v.x);
    m.write_f32(a + 4, v.y);
    m.write_f32(a + 8, v.z);
}

// Millimetres. Aiming only brings the camera forward along its own line: what is under the crosshair stays there.
constexpr float kHeight = 1640, kSide = 440, kFar = 1250, kNear = 820;
constexpr float kLook = 1500;           // from him to the point looked at
constexpr float kWallRoom = 160;       // kept between the camera and a wall
constexpr float kLowest = -0.95f, kHighest = 0.85f;

std::atomic<int> g_dx{0}, g_dy{0};
std::atomic<bool> g_active{false};

float s_yaw = 0, s_pitch = 0;
float s_left_yaw = 0;                  // "Original": what he has turned by himself and the view has not followed yet
float s_rot = 0;                       // his direction at the last picture
bool s_known = false;
float s_on = 0;                        // 0: the camera of the game, 1: this one
float s_aim = 0;                       // 0: walking, 1: the weapon is up
float s_side = kSide, s_back = kFar;   // what the walls leave
float s_lift = 0;                      // with a wall right behind him it looks over his shoulder from higher up
float s_floor = 0;                     // his height, smoothed over the steps of a stair
Vec s_wrote;                           // the place last given to the game
bool s_has_wrote = false;
Vec s_game;                            // the game's own camera at the last picture
bool s_from_scope = false;
int s_idle = 100;                      // readings of the pad since the camera was last made

float s_x = 0, s_y = 0;                // the hand, on the picture

bool turns_leon() { return input::mouse_turn_enabled(); }   // "Turn Leon" and "Side steps": he always looks where the view does

// Standing, walking, aiming, small steps up and down, the knife, crouching, whistling. Ladders, jumps and the rest: the game's camera.
bool own_routine(MMU& m, uint32_t pl) {
    const int state = m.read8(pl + kRoutine), r = m.read8(pl + kRoutine + 1);
    if (state == 1) return true;       // a blow: it stays where it is
    return state == 0 && (r <= 8 || r == 0x0B || r == 0x11 || r == 0x14);
}

bool wanted(MMU& m, uint32_t g, uint32_t pl) {
    const int mode = m.read8(kCamCtrl + kMode);
    const bool rifle_up = mode == kToScope && m.read8(pl + kRoutine) == 0 && m.read8(pl + kRoutine + 1) == 6 && m.read8(pl + kRoutine + 2) == 0;
    if (!enabled() || (mode != kBehind && !rifle_up) || !own_routine(m, pl) || m.read8(g + pg(0x4FB8)) == 1) return false;
    const input::Re4Context c = input::re4_context_read();
    return c.valid && c.mode == input::Re4Mode::Gameplay && c.player && !c.binoculars && !c.death && !c.title_menu && !c.changing_room;
}

// How far one can go from `from` towards `to` before something stops the camera.
float room(GuestCpu& cpu, Vec from, Vec to) {
    MMU& m = cpu.mmu;
    const uint32_t sp = (cpu.gpr[1] - 0x100) & ~0xFu;
    const auto gpr = cpu.gpr;
    const uint32_t a = sp + 0x40, b = sp + 0x50, hit = sp + 0x60, normal = sp + 0x70;
    write(m, a, from);
    write(m, b, to);
    cpu.gpr[1] = sp;
    cpu.gpr[3] = hit;
    cpu.gpr[4] = normal;
    cpu.gpr[5] = a;
    cpu.gpr[6] = b;
    constexpr uint32_t kReturn = 0xFFFFFFF0;
    cpu.lr = kReturn;
    cpu.pc = kFnCameraHit;
    do nj_dispatch_one(cpu);
    while (cpu.pc != kReturn && cpu.alive);
    const bool stopped = cpu.gpr[3] != 0;
    const float all = length(to - from), free = stopped ? std::min(all, length(read(m, hit) - from)) : all;
    cpu.gpr = gpr;
    return free;
}

// What the port calls in the middle of the game's camera routine leaves no trace in its registers.
struct Registers {
    GuestCpu& cpu;
    const decltype(GuestCpu::gpr) gpr = cpu.gpr;
    const decltype(GuestCpu::fpr) fpr = cpu.fpr;
    const decltype(GuestCpu::ps1) ps1 = cpu.ps1;
    const decltype(GuestCpu::cr) cr = cpu.cr;
    const uint32_t lr = cpu.lr, pc = cpu.pc, ctr = cpu.ctr, xer = cpu.xer, fpscr = cpu.fpscr, msr = cpu.msr;
    explicit Registers(GuestCpu& c) : cpu(c) { cpu.msr &= ~0x8000u; }   // no change of thread in the middle
    ~Registers() {
        cpu.gpr = gpr;
        cpu.fpr = fpr;
        cpu.ps1 = ps1;
        cpu.cr = cr;
        cpu.lr = lr;
        cpu.pc = pc;
        cpu.ctr = ctr;
        cpu.xer = xer;
        cpu.fpscr = fpscr;
        cpu.msr = msr;
    }
};

// F10, Camera distance: how much further back than usual while walking.
float further() { return kFar * (float)(Config::get().camera_distance - 100) / 100.0f; }

void follow(float& now, float to) { now += (to - now) * (to < now ? 0.6f : 0.09f); }   // in at once, out slowly

struct View {
    Vec pos, ahead;
    float fovy, reach;                 // reach: from the camera to the point it looks at
};

// The game's registers are put back by the caller.
View over_shoulder(GuestCpu& cpu, uint32_t pl, float fovy) {
    MMU& m = cpu.mmu;
    const Vec at = read(m, pl + kPlace);
    s_floor = std::fabs(at.y - s_floor) > 900 ? at.y : s_floor + (at.y - s_floor) * 0.45f;
    const Vec ahead{std::sin(s_yaw) * std::cos(s_pitch), std::sin(s_pitch), std::cos(s_yaw) * std::cos(s_pitch)};
    const Vec right{-std::cos(s_yaw), 0, std::sin(s_yaw)};
    const Vec head{at.x, s_floor + kHeight, at.z};
    follow(s_side, std::max(0.0f, std::min(kSide, room(cpu, head, head + right * (kSide + kWallRoom)) - kWallRoom)));
    const float over = 280 * std::clamp((620 - s_back) / 500, 0.0f, 1.0f);
    const Vec level = head + right * s_side;
    s_lift += ((over > 0 ? std::max(0.0f, std::min(over, room(cpu, level, level + Vec{0, over + kWallRoom, 0}) - kWallRoom)) : 0.0f) - s_lift) * 0.2f;
    const Vec beside = level + Vec{0, s_lift, 0};
    const float far_back = kFar + further(), back = far_back + (kNear - far_back) * ease(s_aim);
    float free = back;
    for (const float x : {0.0f, -110.0f, 110.0f}) {
        const Vec from = beside + right * (s_side > 200 || x < 0 ? x : 0.0f);
        free = std::min(free, room(cpu, from, from - ahead * (back + kWallRoom)) - kWallRoom);
    }
    follow(s_back, std::max(60.0f, free));
    if (s_back > back) s_back = back;
    // The point looked at is as far in front of him as the game's. When something takes hold of him the game goes from that point back
    // to the camera and stops at the first wall: a point behind a wall left the camera in front of him, and him out of the picture.
    const float before = std::max(0.0f, std::min(kLook, room(cpu, beside, beside + ahead * (kLook + kWallRoom)) - kWallRoom));
    return {beside - ahead * s_back, ahead, fovy, s_back + before};
}

void camera(GuestCpu& cpu, uint32_t cam) {
    MMU& m = cpu.mmu;
    const uint32_t g = m.read32(kPG), pl = m.read32(kPPL);
    const Vec now = read(m, cam + kPos);
    s_idle = 0;
    if (s_has_wrote && length(now - s_wrote) < 0.01f) return;   // the game has not moved its camera: a pause
    s_has_wrote = false;
    if (!heap_ptr(pl)) {
        s_on = 0;
        g_active = false;
        return;
    }
    const uint32_t own = kCamCtrl + kSmooth;
    const bool want = length(now - read(m, own + kPos)) < 0.01f && wanted(m, g, pl);
    const bool cut = length(now - s_game) > 1500;
    s_game = now;
    const int routine = m.read8(pl + kRoutine) == 0 ? m.read8(pl + kRoutine + 1) : -1;
    const bool scope = !want && routine == 6 && m.read8(kCamCtrl + kMode) != kBehind;
    const float rot = m.read_f32(pl + kRotY);
    const Vec at = read(m, pl + kPlace);
    if (want && (s_on == 0 || !s_known)) {
        s_yaw = rot;
        if (!s_from_scope) s_pitch = 0;
        s_left_yaw = 0;
        s_side = kSide;
        s_back = kFar + further();
        s_lift = 0;
        s_floor = at.y;
        s_aim = routine == 6;
        s_known = true;
        s_rot = rot;
    }
    s_on = want ? (cut || s_from_scope ? 1.0f : std::min(1.0f, s_on + 1.0f / 12)) : (cut || scope ? 0.0f : std::max(0.0f, s_on - 1.0f / 12));
    s_from_scope = scope;
    g_active = want;
    if (s_on == 0) return;

    if (turns_leon()) {
        s_left_yaw = 0;
        s_yaw = wrap(s_yaw + wrap(rot - s_yaw) * 0.45f);
    } else {
        s_left_yaw += wrap(rot - s_rot);
        s_yaw = wrap(s_yaw + s_left_yaw * 0.45f);
        s_left_yaw *= 0.55f;
    }
    s_rot = rot;
    s_aim = std::clamp(s_aim + (routine == 6 ? 0.125f : -0.1f), 0.0f, 1.0f);

    const float game_fovy = m.read_f32(cam + kFovy);
    View v;
    {
        const Registers keep(cpu);
        v = over_shoulder(cpu, pl, 50.0f - 5.0f * ease(s_aim));
    }

    static const bool log = NJ_ENV("NJ_SHOULDER_LOG") != nullptr;
    if (log) {
        const Vec d = now - at, a = read(m, cam + kAt) - at;
        const float c = std::cos(rot), s = std::sin(rot);
        NJ_LOG << "[HOMBRO] on=" << s_on << " aim=" << s_aim << " r=" << routine << " yaw=" << s_yaw << " rot=" << rot << " pitch=" << s_pitch << " mira=" << s_x << ',' << s_y << " side=" << s_side
               << " back=" << s_back << " juego: der=" << -(d.x * c - d.z * s) << " alto=" << d.y << " atras=" << -(d.x * s + d.z * c) << " a der=" << -(a.x * c - a.z * s)
               << " alto=" << a.y << " del=" << (a.x * s + a.z * c) << " fovy=" << game_fovy << std::endl;
    }

    const float k = ease(s_on);
    if (k < 1) {
        const Vec was = unit(read(m, cam + kAt) - now);
        v.pos = now + (v.pos - now) * k;
        v.ahead = unit(was + (v.ahead - was) * k);
        v.fovy = game_fovy + (v.fovy - game_fovy) * k;
    }
    // As CameraSetOrientationRoll leaves it, without roll: right, up, back and place in the columns of the matrix.
    const Vec back = v.ahead * -1.0f, right = unit(cross({0, 1, 0}, back)), up = cross(back, right);
    const Vec column[4] = {right, up, back, v.pos};
    for (int i = 0; i < 4; ++i) {
        m.write_f32(cam + 4 * i, column[i].x);
        m.write_f32(cam + 16 + 4 * i, column[i].y);
        m.write_f32(cam + 32 + 4 * i, column[i].z);
    }
    write(m, cam + kPos, v.pos);
    write(m, cam + kAt, v.pos + v.ahead * v.reach);
    m.write_f32(cam + kAt + 12, 0);   // roll
    m.write_f32(cam + kFovy, v.fovy);
    write(m, cam + kUp, up);
    write(m, cam + kBack, back);
    write(m, cam + kRight, right);
    cpu.fpr[1] = cpu.ps1[1] = v.fovy;
    s_wrote = read(m, cam + kPos);
    s_has_wrote = true;
}

// ---- F10, Field of view and Camera distance ------------------------------------------------------------------
// The picture, what the game leaves out of it (VIEW::move) and its effects all read the angle of the camera of the picture, so it is
// changed there and nowhere else. The camera of the game itself is a copy made again at every picture: nothing adds up.
float s_wide = 0;                      // 0: as the game has it, 1: as F10 says
float s_near = 0;                      // the weapon is up: the distance of the game
float s_push = 0;                      // how far back the walls let it go
float s_base = 0, s_given = 0;         // the angle of the game, and the one given in its place
Vec s_base_pos, s_given_pos;
bool s_changed = false;

void wider(GuestCpu& cpu, uint32_t cam) {
    const Config& cf = Config::get();
    const float angle = (float)cf.field_of_view / 100.0f, push = enabled() ? 0.0f : further();   // the crosshair's camera has its own distance
    if (angle == 1 && push == 0 && !s_changed && s_wide == 0 && !g_test_cull) return;
    MMU& m = cpu.mmu;
    const uint32_t g = m.read32(kPG), pl = m.read32(kPPL);
    Vec pos = read(m, cam + kPos);
    float fovy = m.read_f32(cam + kFovy);
    const bool still = s_changed && fovy == s_given && length(pos - s_given_pos) < 0.01f;   // a pause: what was given is still there
    if (still) {
        fovy = s_base;
        pos = s_base_pos;
    }
    const int mode = m.read8(kCamCtrl + kMode);
    const bool own = still || length(pos - read(m, kCamCtrl + kSmooth + kPos)) < 0.01f || active();
    const input::Re4Context c = input::re4_context_read();
    const bool play = own && heap_ptr(pl) && m.read8(g + pg(0x4FB8)) != 1 && c.valid && c.mode == input::Re4Mode::Gameplay && c.player && !c.binoculars && !c.death &&
                      !c.title_menu && !c.changing_room;
    const bool cut = length(pos - s_base_pos) > 1500;
    const bool walk = play && mode == kBehind;
    if (!still) {
        if (walk) s_wide = cut ? 1.0f : std::min(1.0f, s_wide + 1.0f / 12);
        else s_wide = cut || !play || mode == kToScope ? 0.0f : std::max(0.0f, s_wide - 1.0f / 12);
    }
    const bool up = heap_ptr(pl) && m.read8(pl + kRoutine) == 0 && (m.read8(pl + kRoutine + 1) == 6 || m.read8(pl + kRoutine + 1) == 0x0B);
    if (!still) s_near = std::clamp(s_near + (up ? 0.125f : -0.1f), 0.0f, 1.0f);
    s_base = fovy;
    s_base_pos = pos;
    const float k = ease(s_wide);
    float given = fovy;
    if (k > 0 && angle != 1) given = std::atan(std::tan(fovy * kPi / 360) * (1 + (angle - 1) * k)) * 360 / kPi;
    Vec place = pos;
    if (k > 0 && push > 0) {
        const Vec back = unit(pos - read(m, cam + kAt)), right = unit(cross({0, 1, 0}, back));
        const float most = push * k * (1 - ease(s_near));
        float free = most;
        if (most > 1) {
            const Registers keep(cpu);
            for (const float x : {0.0f, -110.0f, 110.0f}) free = std::min(free, room(cpu, pos + right * x, pos + right * x + back * (most + kWallRoom)) - kWallRoom);
        }
        follow(s_push, std::max(0.0f, free));
        s_push = std::min(s_push, most);
        place = pos + back * s_push;
    } else {
        s_push = 0;
    }
    static const bool log = NJ_ENV("NJ_FOV_LOG") != nullptr;
    if (log) {
        static int n = 0, last = -1;
        if (mode != last || ++n % 30 == 0)
            NJ_LOG << "[VISTA] sala=" << std::hex << c.room << std::dec << " modo=" << mode << " juego=" << fovy << " dado=" << given << " parte=" << s_wide << " atras=" << s_push
                   << " apunta=" << s_near << " propia=" << own << " quieta=" << still << " cerca=" << cpu.fpr[3] << " lejos=" << cpu.fpr[4] << std::endl;
        last = mode;
    }
    s_changed = given != fovy || s_push > 0 || g_test_cull;
    if (!s_changed && !still) return;
    m.write_f32(cam + kFovy, g_test_cull ? std::atan(std::tan(given * kPi / 360) * (1 + (float)g_test_cull / 100)) * 360 / kPi : given);
    write(m, cam + kPos, place);
    m.write_f32(cam + 12, place.x);
    m.write_f32(cam + 28, place.y);
    m.write_f32(cam + 44, place.z);
    cpu.fpr[1] = cpu.ps1[1] = given;
    s_given = m.read_f32(cam + kFovy);
    s_given_pos = read(m, cam + kPos);
    if (s_has_wrote) s_wrote = s_given_pos;
}

#ifdef NJ_DEVTOOLS
// NJ_GRABLOG=<recordings>: while something has hold of Leon, where his chest falls on the picture (inside: both within 1, in front: depth
// over 0), and a recording of some of the moments (FifoReplay).
void watch_leon(GuestCpu& cpu, uint32_t cam) {
    static const char* const e = NJ_ENV("NJ_GRABLOG");
    if (!e) return;
    static int left = std::atoi(e), n = 0, seen = -1;
    MMU& m = cpu.mmu;
    const uint32_t pl = m.read32(kPPL);
    if (!heap_ptr(pl)) return;
    const int state = m.read8(pl + kRoutine), r = m.read8(pl + kRoutine + 1);
    if (state * 256 + r != seen) NJ_LOG << "[LEON] now " << state << '/' << r << std::endl;
    if (state * 256 + r != seen) n = 0;
    seen = state * 256 + r;
    ++n;
    static Vec before, held;           // the camera of the last picture, and the one at the end of the last time something held him
    const Vec was = before;
    before = read(m, cam + kPos);
    if (state == 4 && n == 1) {
        const Vec a = read(m, kCamCtrl + kSmooth + kPos), b = read(m, pl + kPlace);
        const auto tell = [&](const char* w, Vec v) { NJ_LOG << ' ' << w << '=' << v.x - b.x << ',' << v.y - b.y << ',' << v.z - b.z; };
        NJ_LOG << "[LEON] grabbed, from him:";
        tell("game", s_game); tell("picture", before); tell("last picture", was); tell("follows", a); tell("end of the last time", held);
        NJ_LOG << std::endl;
    }
    if (state == 4) held = before;
    if (state != 4 || n > 40) return;
    const Vec at = read(m, pl + kPlace), pos = read(m, cam + kPos), ahead = unit(read(m, cam + kAt) - pos), right = unit(cross(ahead, {0, 1, 0})), up = cross(right, ahead);
    const Vec d = at + Vec{0, 1250, 0} - pos;
    const auto dot = [](Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const float t = std::tan(m.read_f32(cam + kFovy) * kPi / 360), z = dot(d, ahead);
    const bool out = z <= 0 || std::fabs(dot(d, right) / (z * t * 4 / 3)) > 1 || std::fabs(dot(d, up) / (z * t)) > 1;
    NJ_LOG << "[LEON] " << state << '/' << r << '/' << (int)m.read8(pl + kRoutine + 2) << " n=" << n << (out ? " OUT" : "") << " x=" << dot(d, right) / (z * t * 4 / 3) << " y=" << dot(d, up) / (z * t) << " depth=" << z
           << " mode=" << (int)m.read8(kCamCtrl + kMode) << " fovy=" << m.read_f32(cam + kFovy) << " on=" << s_on << " smoothed=" << length(pos - read(m, kCamCtrl + kSmooth + kPos)) << " yaw=" << s_yaw << " rot=" << m.read_f32(pl + kRotY) << std::endl;
    if (left > 0 && state == 4 && (n == 4 || n == 10) && out) {
        --left;
        NJ_LOG << "[LEON] recorded" << std::endl;
        gx::rec::request(1);
    }
}
#endif

}  // namespace

int g_test_cull = 0;
bool supported() { return game_version() == GameVersion::Usa; }
bool enabled() { return Config::get().crosshair && supported(); }
bool active() { return g_active.load(std::memory_order_relaxed); }

void mouse(int dx, int dy) {
    g_dx.fetch_add(dx, std::memory_order_relaxed);
    g_dy.fetch_add(dy, std::memory_order_relaxed);
}

float pitch() { return s_pitch; }
void set_pitch(float p) { s_pitch = std::clamp(p, kLowest, kHighest); }
bool aiming() { return s_aim > 0; }
void turned(float yaw) {
    if (!active()) return;
    s_yaw = wrap(s_yaw + yaw);
    s_rot += yaw;
}

void turn(GuestCpu& cpu, float yaw, float up) {
    MMU& m = cpu.mmu;
    const uint32_t pl = m.read32(kPPL);
    if (!heap_ptr(pl)) return;
    m.write_f32(pl + kRotY, m.read_f32(pl + kRotY) + yaw);
    turned(yaw);
    set_pitch(s_pitch + up);
}

void pad_read(GuestCpu& cpu, input::PadState& p) {
    if (++s_idle > 8) {   // no camera of the game any more: a film, a menu
        g_active = false;
        s_known = false;
        s_on = 0;
    }
    const float dx = (float)g_dx.exchange(0, std::memory_order_relaxed), dy = (float)g_dy.exchange(0, std::memory_order_relaxed);
    if (!active()) return;
    MMU& m = cpu.mmu;
    const uint32_t pl = m.read32(kPPL);
    if (!heap_ptr(pl)) return;
    const Config& cf = Config::get();
    const bool own = m.read8(pl + kRoutine) == 0;
    const int routine = m.read8(pl + kRoutine + 1);
    const bool up = own && (routine == 6 || routine == 0x0B);
    // A distance of the hand is an angle, as in mouse_turn.cpp; with the weapon up, the speed of the PC aiming (wii_aim.cpp).
    float yaw, pitch;
    if (up) {
        yaw = -dx * 0.000825f * cf.mouse_sensitivity;
        pitch = dy * 0.00067f * cf.mouse_sensitivity;
    } else {
        yaw = -dx / 450.0f * cf.camera_sensitivity;
        pitch = dy / 620.0f * cf.camera_sensitivity;
    }
    if (p.substick_x) yaw -= (up ? 0.045f : 0.085f) * std::clamp(p.substick_x / 90.0f, -1.0f, 1.0f);
    if (p.substick_y) pitch += (up ? 0.03f : 0.05f) * std::clamp(p.substick_y / 90.0f, -1.0f, 1.0f);
    p.substick_x = p.substick_y = 0;
    yaw = std::clamp(yaw, -0.9f, 0.9f);
    const bool walks_around = own && (routine <= 4 || up);
    if (walks_around && (up || turns_leon())) {
        turn(cpu, yaw, pitch);
    } else {
        s_yaw = wrap(s_yaw + yaw);
        set_pitch(s_pitch + pitch);
    }
    // "Original": he stands as he is while the view goes around him, and turns to where it looks when he sets off or takes aim.
    if (!turns_leon() && own && (up || (routine >= 1 && routine <= 3))) {
        const float rot = m.read_f32(pl + kRotY), most = up ? 0.35f : 0.17f;
        const float step = std::clamp(wrap(s_yaw + s_left_yaw - rot) * 0.4f, -most, most);
        m.write_f32(pl + kRotY, rot + step);
        s_rot += step;
    }
}

void crosshair_at(float& x, float& y) {
    x = s_x;
    y = s_y;
}

// ---- The hand -----------------------------------------------------------------------------------------------
namespace {
float s_unsteady = 0, s_kick = 0, s_much = 0, s_time = 0;
float s_wander[2][2];                  // slow noise, filtered twice
uint32_t s_seed = 0x2545F491;
float noise() {
    s_seed ^= s_seed << 13;
    s_seed ^= s_seed >> 17;
    s_seed ^= s_seed << 5;
    return (float)(int32_t)s_seed / 2147483648.0f;
}
std::atomic<bool> g_shot{false};
uint32_t s_pictures = 0;
}  // namespace

void hand_shot() { g_shot = true; }
uint32_t pictures() { return s_pictures; }

void hand_step(GuestCpu& cpu) {
    ++s_pictures;
    constexpr float kLevel[4] = {0, 0.5f, 1, 1.9f};
    MMU& m = cpu.mmu;
    const uint32_t g = m.read32(kPG), pl = m.read32(kPPL);
    const float level = kLevel[std::clamp(Config::get().crosshair_sway, 0, 3)];
    const bool shot = g_shot.exchange(false);
    const bool up = active() && heap_ptr(g) && heap_ptr(pl) && m.read8(pl + kRoutine) == 0 && m.read8(pl + kRoutine + 1) == 6;
    if (!up || level == 0) {
        s_x *= 0.6f;
        s_y *= 0.6f;
        s_much *= 0.6f;
        s_unsteady = 1;                // the weapon has just come up, or he has just stopped
        s_kick = 0;
        return;
    }
    s_unsteady *= 0.955f;              // half of it is gone in half a second
    s_kick = shot ? 1.0f : s_kick * 0.88f;
    // The game says how steady each weapon is held: how far PlWepLockRand moves it at each picture (cObjWep + 0x338, pistol 0.005).
    float weapon = 1;
    if (const uint32_t wep = m.read32(pl + 0x788); heap_ptr(wep)) {
        if (const uint32_t obj = m.read32(wep + 0x34); heap_ptr(obj)) {
            const float range = m.read_f32(obj + 0x338);
            static float seen = -1;
            static const bool log = NJ_ENV("NJ_SHOULDER_LOG") != nullptr;
            if (log && range != seen) NJ_LOG << "[HOMBRO] pulso del arma " << (int)m.read8(g + pg(0x4FB0)) << ": " << range << std::endl;
            seen = range;
            if (range > 0 && range < 1) weapon = std::clamp(std::sqrt(range / 0.005f), 0.7f, 1.6f);
        }
    }
    const int health = (int16_t)m.read16(g + pg(0x4FA4)), most = (int16_t)m.read16(g + pg(0x4FA6));
    const bool hurt = most > 0 && health * 3 <= most * 2;   // when the game itself makes him walk hurt
    const float to = 0.0105f * level * weapon * (0.7f + 0.8f * s_unsteady + 1.1f * s_kick) * (hurt ? 1.5f : 1.0f);
    s_much += (to - s_much) * 0.3f;
    s_time += 1.0f / 30 * (hurt ? 1.3f : 1.0f);
    float w[2];
    for (int i = 0; i < 2; ++i) {
        s_wander[i][0] += (noise() * 3.4f - s_wander[i][0]) * 0.17f;
        s_wander[i][1] += (s_wander[i][0] - s_wander[i][1]) * 0.3f;
        w[i] = s_wander[i][1];
    }
    const float x = s_much * (0.45f * std::sin(2 * kPi * 0.21f * s_time) + 0.6f * w[0]);
    const float y = s_much * (0.65f * std::sin(2 * kPi * 0.29f * s_time + 1.1f) + 0.5f * w[1]);
    const float t = std::tan(m.read_f32(g + kCam + kFovy) * kPi / 360.0f);
    if (t > 0.05f && t < 5) {
        s_x = x / (t * 4 / 3);
        s_y = y / t;
    }
}

}  // namespace nj::runtime::shoulder

// C_MTXPerspective, called by the game's camera routine (CameraMain) when the camera of the picture is known and its matrices are not made yet.
void nj_camera_projection(nj::runtime::GuestCpu& cpu, void (*orig)(nj::runtime::GuestCpu&)) {
    using namespace nj::runtime;
    using namespace nj::runtime::shoulder;
    const uint32_t g = cpu.mmu.read32(kPG);
    if (cpu.lr == 0x800BEAFCu && heap_ptr(g) && cpu.gpr[3] == g + kCam + kProj) {
        camera(cpu, g + kCam);
        if (supported()) wider(cpu, g + kCam);
#ifdef NJ_DEVTOOLS
        watch_leon(cpu, g + kCam);
#endif
    }
    orig(cpu);
}
