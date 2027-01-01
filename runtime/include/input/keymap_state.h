#pragma once
// From key presses to what the game reads. No SDL window, no game memory: tested by runtime/tests/keymap_test.cpp.
#include <cstdint>

#include "input/bindings.h"

namespace nj::runtime::input {

constexpr int kSourceCount = 512 + 17 + 2;
int source_index(const Source& s);   // -1: none

// Keys, mouse buttons and wheel notches as the game will see them. The window receives events at any time and the game reads its pad
// 30 times a second: every change waits until the game has read the previous one, so a short press or a wheel notch is never lost.
class KeyStates {
 public:
    void press(int i);
    void release(int i);
    void notch(int i);       // wheel: press and release
    void release_all();
    // `next_pub`: number of the state about to be published; `last_read`: number of the last one the game read; `ms`: clock.
    void step(uint32_t next_pub, uint32_t last_read, uint32_t ms);
    bool on(int i) const { return s_[i].on; }

 private:
    struct St { bool on = false, down = false; uint8_t pend = 0; uint32_t pub = 0; };
    St s_[kSourceCount];
    uint32_t seen_read_ = 0, seen_ms_ = 0;
};

struct Situation {
    uint8_t ctx = CtxMenu;       // one Context
    bool text = false;           // a message waits for "accept" over the scene or the cutscene
    bool aiming = false, qte = false, binoculars = false;
    uint8_t ask = AskNone;       // the quick-time event that waits right now
    bool mash = false;           // `qte` asks for A again and again
};

struct Resolved {
    uint8_t ctx = CtxMenu;       // the context that counted
    uint8_t ask = AskNone;       // and the event
    uint64_t keys = 0;           // logical keys of the game
    float x = 0, y = 0;          // main stick
    float cx = 0, cy = 0;        // C stick
    bool aim = false, knife = false, any = false;
};

class Resolver {
 public:
    Resolved step(const Keymap& m, const KeyStates& k, const Situation& s, uint32_t next_pub, uint32_t last_read);

 private:
    uint8_t ctx_ = 0;
    bool stale_[kSourceCount] = {};   // held since before the last change of context: it needs a new press
    bool was_[kSourceCount] = {};     // on at the previous step
    bool text_was_ = false, bino_was_ = false;
    uint32_t text_pub_ = 0;           // since when a message waits
    uint32_t run_pub_ = 0;            // from here on a Run key held since before works again
    bool turn_was_ = false;
    int turn_ = 0;                    // quick turn: 1 releases CANCEL, 2 presses BACK + CANCEL
    uint32_t turn_pub_ = 0;
    // Quick-time events
    void step_ask(const Keymap& m, const KeyStates& k, uint8_t now, uint32_t next_pub, uint32_t last_read);
    uint8_t ask_ = AskNone;
    uint32_t ask_pub_ = 0;            // when it was last seen: the game takes the offer away for a moment in every picture
    bool fresh_[kSourceCount] = {};   // pressed since the event began: it answers the event and nothing else until it is let go
    bool ask_was_[kSourceCount] = {};
    uint32_t down_pub_[2] = {}, both_pub_ = 0;   // the pair: last time each key was down, and when the answer was given
    bool both_ = false;
};

// The GameCube buttons that turn these logical keys on, for the games without the table (another disc, native core).
uint16_t gc_buttons(uint64_t keys);

}  // namespace nj::runtime::input
