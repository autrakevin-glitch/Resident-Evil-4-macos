#include "perf_figures.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <mutex>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif

#include "runtime/gfx_settings.h"

namespace nj::runtime::perf {
namespace {

using Clock = std::chrono::steady_clock;

struct Shown { float gap, due; bool judged; };
constexpr int kKept = 600;   // ten seconds at 60

struct State {
    std::mutex m;   // the display and the graphics card tell their times from other threads
    Shown ring[kKept];
    int head = 0, n = 0;
    double last_at = 0;
    Clock::time_point last_seen = Clock::now();
    double gpu[2] = {};
    unsigned gpu_n[2] = {};
};
State &st() {
    static State *s = new State;   // never destroyed: those threads may still run at exit
    return *s;
}

// Host thread only.
float s_hold = 1000.0f / 30, s_due = 1000.0f / 30;
bool s_new = false;
double s_cpu = 0;
unsigned s_cpu_n = 0;
Clock::time_point s_unjudged_until;

float memory_mb() {
#if defined(__APPLE__)
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS) return (float)(info.phys_footprint / 1048576.0);
#endif
    return -1;
}

}  // namespace

double thread_ms() {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
#else
    return 0;
#endif
}

void picture_drawn(float hold, double cpu) {
    s_due = s_hold;
    s_hold = hold;
    s_new = true;
    s_cpu += cpu;
    ++s_cpu_n;
}

float take_new() {
    if (!s_new) return 0;
    s_new = false;
    return s_due;
}

void picture_shown(double at, float due) {
    if (due <= 0) return;
    State &s = st();
    std::lock_guard<std::mutex> l(s.m);
    if (at <= s.last_at) return;
    if (s.last_at > 0) {
        s.ring[s.head] = {(float)((at - s.last_at) * 1000.0), due, true};
        s.head = (s.head + 1) % kKept;
        s.n = std::min(s.n + 1, kKept);
    }
    s.last_at = at;
    s.last_seen = Clock::now();
}

void gpu_time(double ms, bool window) {
    State &s = st();
    std::lock_guard<std::mutex> l(s.m);
    s.gpu[window] += ms;
    ++s.gpu_n[window];
}

void not_judged() { s_unjudged_until = Clock::now() + std::chrono::milliseconds(500); }

const Figures &read() {
    static Figures f;
    static Clock::time_point words = {}, memory = {};
    const auto now = Clock::now();
    const bool judged = now >= s_unjudged_until;
    State &s = st();
    std::lock_guard<std::mutex> l(s.m);
    const auto back = [&](int i) -> Shown & { return s.ring[(s.head - 1 - i + kKept) % kKept]; };   // 0: the newest
    if (!judged)
        for (int i = 0; i < std::min(s.n, 2); ++i) back(i).judged = false;   // loading, menus: neither late nor on time
    f.judged = judged;
    f.mark = gfx::g_fps_target == 0 || gfx::g_fps_target > 30 ? 1000.0f / 60 : 1000.0f / 30;
    f.graph_n = std::min(s.n, kGraph);
    for (int i = 0; i < f.graph_n; ++i) f.graph[f.graph_n - 1 - i] = back(i).gap;
    if (now - words < std::chrono::milliseconds(400)) return f;   // figures that change faster cannot be read
    words = now;
    float gaps = 0, dues = 0;
    int n = 0;
    for (; n < s.n && gaps < 500.0f; ++n) gaps += back(n).gap, dues += back(n).due;
    const float idle = std::chrono::duration<float, std::milli>(now - s.last_seen).count();
    if (idle > 1000.0f || n == 0) f.fps = f.ms = 0, f.pace = 1, f.judged = false;
    else f.fps = n * 1000.0f / gaps, f.ms = gaps / n, f.pace = dues / gaps;
    int late = 0, all = 0;
    for (int i = 0; i < s.n; ++i)
        if (const Shown &p = back(i); p.judged) ++all, late += p.gap > p.due + 8.4f;   // half a refresh of a 60 Hz display
    f.on_time = all >= 30 ? 100.0f * (float)(all - late) / (float)all : -1;
    if (s.gpu_n[0] && s.gpu_n[1]) f.gpu = (float)(s.gpu[0] / s.gpu_n[0] + s.gpu[1] / s.gpu_n[1]);
    if (s_cpu_n) f.cpu = s_cpu > 0 ? (float)(s_cpu / s_cpu_n) : -1;
    for (int i : {0, 1}) s.gpu[i] = 0, s.gpu_n[i] = 0;
    s_cpu = 0, s_cpu_n = 0;
    if (now - memory > std::chrono::seconds(2)) memory = now, f.memory = memory_mb();
    return f;
}

}  // namespace nj::runtime::perf
