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
Mat angles(float yaw, float pitch, float roll);   // degrees, as in the curves

// Values of the curves at one moment, in Leon's frame: x to the left, y up, z ahead, millimetres and degrees, the ground at 0.
struct Foot {
    float x, y, z, yaw, pitch, toe, down;
};
struct Hand {   // from the chest, turned with it; `wrist` tips it from the line of the forearm, upwards when positive
    float x, y, z, wrist;
};
struct Curves {
    float px, py, pz, pyaw, ppitch, proll, cyaw, cpitch, croll, hyaw, hpitch, hroll;
    Hand hand[2];   // right, left
    Foot foot[2];   // right, left
};
constexpr int kChannels = sizeof(Curves) / sizeof(float);

Curves idle(float t);                          // t: 0..1, one breath
// direction in radians, positive to the left; the right foot lands at phase 0; run: 0 walks, 1 runs
Curves walk(float direction, float phase, float run);
float walk_cycle(float direction, float run);   // distance covered in one cycle
Curves turned(Curves c, float angle);           // the body turned by that much, radians: the chest nearly so, the head by half
Curves mix(const Curves& a, const Curves& b, float t);

constexpr int kParts = 26;
struct Rig {
    Vec offset[kParts];   // from its parent, read from the game
};
extern const int kParent[kParts];
// Both hands on a weapon: where they are and how they are turned, from the chest, and where the elbows go.
struct Hold {
    Mat hand[2];   // right, left
    Vec pole[2];
};
// Every part in Leon's frame; 6 and 12 only follow. With `hold`, the hands of the curves are not used.
void solve(const Curves& c, const Rig& rig, Mat out[kParts], const Hold* hold = nullptr);
// The leg again, from hips that have moved, to this foot; the knee goes to `pole`. The toes keep their turn on the foot.
void set_leg(Mat w[kParts], const Rig& rig, int side, const Mat& foot, const Mat& toes, Vec pole);

}  // namespace nj::runtime::remaster
