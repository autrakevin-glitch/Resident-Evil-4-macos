#pragma once

// Leon's own new walk (F10, with the side steps): curves drawn for this project, not taken from any game, turned into the bones he has in
// the player's own copy. This part knows nothing of the game's memory: curves in, matrices out.

namespace nj::runtime::remaster {

struct Vec {
    float x = 0, y = 0, z = 0;
};
struct Mat {   // the three axes of a bone, and its place
    Vec x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, at;
};
Vec operator+(Vec a, Vec b);
Vec operator-(Vec a, Vec b);
Vec operator*(Vec a, float k);
float dot(Vec a, Vec b);
Mat mul(const Mat& a, const Mat& b);
Mat inverse(const Mat& a);          // axes of length one
Mat blend(const Mat& a, const Mat& b, float t);

// Values of the curves at one moment, in Leon's frame: x to the left, y up, z ahead, millimetres and degrees, the ground at 0.
struct Foot {
    float x, y, z, yaw, pitch, toe, down;
};
struct Curves {
    float px, py, pz, pyaw, ppitch, proll, cyaw, cpitch, croll, hyaw, hpitch, hroll, gx, gy, gz, gyaw, gpitch, groll;
    Foot foot[2];   // right, left
};
constexpr int kChannels = sizeof(Curves) / sizeof(float);

Curves idle(float t);                          // t: 0..1, one breath
Curves walk(float direction, float phase);     // direction in radians, positive to the left; the right foot lands at phase 0
float walk_cycle(float direction);             // distance walked in one cycle
Curves mix(const Curves& a, const Curves& b, float t);

constexpr int kParts = 26;
struct Rig {
    Vec offset[kParts];   // from its parent, read from the game
    Mat left_in_right;    // the left hand as the right one sees it: how the weapon is held
};
extern const int kParent[kParts];
// Every part in Leon's frame; 6 and 12 are left alone.
void solve(const Curves& c, const Rig& rig, Mat out[kParts]);

}  // namespace nj::runtime::remaster
