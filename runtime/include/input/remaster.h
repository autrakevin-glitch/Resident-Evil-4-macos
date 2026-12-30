#pragma once

#include <cstdint>

// "Animations: Remaster (test)" (F10, with the side steps): Leon stands, walks and runs with our own animation (input/remaster_pose.h). Where he
// is, what he hits and how fast he goes stay the game's; so do aiming, reloading and everything else, reached by a short blend.

namespace nj::runtime {
class MMU;
}

namespace nj::runtime::remaster {

// Once in a picture, after his own routine. `free`: he only stands, walks or runs, under the player's control.
void picture(MMU& m, uint32_t pl, bool free);
// The routine did not run: something else moves him.
void lost();
// Right before the game makes the matrices of the parts from their local ones.
void put(MMU& m, uint32_t pl);
// He stands and walks with it at this moment: the turned hips of the other side steps are not wanted.
bool active();

}  // namespace nj::runtime::remaster
