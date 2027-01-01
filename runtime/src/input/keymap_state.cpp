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

namespace {
int ask_action(uint8_t ask) { return ask == AskTapA || ask == AskTapB ? ActQteTap : ask == AskAB ? ActQteAB : ActQteLR; }
constexpr uint32_t kAskHold = 6;   // publications, 0.1 s
}  // namespace

// The keys of a quick-time event. One that was already down when the event began goes on with what it was doing (walking, aiming) and
// does not answer until it is pressed again. For a pair the game wants one new press while the other button is down: a key let go up to
// 0.1 s before still counts, and the answer is one press of both buttons at once.
void Resolver::step_ask(const Keymap& m, const KeyStates& k, uint8_t now, uint32_t next_pub, uint32_t last_read) {
    if (now == AskNone && ask_ != AskNone && next_pub - ask_pub_ < kAskHold) now = ask_;
    else if (now != AskNone) ask_pub_ = next_pub;
    if (now != ask_) {
        if (now == AskNone || ask_ == AskNone || ask_action(now) != ask_action(ask_)) {
            for (int i = 0; i < kSourceCount; ++i) {
                if (fresh_[i] && k.on(i)) stale_[i] = true;   // the click that dodged does not shoot
                fresh_[i] = false;
                ask_was_[i] = k.on(i);
            }
            both_ = false;
            down_pub_[0] = down_pub_[1] = next_pub - 1000;
        }
        ask_ = now;
    }
    if (ask_ == AskNone) return;
    const int act = ask_action(ask_);
    bool pressed = false;
    for (int j = 0; j < 2; ++j) {
        const int i = source_index(ask_source(m, act, j));
        if (i < 0) continue;
        if (k.on(i) && !ask_was_[i]) fresh_[i] = pressed = true;
        if (k.on(i)) down_pub_[j] = next_pub;
        else fresh_[i] = false;
    }
    for (int i = 0; i < kSourceCount; ++i) ask_was_[i] = k.on(i);
    if (both_ && last_read >= both_pub_) both_ = false;
    if (pressed && next_pub - down_pub_[0] <= kAskHold && next_pub - down_pub_[1] <= kAskHold) {
        both_ = true;
        both_pub_ = next_pub;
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
    if (bino_was_ && !s.binoculars)   // the key that put them down does nothing else until it is pressed again
        for (int i = 0; i < kSourceCount; ++i) stale_[i] = stale_[i] || was_[i];
    bino_was_ = s.binoculars;
    for (int i = 0; i < kSourceCount; ++i)
    {
        was_[i] = k.on(i);
        if (!was_[i]) stale_[i] = false;
    }

    step_ask(m, k, s.ctx == CtxMenu ? (uint8_t)AskNone : s.ask, next_pub, last_read);

    bool on[ActCount] = {};
    bool bound[kSourceCount] = {};
    for (int a = 0; a < ActCount; ++a) {
        const Action& d = action(a);
        if (!(d.ctx & s.ctx)) continue;
        for (const Source& src : m.slot[a]) {
            const int i = source_index(src);
            if (i < 0) continue;
            bound[i] = true;
            if (fresh_[i]) continue;   // it is answering a quick-time event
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

    r.ask = ask_;
    if (ask_ != AskNone) {   // only the keys of the event answer it, the ones the picture shows
        auto down = [&](int j) { const int i = source_index(ask_source(m, ask_action(ask_), j)); return i >= 0 && fresh_[i]; };
        uint64_t mine = 0, give = 0;
        switch (ask_) {
        case AskTapA: mine = lk(LK_A) | lk(LK_CK) | lk(LK_OK); if (down(0) || down(1)) give = mine; break;
        case AskTapB: mine = give = lk(LK_B); if (!down(0) && !down(1)) give = 0; break;
        case AskAB: mine = lk(LK_A) | lk(LK_B) | lk(LK_OK); if (both_) give = lk(LK_A) | lk(LK_B); break;
        case AskLR: mine = lk(LK_LB) | lk(LK_RB); if (both_) give = mine; break;
        case AskL: mine = lk(LK_LB) | lk(LK_RB); if (down(0)) give = lk(LK_LB); break;
        case AskR: mine = lk(LK_LB) | lk(LK_RB); if (down(1)) give = lk(LK_RB); break;
        }
        r.keys = (r.keys & ~mine) | give;
        r.any = r.any || give;
    } else if (s.qte) {   // the others ask for buttons, not for actions
        // While playing, an offer for another button (an order to Ashley) must not turn Fire into the A that opens doors and kicks.
        if (on[ActInteract] || (on[ActFire] && (s.ctx != CtxScene || s.mash))) r.keys |= lk(LK_A);
        if (on[ActRun] || on[ActReload]) r.keys |= lk(LK_B);
        if (on[ActAim]) r.keys |= lk(LK_RB);
        if (on[ActKnife]) r.keys |= lk(LK_LB);
        if (on[ActAshley]) r.keys |= lk(LK_X);
        if (on[ActInventory]) r.keys |= lk(LK_Y);
    }
    if (s.binoculars && on[ActPause]) r.keys &= ~lk(LK_OPTION);
    if (s.binoculars && (on[ActAim] || on[ActPause])) r.keys |= lk(LK_B) | lk(LK_CANCEL);   // the aim button and the pause one put them down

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
