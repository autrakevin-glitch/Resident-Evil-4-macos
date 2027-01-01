// What the performance counter shows (launcher/fps_counter.h): every figure is measured while playing, none is worked out from a setting.
#pragma once

namespace nj::runtime::perf {

constexpr int kGraph = 96;

struct Figures {
    float fps = 0;          // new pictures of the game per second; the same one shown twice counts once
    float ms = 0;           // mean time between two of them
    float on_time = -1;     // % of the last pictures that came when they should; below 0: not known yet
    float gpu = -1;         // ms of the graphics card for one picture (the game's and the window's); below 0: not measured with this engine
    float cpu = -1;         // ms of processor that the drawing thread needs to prepare one
    float memory = -1;      // MB of the whole program, as in Activity Monitor
    float pace = 1;         // 1: as fast as it should go here; 0.5: half
    bool judged = false;    // false: loading, a movie... its pace says nothing
    float mark = 33.3f;     // ms that a picture lasts in the chosen mode
    float graph[kGraph] = {};   // ms between pictures, the oldest first
    int graph_n = 0;
};

// The renderer has drawn a picture of the game. `hold`: ms until the next one should come (33.3 when nothing between the two pictures of the
// game can be drawn: still screens, cuts, the 30 FPS mode). `cpu`: ms of processor that it took.
void picture_drawn(float hold, double cpu);
double thread_ms();                          // processor time of this thread
// The ms that the last picture drawn should have come after the one before; 0: already taken, the window shows the same one again.
float take_new();
void picture_shown(double at, float due);    // seconds; `at`: when it reached the display where the system says so, when it was sent elsewhere
void gpu_time(double ms, bool window);       // any thread; window: the pass over the window (menus, this counter)
void not_judged();                           // for the next half second
const Figures &read();                       // once per picture

}  // namespace nj::runtime::perf
