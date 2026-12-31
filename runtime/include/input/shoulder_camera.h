#pragma once
#include <cstdint>

// The camera of the crosshair (F10, Crosshair): always over the right shoulder of Leon, who stands to the left of the picture, with the
// crosshair at one fixed place, walking or aiming. The view turns with the mouse or the right stick and never comes back by itself.
// Off, or wherever the game has a camera of its own (scenes, ladders, scopes, binoculars, Ashley's parts): the camera of the game, untouched.
//
// The game works out its own camera as always; its place and direction are changed right before the matrices of the picture are made from
// them (nj_camera_projection, the call of C_MTXPerspective in the game's camera routine), so nothing the game remembers is altered.

namespace nj::runtime {
struct GuestCpu;
namespace input { struct PadState; }
}

namespace nj::runtime::shoulder {

extern int g_test_cull;   // tests: the game keeps things up to this % wider than the picture, to see what a wide picture lacks
bool supported();   // the disc of this game is the one it was made for
bool enabled();   // the crosshair is on, and this version of the game can have the camera
bool active();    // the camera is over the shoulder, or on its way there: it looks where turn() says

// Input thread: points moved by the mouse, y up.
void mouse(int dx, int dy);

// Game's thread.
void pad_read(GuestCpu& cpu, input::PadState& pad);   // before the side steps: takes the mouse and the right stick
void turn(GuestCpu& cpu, float yaw, float pitch);     // turns Leon and the view together (radians: left, up)
void turned(float yaw);                               // he has been turned by hand: the view goes with him at once
float pitch();                                        // of the view, radians, up is positive
void set_pitch(float p);
bool aiming();                                        // the weapon is up

// The hand is never quite still: where the crosshair is on the picture, -1..1 in the 4:3 picture, y down. The shot goes there.
void hand_step(GuestCpu& cpu);                        // once in a picture of the game
void hand_shot();                                     // the weapon has just fired
uint32_t pictures();                          // counts the pictures of the game
void crosshair_at(float& x, float& y);

}  // namespace nj::runtime::shoulder
