#pragma once
#include <cstdint>

// From the aim key to the first shot. The game raises the weapon with an animation and only listens to the hand and to Fire at its end.
// Here the hand is followed from the first moment, a Fire pressed on the way is kept for the end, and with F10 "Aim speed-up: Fast" the
// animation itself is played faster.

namespace nj::runtime {
struct GuestCpu;
namespace input { struct PadState; }
}

namespace nj::runtime::aim_raise {

bool scoped();   // the picture is the one of a scope: the mouse goes to nj_aim_scope_mouse, whatever aims without it

void pad_read(GuestCpu& cpu, input::PadState& pad);   // game's thread, at each reading of the pad

void fire_first(GuestCpu& cpu);   // Fire of the keyboard is for the weapon, not for the action the game offers

}  // namespace nj::runtime::aim_raise

void nj_aim_scope_mouse(nj::runtime::GuestCpu& cpu, uint32_t scope);              // the hand's movement, for the camera of the scope
bool nj_aim_gun(int weapon);                                                    // hle/wii_aim.cpp: a firearm, not something to throw
void nj_aim_raise_mouse(nj::runtime::GuestCpu& cpu, bool raising, bool drop);   // the hand's movement since the last call
void nj_aim_from_view(nj::runtime::GuestCpu& cpu);   // the cameras of the game: the weapon starts from where they look
void nj_aim_shoulder_arms(nj::runtime::GuestCpu& cpu, int sub, int step);   // the camera over the shoulder: the arms go up to where it looks
