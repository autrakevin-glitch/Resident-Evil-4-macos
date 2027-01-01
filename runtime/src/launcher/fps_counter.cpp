#include "fps_counter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include "../core/perf_figures.h"
#include "i18n.h"
#include "runtime/config.h"

namespace nj::runtime::gfx::fps_counter {
namespace {


constexpr ImU32 kWhite = IM_COL32(245, 246, 244, 255), kGold = IM_COL32(244, 205, 120, 255), kGreen = IM_COL32(104, 226, 132, 255), kAmber = IM_COL32(255, 190, 66, 255),
                kRed = IM_COL32(255, 92, 78, 255), kPlate = IM_COL32(12, 14, 16, 205), kDim = IM_COL32(176, 182, 184, 255);

// 0: of the plain styles; then one for each menu style: the fonts of their titles.
struct Digits { const char *id, *file; int index; };
constexpr Digits kDigits[] = {{"", "Avenir Next Condensed.ttc", 0}, {"briefcase", "Supplemental/Copperplate.ttc", 0}, {"casefile", "Supplemental/AmericanTypewriter.ttc", 2},
                              {"gothic", "Supplemental/Cochin.ttc", 1}, {"glass", "Avenir Next.ttc", 2}, {"modern", "Avenir Next Condensed.ttc", 2}};
ImFont *g_digits[std::size(kDigits)] = {};

// A little of its own opacity (fade() of the menus replaces it).
ImU32 fade(ImU32 c, float k) { return (c & ~IM_COL32_A_MASK) | ((ImU32)(((c >> IM_COL32_A_SHIFT) & 255) * k) << IM_COL32_A_SHIFT); }

struct Ink {   // where and how a style draws
    ImDrawList *dl;
    float u, alpha;
    ImU32 a(ImU32 c) const { return fade(c, alpha); }
    static float width(ImFont *f, float px, const char *s) { return f->CalcTextSizeA(px, 1e9f, 0, s).x; }
    void text(ImFont *f, float px, float x, float y, ImU32 c, const char *s) const { dl->AddText(f, px, ImVec2(std::floor(x), std::floor(y)), a(c), s); }
    // Centred on the height y; align: 0 left, 1 right, 2 centre.
    void line(ImFont *f, float px, float x, float y, ImU32 c, const char *s, int align = 0) const {
        const float w = align ? width(f, px, s) : 0;
        text(f, px, x - (align == 1 ? w : align == 2 ? w * 0.5f : 0), y - px * 0.5f, c, s);
    }
    void box(ImVec2 p, ImVec2 q, ImU32 c, float r) const { dl->AddRectFilled(p, q, a(c), r); }
};
// Every digit as wide as the widest, so that the number does not shake.
float digits_width(ImFont *f, float px, const char *s) {
    const float w = Ink::width(f, px, "0");
    float x = 0;
    for (; *s; ++s) { const char one[2] = {*s, 0}; x += *s >= '0' && *s <= '9' ? w : Ink::width(f, px, one); }
    return x;
}
void digits(const Ink &k, ImFont *f, float px, float x, float y, ImU32 c, const char *s) {
    const float w = Ink::width(f, px, "0");
    for (; *s; ++s) {
        const char one[2] = {*s, 0};
        const float o = Ink::width(f, px, one), cell = *s >= '0' && *s <= '9' ? w : o;
        k.text(f, px, x + (cell - o) * 0.5f, y, c, one);
        x += cell;
    }
}

struct Words {   // the figures as they are written
    char fps[12], ms[20], on_time[12], gpu[16], cpu[16], memory[16], hz[16];
    Words(const perf::Figures &f, int rate) {
        std::snprintf(fps, sizeof fps, "%.0f", f.fps);
        std::snprintf(ms, sizeof ms, "%.1f ms", f.ms);
        if (f.on_time < 0) std::snprintf(on_time, sizeof on_time, "-"); else std::snprintf(on_time, sizeof on_time, "%.1f %%", std::floor(f.on_time * 10) / 10);   // 99.96 is not 100
        std::snprintf(gpu, sizeof gpu, "%.1f ms", f.gpu);
        std::snprintf(cpu, sizeof cpu, "%.1f ms", f.cpu);
        if (f.memory >= 1024) std::snprintf(memory, sizeof memory, "%.1f GB", f.memory / 1024); else std::snprintf(memory, sizeof memory, "%.0f MB", f.memory);
        std::snprintf(hz, sizeof hz, "%d Hz", rate);
    }
};

// Time between pictures, with the mark of what it should be: up is slower.
void graph(const Ink &k, ImVec2 p, ImVec2 q, const perf::Figures &f, ImU32 c, bool mark_text, ImFont *font) {
    const float top = f.mark * 2.6f, h = q.y - p.y, my = q.y - h * f.mark / top, dash = 3.0f * k.u;
    for (float x = p.x; x < q.x; x += dash * 2) k.dl->AddLine(ImVec2(x, my), ImVec2(std::min(x + dash, q.x), my), k.a(fade(kDim, 0.75f)), std::max(1.0f, 0.5f * k.u));
    if (mark_text) {
        char t[16];
        std::snprintf(t, sizeof t, "%.1f", f.mark);
        k.line(font, 5.4f * k.u, q.x, my - 4.2f * k.u, fade(kDim, 0.8f), t, 1);
    }
    if (f.graph_n < 2) return;
    static std::array<ImVec2, perf::kGraph> at;
    const float step = (q.x - p.x) / (perf::kGraph - 1), x0 = q.x - step * (f.graph_n - 1);
    for (int i = 0; i < f.graph_n; ++i) at[(size_t)i] = ImVec2(x0 + step * i, q.y - h * std::clamp(f.graph[i] / top, 0.02f, 1.0f));
    k.dl->AddPolyline(at.data(), f.graph_n, k.a(c), 0, std::max(1.3f, 0.9f * k.u));
}

}  // namespace

void add_fonts(ImGuiIO &io, float px) {
    static const ImWchar few[] = {' ', ' ', '-', '9', 0};
    for (size_t i = 0; i < std::size(kDigits); ++i) {
        g_digits[i] = nullptr;
#if defined(__APPLE__)
        ImFontConfig c;
        c.FontNo = kDigits[i].index;
        g_digits[i] = io.Fonts->AddFontFromFileTTF((std::string("/System/Library/Fonts/") + kDigits[i].file).c_str(), px * 2.6f, &c, few);
#endif
    }
}

float seen(const perf::Figures &f, double now) {
    if (Config::get().counter_when == 0) return 1;
    static double until = -1;
    if (f.judged && f.fps > 0 && f.pace < 0.95f) until = now + 3.0;
    return (float)std::clamp((until - now) / 0.4, 0.0, 1.0);
}

perf::Figures sample(double t) {
    perf::Figures f;
    f.mark = 1000.0f / 60;
    f.judged = true;
    f.graph_n = perf::kGraph;
    const int at = (int)(t * 20);
    float sum = 0;
    for (int i = 0; i < perf::kGraph; ++i) {
        const int n = (at + i) % 230;
        f.graph[i] = n > 200 && n < 214 && n % 3 ? f.mark * 2 : f.mark + 0.5f * std::sin(n * 1.7f);
        if (i >= perf::kGraph - 30) sum += f.graph[i];
    }
    f.ms = sum / 30, f.fps = 1000 / f.ms, f.pace = f.mark / f.ms;
    f.on_time = 99.1f, f.gpu = 6.4f, f.cpu = 5.2f, f.memory = 1740;
    return f;
}

void draw(ImDrawList *dl, ImVec2 a, ImVec2 b, float unit, const perf::Figures &f, const Look &look, const ImVec4 *keep_off) {
    const Config &cf = Config::get();
    int style = std::clamp(cf.counter_style, 0, Config::CounterStyles - 1);
    if (look.small && (style == Config::CounterGraph || style == Config::CounterPanel || style == Config::CounterGauge || style == Config::CounterBar)) style = Config::CounterPill;
    const int at = look.small ? 3 : cf.counter_place;   // the one corner that those screens leave empty
    const float u = unit * (look.small ? std::min(cf.counter_size, 120) : cf.counter_size) / 100.0f, op = cf.counter_opacity / 100.0f;
    ImFont *const plain = ImGui::GetIO().Fonts->Fonts[0];
    ImFont *const text = look.text.text ? look.text.text : plain, *const strong = look.text.strong ? look.text.strong : plain;
    ImFont *const number = g_digits[0] ? g_digits[0] : strong;
    const Words w(f, look.hz);
    const bool hz = cf.counter_hz && look.hz > 0;
    // 0 as it should, 1 a little slow, 2 slow
    const int state = !f.judged || f.fps <= 0 || f.pace >= 0.95f ? 0 : f.pace >= 0.8f ? 1 : 2;
    const ImU32 fixed[] = {0, kWhite, kGold, kGreen};
    const int chosen = std::clamp(cf.counter_color, 0, 3);
    const auto tone = [&](ImU32 good) { return chosen ? fixed[chosen] : state == 2 ? kRed : state == 1 ? kAmber : good; };
    const Ink k{dl, u, op};

    const float margin = 9.0f * unit;
    const auto place = [&](float bw, float bh) {
        const int p = at;
        ImVec2 o(p == 0 || p == 3 ? a.x + margin : p == 1 ? (a.x + b.x - bw) * 0.5f : b.x - margin - bw, p >= 3 ? b.y - margin - bh : a.y + margin);
        if (p >= 3 && keep_off && o.x < keep_off->z && o.x + bw > keep_off->x && o.y < keep_off->w && o.y + bh > keep_off->y) o.y = std::max(a.y + margin, keep_off->y - bh - 2 * unit);
        o.x = std::max(a.x, std::min(o.x, b.x - bw));
        return ImVec2(std::floor(o.x), std::floor(o.y));
    };
    const auto end = [](ImVec2 o, float bw, float bh) { return ImVec2(o.x + bw, o.y + bh); };

    switch (style) {
    case Config::CounterNumber: {
        const float px = 30 * u, nw = digits_width(number, px, w.fps), hw = hz ? Ink::width(strong, 7 * u, w.hz) : 0;
        const ImVec2 o = place(std::max(nw, hw), (hz ? 32 : 25) * u);
        const float x = at == 0 || at == 3 ? o.x : at == 1 ? o.x + (std::max(nw, hw) - nw) * 0.5f : o.x + std::max(nw, hw) - nw;
        const ImU32 shade = IM_COL32(0, 0, 0, 80);
        for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(1, 1.4f), ImVec2(0, 2.2f)}) digits(k, number, px, x + d.x * 0.8f * u, o.y - 3 * u + d.y * 0.8f * u, shade, w.fps);
        digits(k, number, px, x, o.y - 3 * u, tone(kWhite), w.fps);
        if (hz) {
            const float hx = at == 0 || at == 3 ? o.x : at == 1 ? o.x + (std::max(nw, hw) - hw) * 0.5f : o.x + std::max(nw, hw) - hw;
            k.line(strong, 7 * u, hx + 0.6f * u, o.y + 29 * u, IM_COL32(0, 0, 0, 170), w.hz);
            k.line(strong, 7 * u, hx, o.y + 28.4f * u, kWhite, w.hz);
        }
        break;
    }
    case Config::CounterPill: {
        const float px = 9.6f * u, nw = digits_width(strong, px, w.fps), lw = Ink::width(text, 8 * u, "FPS"), hw = hz ? Ink::width(text, 8 * u, w.hz) + 9 * u : 0, bh = 16 * u, bw = 18 * u + nw + 3.5f * u + lw + hw + 8 * u;
        const ImVec2 o = place(bw, bh);
        const float y = o.y + bh * 0.5f;
        k.box(o, end(o, bw, bh), kPlate, bh * 0.5f);
        dl->AddRect(o, end(o, bw, bh), k.a(IM_COL32(255, 255, 255, 30)), bh * 0.5f, 0, std::max(1.0f, 0.5f * u));
        dl->AddCircleFilled(ImVec2(o.x + 10 * u, y), 4.2f * u, k.a(fade(tone(kGreen), 0.25f)), 20);
        dl->AddCircleFilled(ImVec2(o.x + 10 * u, y), 2.5f * u, k.a(tone(kGreen)), 16);
        digits(k, strong, px, o.x + 18 * u, y - px * 0.5f, chosen ? fixed[chosen] : kWhite, w.fps);
        k.line(text, 8 * u, o.x + 21.5f * u + nw, y, kDim, "FPS");
        if (hz) {
            dl->AddLine(ImVec2(o.x + bw - 8 * u - hw + 4.5f * u, o.y + 4 * u), ImVec2(o.x + bw - 8 * u - hw + 4.5f * u, o.y + bh - 4 * u), k.a(fade(kDim, 0.5f)), std::max(1.0f, 0.5f * u));
            k.line(text, 8 * u, o.x + bw - 8 * u, y, kDim, w.hz, 1);
        }
        break;
    }
    case Config::CounterGraph:
    case Config::CounterPanel: {
        struct Row { const char *name, *value; } rows[6];
        int n = 0;
        const bool full = style == Config::CounterPanel, line = !full || cf.counter_parts[Config::PartGraph], ms = !full || cf.counter_parts[Config::PartMs];
        if (full) {
            if (cf.counter_parts[Config::PartEngine] && *look.engine) rows[n++] = {TXT("Engine"), look.engine};
            if (cf.counter_parts[Config::PartOnTime]) rows[n++] = {TXT("On time"), w.on_time};
            if (cf.counter_parts[Config::PartGpu] && f.gpu >= 0) rows[n++] = {"GPU", w.gpu};
            if (cf.counter_parts[Config::PartCpu] && f.cpu >= 0) rows[n++] = {"CPU", w.cpu};
            if (cf.counter_parts[Config::PartMemory] && f.memory >= 0) rows[n++] = {TXT("Memory"), w.memory};
            if (hz) rows[n++] = {TXT("Display"), w.hz};
        }
        const float bw = 104 * u, head = 19 * u, gh = line ? 27 * u : 0, rh = 10 * u, bh = 5 * u + head + gh + (n ? n * rh + 3 * u : 0) + (line || n ? 4 * u : 0);
        const ImVec2 o = place(bw, bh);
        k.box(o, end(o, bw, bh), kPlate, 5 * u);
        dl->AddRect(o, end(o, bw, bh), k.a(IM_COL32(255, 255, 255, 26)), 5 * u, 0, std::max(1.0f, 0.5f * u));
        const float x0 = o.x + 7 * u, x1 = o.x + bw - 7 * u, hy = o.y + 14 * u, px = 17 * u, nw = digits_width(number, px, w.fps);
        digits(k, number, px, x0, hy - px * 0.5f, tone(kWhite), w.fps);
        k.line(text, 7.2f * u, x0 + nw + 3 * u, hy + 2 * u, kDim, "FPS");
        if (ms) k.line(strong, 7.6f * u, x1, hy + 1.8f * u, kWhite, w.ms, 1);
        if (!full && hz) k.line(text, 5.4f * u, x1, hy - 6 * u, kDim, w.hz, 1);
        float y = o.y + 5 * u + head;
        if (line) graph(k, ImVec2(x0, y), ImVec2(x1, y + 25 * u), f, tone(kGreen), true, text), y += gh;
        if (n) y += 3 * u;
        for (int i = 0; i < n; ++i, y += rh) {
            float px1 = 7.2f * u;   // longer in some languages
            while (px1 > 4 * u && Ink::width(text, px1, rows[i].name) + Ink::width(strong, 7.2f * u, rows[i].value) > x1 - x0 - 4 * u) px1 *= 0.93f;
            k.line(text, px1, x0, y + rh * 0.5f, kDim, rows[i].name);
            k.line(strong, 7.2f * u, x1, y + rh * 0.5f, kWhite, rows[i].value, 1);
        }
        break;
    }
    case Config::CounterBar: {
        const float bh = 14 * u, y = a.y + bh * 0.5f, px = 7.6f * u;
        k.box(a, ImVec2(b.x, a.y + bh), kPlate, 0);
        dl->AddLine(ImVec2(a.x, a.y + bh), ImVec2(b.x, a.y + bh), k.a(IM_COL32(255, 255, 255, 30)), std::max(1.0f, 0.5f * u));
        struct Cell { const char *name, *value; } cells[6];
        int n = 0;
        if (cf.counter_parts[Config::PartGpu] && f.gpu >= 0) cells[n++] = {"GPU", w.gpu};
        if (cf.counter_parts[Config::PartCpu] && f.cpu >= 0) cells[n++] = {"CPU", w.cpu};
        if (cf.counter_parts[Config::PartMemory] && f.memory >= 0) cells[n++] = {"RAM", w.memory};
        if (cf.counter_parts[Config::PartOnTime]) cells[n++] = {TXT("On time"), w.on_time};
        if (hz) cells[n++] = {"", w.hz};
        if (cf.counter_parts[Config::PartEngine] && *look.engine) cells[n++] = {"", look.engine};
        float x = a.x + margin;
        const float nw = digits_width(strong, px * 1.15f, w.fps);
        digits(k, strong, px * 1.15f, x, y - px * 0.575f, tone(kGreen), w.fps);
        k.line(text, px, x + nw + 2.5f * u, y, kDim, "FPS");
        x += nw + 22 * u;
        if (cf.counter_parts[Config::PartMs]) k.line(strong, px, x, y, kWhite, w.ms), x += Ink::width(strong, px, "000.0 ms") + 10 * u;
        const bool line = cf.counter_parts[Config::PartGraph] && b.x - x > 150 * u;
        const float stop = b.x - margin - (line ? 84 * u : 0);
        for (int i = 0; i < n; ++i) {
            const float lw = *cells[i].name ? Ink::width(text, px, cells[i].name) + 3 * u : 0, vw = std::max(Ink::width(strong, px, cells[i].value), Ink::width(strong, px, "00.0 ms"));
            if (x + lw + vw > stop) break;   // never one over the other
            if (lw > 0) k.line(text, px, x, y, kDim, cells[i].name);
            k.line(strong, px, x + lw, y, kWhite, cells[i].value);
            x += lw + vw + 10 * u;
        }
        if (line) graph(k, ImVec2(b.x - margin - 76 * u, a.y + 2 * u), ImVec2(b.x - margin, a.y + bh - 2 * u), f, tone(kGreen), false, text);
        break;
    }
    case Config::CounterMenu: {
        ImU32 plate = IM_COL32(24, 18, 15, 225), edge = IM_COL32(122, 52, 33, 255), ink = IM_COL32(232, 220, 190, 255), dim = IM_COL32(170, 154, 130, 255), warn = kRed;
        ImFont *num = number, *small = text;
        float round = 2;
        if (look.theme) {
            const nj::rmenu::Palette p = look.theme->palette();
            plate = fade(p.panel, 0.9f), edge = p.accent, ink = p.accent, dim = p.dim, warn = p.warn;
            const std::string id = nj::rmenu::style_id(look.menu_style);
            if (id == "modern" || id == "casefile") ink = p.text;   // their accent is red, which here means slow
            if (id == "briefcase") plate = IM_COL32(44, 25, 15, 232), edge = IM_COL32(201, 160, 88, 255), ink = IM_COL32(244, 215, 150, 255);
            if (id == "glass") round = 6;
            for (size_t i = 1; i < std::size(kDigits); ++i)
                if (g_digits[i] && id == kDigits[i].id) num = g_digits[i];
            if (look.menu.text) small = look.menu.text;
        }
        const ImU32 c = chosen ? fixed[chosen] : state ? warn : ink;
        const float px = 17 * u, nw = digits_width(num, px, w.fps), lw = Ink::width(small, 7 * u, "FPS"), hw = hz ? Ink::width(small, 7 * u, w.hz) + 5 * u : 0, bh = 22 * u, bw = 9 * u + nw + 4 * u + lw + hw + 9 * u;
        const ImVec2 o = place(bw, bh), e = end(o, bw, bh);
        const float line = std::max(1.0f, 0.7f * u), y = o.y + bh * 0.5f;
        k.box(o, e, plate, round * u);
        dl->AddRect(o, e, k.a(edge), round * u, 0, line);
        dl->AddRect(ImVec2(o.x + 1.8f * u, o.y + 1.8f * u), ImVec2(e.x - 1.8f * u, e.y - 1.8f * u), k.a(fade(edge, 0.35f)), std::max(0.0f, round - 1.5f) * u, 0, line);
        digits(k, num, px, o.x + 9 * u, y - px * 0.5f, c, w.fps);
        k.line(small, 7 * u, o.x + 13 * u + nw, y + 1.6f * u, dim, "FPS");
        if (hz) k.line(small, 7 * u, e.x - 9 * u, y + 1.6f * u, dim, w.hz, 1);
        break;
    }
    case Config::CounterGauge: {
        const float r = 21 * u, bw = 2 * r, bh = 2 * r;
        const ImVec2 o = place(bw, bh), c(o.x + r, o.y + r);
        constexpr float from = 2.3562f, sweep = 4.7124f;   // three quarters of a turn, open below
        dl->AddCircleFilled(c, r, k.a(kPlate), 48);
        const float full = 1000.0f / f.mark, part = std::clamp(f.fps / full, 0.0f, 1.0f);
        dl->PathArcTo(c, r - 3.6f * u, from, from + sweep, 40);
        dl->PathStroke(k.a(IM_COL32(255, 255, 255, 36)), 0, 2.6f * u);
        if (part > 0.01f) {
            dl->PathArcTo(c, r - 3.6f * u, from, from + sweep * part, 40);
            dl->PathStroke(k.a(tone(kGreen)), 0, 2.6f * u);
        }
        for (int i = 0; i <= 6; ++i) {
            const float t = from + sweep * i / 6, cs = std::cos(t), sn = std::sin(t);
            dl->AddLine(ImVec2(c.x + cs * (r - 6.4f * u), c.y + sn * (r - 6.4f * u)), ImVec2(c.x + cs * (r - 8.0f * u), c.y + sn * (r - 8.0f * u)), k.a(fade(kWhite, 0.55f)), std::max(1.0f, 0.6f * u));
        }
        const float px = 14 * u;
        digits(k, number, px, c.x - digits_width(number, px, w.fps) * 0.5f, c.y - px * 0.58f, chosen ? fixed[chosen] : kWhite, w.fps);
        k.line(strong, 5 * u, c.x, c.y + 9.2f * u, kDim, "FPS", 2);
        if (hz) k.line(text, 4.6f * u, c.x, c.y + 15 * u, kDim, w.hz, 2);
        break;
    }
    default: {   // Classic, as it has always been; its refresh rate was always shown
        char t[48];
        if (look.hz > 0) std::snprintf(t, sizeof t, "%.1f FPS / %d Hz", f.fps, look.hz); else std::snprintf(t, sizeof t, "%.1f FPS", f.fps);
        const float px = 11.7f * u, bw = Ink::width(plain, px, t) + 8 * u, bh = px + 7 * u;
        const ImVec2 o = place(bw, bh);
        k.box(o, end(o, bw, bh), IM_COL32(11, 11, 13, 102), 2.3f * u);
        dl->AddRect(o, end(o, bw, bh), k.a(IM_COL32(107, 13, 20, 153)), 2.3f * u);
        k.text(plain, px, o.x + 4 * u, o.y + 3.5f * u, tone(IM_COL32(64, 242, 89, 255)), t);
        break;
    }
    }
}

}  // namespace nj::runtime::gfx::fps_counter
