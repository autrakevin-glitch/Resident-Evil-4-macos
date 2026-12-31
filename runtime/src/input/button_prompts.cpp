#include "input/button_prompts.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

#include "../launcher/i18n.h"
#include "input/re4_context.h"
#include "runtime/gfx_settings.h"

namespace nj::runtime::input {

namespace {

int key_of(const Keymap& m, int act) {
    for (const Source& s : m.slot[act])
        if (const int i = source_index(s); i >= 0) return i;
    return -1;
}

std::atomic<uint64_t> g_now[AskCount][PbCount];   // one set for each quick-time event: which one it is, is only known when the picture is drawn
std::atomic<uint8_t> g_count[AskCount][PbCount];

}  // namespace

PromptKeys prompt_keys(int b, const Keymap& m, const Situation& s) {
    PromptKeys out;
    auto give = [&](std::initializer_list<int> v) {
        for (int i : v) {
            if (i < 0) { out = PromptKeys{}; return; }
            out.src[out.n++] = (uint16_t)i;
        }
    };
    const bool menu = s.ctx == CtxMenu;
    if (!menu && s.ask != AskNone) {   // the keys that answer the quick-time event (Resolver::step_ask)
        const bool tap = s.ask == AskTapA || s.ask == AskTapB;
        if ((s.ask == AskTapA && b == PbA) || (s.ask == AskTapB && b == PbB)) {
            const int i = source_index(ask_source(m, ActQteTap, 0));
            give({i >= 0 ? i : source_index(ask_source(m, ActQteTap, 1))});
            return out;
        }
        if (!tap && (s.ask == AskAB ? b == PbA || b == PbB : b == PbL || b == PbR)) {
            give({source_index(ask_source(m, s.ask == AskAB ? ActQteAB : ActQteLR, b == PbB || b == PbR))});
            return out;
        }
    }
    auto act = [&](int scene, int in_menu) { give({key_of(m, menu ? in_menu : scene)}); };
    switch (b) {
    case PbA:
        act(ActInteract, ActMenuAccept);
        if (!out.n && menu) give({SDL_SCANCODE_RETURN});   // always works there (Resolver)
        break;
    case PbB:
        if (s.binoculars && !menu) give({key_of(m, ActAim)});   // puts them down
        else act(ActRun, ActMenuBack);
        if (!out.n && menu) give({SDL_SCANCODE_ESCAPE});
        break;
    case PbX: act(ActAshley, ActMenuMove); break;
    case PbY: act(ActInventory, ActMenuExamine); break;
    case PbL: act(ActKnife, ActMenuPrev); break;
    case PbR: act(ActAim, ActMenuNext); break;
    case PbStart: give({key_of(m, s.ctx == CtxCutscene ? ActSkip : ActPause)}); break;
    case PbStick:
        if (s.binoculars && !menu) give({kMouseMove});
        else if (menu) give({key_of(m, ActMenuUp), key_of(m, ActMenuLeft), key_of(m, ActMenuDown), key_of(m, ActMenuRight)});
        else give({key_of(m, ActForward), key_of(m, ActLeft), key_of(m, ActBack), key_of(m, ActRight)});
        break;
    case PbCStick:
        if (s.binoculars || s.aiming) give({key_of(m, ActZoomIn), key_of(m, ActZoomOut)});
        else if (!menu) give({kMouseMove});
        break;
    default: break;
    }
    return out;
}

static std::atomic<bool> g_keys{true};
bool prompts_are_keys() { return g_keys.load(std::memory_order_relaxed); }

void prompts_publish(const Keymap& m, Situation s, uint8_t ctx, uint32_t ms) {
    s.ctx = ctx;
    // Automatic: the last device that was used, but not back and forth: two hands on two devices would make the pictures blink.
    static bool kb = true;
    static uint32_t since = 0;
    const bool want = gfx::g_last_device == 0;
    if (want != kb && ms - since > 700) { kb = want; since = ms; }
    const int mode = gfx::g_button_prompts;
    const bool on = mode == 1 || (mode == 0 && kb);
    g_keys.store(on, std::memory_order_relaxed);
    for (int a = 0; a < AskCount; ++a) {
        s.ask = (uint8_t)a;
        for (int b = 0; b < PbCount; ++b) {
            const PromptKeys k = on ? prompt_keys(b, m, s) : PromptKeys{};
            g_count[a][b].store(0, std::memory_order_release);
            g_now[a][b].store(k.packed(), std::memory_order_release);
            g_count[a][b].store(k.n, std::memory_order_release);
        }
    }
}

PromptKeys prompt_now(int b) {
    PromptKeys k;
    if (b < 0 || b >= PbCount) return k;
    // The event is read from the game here: the first picture of the offer already has the right key, and so has the last one, which is
    // drawn when the game has taken the offer away.
    static std::atomic<uint32_t> last{0};   // ms << 3 | ask
    const uint32_t ms = SDL_GetTicks() & 0x1FFFFFFF;
    uint8_t a = re4_ask();
    if (a != AskNone) last.store(ms << 3 | a, std::memory_order_relaxed);
    else if (const uint32_t l = last.load(std::memory_order_relaxed); ms - (l >> 3) < 100) a = l & 7;
    k.n = g_count[a][b].load(std::memory_order_acquire);
    const uint64_t v = g_now[a][b].load(std::memory_order_acquire);
    for (int i = 0; i < 4; ++i) k.src[i] = (uint16_t)(v >> (16 * i));
    return k;
}

// ---------------------------------------------------------------- drawing
namespace {

struct Col { float r, g, b, a; };
constexpr Col kInk{0.09f, 0.09f, 0.10f, 1}, kBlack{0, 0, 0, 1}, kRed{0.80f, 0.13f, 0.10f, 1}, kLight{0.90f, 0.90f, 0.87f, 1}, kMid{0.66f, 0.66f, 0.64f, 1},
    kSide{0.34f, 0.34f, 0.34f, 1};

struct Pt { float x, y; };

struct Canvas {
    uint8_t* px;
    int stride, rows;
    float s;   // pixels per unit

