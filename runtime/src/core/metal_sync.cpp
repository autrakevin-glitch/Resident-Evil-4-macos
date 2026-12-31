// The refresh of the display, for native Metal (metal_native.mm), and the swap of OpenGL.
// NJ_TIRONES=1 : releve des images en retard ([TIRON]) et du rythme ([RITMO]) avec OpenGL.
#include "gl_backend.h"

#include "runtime/env.h"
#include "runtime/log.h"

#ifndef NJ_GLES

#include <SDL.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

#if defined(__APPLE__)
#include <CoreVideo/CoreVideo.h>
#define NJ_METAL_SYNC 1
#elif defined(NJ_TEST_CV)
#include NJ_TEST_CV
#define NJ_METAL_SYNC 1
#endif

namespace nj::runtime {
namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

#ifdef NJ_METAL_SYNC
struct Ticks {
  std::mutex m;
  std::condition_variable cv;
  uint64_t count = 0;
  CVDisplayLinkRef link = nullptr;
  bool ok = false;
};
Ticks &ticks() {   // jamais detruit : le fil de l'ecran peut encore appeler a la fermeture
  static Ticks *t = new Ticks;
  return *t;
}
CVReturn on_tick(CVDisplayLinkRef, const CVTimeStamp *, const CVTimeStamp *, CVOptionFlags, CVOptionFlags *, void *) {
  Ticks &t = ticks();
  {
    std::lock_guard<std::mutex> l(t.m);
    ++t.count;
  }
  t.cv.notify_one();
  return kCVReturnSuccess;
}
bool start_ticks() {
  Ticks &t = ticks();
  static const bool started = [&t] {
    if (CVDisplayLinkCreateWithActiveCGDisplays(&t.link) != kCVReturnSuccess || !t.link) return false;
    return CVDisplayLinkSetOutputCallback(t.link, &on_tick, nullptr) == kCVReturnSuccess &&
           CVDisplayLinkStart(t.link) == kCVReturnSuccess;
  }();
  return started;
}
// Attend le prochain balayage ; au plus 50 ms (ecran en veille). Rend le nombre de balayages depuis l'appel precedent.
unsigned wait_tick() {
  static uint64_t last = 0;
  Ticks &t = ticks();
  std::unique_lock<std::mutex> l(t.m);
  const uint64_t from = t.count;
  t.cv.wait_for(l, std::chrono::milliseconds(50), [&] { return t.count != from; });
  const unsigned n = (unsigned)(t.count - last);
  last = t.count;
  return n;
}
#endif

}  // namespace

unsigned display_wait_tick() {
#ifdef NJ_METAL_SYNC
  if (start_ticks()) return wait_tick();
#endif
  return 0;
}

void gl_backend_swap(SDL_Window *window, double prepare_ms, double render_ms) {
  static const bool diag = NJ_ENV("NJ_TIRONES") != nullptr;
  const auto s = Clock::now();
  SDL_GL_SwapWindow(window);
  if (!diag) return;
  const double swap = ms_since(s);
  static Clock::time_point last = Clock::now(), report = last;
  static unsigned n = 0, bucket[3] = {}, late = 0, last_links = 0;
  static double last_link_ms = 0;
  const double dt = ms_since(last);
  last = Clock::now();
  ++n;
  const unsigned refreshes = (unsigned)(dt / 16.67 + 0.5);
  ++bucket[refreshes <= 1 ? 0 : refreshes == 2 ? 1 : 2];
  if (dt > 25.0) {
    ++late;
    NJ_PRINTF("[TIRON] dt=%.1f dibujar=%.1f preparar=%.1f mostrar=%.1f programas=%u/%.1f\n", dt, render_ms,
              prepare_ms, swap, glstat::links - last_links, glstat::link_ms - last_link_ms);
  }
  last_links = glstat::links;
  last_link_ms = glstat::link_ms;
  if (ms_since(report) >= 5000.0) {
    NJ_PRINTF("[RITMO] imagenes=%u a_tiempo=%u un_hueco=%u mas=%u tarde=%u\n", n, bucket[0], bucket[1], bucket[2], late);
    n = late = bucket[0] = bucket[1] = bucket[2] = 0;
    report = Clock::now();
  }
}

}  // namespace nj::runtime
#endif
