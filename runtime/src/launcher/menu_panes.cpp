// The menu with its sections and settings on one screen: what the keys, the mouse and the pad do. The look is the theme's (menu_theme.h).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "menu_theme.h"

namespace nj::rmenu {
namespace {

bool pressed(ImGuiKey a, ImGuiKey b, bool repeat = true) { return ImGui::IsKeyPressed(a, repeat) || ImGui::IsKeyPressed(b, repeat); }
bool usable(const Option &o) { return !o.enabled || o.enabled(); }
bool cursor_stops(const Option &o) { return o.kind != Kind::Title; }

int place(const Option &o) {
    if (o.kind == Kind::Toggle) return o.value && *o.value ? 1 : 0;
    for (int i = 0; i < o.n; ++i)
        if (o.value && (o.values ? o.values[i] : i) == *o.value) return i;
    return 0;
}

void put(Option &o, int v, bool &changed) {
    if (!o.value || *o.value == v) return;
    *o.value = v;
    changed = true;
    if (o.on_change) o.on_change(v);
    if (o.change_fn) o.change_fn(v);
}

void take(Option &o, int i, bool &changed) {
    if (o.kind == Kind::Toggle) put(o, i, changed);
    else if (o.n > 0) put(o, o.values ? o.values[i] : i, changed);
}

void step(Option &o, int dir, bool &changed) {
    if (!usable(o)) return;
    if (o.kind == Kind::Toggle) put(o, *o.value ? 0 : 1, changed);
    else if (o.kind == Kind::Choice && o.n > 0) take(o, (place(o) + dir + o.n) % o.n, changed);
    else if (o.kind == Kind::Slider) put(o, std::clamp(*o.value + dir * o.step, o.lo, o.hi), changed);
}

void act(Option &o, int cell, bool &changed) {
    if (!usable(o)) return;
    if (o.kind == Kind::Keys) o.cell_act(cell, false);
    else if (o.kind == Kind::Action) { if (o.run_fn) o.run_fn(); else if (o.run) o.run(); }
    else step(o, +1, changed);
}

const char *label_of(const Option &o, Translate tr) { return o.label_str.empty() ? tr(o.label) : o.label_str.c_str(); }

std::string value_text(const Option &o, Translate tr) {
    if (o.text_fn) return o.text_fn();
    if (o.text) return tr(o.text());
    return o.kind == Kind::Action ? tr("Run") : "";
}

// The section next to `from` in that direction: the nearest one, those in line first. `from` when there is none.
int beside(const Layout &l, int from, int dx, int dy) {
    const Box &a = l.section[(size_t)from];
    int best = from;
    float least = 1e9f;
    for (int i = 0; i < (int)l.section.size(); ++i) {
        const Box &b = l.section[(size_t)i];
        const float along = dx ? (dx > 0 ? b.x0 - a.x1 : a.x0 - b.x1) : (dy > 0 ? b.y0 - a.y1 : a.y0 - b.y1);
        if (i == from || along < -1.0f) continue;
        const float gap = dx ? std::max({0.0f, b.y0 - a.y1, a.y0 - b.y1}) : std::max({0.0f, b.x0 - a.x1, a.x0 - b.x1});
        const float off = dx ? std::fabs(b.cy() - a.cy()) : std::fabs(b.x0 + b.x1 - a.x0 - a.x1) * 0.5f;
        const float cost = along + gap * 4.0f + off * 0.5f;
        if (cost < least) { least = cost; best = i; }
    }
    return best;
}

int slider_held = -1;
bool dragging = false, press_in_rows = false;
float drag_y = 0, drag_scroll = 0;

void preview(const Pen &p, const Skin &sk, State &st, const Option &o, const Box &b) {
    ImDrawList *dl = p.dl;
    if (b.w() < 40.0f * p.dp || b.h() < 30.0f * p.dp) return;
    if (o.table_fn) {
        const auto rows = o.table_fn();
        const float rh = std::min(15.0f * p.dp, b.h() / std::max<size_t>(1, rows.size())), px = rh * 0.6f;
        float y = b.y0;
        for (const auto &r : rows) {
            const Skin::Tex *ic = r.first == "A" ? &sk.g_a : r.first == "X" ? &sk.g_orb : r.first == "L" ? &sk.g_lr : r.first == "R" ? &sk.g_r
                                : r.first == "B" ? &sk.g_b : r.first == "Y" ? &sk.g_y : r.first == "Start" ? &sk.g_start : nullptr;
            if (ic && ic->id) {
                const float h = rh * 0.86f, w = std::min(h * ic->w / std::max(1, ic->h), b.w() * 0.3f);
                dl->AddImage(ic->id, ImVec2(b.x0, y), ImVec2(b.x0 + w, y + h));
            } else p.fit(p.f.text, px, {b.x0, y, b.x0 + b.w() * 0.33f, y + rh}, p.c.accent, p.tr(r.first.c_str()));
            p.fit(p.f.text, px, {b.x0 + b.w() * 0.36f, y, b.x1, y + rh}, p.c.text, p.tr(r.second.c_str()));
            y += rh;
        }
        return;
    }
    const bool shots = o.preview != 0 && sk.shot_before.id && sk.shot_live.id;
    if (!o.preview_fn && !shots) return;
    const float ratio = shots ? (float)sk.shot_live.h / std::max(1, sk.shot_live.w) : o.preview_h;
    const float cap = 13.0f * p.dp, w = std::min(b.w(), (b.h() - cap) / ratio), h = w * ratio;
    const ImVec2 a(b.x0 + (b.w() - w) * 0.5f, b.y0), e(a.x + w, a.y + h);
    dl->AddRectFilled(a, e, IM_COL32(0, 0, 0, 255));
    dl->PushClipRect(a, e, true);
    if (shots) {
        const float sx = a.x + w * st.split;
        dl->AddImage(sk.shot_before.id, a, ImVec2(sx, e.y), ImVec2(0, 1), ImVec2(st.split, 0));
        dl->AddImage(sk.shot_live.id, ImVec2(sx, a.y), e, ImVec2(st.split, 1), ImVec2(1, 0));
        dl->AddLine(ImVec2(sx, a.y), ImVec2(sx, e.y), p.c.on, 1.0f * p.dp);
    } else o.preview_fn(dl, a, e, p.dp);
    dl->PopClipRect();
    dl->AddRect(a, e, p.c.line, 0, 0, 0.7f * p.dp);
    const Box under{a.x, e.y + 1.5f * p.dp, e.x, e.y + cap};
    if (shots) {
        p.fit(p.f.text, 7.0f * p.dp, under, p.c.dim, p.tr("Before"));
        p.fit(p.f.text, 7.0f * p.dp, under, p.c.dim, p.tr("Now"), 1);
        const ImVec2 m = ImGui::GetIO().MousePos;
        if (ImGui::IsMouseDown(0) && Box{a.x - 4 * p.dp, a.y, e.x + 4 * p.dp, e.y}.has(m)) st.split = std::clamp((m.x - a.x) / w, 0.05f, 0.95f);
    } else if (o.preview_cap) p.fit(p.f.text, 7.0f * p.dp, under, p.c.dim, p.tr(o.preview_cap), 2);
}

}  // namespace

bool draw_panes(std::vector<Category> &secs, State &st, const Theme &th, const Fonts &f, const Skin &sk, Translate tr, ImVec2 size, float dp, bool keys, bool &quit) {
    if (secs.empty()) return false;
    ImGuiIO &io = ImGui::GetIO();
    const Pen p{ImGui::GetWindowDrawList(), f, th.palette(), tr, size, dp, (float)ImGui::GetTime()};
    const int ns = (int)secs.size();
    bool changed = false;
    st.category = std::clamp(st.category, 0, ns - 1);
    const Layout l = th.layout(p, ns);
    const ImVec2 m = io.MousePos;
    const bool moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    // st.page: -1 while the cursor is on the sections, 0 on the settings
    const auto open = [&](int i) {
        st.category = i;
        st.row = 0;
        st.cell = 0;
        st.scroll = 0;
        st.seen_row = -1;
        slider_held = -1;
    };

    // ---- sections
    const bool up = pressed(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp), down = pressed(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown);
    const bool left = pressed(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft), right = pressed(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight);
    const bool enter = pressed(ImGuiKey_Enter, ImGuiKey_GamepadFaceDown, false);
    const bool back = pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight, false);
    if (pressed(ImGuiKey_PageDown, ImGuiKey_GamepadR1, false)) open((st.category + 1) % ns);
    if (pressed(ImGuiKey_PageUp, ImGuiKey_GamepadL1, false)) open((st.category + ns - 1) % ns);
    bool entered = false;
    if (st.page < 0) {
        int to = st.category;
        if (left) to = beside(l, to, -1, 0);
        if (right) to = beside(l, to, 1, 0);
        if (up) to = beside(l, to, 0, -1);
        if (down) to = beside(l, to, 0, 1);
        const bool in = enter || (to == st.category && (right || (down && l.tabs)));
        if (to != st.category) open(to);
        else if (in) { st.page = 0; entered = true; }
        if (back) quit = true;
    } else if (back) {
        st.page = -1;
    }
    for (int i = 0; i < ns; ++i)
        if (io.MouseReleased[0] && !dragging && slider_held < 0 && l.section[i].has(m)) { open(i); st.page = -1; }

