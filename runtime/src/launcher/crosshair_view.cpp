#include "crosshair_view.h"

#include <algorithm>

#include "input/crosshair.h"
#include "input/re4_context.h"
#include "input/touch_overlay.h"
#include "runtime/config.h"

namespace nj::runtime::gfx {

void crosshair_draw(ImDrawList *dl, ImVec2 c, float h, bool enemy) {
    const auto &cf = Config::get();
    static const ImU32 rgb[] = {IM_COL32(255, 255, 255, 0), IM_COL32(70, 255, 90, 0), IM_COL32(70, 235, 255, 0), IM_COL32(255, 225, 60, 0), IM_COL32(255, 60, 50, 0)};
    const float op = cf.crosshair_opacity / 100.0f;
    // On an enemy it turns red; the red one turns white instead.
    const ImU32 base = enemy ? rgb[cf.crosshair_color == 4 ? 0 : 4] : rgb[std::clamp(cf.crosshair_color, 0, 4)];
    const ImU32 ink = base | ((ImU32)(255 * op) << IM_COL32_A_SHIFT), edge = IM_COL32(0, 0, 0, (int)(170 * op));
    const float u = h / 480.0f * cf.crosshair_size / 100.0f;   // one line of the picture
    // Never thinner than a line one can see, at the smallest size or in a small window.
    const float px = h / 480.0f, w = std::max(1.7f * u, 1.3f * px), o = std::max(0.8f * u, 0.6f * px);
    if (cf.crosshair_shape == 1) {
        dl->AddCircle(c, 9.0f * u, edge, 64, w + 2 * o);
        dl->AddCircle(c, 9.0f * u, ink, 64, w);
    } else if (cf.crosshair_shape == 2) {
        const float r = std::max(2.6f * u, 1.6f * px);
        dl->AddCircleFilled(c, r + o, edge, 32);
        dl->AddCircleFilled(c, r, ink, 32);
    } else {
        const float gap = 4.5f * u, end = 11.5f * u;
        const ImVec2 box[4][2] = {{{c.x - end, c.y - w / 2}, {c.x - gap, c.y + w / 2}}, {{c.x + gap, c.y - w / 2}, {c.x + end, c.y + w / 2}},
                                  {{c.x - w / 2, c.y - end}, {c.x + w / 2, c.y - gap}}, {{c.x - w / 2, c.y + gap}, {c.x + w / 2, c.y + end}}};
        for (auto &b : box) dl->AddRectFilled(ImVec2(b[0].x - o, b[0].y - o), ImVec2(b[1].x + o, b[1].y + o), edge, o);
        for (auto &b : box) dl->AddRectFilled(b[0], b[1], ink, 0.3f * u);
    }
}

bool crosshair_place(int draw_w, int draw_h, ImVec2 display, ImVec2 &at, float &h, bool &enemy) {
    if (!crosshair::enabled() || draw_w <= 0 || draw_h <= 0) return false;
    const crosshair::View v = crosshair::view();
    if (!v.on) return false;
    const input::Re4Context c = input::re4_context_read();
    // Only while the player is in charge: not in cutscenes, movies, menus, the case, the shop, texts, button prompts of the action scenes,
    // the binoculars, the death screen or a black screen. The label of an offered action (OPEN, SAVE) is a text too, but the player goes on.
    if (!c.valid || c.mode != input::Re4Mode::Gameplay || !c.player || c.binoculars || (c.text_wait && !c.prompt) || c.death || c.title_menu ||
        c.qte != input::Re4Qte::None || c.choice_count > 0 || c.changing_room || c.fade > 0.5f)
        return false;
    const auto r = input::touch::game_rect(draw_w, draw_h);
    const float sx = display.x / draw_w, sy = display.y / draw_h;
    at = ImVec2((r.x + r.w * 0.5f * (1.0f + v.x)) * sx, (r.y + r.h * 0.5f * (1.0f + v.y)) * sy);
    h = r.h * sy;
    enemy = v.enemy;
    return true;
}

}  // namespace nj::runtime::gfx
