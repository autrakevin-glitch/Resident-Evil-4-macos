#include "input/aim_raise.h"

#include <algorithm>
#include <atomic>

#include "input/bindings.h"
#include "input/input_source.h"
#include "input/shoulder_camera.h"
#include "runtime/config.h"
#include "runtime/cpu_context.h"
#include "runtime/game_version.h"
#include "runtime/env.h"
#include "runtime/log.h"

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

constexpr uint32_t kActionFlags = 0x500C, kOffersA = 0x00200000u, kPressedA = 0x00004000u;   // pG

// The raise at three times its speed takes, with the picture or two around it, about half the time. The slash cuts from frame 6 to 10,
// once in each: the first one is played at twice its speed up to frame 5 and then as always, so it cuts what it always did.
constexpr float kRaise = 3.0f, kSlash = 2.0f, kSlashFrom = 5.0f;

bool heap_ptr(uint32_t p) { return p >= 0x80000000u && p < 0x81800000u; }

std::atomic<bool> s_scoped{false};
int s_kept = 0;          // readings left to a Fire pressed too early; 0: none
bool s_fire_key = false, s_act_key = false, s_fire_only = false;   // Fire (and not Interact too) and Interact of the keyboard, at the last reading
bool s_typed = false, s_kept_typed = false;   // the same Fire, and whether the one kept came from the keyboard: a pad's A stays as it was
int s_act = 0;           // readings left to an Interact pressed with a weapon up
int s_lost = 0;          // readings with the aim key held and no weapon going up
float s_speed = 1.0f;    // what has been asked of the animation of the player
float s_frame = 0;
bool s_again = false;    // the raise has started over: whatever it waits for, it gets it at its own speed
bool s_first = false;

}  // namespace

void fire_first(GuestCpu& cpu) {
    MMU& m = cpu.mmu;
    const uint32_t g = s_fire_only ? m.read32(kPG) : 0;
    if (!heap_ptr(g)) return;
    const uint32_t at = g + pg(kActionFlags), flags = m.read32(at);
    if (flags & kOffersA) m.write32(at, flags & ~kOffersA);
}

bool scoped() { return s_scoped.load(std::memory_order_relaxed); }

void pad_read(GuestCpu& cpu, input::PadState& pad) {
    MMU& m = cpu.mmu;
    const uint32_t pl = m.read32(kPPL), g = m.read32(kPG);
    if (!heap_ptr(pl) || !heap_ptr(g)) {
        s_scoped = false;
        s_kept = 0;
        s_speed = 1.0f;
        s_first = s_fire_only = false;
        return;
    }
    const bool own = m.read8(pl + kRoutine) == 0;
    const int arm = m.read8(g + pg(0x4FB0));
    const int routine = m.read8(pl + kRoutine + 1), sub = m.read8(pl + kRoutine + 2), step = m.read8(pl + kRoutine + 3);
    const bool knife = own && routine == 0x0B, gun = own && routine == 6 && ::nj_aim_gun(arm);
    const bool weapon = knife || gun, raising = weapon && sub == 0;
    const bool held = m.read32(kKey + 0x14) & kAim;
    const float frame = m.read_f32(pl + kFrame);

#ifdef NJ_DEVTOOLS
    if (NJ_ENV("NJ_MELEETEST") || NJ_ENV("NJ_DOORTEST")) {   // bits of the offered action, as they are between two readings
        static uint32_t was = 0;
        const uint32_t f = m.read32(g + pg(0x500C)) & 0x204000u;
        if (f != was) NJ_LOG << "[Melee] flags " << std::hex << f << " routine " << m.read32(pl + kRoutine) << std::dec << std::endl;
        was = f;
    }
#endif
#ifdef NJ_DEVTOOLS
    if (NJ_ENV("NJ_ZOOMLOG")) {   // the scope and the binoculars: camera at work, C stick the game reads and how close each one is (0..1)
        static uint32_t n = 0, last = 0;
        const uint32_t c = m.read32(kCamCtrl + kScope), pad4 = m.read32(GameAddr{0x80287E90});
        const uint32_t now = (pad4 & 0xFF) ^ (uint32_t)m.read8(kCamCtrl + kMode) << 8 ^ (uint32_t)m.read8(pl + 0x51F) << 16;
        if (++n % 15 == 0 || now != last)
            NJ_LOG << "[Zoom] tick " << n << " mode " << (int)m.read8(kCamCtrl + kMode) << " bino " << (int)m.read8(pl + 0x51F) << " c " << (int)(int8_t)(pad4 & 0xFF) << " scope "
                   << (heap_ptr(c) ? m.read_f32(c + 0x138) : -1.0f) << " binoculars " << (heap_ptr(c) ? m.read_f32(c + 0x124) : -1.0f) << " k " << m.read_f32(GameAddr{0x801E67D0}) << ' '
                   << m.read_f32(GameAddr{0x801E6840}) << std::endl;
        last = now;
    }
#endif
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

    const bool typed = pad.keys & kFire;
    // Fire. The game only looks at it once the weapon is up: a press during the raise stays down until then, for one shot.
    if ((m.read32(kKey + 0x1C) & kFire) && held && (raising || (own && routine <= 4 && s_lost <= 4))) { s_kept = 45; s_kept_typed = typed || s_typed; }
    if (s_kept && (--s_kept == 0 || !held || !own || (weapon ? sub >= 2 : s_lost > 4))) s_kept = 0;
    if (s_kept) pad.keys |= kFire;
    s_typed = typed;

    // With a weapon up the game gives a press of Fire to the action it offers (a kick, a door, something to take): on its pad both are the A
    // button. On the keyboard Fire has a key of its own: it is for the weapon (fire_first), and what it may still have said to the action is
    // taken back here, before the game looks. Interact does the action, as A would. The game sees a key one reading late.
    const bool act_key = pad.keys & input::lk(input::LK_A), up = own && (routine == 6 || routine == 0x0B);
    const bool fire_key = (typed || (s_kept && s_kept_typed)) && !act_key && !(pad.buttons & 0x0100);
    s_fire_only = up && (fire_key || s_fire_key);
    s_fire_key = fire_key;
    // Right after it is raised the knife does not look at the mouse yet (step 4) and fire_first has no place in the game's code: the slash
    // starts here, as the game starts it (0x800446A0).
    if (s_fire_only && fire_key && knife && sub == 1 && step == 4 && held && (m.read32(g + pg(kActionFlags)) & kOffersA) && !(m.read32(g + pg(kActionFlags) + 8) & 0x80000000u)) {
        m.write8(pl + kRoutine + 2, 2);
        m.write8(pl + kRoutine + 3, 0);
    }
    s_act = !up ? 0 : act_key && !s_act_key ? 3 : std::max(0, s_act - 1);
    s_act_key = act_key;
    const uint32_t flags = m.read32(g + pg(kActionFlags));
    if (s_act && (flags & kOffersA)) {
        m.write32(g + pg(kActionFlags), flags | kPressedA);
        s_act = 0;
    } else if (s_fire_only && (flags & kPressedA)) m.write32(g + pg(kActionFlags), flags & ~kPressedA);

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