    void blend(int x, int y, const Col& c, float cover) const {
        const float a = c.a * std::clamp(cover, 0.0f, 1.0f);
        if (a <= 0) return;
        uint8_t* p = px + ((size_t)y * stride + x) * 4;
        const float da = p[3] / 255.0f, oa = a + da * (1 - a);
        const float in[3] = {c.r, c.g, c.b};
        for (int i = 0; i < 3; ++i) p[i] = (uint8_t)std::lround(std::clamp((in[i] * a + p[i] / 255.0f * da * (1 - a)) / oa, 0.0f, 1.0f) * 255);
        p[3] = (uint8_t)std::lround(oa * 255);
    }
    template <class F> void each(float x0, float y0, float x1, float y1, F f) const {
        const int ax = std::max(0, (int)std::floor(x0 * s)), bx = std::min(stride - 1, (int)std::ceil(x1 * s)), by = std::min(rows, (int)std::ceil(y1 * s));
        for (int y = std::max(0, (int)std::floor(y0 * s)); y < by; ++y)
            for (int x = ax; x < bx; ++x) f(x, y, (x + 0.5f) / s, (y + 0.5f) / s);
    }
    static float box(float x, float y, float x0, float y0, float x1, float y1, float r) {   // distance to a rounded box, negative inside
        const float qx = std::fabs(x - (x0 + x1) / 2) - (x1 - x0) / 2 + r, qy = std::fabs(y - (y0 + y1) / 2) - (y1 - y0) / 2 + r;
        return std::min(std::max(qx, qy), 0.0f) + std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) - r;
    }
    // clip: 0 all, 1 left half, 2 right half of the box, only above `cut`
    void rbox(float x0, float y0, float x1, float y1, float r, const Col& top, const Col& bottom, int clip = 0, float cut = 1e9f) const {
        r = std::min({r, (x1 - x0) / 2, (y1 - y0) / 2});
        const float mid = (x0 + x1) / 2;
        each(x0 - 1, y0 - 1, x1 + 1, std::min(y1 + 1, cut), [&](int px_, int py, float x, float y) {
            if ((clip == 1 && x > mid) || (clip == 2 && x < mid)) return;
            const float t = std::clamp((y - y0) / (y1 - y0), 0.0f, 1.0f);
            blend(px_, py, {top.r + (bottom.r - top.r) * t, top.g + (bottom.g - top.g) * t, top.b + (bottom.b - top.b) * t, top.a}, 0.5f - box(x, y, x0, y0, x1, y1, r) * s);
        });
    }
    void line(const Pt* p, int n, float w, const Col& c) const {   // one shape: the joints are not darker
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = 0; i < n; ++i) { x0 = std::min(x0, p[i].x); x1 = std::max(x1, p[i].x); y0 = std::min(y0, p[i].y); y1 = std::max(y1, p[i].y); }
        each(x0 - w, y0 - w, x1 + w, y1 + w, [&](int px_, int py, float x, float y) {
            float d = 1e9f;
            for (int i = 0; i + 1 < std::max(n, 2); ++i) {
                const Pt a = p[i], b = p[std::min(i + 1, n - 1)];
                const float vx = b.x - a.x, vy = b.y - a.y, l = vx * vx + vy * vy;
                const float t = l > 0 ? std::clamp(((x - a.x) * vx + (y - a.y) * vy) / l, 0.0f, 1.0f) : 0.0f;
                d = std::min(d, std::hypot(x - a.x - vx * t, y - a.y - vy * t));
            }
            blend(px_, py, c, 0.5f + (w / 2 - d) * s);
        });
    }
    void triangle(float cx, float cy, float r, int dir, const Col& c) const {   // 0 up, 1 left, 2 down, 3 right
        static const float dx[] = {0, -1, 0, 1}, dy[] = {-1, 0, 1, 0};
        const float ux = dx[dir], uy = dy[dir];
        each(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1, [&](int px_, int py, float x, float y) {
            const float a = (x - cx) * ux + (y - cy) * uy, b = std::fabs((x - cx) * uy + (y - cy) * ux);
            blend(px_, py, c, 0.5f - std::max(-a - r * 0.6f, (a + b * 1.0f - r * 0.6f) * 0.707f) * s);
        });
    }
};

