// NJ_TEST_EVENTS (NJ_DEVTOOLS): plays keys and mouse into SDL's own queue, to test the bindings and the F10 page in the real program
// without touching the machine's keyboard. "s:WHAT[,s:WHAT...]", seconds after the first scene (or after the start with
// NJ_TEST_EVENTS_START=1). WHAT, with the names of input.ini: E = short press, +E = hold, -E = let go, MA_WU / MA_WD = one notch,
// *name = picture of the window with the menu (OpenGL), saved as name.bmp, @x;y = pointer to that fraction of the window, ~dx;dy = mouse movement,
// J_A, J_B, J_L1, J_R1, J_UP, J_DOWN, J_LEFT, J_RIGHT = short press on a pad that does not exist,
// !30 = records 30 pictures of the game (.dff, for FifoReplay).
#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "input/bindings.h"
#include "input/mouse_events.h"
#include "input/mouse_turn.h"
#include "runtime/env.h"
#include "runtime/gx/fifo_record.h"
#include "runtime/log.h"

namespace nj::runtime::input {

#ifdef NJ_DEVTOOLS
// The real keyboard and mouse are ignored meanwhile: somebody using the machine must not change the test.
static thread_local bool g_ours = false;
static SDL_Window* g_win = nullptr;
static std::string g_shot;
std::string test_events_shot() { return std::exchange(g_shot, {}); }
static int SDLCALL only_ours(void*, SDL_Event* e) {
    return g_ours || !((e->type >= SDL_KEYDOWN && e->type < SDL_JOYAXISMOTION) ||
                       (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_FOCUS_LOST));
}

static int pad_button(const std::string& w) {
    static const std::pair<const char*, int> names[] = {{"J_A", SDL_CONTROLLER_BUTTON_A}, {"J_B", SDL_CONTROLLER_BUTTON_B}, {"J_L1", SDL_CONTROLLER_BUTTON_LEFTSHOULDER},
        {"J_R1", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}, {"J_UP", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"J_DOWN", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
        {"J_LEFT", SDL_CONTROLLER_BUTTON_DPAD_LEFT}, {"J_RIGHT", SDL_CONTROLLER_BUTTON_DPAD_RIGHT}};
    for (const auto& [n, b] : names) if (w == n) return b;
    return -1;
}

void test_push(const char* what, bool down) {
    if (!g_win) return;
    const Uint32 id = SDL_GetWindowID(g_win);
    const Source s = parse_source(what);
    SDL_Event e{};
    int dx = 0, dy = 0;
    if (std::sscanf(what, "~%d;%d", &dx, &dy) == 2) {
        e.type = SDL_MOUSEMOTION;
        e.motion.windowID = id;
        e.motion.xrel = dx;
        e.motion.yrel = dy;
    } else if (s.kind == Source::MouseButton) {
        e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.windowID = id;
        e.button.button = (Uint8)s.code;
        e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.button.clicks = 1;
    } else {
        e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.windowID = id;
        e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        e.key.keysym.scancode = (SDL_Scancode)s.code;
        e.key.keysym.sym = SDL_GetKeyFromScancode((SDL_Scancode)s.code);
    }
    g_ours = true;
    SDL_PushEvent(&e);
    g_ours = false;
}

void test_events_tick(SDL_Window* win) {
    if (!g_win && NJ_ENV("NJ_QTEREAL")) SDL_SetEventFilter(only_ours, nullptr);
    g_win = win;
    struct Step { double at; std::string what; };
    static std::vector<Step> steps;
    static size_t next = 0;
    static const bool on = [] {
        const char* e = NJ_ENV("NJ_TEST_EVENTS");
        if (!e) return false;
        SDL_SetEventFilter(only_ours, nullptr);
        std::stringstream in(e);
        std::string item;
        while (std::getline(in, item, ',')) {
            const size_t c = item.find(':');
            if (c == std::string::npos) continue;
            const double at = std::atof(item.substr(0, c).c_str());
            const std::string what = item.substr(c + 1);
            const Source s = parse_source(what);
            if (s.kind == Source::Key || s.kind == Source::MouseButton || pad_button(what) >= 0) {
                steps.push_back({at, "+" + what});
                steps.push_back({at + 0.08, "-" + what});
            } else {
                steps.push_back({at, what});
            }
        }
        std::stable_sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.at < b.at; });
        return true;
    }();
    if (!on || next >= steps.size()) return;
    static const bool from_start = NJ_ENV("NJ_TEST_EVENTS_START") != nullptr;
    static Uint32 t0 = 0;
    static int mx = 0, my = 0;
    if (!t0) {
        if (!from_start && !game_in_scene()) return;
        t0 = SDL_GetTicks();
    }
    const double t = (SDL_GetTicks() - t0) / 1000.0;
    const Uint32 id = SDL_GetWindowID(win);
    for (; next < steps.size() && steps[next].at <= t; ++next) {
        const std::string& w = steps[next].what;
        NJ_LOG << "[Test] " << steps[next].at << " s: " << w << " ms=" << SDL_GetTicks() << std::endl;
        if (w[0] == '*') { g_shot = w.substr(1) + ".bmp"; continue; }
        if (w[0] == '!') { gx::rec::request(std::atoi(w.c_str() + 1)); continue; }   // !30: records 30 pictures (.dff)
        SDL_Event e{};
        float a = 0, b = 0;
        if (std::sscanf(w.c_str(), "@%f;%f", &a, &b) == 2 || std::sscanf(w.c_str(), "~%f;%f", &a, &b) == 2) {
            int ww = 0, wh = 0;
            SDL_GetWindowSize(win, &ww, &wh);
            e.type = SDL_MOUSEMOTION;
            e.motion.windowID = id;
            e.motion.xrel = w[0] == '~' ? (int)a : (int)(a * ww) - mx;
            e.motion.yrel = w[0] == '~' ? (int)b : (int)(b * wh) - my;
            if (w[0] == '@') { mx = (int)(a * ww); my = (int)(b * wh); }
            e.motion.x = mx;
            e.motion.y = my;
            g_ours = true;
            SDL_PushEvent(&e);
            g_ours = false;
            continue;
        }
        const bool down = w[0] == '+', up = w[0] == '-';
        if (const int button = pad_button(down || up ? w.substr(1) : w); button >= 0) {
            static SDL_Joystick* pad = [] {
                SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
                return SDL_JoystickOpen(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0));
            }();
            if (pad) SDL_JoystickSetVirtualButton(pad, button, down ? SDL_PRESSED : SDL_RELEASED);
            continue;
        }
        const Source s = parse_source(down || up ? w.substr(1) : w);
        if (s.kind == Source::WheelUp || s.kind == Source::WheelDown) {
            e.type = SDL_MOUSEWHEEL;
            e.wheel.windowID = id;
            e.wheel.y = s.kind == Source::WheelUp ? 1 : -1;
            e.wheel.preciseY = (float)e.wheel.y;
        } else if (s.kind == Source::MouseButton) {
            e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
            e.button.windowID = id;
            e.button.button = (Uint8)s.code;
            e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
            e.button.clicks = 1;
            e.button.x = mx;
            e.button.y = my;
        } else if (s.kind == Source::Key) {
            e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
            e.key.windowID = id;
            e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
            e.key.keysym.scancode = (SDL_Scancode)s.code;
            e.key.keysym.sym = SDL_GetKeyFromScancode((SDL_Scancode)s.code);
        } else {
            continue;
        }
        g_ours = true;
        SDL_PushEvent(&e);
        g_ours = false;
    }
}
#else
void test_push(const char*, bool) {}
void test_events_tick(SDL_Window*) {}
std::string test_events_shot() { return {}; }
#endif

}  // namespace nj::runtime::input
