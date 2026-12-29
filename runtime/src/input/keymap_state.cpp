#include "input/keymap_state.h"

#include <SDL_scancode.h>

namespace nj::runtime::input {

int source_index(const Source& s) {
    switch (s.kind) {
    case Source::Key: return s.code > 0 && s.code < 512 ? s.code : -1;
    case Source::MouseButton: return s.code > 0 && s.code <= 16 ? 512 + s.code : -1;
    case Source::WheelUp: return 512 + 17;
    case Source::WheelDown: return 512 + 18;
    default: return -1;
    }
}

bool source_index_ok(const Source& s) { return source_index(s) >= 0; }

// pend: changes still to show, alternating from `on`. More than a few would make the game lag behind the hand.
void KeyStates::press(int i) {
    if (i < 0 || i >= kSourceCount || s_[i].down) return;
    s_[i].down = true;
    if (s_[i].pend < 6) ++s_[i].pend; else s_[i].pend -= 1;
}

void KeyStates::release(int i) {
    if (i < 0 || i >= kSourceCount || !s_[i].down) return;
    s_[i].down = false;
    ++s_[i].pend;
}

void KeyStates::notch(int i) {
    if (i < 0 || i >= kSourceCount || s_[i].pend >= 6) return;
    s_[i].pend += 2;
}

void KeyStates::release_all() {
    for (St& s : s_) s = St{};
}

void KeyStates::step(uint32_t next_pub, uint32_t last_read, uint32_t ms) {
    if (last_read != seen_read_) { seen_read_ = last_read; seen_ms_ = ms; }
    const bool reading = ms - seen_ms_ < 400;   // loading: the game does not look, nothing is kept for later
    for (St& s : s_) {
        if (!reading) {
            s.on = s.down;
            s.pend = 0;
            s.pub = next_pub;
        } else if (s.pend && last_read >= s.pub + (s.on && &s >= s_ + 512 + 17 ? 4u : 0u)) {   // a notch lasts a little longer: zoom is a speed
            s.on = !s.on;
            --s.pend;
            s.pub = next_pub;
        }
    }
}

Resolved Resolver::step(const Keymap& m, const KeyStates& k, const Situation& now, uint32_t next_pub, uint32_t last_read) {
    // A message only counts as a menu once it has waited for 0.2 s: the label of an offered action stays for a moment after the
    // offer is gone, and the player must not stop there.
    Situation s = now;
    if (!s.text || !text_was_) text_pub_ = next_pub;
    text_was_ = s.text;
    if (s.text && next_pub - text_pub_ >= 12) s.ctx = CtxMenu;

    if (s.ctx != ctx_) {
        for (int i = 0; i < kSourceCount; ++i) stale_[i] = ctx_ != 0 && was_[i];
        ctx_ = s.ctx;
        run_pub_ = next_pub + 18;
    }
    for (int i = 0; i < kSourceCount; ++i)
    {
        was_[i] = k.on(i);
        if (!was_[i]) stale_[i] = false;
    }

    bool on[ActCount] = {};
    bool bound[kSourceCount] = {};
    for (int a = 0; a < ActCount; ++a) {
        const Action& d = action(a);
        if (!(d.ctx & s.ctx)) continue;
        for (const Source& src : m.slot[a]) {
            const int i = source_index(src);
            if (i < 0) continue;
            bound[i] = true;
            // Run is also "cancel": coming back by itself it would answer No to the question that is just opening. It waits
            // until the scene has lasted a moment (0.3 s), and in cutscenes it needs a new press.
            const bool held = a == ActRun ? s.ctx == CtxScene && (int32_t)(next_pub - run_pub_) >= 0 : d.hold;
            on[a] = on[a] || (k.on(i) && (held || !stale_[i]));
        }
    }
    if (s.ctx == CtxMenu) {   // whatever the player assigns, the menus can be used
        const struct { int key, act; } fixed[] = {
            {SDL_SCANCODE_RETURN, ActMenuAccept}, {SDL_SCANCODE_KP_ENTER, ActMenuAccept}, {SDL_SCANCODE_ESCAPE, ActMenuBack}, {SDL_SCANCODE_UP, ActMenuUp},
            {SDL_SCANCODE_DOWN, ActMenuDown}, {SDL_SCANCODE_LEFT, ActMenuLeft}, {SDL_SCANCODE_RIGHT, ActMenuRight}};
        for (const auto& f : fixed)
            if (!bound[f.key] && k.on(f.key) && !stale_[f.key]) on[f.act] = true;
    }

    Resolved r;
    r.ctx = s.ctx;
    for (int a = 0; a < ActCount; ++a)
        if (on[a]) {
            r.keys |= action(a).keys;
            r.any = true;
        }
    r.aim = on[ActAim];
    r.knife = on[ActKnife];
    r.y = (float)(on[ActForward] || on[ActMenuUp]) - (float)(on[ActBack] || on[ActMenuDown]);
    r.x = (float)(on[ActRight] || on[ActMenuRight]) - (float)(on[ActLeft] || on[ActMenuLeft]);
    r.cy = (float)(on[ActZoomIn] || on[ActLookUp]) - (float)(on[ActZoomOut] || on[ActLookDown]);
    r.cx = (float)on[ActLookRight] - (float)on[ActLookLeft];

    if (s.qte) {   // quick-time events ask for buttons, not for actions
        if (on[ActInteract] || on[ActFire]) r.keys |= lk(LK_A);
        if (on[ActRun] || on[ActReload]) r.keys |= lk(LK_B);
        if (on[ActAim]) r.keys |= lk(LK_RB);
        if (on[ActKnife]) r.keys |= lk(LK_LB);
        if (on[ActAshley]) r.keys |= lk(LK_X);
        if (on[ActInventory]) r.keys |= lk(LK_Y);
    }
    if (s.binoculars && on[ActAim]) r.keys |= lk(LK_B) | lk(LK_CANCEL);   // the aim button puts them down

    // 180 turn (0x8013E340): the game wants BACK held and a NEW press of CANCEL. If the player is running, CANCEL is already
    // down: it is released for one reading first.
    if (on[ActQuickTurn] && !turn_was_ && !turn_ && !s.aiming) {
        turn_ = 1;
        turn_pub_ = next_pub;
    } else if (turn_ && last_read >= turn_pub_) {
        turn_ = turn_ == 1 ? 2 : 0;
        turn_pub_ = next_pub;
    }
    turn_was_ = on[ActQuickTurn];
    if (s.ctx != CtxScene) turn_ = 0;
    if (turn_) {
        r.x = r.y = 0.0f;
        r.keys &= ~(lk(LK_CANCEL) | lk(LK_RUN));
        r.keys |= lk(LK_BACK);
        if (turn_ == 2) r.keys |= lk(LK_CANCEL);
        r.any = true;
    }
    return r;
}

uint16_t gc_buttons(uint64_t keys) {
    static const struct { uint64_t keys; uint16_t bit; } t[] = {
        {lk(LK_FIRE) | lk(LK_CK) | lk(LK_A) | lk(LK_OK), 0x0100},
        {lk(LK_RUN) | lk(LK_B) | lk(LK_CANCEL), 0x0200},
        {lk(LK_ASHLEY) | lk(LK_X), 0x0400},
        {lk(LK_SSCRN) | lk(LK_Y), 0x0800},
        {lk(LK_ST) | lk(LK_OPTION) | lk(LK_EV_CANCEL), 0x1000},
        {lk(LK_MAP), 0x0010},
        {lk(LK_KAMAE) | lk(LK_RB), 0x0020},
        {lk(LK_KNIFE) | lk(LK_LB), 0x0040},
        {lk(LK_LU), 0x0008}, {lk(LK_LD) | lk(LK_BACK), 0x0004}, {lk(LK_LR), 0x0002}, {lk(LK_LL), 0x0001},
    };
    uint16_t b = 0;
    for (const auto& e : t)
        if (keys & e.keys) b |= e.bit;
    return b;
}

}  // namespace nj::runtime::input
