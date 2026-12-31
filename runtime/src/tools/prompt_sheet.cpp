// PromptSheet <out.ppm> [en|es]: every key and mouse picture of input/button_prompts.cpp at its real sizes, over the colours of the game. No window.
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../launcher/i18n.h"
#include "input/button_prompts.h"

using namespace nj::runtime::input;

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    if (argc > 2) nj::runtime::i18n::init(argv[2]);
    struct Box { int b; float w, h; };
    const Box kBoxes[] = {{PbA, 32, 32}, {PbB, 36, 36}, {PbX, 24, 32}, {PbY, 36, 25}, {PbL, 59, 51}, {PbStart, 47, 23}};
    const char* keys[] = {"E", "Q", "W", "M", "8", "G", "R", "S", "LSHIFT", "SPACE", "RETURN", "TAB", "ESCAPE", "LCONTROL", "LALT", "BACKSPACE", "DELETE", "HOME", "PGUP", "UP", "F5", "KEYPAD 5", "[", "MB_LEFT", "MB_RIGHT", "MB_MIDDLE", "MB_X1", "MA_WU", "MA_WD"};
    const int n = (int)std::size(keys), S = argc > 3 ? atoi(argv[3]) : 3, W = 8 * 64 * S, H = ((n + 7) / 8 * 2 + 5) * 56 * S;
    std::vector<uint8_t> px((size_t)W * H * 4);
    for (size_t i = 0; i < px.size(); i += 4) { px[i] = 70; px[i + 1] = 62; px[i + 2] = 50; px[i + 3] = 255; }
    auto put = [&](int col, int row, const Box& b, const PromptKeys& k) {
        std::vector<uint8_t> one((size_t)(b.w * S) * (size_t)(b.h * S) * 4);
        draw_prompt(b.b, k, one.data(), (int)(b.w * S), (int)(b.h * S), 0, 0, b.w, b.h, (float)S);
        for (int y = 0; y < (int)(b.h * S); ++y)
            for (int x = 0; x < (int)(b.w * S); ++x) {
                const uint8_t* s = &one[((size_t)y * (int)(b.w * S) + x) * 4];
                uint8_t* d = &px[((size_t)(row * 56 * S + 2 * S + y) * W + col * 64 * S + 2 * S + x) * 4];
                for (int c = 0; c < 3; ++c) d[c] = (uint8_t)((s[c] * s[3] + d[c] * (255 - s[3])) / 255);
            }
    };
    for (int i = 0; i < n; ++i) {
        PromptKeys k;
        k.n = 1;
        k.src[0] = (uint16_t)source_index(parse_source(keys[i]));
        put(i % 8, i / 8 * 2, kBoxes[0], k);
        put(i % 8, i / 8 * 2 + 1, kBoxes[4], k);
    }
    const int row = (n + 7) / 8 * 2;
    const Keymap m = default_keymap();
    int col = 0;
    for (uint8_t ctx : {(uint8_t)CtxScene, (uint8_t)CtxMenu, (uint8_t)CtxCutscene, (uint8_t)0}) {
        Situation s;
        s.ctx = ctx ? ctx : (uint8_t)CtxScene;
        s.binoculars = !ctx;
        col = 0;
        const Box all[] = {{PbA, 32, 32}, {PbB, 36, 36}, {PbX, 24, 32}, {PbY, 36, 25}, {PbL, 59, 51}, {PbR, 59, 48}, {PbStick, 48, 48}, {ctx ? PbStart : PbCStick, ctx ? 47.f : 32.f, ctx ? 23.f : 32.f}};
        for (const Box& b : all) put(col++, row + (ctx == CtxScene ? 0 : ctx == CtxMenu ? 1 : ctx == CtxCutscene ? 2 : 3), b, prompt_keys(b.b, m, s));
    }
    // quick-time actions: tap A, tap B, A + B, L + R, L alone, R alone
    col = 0;
    for (uint8_t ask : {AskTapA, AskTapB, AskAB, AskLR, AskL, AskR}) {
        Situation s;
        s.ctx = CtxScene;
        s.ask = ask;
        static const Box a{PbA, 32, 32}, b{PbB, 36, 36}, l{PbL, 59, 51}, r{PbR, 59, 48};
        const bool lr = ask >= AskLR, first = ask != AskTapB && ask != AskR, second = ask != AskTapA && ask != AskL;
        if (first) put(col++, row + 4, lr ? l : a, prompt_keys(lr ? PbL : PbA, m, s));
        if (second) put(col++, row + 4, lr ? r : b, prompt_keys(lr ? PbR : PbB, m, s));
    }
    FILE* f = std::fopen(argv[1], "wb");
    if (!f) return 1;
    std::fprintf(f, "P6 %d %d 255\n", W, H);
    for (size_t i = 0; i < px.size(); i += 4) std::fwrite(&px[i], 1, 3, f);
    std::fclose(f);
    return 0;
}
