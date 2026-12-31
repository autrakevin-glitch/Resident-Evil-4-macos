#pragma once
// Which key stands for each button of the pad the game shows. The game draws a green A for "interact", for "accept" and for a button of
// a quick-time event; with a keyboard these are different keys. What each one is right now comes from the player's own bindings and from
// what the game is showing, the same data the keyboard source uses (input/keymap_state.cpp).
#include <cstdint>

#include "input/keymap_state.h"

namespace nj::runtime::input {

enum PadButton : int { PbA, PbB, PbX, PbY, PbL, PbR, PbStart, PbStick, PbCStick, PbCount };

constexpr int kMouseMove = 1000;   // not a key: moving the mouse

// Up to four keys: one for a button; up, left, down, right for the stick; in and out for the C stick. source_index() of each one.
struct PromptKeys {
    uint8_t n = 0;
    uint16_t src[4] = {};
    uint64_t packed() const { return (uint64_t)src[0] | (uint64_t)src[1] << 16 | (uint64_t)src[2] << 32 | (uint64_t)src[3] << 48; }
};

// Without state, tested by src/tools/keymap_test.cpp. n = 0: no key is assigned, the button of the pad stays.
PromptKeys prompt_keys(int button, const Keymap& m, const Situation& s);

// Host thread, every poll. `ctx`: the context that counted (Resolved::ctx).
void prompts_publish(const Keymap& m, Situation s, uint8_t ctx, uint32_t ms);

// Any thread. prompt_now: the keys for this button, or n = 0 when the buttons of the pad are to be shown.
PromptKeys prompt_now(int button);
bool prompts_are_keys();   // for the menus of the port: keys or buttons

// Drawn by us, nothing is taken from anywhere: a picture of w x h units, `scale` pixels per unit, RGBA. Added over what `out` holds.
void draw_prompt(int button, const PromptKeys& k, uint8_t* out, int stride_px, int rows, float x, float y, float w, float h, float scale);

}  // namespace nj::runtime::input