// Our own letters: strokes on a grid of 8 x 12, x as 0-8 and y as 0-9, a, b, c; a space lifts the pen.
const char* glyph(char32_t c) {
    switch (c) {
    case 'A': return "0c408c 1878";
    case 'B': return "000c5c7b8a88775606 000050727456";
    case 'C': return "826020020a2c6c8a";
    case 'D': return "000c5c8a825000";
    case 'E': return "80000c8c 0666";
    case 'F': return "80000c 0666";
    case 'G': return "826020020a2c6c8a8757";
    case 'H': return "000c 808c 0686";
    case 'I': return "404c 2060 2c6c";
    case 'J': return "808a6c2c0a08";
    case 'K': return "000c 8007 358c";
    case 'L': return "000c8c";
    case 'M': return "0c0047808c";
    case 'N': return "0c008c80";
    case 'O': case '0': return "20020a2c6c8a826020";
    case 'P': return "0c00608284 846707";
    case 'Q': return "20020a2c6c8a826020 588c";
    case 'R': return "0c00608284 846707 478c";
    case 'S': return "8160200204266688 888a6c2c0b";
    case 'T': return "0080 404c";
    case 'U': return "000a2c6c8a80";
    case 'V': return "004c80";
    case 'W': return "002c456c80";
    case 'X': return "008c 800c";
    case 'Y': return "004680 464c";
    case 'Z': return "00800c8c";
    case '1': return "12404c 1c7c";
    case '2': return "02206082840c8c";
    case '3': return "012060828466 3666888a6c2c0b";
    case '4': return "6c600888";
    case '5': return "8000056587 878a6c2c0b";
    case '6': return "7030030a2c6c8a87652507";
    case '7': return "00803c";
    case '8': return "602002042666848260 26080a2c6c8a8866";
    case '9': return "1c5c898260200205276785";
    case '-': return "1676";
    case '=': return "1474 1878";
    case '+': return "1676 4349";
    case '[': return "60202c6c";
    case ']': return "20606c2c";
    case ';': return "4343 494b2c";
    case ':': return "4343 4949";
    case '\'': return "4044";
    case ',': return "4a4b3c";
    case '.': return "4b4c";
    case '/': return "0c80";
    case '\\': return "008c";
    case '`': return "2042";
    case '<': return "71167b";
    case '>': return "11761b";
    case '*': return "1373 1973 1379";
    // signs of the wide keys
    case 1: return "400727 272c6c67 678740";      // shift
    case 2: return "828808 35083b";               // enter
    case 3: return "060a8a86";                    // space
    case 4: return "0676 437649 8389";            // tab
    case 5: return "4c40 044084";                 // up
    case 6: return "8606 41064b";                 // left
    case 7: return "404c 084c88";                 // down
    case 8: return "0686 41864b";                 // right
    default: return nullptr;
    }
}