    // ---- settings
    std::vector<Option> &opts = secs[st.category].options;
    const int n = (int)opts.size();
    const float view = l.rows.h(), rh = l.row_h, max_scroll = std::max(0.0f, n * rh - view);
    st.row = std::clamp(st.row, 0, std::max(0, n - 1));
    if (n && st.page >= 0) {
        if (!entered) {
            const int from = st.row;
            if (down) do ++st.row; while (st.row < n && !cursor_stops(opts[st.row]));
            if (st.row >= n) st.row = from;
            if (up) do --st.row; while (st.row >= 0 && !cursor_stops(opts[st.row]));
            if (st.row < 0) { st.row = from; if (l.tabs) st.page = -1; else st.scroll = 0; }
        }
        while (st.row < n - 1 && !cursor_stops(opts[st.row])) ++st.row;
        Option &o = opts[st.row];
        if (!entered && o.kind == Kind::Keys) {
            if (left) st.cell = 0;
            if (right) st.cell = 1;
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || pressed(ImGuiKey_Backspace, ImGuiKey_GamepadFaceLeft, false)) o.cell_act(st.cell, true);
        } else if (!entered) {
            if (left) step(o, -1, changed);
            if (right) step(o, +1, changed);
        }
        if (enter && !entered) act(o, st.cell, changed);
    }
    if (st.row != st.seen_row) {
        const float y = st.row * rh;
        if (y - rh < st.scroll) st.scroll = y - rh;
        if (y + 2 * rh > st.scroll + view) st.scroll = y + 2 * rh - view;
        st.seen_row = st.row;
    }
    const bool in_rows = l.rows.has(m);
    if (in_rows && io.MouseWheel != 0.0f) st.scroll -= io.MouseWheel * rh * 1.5f;
    if (io.MouseClicked[0]) { press_in_rows = in_rows; dragging = false; drag_y = m.y; drag_scroll = st.scroll; }
    if (io.MouseDown[0] && press_in_rows && slider_held < 0) {
        if (std::fabs(m.y - drag_y) > 5.0f * dp && max_scroll > 0) dragging = true;
        if (dragging) st.scroll = drag_scroll - (m.y - drag_y);
    }
    const Box rail{l.rows.x1 + 3.0f * dp, l.rows.y0, l.rows.x1 + 6.0f * dp, l.rows.y1};
    if (max_scroll > 0 && io.MouseDown[0] && !press_in_rows && Box{rail.x0 - 4 * dp, rail.y0, rail.x1 + 5 * dp, rail.y1}.has(m))
        st.scroll = (m.y - rail.y0) / std::max(1.0f, rail.h()) * max_scroll;
    st.scroll = std::clamp(st.scroll, 0.0f, max_scroll);

    // ---- drawing, and the clicks on what is drawn
    th.background(p, sk.shot_before);
    th.frame(p, l, tr("Options"), tr(secs[st.category].label));
    for (int i = 0; i < ns; ++i) th.section(p, l.section[i], i, tr(secs[i].label), i == st.category, i == st.category && st.page < 0, l.section[i].has(m));
    p.dl->PushClipRect(ImVec2(l.rows.x0, l.rows.y0), ImVec2(l.rows.x1, l.rows.y1), true);
    const bool click = io.MouseReleased[0] && press_in_rows && !dragging && slider_held < 0;
    const float tx = 9.0f * dp, pad = 9.0f * dp;
    for (int i = 0; i < n; ++i) {
        const Box b{l.rows.x0, l.rows.y0 + i * rh - st.scroll, l.rows.x1, l.rows.y0 + (i + 1) * rh - st.scroll};
        if (b.y1 < l.rows.y0 || b.y0 > l.rows.y1) continue;
        Option &o = opts[i];
        if (o.kind == Kind::Title) { th.heading(p, b, tr(o.label)); continue; }
        const bool over = in_rows && b.has(m);
        if (over && moved && !io.MouseDown[0]) { st.row = st.seen_row = i; st.page = 0; }
        const bool chosen = st.page >= 0 && i == st.row, en = usable(o);
        const bool hit = click && over;
        if (hit) { st.row = st.seen_row = i; st.page = 0; }
        th.row(p, b, chosen, over);
        const std::string val = o.kind == Kind::Info || o.kind == Kind::Action ? value_text(o, tr) : std::string();
        const bool alone = o.kind == Kind::Info && val.empty();
        const float mid = b.x0 + b.w() * (alone ? 1.0f : o.kind == Kind::Info ? 0.36f : 0.5f);
        p.fit(f.text, tx, {b.x0 + pad, b.y0, mid - pad * 0.5f, b.y1}, !en ? (chosen ? p.c.dim : p.c.off) : chosen ? p.c.on : p.c.text, label_of(o, tr));
        const Box v{mid, b.y0, b.x1 - pad, b.y1};
        if (o.kind == Kind::Choice || o.kind == Kind::Toggle) {
            std::vector<const char *> names;
            if (o.kind == Kind::Toggle) names = {tr("Off"), tr("On")};
            else for (int k = 0; k < o.n; ++k) names.push_back(tr(o.names[k]));
            std::vector<Hit> hits;
            Box vb = v;
            std::function<void()> link;
            for (auto k = o.links.rbegin(); k != o.links.rend(); ++k) {   // small words after the value: move up, move down, remove
                const char *t = tr(k->first.c_str());
                const float w = p.width(f.text, t, tx * 0.8f);
                const Box lb{vb.x1 - w, b.y0, vb.x1, b.y1};
                p.fit(f.text, tx * 0.8f, lb, lb.has(m) ? p.c.on : p.c.dim, t);
                p.dl->AddLine(ImVec2(lb.x0, lb.cy() + tx * 0.6f), ImVec2(lb.x1, lb.cy() + tx * 0.6f), p.c.accent, 0.6f * dp);
                if (hit && lb.has(m)) link = k->second;
                vb.x1 = lb.x0 - 9.0f * dp;
            }
            if (!names.empty()) th.choice(p, vb, names, place(o), o.kind == Kind::Toggle, chosen, en, hits);
            if (link) link();
            else if (hit && en)
                for (const Hit &h : hits)
                    if (h.b.has(m)) {
                        if (h.what == kStepBack) step(o, -1, changed);
                        else if (h.what == kStepOn) step(o, +1, changed);
                        else take(o, h.what, changed);
                        break;
                    }
        } else if (o.kind == Kind::Slider) {
            Box track;
            const int span = std::max(1, o.hi - o.lo);
            th.slider(p, v, std::clamp((float)(*o.value - o.lo) / span, 0.0f, 1.0f), *o.value, chosen, en, track);
            if (en && in_rows && io.MouseClicked[0] && Box{track.x0 - 6 * dp, b.y0, track.x1 + 6 * dp, b.y1}.has(m)) slider_held = i;
            if (en && slider_held == i && io.MouseDown[0]) {
                const float at = std::clamp((m.x - track.x0) / std::max(1.0f, track.w()), 0.0f, 1.0f);
                put(o, std::clamp(o.lo + (int)std::lround(at * span / o.step) * o.step, o.lo, o.hi), changed);
                st.row = st.seen_row = i;
            }
        } else if (o.kind == Kind::Keys) {
            const float gap = 5.0f * dp, w = std::min((v.w() - gap) * 0.5f, 80.0f * dp);
            for (int k = 0; k < 2; ++k) {
                const float x = v.x1 - (2 - k) * w - (1 - k) * gap;
                const Box kb{x, b.y0 + 2.5f * dp, x + w, b.y1 - 2.5f * dp};
                const bool here = chosen && st.cell == k;
                p.dl->AddRectFilled(ImVec2(kb.x0, kb.y0), ImVec2(kb.x1, kb.y1), sk.panel_col, 2.0f * dp);
                p.dl->AddRect(ImVec2(kb.x0, kb.y0), ImVec2(kb.x1, kb.y1), here ? p.c.accent : p.c.line, 2.0f * dp, 0, (here ? 1.0f : 0.5f) * dp);
                const std::string raw = o.cell_fn(k);
                p.fit(f.text, tx * 0.9f, {kb.x0 + 3 * dp, kb.y0, kb.x1 - 3 * dp, kb.y1}, raw.empty() ? sk.dim_text : sk.cream_hi, raw.empty() ? "-" : raw.c_str(), 2);
                if (over && kb.has(m) && (hit || io.MouseReleased[1])) { st.row = st.seen_row = i; st.cell = k; st.page = 0; o.cell_act(k, !hit); }
            }
        } else if (!alone) {
            const bool go = o.kind == Kind::Action;
            p.fit(f.text, tx, v, !en ? p.c.off : go ? (chosen ? p.c.accent : p.c.text) : p.c.dim, val.c_str(), 1);
            if (go && hit && en) act(o, 0, changed);
        }
    }
    p.dl->PopClipRect();
    if (max_scroll > 0) {
        const float bar = std::max(12.0f * dp, rail.h() * view / (n * rh)), y = rail.y0 + (rail.h() - bar) * st.scroll / max_scroll;
        p.dl->AddRectFilled(ImVec2(rail.x0, rail.y0), ImVec2(rail.x0 + 1.5f * dp, rail.y1), p.c.line, 1.0f * dp);
        p.dl->AddRectFilled(ImVec2(rail.x0, y), ImVec2(rail.x0 + 1.5f * dp, y + bar), p.c.accent, 1.0f * dp);
    }
    if (!io.MouseDown[0]) { dragging = false; slider_held = -1; press_in_rows = false; }

    st.preview_active = false;
    if (n) {
        const Option &o = opts[st.row];
        const bool warn = o.warn && o.warn_when && o.value && o.warn_when(*o.value);
        const char *hint = o.hint ? tr(o.hint) : "", *wt = warn ? tr(o.warn) : "";
        float px = 8.4f * dp;
        const auto tall = [&] { return p.wrap(f.text, px, {}, l.hint.w(), 0, hint, false) + (warn ? p.wrap(f.text, px, {}, l.hint.w(), 0, wt, false) : 0.0f); };
        while (px > 4.0f * dp && tall() > l.hint.h()) px *= 0.95f;
        const float h = p.wrap(f.text, px, ImVec2(l.hint.x0, l.hint.y0), l.hint.w(), p.c.dim, hint);
        if (warn) p.wrap(f.text, px, ImVec2(l.hint.x0, l.hint.y0 + h), l.hint.w(), p.c.warn, wt);
        st.preview_active = o.preview != 0 && sk.shot_before.id && sk.shot_live.id;
        preview(p, sk, st, o, l.preview);
    }
    footer(p, sk, l.foot_x, l.foot_y, keys);
    return changed;
}

}  // namespace nj::rmenu
