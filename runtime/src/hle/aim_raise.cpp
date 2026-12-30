#include "input/aim_raise.h"

#include <algorithm>
#include <atomic>

#include "input/bindings.h"
#include "input/input_source.h"
#include "input/shoulder_camera.h"
#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/game_version.h"

namespace nj::runtime::aim_raise {
namespace {

constexpr GameAddr kPG{0x80314BC8};    // Global* pG
constexpr GameAddr kPPL{0x803159F4};   // cPlayer* pPL
constexpr GameAddr kKey{0x802E94D0};   // Key: on +0x10, newly pressed +0x18, 64 bits each
constexpr GameAddr kCamCtrl{0x80270604};
constexpr uint32_t kMode = 0x34, kScope = 0x68C;     // which camera is at work; the one of the scope
constexpr uint8_t kInScope = 0x10;
constexpr uint32_t kRoutine = 0xFC;    // 0 / 6 weapon or 0xB knife / 0 raises, 1 holds, 2 fires, 3 lowers / step
constexpr uint32_t kFrame = 0x290, kFrames = 0x294, kSpeed = 0x298;   // the animation of the player: MotionWork (pl + 0x1D8) +0xB8, +0xBC, +0xC0
constexpr uint32_t kFire = 1u << input::LK_FIRE, kAim = (1u << input::LK_KAMAE) | (1u << input::LK_KNIFE);

// The raise at three times its speed takes, with the picture or two around it, about half the time. The slash cuts from frame 6 to 10,
// once in each: the first one is played at twice its speed up to frame 5 and then as always, so it cuts what it always did.
constexpr float kRaise = 3.0f, kSlash = 2.0f, kSlashFrom = 5.0f;

bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

std::atomic<bool> s_scoped{false};
int s_kept = 0;          // readings left to a Fire pressed too early; 0: none
int s_lost = 0;          // readings with the aim key held and no weapon going up
float s_speed = 1.0f;    // what has been asked of the animation of the player
float s_frame = 0;
bool s_again = false;    // the raise has started over: whatever it waits for, it gets it at its own speed
bool s_first = false;

}  // namespace

bool scoped() { return s_scoped.load(std::memory_order_relaxed); }

void pad_read(GuestCpu& cpu, input::PadState& pad) {
    MMU& m = cpu.mmu;
    const uint32_t pl = m.read32(kPPL), g = m.read32(kPG);
    if (!heap_ptr(pl) || !heap_ptr(g)) {
        s_scoped = false;
        s_kept = 0;
        s_speed = 1.0f;
        s_first = false;
        return;
    }
    const bool own = m.read8(pl + kRoutine) == 0;
    const int arm = m.read8(g + pg(0x4FB0));
    const int routine = m.read8(pl + kRoutine + 1), sub = m.read8(pl + kRoutine + 2), step = m.read8(pl + kRoutine + 3);
    const bool knife = own && routine == 0x0B, gun = own && routine == 6 && ::nj_aim_gun(arm);
    const bool weapon = knife || gun, raising = weapon && sub == 0;
    const bool held = m.read32(kKey + 0x14) & kAim;
    const float frame = m.read_f32(pl + kFrame);

    ::nj_aim_from_view(cpu);

    // A scope has a camera of its own, which only listens to the stick.
    const uint32_t scope = m.read32(kCamCtrl + kScope);
    const bool lens = gun || (own && routine == 6 && (arm == 0xD || arm == 0x2E));   // the rocket launchers have one too
    const bool scoped = lens && sub != 0 && m.read8(kCamCtrl + kMode) == kInScope && heap_ptr(scope);
    if (scoped && s_scoped.load(std::memory_order_relaxed)) ::nj_aim_scope_mouse(cpu, scope);
    s_scoped.store(scoped, std::memory_order_relaxed);
    // It starts level: it goes on from where the camera over the shoulder looked, and that one from where the scope did. Down is positive.
    static bool s_scope_seen = false;
    const bool seen = lens && m.read8(kCamCtrl + kMode) == kInScope && heap_ptr(scope);
    // With the laser, from the height of the arms (1.19 rad for the whole of m3r, measured).
    const float look = shoulder::enabled() ? shoulder::pitch() : 1.19f * m.read_f32(GameAddr{0x8027692C});
    if (seen && s_scope_seen && shoulder::enabled()) shoulder::set_pitch(-m.read_f32(scope + 0x114));
    else if (seen && !s_scope_seen) m.write_f32(scope + 0x114, std::clamp(-look, m.read_f32(scope + 0x120), m.read_f32(scope + 0x12C)));
    s_scope_seen = seen;

    // The hand. Step 0 puts the weapon back to where the camera looks: what comes before it waits for step 1. The knife stays deaf for the
    // rest of its animation (step 4), half a second more, and a scoped rifle until the scope is there.
    const bool deaf_rifle = gun && (arm == 9 || arm == 0xA) && sub == 1 && !scoped;
    s_lost = held && !weapon ? s_lost + 1 : 0;
    ::nj_aim_raise_mouse(cpu, (raising && step == 1) || (knife && sub == 1 && step == 4) || deaf_rifle, (!held && !weapon) || s_lost > 4);

    if (knife || (own && routine == 6)) ::nj_aim_shoulder_arms(cpu, sub, step);

    // Fire. The game only looks at it once the weapon is up: a press during the raise stays down until then, for one shot.
    if ((m.read32(kKey + 0x1C) & kFire) && held && (raising || (own && routine <= 4 && s_lost <= 4))) s_kept = 45;
    if (s_kept && (--s_kept == 0 || !held || !own || (weapon ? sub >= 2 : s_lost > 4))) s_kept = 0;
    if (s_kept) pad.keys |= kFire;

    // The speed.
    if (raising) s_first = true;
    else if (!weapon || sub > 2) s_first = false;
    float want = 1.0f;
    if (Config::get().aim_raise_fast) {
        // Some weapons are up on the very last frame, after which the animation begins again: it must not be jumped over.
        if (raising) {
            if (step != 1) s_again = false;
            else if (frame < s_frame) s_again = true;
            const float left = (float)m.read16(pl + kFrames) - 1.0f - frame;
            if (step == 1 && !s_again && left > 1.0f) want = std::min(kRaise, left);
        }
        else if (s_first && knife && sub == 2 && step == 1) want = frame + kSlash <= kSlashFrom ? kSlash : 1.0f;
        if (knife && sub == 2 && step == 1 && frame > kSlashFrom) s_first = false;
    }
    const float speed = m.read_f32(pl + kSpeed);
    if (s_speed != 1.0f && speed != s_speed) s_speed = 1.0f;   // another animation has begun, with its own
    if (want != s_speed && speed == s_speed) {
        m.write_f32(pl + kSpeed, want);
        s_speed = want;
    }
    s_frame = raising && step == 1 ? frame : 0.0f;
}

}  // namespace nj::runtime::aim_raise