std::u32string utf8(const char* p) {
    std::u32string out;
    while (*p) {
        const uint8_t c = (uint8_t)*p++;
        if (c < 0x80) { out += (char32_t)c; continue; }
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
        char32_t v = c & (0x3F >> n);
        while (n-- && *p) v = v << 6 | ((uint8_t)*p++ & 0x3F);
        out += v;
    }
    for (char32_t& c : out) {
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= 0xE0 && c <= 0xFE && c != 0xF7) c -= 32;
    }
    return out;
}

// Letter with its mark: 0xD1 -> N ~
struct Marked { char32_t code; char base; const char* mark; };
const Marked kMarked[] = {{0xD1, 'N', "01206180"}, {0xC1, 'A', "3260"}, {0xC9, 'E', "3260"}, {0xCD, 'I', "3260"}, {0xD3, 'O', "3260"}, {0xDA, 'U', "3260"},
                          {0xC4, 'A', "2121 6161"}, {0xD6, 'O', "2121 6161"}, {0xDC, 'U', "2121 6161"}, {0xC0, 'A', "2052"}, {0xC8, 'E', "2052"}, {0xD9, 'U', "2052"}};

bool have_glyph(char32_t c) {
    if (glyph(c) || c == 0xC7 || c == ' ') return true;
    for (const auto& m : kMarked) if (m.code == c) return true;
    return false;
}

void strokes(const Canvas& cv, const char* g, float x, float y, float w, float h, float pen, const Col& c) {
    Pt p[24];
    int n = 0;
    auto val = [](char ch) { return ch >= 'a' ? ch - 'a' + 10 : ch - '0'; };
    for (;; ) {
        if (*g == ' ' || !*g) {
            if (n) cv.line(p, n, pen, c);
            n = 0;
            if (!*g) return;
            ++g;
            continue;
        }
        if (!g[1] || g[1] == ' ') { ++g; continue; }
        if (n < 24) p[n++] = {x + val(g[0]) / 8.0f * w, y + val(g[1]) / 12.0f * h};
        g += 2;
    }
}

void letter(const Canvas& cv, char32_t c, float x, float y, float w, float h, float pen, const Col& col) {
    if (const char* g = glyph(c)) { strokes(cv, g, x, y, w, h, pen, col); return; }
    if (c == 0xC7) {
        strokes(cv, glyph('C'), x, y, w, h * 0.86f, pen, col);
        strokes(cv, "4a4c3c", x, y, w, h, pen, col);
        return;
    }
    for (const auto& m : kMarked)
        if (m.code == c) {
            strokes(cv, glyph((unsigned char)m.base), x, y + h * 0.28f, w, h * 0.72f, pen, col);
            strokes(cv, m.mark, x, y - h * 0.04f, w, h, pen, col);
        }
}

struct Label { int sign = 0; std::u32string text; };

#define N_(s) s
Label label_of(int i) {
    static const struct { int code, sign; const char* text; } kNamed[] = {
        {SDL_SCANCODE_SPACE, 3, N_("SPACE")}, {SDL_SCANCODE_LSHIFT, 1, N_("SHIFT")}, {SDL_SCANCODE_RSHIFT, 1, N_("SHIFT")}, {SDL_SCANCODE_RETURN, 2, N_("ENTER")},
        {SDL_SCANCODE_KP_ENTER, 2, N_("ENTER")}, {SDL_SCANCODE_TAB, 4, "TAB"}, {SDL_SCANCODE_ESCAPE, 0, "ESC"}, {SDL_SCANCODE_LCTRL, 0, "CTRL"},
        {SDL_SCANCODE_RCTRL, 0, "CTRL"}, {SDL_SCANCODE_LALT, 0, "ALT"}, {SDL_SCANCODE_RALT, 0, "ALT"}, {SDL_SCANCODE_CAPSLOCK, 1, N_("CAPS")},
        {SDL_SCANCODE_BACKSPACE, 6, nullptr}, {SDL_SCANCODE_DELETE, 0, N_("DEL")}, {SDL_SCANCODE_INSERT, 0, "INS"}, {SDL_SCANCODE_HOME, 0, N_("HOME")},
        {SDL_SCANCODE_END, 0, N_("END")}, {SDL_SCANCODE_PAGEUP, 5, N_("PAGE")}, {SDL_SCANCODE_PAGEDOWN, 7, N_("PAGE")}, {SDL_SCANCODE_UP, 5, nullptr},
        {SDL_SCANCODE_LEFT, 6, nullptr}, {SDL_SCANCODE_DOWN, 7, nullptr}, {SDL_SCANCODE_RIGHT, 8, nullptr}};
    Label l;
    for (const auto& n : kNamed)
        if (n.code == i) {
            l.sign = n.sign;
            if (n.text) l.text = utf8(i18n::tr(n.text));
            return l;
        }
    auto clean = [](const char* n) {
        std::u32string t = utf8(n ? n : "");
        if (t.rfind(U"KEYPAD ", 0) == 0) t = U"N" + t.substr(7);
        for (char32_t c : t) if (!have_glyph(c)) return std::u32string();
        return t;
    };
    l.text = clean(SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)i)));   // the letter printed on the player's own keyboard
    if (l.text.empty()) l.text = clean(SDL_GetScancodeName((SDL_Scancode)i));
    if (l.text.empty()) l.text = U"?";
    return l;
}

