// MenuSheet <folder> <width> <height> [style [lang [keys]]]: pictures of the menu, of the shaders screen and of the start screen, in a window that never shows.
// keys "metal": the same shaders and start screens drawn with Metal, and a grey ramp at brightness 34, 64 and 114.
// keys: d u l r e(nter) x(esc) q(previous section) n(ext section), w(ait), and f to take a picture; the same on a pad: D U L R A B Q N; the menu is drawn a few times after each.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "input/bindings.h"
#include "../core/metal_native.h"
#include "../core/ui_gpu.h"
#include "common/gl.h"
#include "launcher/launcher.h"
#include "../launcher/menu_theme.h"
#include "runtime/config.h"
#include "runtime/gfx_settings.h"

extern "C" const unsigned long long g_nj_dol_fnv = 0;   // no translated game here
namespace gfx = nj::runtime::gfx;

static void picture(const std::string &path, int w, int h, bool shown) {
    std::vector<uint8_t> px((size_t)w * h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadBuffer(shown ? GL_FRONT : GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 24, SDL_PIXELFORMAT_RGB24);
    if (!s) return;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) ((uint8_t *)s->pixels)[(size_t)y * s->pitch + x * 3 + c] = px[((size_t)(h - 1 - y) * w + x) * 4 + c];
    SDL_SaveBMP(s, path.c_str());
    SDL_FreeSurface(s);
    std::printf("%s gl 0x%x\n", path.c_str(), (unsigned)glGetError());
}

static int metal_pictures(const std::string &dir, int w, int h) {
    namespace mn = nj::runtime::metal_native;
    SDL_Window *win = SDL_CreateWindow("MenuSheet", 0, 0, w, h, SDL_WINDOW_METAL | SDL_WINDOW_HIDDEN);
    if (!win || !mn::open(win)) return 3;
    mn::set_vsync(false);
    gfx::set_config_path((dir + "/config.toml").c_str());
    for (int i = 0; i < 4; ++i) {
        if (i == 3) mn::request_shot(dir + "/shaders.bmp");
        if (!mn::begin(0, 0, 0)) { std::printf("no drawable\n"); return 4; }
        gfx::shaders_frame(win, 212, 431);
        mn::present();
    }
    std::vector<uint8_t> ramp(256 * 16 * 4, 255);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 256; ++x)
            for (int c = 0; c < 3; ++c) ramp[(size_t)(y * 256 + x) * 4 + c] = (uint8_t)x;
    for (int b : {34, 64, 114}) {
        const float src[4] = {0, 0, 256, 16}, dst[4] = {0, 0, 256, 16};
        mn::request_shot(dir + "/ramp" + std::to_string(b) + ".bmp");
        if (!mn::begin(0, 0, 0)) return 4;
        mn::draw_movie(ramp.data(), 256, 16, src, dst, b / 64.f);
        mn::present();
    }
    setenv("NJ_START_SHOT", (dir + "/start.bmp").c_str(), 1);
    SDL_AddTimer(3500, [](Uint32, void *) -> Uint32 { SDL_Event q{}; q.type = SDL_QUIT; SDL_PushEvent(&q); return 0; }, nullptr);
    std::string a, b, c;
    nj::launcher::run(win, a, b, c);
    mn::close();
    return 0;
}

static const char kPad[] = "DULRABQN";   // d-pad, A, B, L1, R1

int main(int argc, char **argv) {
    if (argc < 4) return 1;
    const std::string dir = argv[1], lang = argc > 5 ? argv[5] : "en", keys = argc > 6 ? argv[6] : "f";
    int w = std::atoi(argv[2]), h = std::atoi(argv[3]);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) < 0) return 2;
    if (keys == "metal") {
        nj::runtime::Config::get().ui_language = lang;
        gfx::g_menu_style = nj::rmenu::style_of_id(argv[4]);
        return metal_pictures(dir, w, h);
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *win = SDL_CreateWindow("MenuSheet", 0, 0, w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!ctx || !gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress)) { std::printf("%s\n", SDL_GetError()); return 3; }
    SDL_GL_GetDrawableSize(win, &w, &h);
    nj::runtime::Config::get().ui_language = lang;
    gfx::g_menu_style = nj::rmenu::style_of_id(argc > 4 ? argv[4] : "modern");
    gfx::set_config_path((dir + "/config.toml").c_str());
    nj::runtime::input::bindings_load(dir + "/input.ini");
    const auto clear = [&] {   // stands for the game behind the menu
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, w, h);
        glEnable(GL_SCISSOR_TEST);
        for (int i = 0; i < 24; ++i) {
            glScissor(w * i / 24, 0, w / 24 + 1, h);
            glClearColor(0.25f + 0.2f * (i & 1), 0.28f + 0.012f * i, 0.22f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
    };
    // a pad that does not exist, for the capital letters
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // a hidden window never has the focus
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    SDL_Joystick *pad = SDL_JoystickOpen(SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0));
    clear();
    gfx::shaders_frame(win, 212, 431);
    picture(dir + "/shaders.bmp", w, h, false);
    gfx::menu_toggle();
    const auto frames = [&](int n) { for (int i = 0; i < n; ++i) { clear(); gfx::menu_frame(win); SDL_Delay(17); } };
    frames(3);
    int shot = 0;
    for (const char k : keys) {
        if (k == 'f') { picture(dir + "/menu" + std::to_string(shot++) + ".bmp", w, h, false); continue; }
        if (k == 'w') { frames(25); continue; }
        if (const char *at = std::strchr(kPad, k); pad && at) {
            static const int kButtons[] = {SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_LEFT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_A,
                                           SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER};
            for (int down : {1, 0}) {
                SDL_JoystickSetVirtualButton(pad, kButtons[at - kPad], (Uint8)down);
                SDL_Event e;
                while (SDL_PollEvent(&e)) if (e.type >= SDL_JOYAXISMOTION && e.type <= SDL_CONTROLLERSENSORUPDATE) gfx::menu_event(&e);
                frames(3);
            }
            continue;
        }
        const SDL_Scancode sc = k == 'd' ? SDL_SCANCODE_DOWN : k == 'u' ? SDL_SCANCODE_UP : k == 'l' ? SDL_SCANCODE_LEFT : k == 'r' ? SDL_SCANCODE_RIGHT
                                : k == 'e' ? SDL_SCANCODE_RETURN : k == 'x' ? SDL_SCANCODE_ESCAPE : k == 'q' ? SDL_SCANCODE_PAGEUP : SDL_SCANCODE_PAGEDOWN;
        SDL_Event e{};
        e.key.windowID = SDL_GetWindowID(win);
        e.key.keysym.scancode = sc;
        e.key.keysym.sym = SDL_GetKeyFromScancode(sc);
        e.type = SDL_KEYDOWN;
        gfx::menu_event(&e);
        frames(2);
        e.type = SDL_KEYUP;
        gfx::menu_event(&e);
        frames(2);
    }
    // start screen: asks for the discs (none in this profile) and is told to close after a second and a half
    SDL_AddTimer(1500, [](Uint32, void *) -> Uint32 { SDL_Event q{}; q.type = SDL_QUIT; SDL_PushEvent(&q); return 0; }, nullptr);
    std::string a, b, c;
    nj::launcher::run(win, a, b, c);
    picture(dir + "/start.bmp", w, h, true);
    return 0;
}
