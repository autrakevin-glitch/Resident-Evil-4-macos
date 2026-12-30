#pragma once

// "Side steps" movement (F10): left and right walk sideways instead of turning, Leon faces where the camera looks and the mouse or the
// right stick turns both. Off: the movement of the game, untouched.
//
// The game has no such steps, so its own walk, run and step back are used. The distance walked comes from the animation, which advances
// him along his matrix (MotionAddSpeed) before the walls, the floor and the enemies are checked in the same picture (cPlayer::move):
// turning that matrix for the length of the routine sends him sideways, and everything that follows works as for any other step.
// The legs are then turned towards the walk, and the waist the other way, with the means the game has for the waist.

namespace nj::runtime {
struct GuestCpu;
namespace input { struct PadState; }
}

namespace nj::runtime::side_steps {

bool enabled();
// The game reads its pad: the direction asked for becomes forward or back for the game, and is kept for the routine.
void pad_read(GuestCpu& cpu, input::PadState& pad);

}  // namespace nj::runtime::side_steps
