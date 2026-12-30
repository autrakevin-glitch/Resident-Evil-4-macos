#pragma once
// Crosshair of the port, drawn over the picture in place of the laser of the weapons (src/hle/crosshair.cpp).
#include "runtime/cpu_context.h"

namespace nj::runtime::crosshair {

bool enabled();   // F10, Crosshair

// Game's thread. The game works out the laser as usual (it also decides whether the trigger may fire), only its drawing is left out.
void laser_begin(GuestCpu& cpu);                 // cObjWep::drawLaserSight: this r3, draw r4, noCalc r5
void laser_line(uint32_t at);                    // cObjWep::getMarkerPos: where the game keeps the end of the line
void pad_read(GuestCpu& cpu);                    // each PADRead, just before the game draws what it has worked out

// The state follows the picture it belongs to: written when the copy to the screen is read in the command stream, taken when it is drawn.
void picture_read(uint64_t n);                   // reading thread: picture n ends here
void picture_taken(uint64_t n);                  // drawing thread: n becomes the current one, the current one the previous
void picture_shown(float t);                     // 0.5: the picture in between, 1: the current one

struct View {
    bool on = false;        // false: nothing to draw (scope, no player)
    bool enemy = false;     // the shot would hit an enemy
    float x = 0, y = 0;     // -1..1 in the 4:3 picture, y down
};
View view();

}  // namespace nj::runtime::crosshair