void text(const Canvas& cv, const std::u32string& t, float cx, float y, float h, float room) {
    const float n = (float)t.size(), gap = 0.42f;   // of a letter
    const float w = std::min(h * 0.62f, room / (n + gap * (n - 1)));
    const float pen = std::min({h * 0.17f, w * 0.30f, 2.6f});
    float x = cx - w * (n + gap * (n - 1)) / 2;
    for (char32_t c : t) {
        letter(cv, c, x, y, w, h, pen, kInk);
        x += w * (1 + gap);
    }
}

void key_cap(const Canvas& cv, int src, float x, float y, float w, float h) {
    const Label l = label_of(src);
    const bool wide = l.text.size() > 2, both = l.sign && !l.text.empty();
    float cw = w, ch = h;
    if (!wide) cw = ch = std::min(w, h);
    else ch = std::min(h, both ? w : w * 0.8f);
    ch = std::min(ch, wide ? 34.0f : 40.0f);
    if (!wide) cw = ch;
    x += (w - cw) / 2;
    y += (h - ch) / 2;
    const float o = std::clamp(ch * 0.045f, 0.7f, 1.5f), r = std::min(cw, ch) * 0.20f, lip = ch * 0.13f;
    cv.rbox(x, y, x + cw, y + ch, r, kBlack, kBlack);
    cv.rbox(x + o, y + o, x + cw - o, y + ch - o, r - o * 0.6f, kMid, kSide);
    const float fx0 = x + o + ch * 0.055f, fx1 = x + cw - o - ch * 0.055f, fy0 = y + o + ch * 0.03f, fy1 = y + ch - o - lip;
    cv.rbox(fx0, fy0, fx1, fy1, r * 0.8f, kLight, {0.76f, 0.76f, 0.73f, 1});
    const float fw = fx1 - fx0, fh = fy1 - fy0, cx = (fx0 + fx1) / 2, pad = fh * 0.10f, room = fw - 2 * std::max(pad, 1.2f);
    if (both) {
        const float sh = fh * 0.40f, th = fh * 0.36f;
        const float sw = l.sign == 3 ? sh * 1.7f : sh * 0.9f;
        letter(cv, (char32_t)l.sign, cx - sw / 2, fy0 + fh * 0.08f, sw, sh, sh * 0.15f, kInk);
        text(cv, l.text, cx, fy0 + fh * 0.565f, th, room);
    } else if (l.sign) {
        const float sh = fh * 0.62f;
        letter(cv, (char32_t)l.sign, cx - sh / 2, fy0 + (fh - sh) / 2, sh, sh, sh * 0.15f, kInk);
    } else {
        const float th = wide ? std::min(fh * 0.60f, room / l.text.size() * 1.75f) : fh * 0.66f;
        text(cv, l.text, cx, fy0 + (fh - th) / 2, th, room);
    }
}

// what: 1 left, 2 wheel click, 3 right, 4 and more: side buttons; -1 wheel up, -2 wheel down, -3 both, -4 moving
void mouse(const Canvas& cv, int what, float x, float y, float w, float h) {
    const float margin = what == -4 ? 0.20f : 0.0f;
    const float mh = std::min(h * (1 - 2 * margin), w * (1 - 2 * margin) * 1.45f), mw = mh * 0.69f;
    const float cx = x + w / 2, cy = y + h / 2, x0 = cx - mw / 2, y0 = cy - mh / 2, x1 = cx + mw / 2, y1 = cy + mh / 2;
    const float o = std::clamp(mh * 0.04f, 0.7f, 1.5f), r = mw * 0.47f, cut = y0 + mh * 0.42f;
    cv.rbox(x0, y0, x1, y1, r, kBlack, kBlack);
    cv.rbox(x0 + o, y0 + o, x1 - o, y1 - o, r - o, kLight, {0.62f, 0.62f, 0.60f, 1});
    if (what == 1) cv.rbox(x0 + o, y0 + o, x1 - o, y1 - o, r - o, kRed, {0.55f, 0.06f, 0.05f, 1}, 1, cut);
    if (what == 3) cv.rbox(x0 + o, y0 + o, x1 - o, y1 - o, r - o, kRed, {0.55f, 0.06f, 0.05f, 1}, 2, cut);
    const float pen = std::max(0.7f, mh * 0.035f);
    const Pt across[] = {{x0 + o, cut}, {x1 - o, cut}}, down[] = {{cx, y0 + o}, {cx, cut}};
    cv.line(across, 2, pen, kInk);
    cv.line(down, 2, pen, kInk);
    const bool wheel = what == 2 || (what <= -1 && what >= -3);
    const float ww = mw * (wheel ? 0.15f : 0.10f), wy = y0 + mh * 0.235f, wh = mh * (wheel ? 0.13f : 0.10f);
    cv.rbox(cx - ww - pen, wy - wh - pen, cx + ww + pen, wy + wh + pen, ww + pen, kInk, kInk);
    cv.rbox(cx - ww, wy - wh, cx + ww, wy + wh, ww, wheel ? kRed : kMid, wheel ? kRed : kMid);
    if (what <= -1 && what >= -3) {
        const float ty = y0 + mh * 0.70f, tr = mw * 0.27f;
        if (what == -3) { cv.triangle(cx, ty - tr * 0.62f, tr * 0.8f, 0, kRed); cv.triangle(cx, ty + tr * 0.62f, tr * 0.8f, 2, kRed); }
        else cv.triangle(cx, ty, tr * 1.1f, what == -1 ? 0 : 2, kRed);
    }
    if (what >= 4) text(cv, utf8(std::to_string(what).c_str()), cx, y0 + mh * 0.52f, mh * 0.32f, mw * 0.7f);
    if (what == -4) {
        const float tr = std::min(w, h) * 0.13f, dx = mw / 2 + tr * 0.9f, dy = mh / 2 + tr * 0.7f;
        const float px[] = {0, -dx, 0, dx}, py[] = {-dy, 0, dy, 0};
        for (int d = 0; d < 4; ++d) { cv.triangle(cx + px[d], cy + py[d], tr * 1.35f, d, kBlack); cv.triangle(cx + px[d], cy + py[d], tr, d, kLight); }
    }
}

void one(const Canvas& cv, int src, float x, float y, float w, float h) {
    if (src == kMouseMove) mouse(cv, -4, x, y, w, h);
    else if (src == 512 + 17) mouse(cv, -1, x, y, w, h);
    else if (src == 512 + 18) mouse(cv, -2, x, y, w, h);
    else if (src > 512) mouse(cv, src - 512, x, y, w, h);
    else key_cap(cv, src, x, y, w, h);
}

}  // namespace

void draw_prompt(int button, const PromptKeys& k, uint8_t* out, int stride, int rows, float x, float y, float w, float h, float scale) {
    const Canvas cv{out, stride, rows, scale};
    if (k.n == 1) one(cv, k.src[0], x, y, w, h);
    else if (k.n == 2) {
        const int a = k.src[0], b = k.src[1];
        if (a == 512 + 17 && b == 512 + 18) mouse(cv, -3, x, y, w, h);
        else { one(cv, a, x, y, w / 2, h); one(cv, b, x + w / 2, y, w / 2, h); }   // in, out
    } else if (k.n == 4) {   // the cross of keys
        const float c = std::min(w / 3, h / 2), x0 = x + (w - 3 * c) / 2, y0 = y + (h - 2 * c) / 2;
        one(cv, k.src[0], x0 + c, y0, c, c);
        for (int i = 1; i < 4; ++i) one(cv, k.src[i], x0 + (i - 1) * c, y0 + c, c, c);
    }
}

}  // namespace nj::runtime::input
