// Native Metal output: see metal_native.h. Compiled with ARC.
#include "metal_native.h"
#include "gl_backend.h"
#include "metal_internal.h"
#include "perf_figures.h"

#include "runtime/config.h"
#include "runtime/env.h"
#include "runtime/gx/frame_renderer.h"
#include "runtime/log.h"

#include "imgui.h"

#include <SDL.h>
#include <SDL_metal.h>

#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

namespace nj::runtime::metal_native {
namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

constexpr int kInFlight = 3;                          // pictures the GPU may still be working on
constexpr MTLPixelFormat kLayerFormat = MTLPixelFormatBGRA8Unorm;   // same bytes as OpenGL's window: no sRGB conversion

// Per picture memory, written by the CPU and read by the GPU: a slot is used again only once the GPU is done with it.
struct Slot {
  id<MTLBuffer> buf = nil;
  size_t used = 0;
};

struct State {
  SDL_MetalView view = nullptr;
  CAMetalLayer *layer = nil;
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> queue = nil;
  id<MTLRenderPipelineState> ui_pipeline = nil;
  id<MTLSamplerState> ui_sampler = nil;
  id<MTLRenderPipelineState> game_pipeline = nil;
  dispatch_semaphore_t free_slots = nullptr;
  Slot slots[kInFlight];
  int slot = 0;
  bool vsync = true, metal4 = false;
  std::string name;
  // the picture being drawn
  id<CAMetalDrawable> drawable = nil;
  id<MTLCommandBuffer> commands = nil;
  id<MTLRenderCommandEncoder> encoder = nil;
  std::string shot;
};
State *s = nullptr;   // never destroyed at exit: completion handlers may still run

// What the display did with our pictures, every 5 seconds ([METAL-N]).
struct Pace {
  std::mutex m;
  double last_shown = 0;
  std::vector<double> gaps;      // ms between two pictures on the screen
  double gpu_ms = 0;
  unsigned gpu_n = 0, dropped = 0, errors = 0;
  double refresh_ms = 1000.0 / 60.0;
};
Pace &pace() {
  static Pace *p = new Pace;
  return *p;
}
unsigned s_presented = 0, s_no_drawable = 0;
double s_wait_ms = 0;
Clock::time_point s_report = Clock::now();

void on_shown(CFTimeInterval at) {
  Pace &p = pace();
  std::lock_guard<std::mutex> l(p.m);
  if (at <= 0) {
    ++p.dropped;
    return;
  }
  if (p.last_shown > 0) p.gaps.push_back((at - p.last_shown) * 1000.0);
  p.last_shown = at;
}

void report() {
  if (ms_since(s_report) < 5000.0) return;
  s_report = Clock::now();
  std::vector<double> gaps;
  double gpu = 0;
  unsigned dropped = 0, errors = 0;
  double refresh = 0;
  {
    Pace &p = pace();
    std::lock_guard<std::mutex> l(p.m);
    gaps.swap(p.gaps);
    gpu = p.gpu_n ? p.gpu_ms / p.gpu_n : 0;
    p.gpu_ms = 0;
    p.gpu_n = 0;
    std::swap(dropped, p.dropped);
    std::swap(errors, p.errors);
    refresh = p.refresh_ms;
  }
  unsigned one = 0, two = 0, more = 0;
  for (double g : gaps) {
    const int n = (int)(g / refresh + 0.5);
    ++(n <= 1 ? one : n == 2 ? two : more);
  }
  std::sort(gaps.begin(), gaps.end());
  const double mid = gaps.empty() ? 0 : gaps[gaps.size() / 2], p95 = gaps.empty() ? 0 : gaps[gaps.size() * 95 / 100];
  // Pictures of a window behind others are never shown: tells that apart from a real problem.
  NSWindow *win = s->view ? ((__bridge NSView *)s->view).window : nil;
  const bool covered = win && !(win.occlusionState & NSWindowOcclusionStateVisible);
  NJ_PRINTF("[METAL-N] pictures=%u on_time=%u one_late=%u more=%u gap_ms=%.2f p95=%.2f gpu_ms=%.2f wait_ms=%.1f "
            "not_shown=%u covered=%d front=%d no_drawable=%u errors=%u vsync=%d\n",
            s_presented, one, two, more, mid, p95, gpu, s_presented ? s_wait_ms / s_presented : 0, dropped,
            (int)covered, (int)NSApp.active, s_no_drawable,
            errors, (int)s->vsync);
  s_presented = s_no_drawable = 0;
  s_wait_ms = 0;
}

// Room for `bytes` in the current slot, aligned for vertex and constant data.
id<MTLBuffer> reserve(size_t bytes, size_t &offset) {
  Slot &sl = s->slots[s->slot];
  const size_t at = (sl.used + 255) & ~(size_t)255;
  if (!sl.buf || at + bytes > sl.buf.length) {
    // The full buffer stays alive until the GPU is done: the command buffer holds it.
    const size_t want = std::max<size_t>(bytes, sl.buf ? sl.buf.length * 2 : (size_t)1 << 20);
    sl.buf = [s->device newBufferWithLength:want
                                    options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
    sl.used = 0;
    if (!sl.buf) return nil;
    offset = 0;
    sl.used = bytes;
    return sl.buf;
  }
  offset = at;
  sl.used = at + bytes;
  return sl.buf;
}

const char *kUiShader = R"(
#include <metal_stdlib>
using namespace metal;
struct In  { float2 pos [[attribute(0)]]; float2 uv [[attribute(1)]]; float4 col [[attribute(2)]]; };
struct Out { float4 pos [[position]]; float2 uv; float4 col; };
struct Area { float2 origin, scale; };
vertex Out ui_vertex(In in [[stage_in]], constant Area &a [[buffer(1)]]) {
  Out o;
  const float2 p = (in.pos - a.origin) * a.scale;
  o.pos = float4(p.x - 1.0, 1.0 - p.y, 0.0, 1.0);
  o.uv = in.uv;
  o.col = in.col;
  return o;
}
fragment float4 ui_fragment(Out in [[stage_in]], texture2d<float> t [[texture(0)]], sampler smp [[sampler(0)]]) {
  return in.col * t.sample(smp, in.uv);
}
)";

bool make_ui_pipeline() {
  NSError *err = nil;
  id<MTLLibrary> lib = [s->device newLibraryWithSource:@(kUiShader) options:nil error:&err];
  if (!lib) {
    NJ_ERR << "[METAL-N] menu shader refused: " << (err ? err.localizedDescription.UTF8String : "?") << std::endl;
    return false;
  }
  MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor];
  v.attributes[0].format = MTLVertexFormatFloat2;
  v.attributes[0].offset = offsetof(ImDrawVert, pos);
  v.attributes[1].format = MTLVertexFormatFloat2;
  v.attributes[1].offset = offsetof(ImDrawVert, uv);
  v.attributes[2].format = MTLVertexFormatUChar4Normalized;
  v.attributes[2].offset = offsetof(ImDrawVert, col);
  v.layouts[0].stride = sizeof(ImDrawVert);

  MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
  d.label = @"menus";
  d.vertexFunction = [lib newFunctionWithName:@"ui_vertex"];
  d.fragmentFunction = [lib newFunctionWithName:@"ui_fragment"];
  d.vertexDescriptor = v;
  MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
  c.pixelFormat = kLayerFormat;
  c.blendingEnabled = YES;
  c.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
  c.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
  c.sourceAlphaBlendFactor = MTLBlendFactorOne;
  c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
  s->ui_pipeline = [s->device newRenderPipelineStateWithDescriptor:d error:&err];
  if (!s->ui_pipeline) {
    NJ_ERR << "[METAL-N] menu pipeline refused: " << (err ? err.localizedDescription.UTF8String : "?") << std::endl;
    return false;
  }
  MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
  sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;   // edges: clamped by default
  s->ui_sampler = [s->device newSamplerStateWithDescriptor:sd];
  return s->ui_sampler != nil;
}

// ImGui asks for its font textures to be made, completed or dropped. It only ever adds to areas never used before, so
// writing while the GPU reads the rest is fine.
void update_texture(ImTextureData *tex) {
  if (tex->Status == ImTextureStatus_WantCreate) {
    const uint64_t id = make_texture(tex->Width, tex->Height, (const uint8_t *)tex->GetPixels());
    if (!id) return;   // asked again at the next picture
    tex->SetTexID((ImTextureID)id);
    tex->SetStatus(ImTextureStatus_OK);
  } else if (tex->Status == ImTextureStatus_WantUpdates) {
    id<MTLTexture> t = (__bridge id<MTLTexture>)(void *)(uintptr_t)tex->TexID;
    for (const ImTextureRect &r : tex->Updates)
      [t replaceRegion:MTLRegionMake2D(r.x, r.y, r.w, r.h)
           mipmapLevel:0
             withBytes:tex->GetPixelsAt(r.x, r.y)
           bytesPerRow:(NSUInteger)tex->GetPitch()];
    tex->SetStatus(ImTextureStatus_OK);
  } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
    drop_texture((uint64_t)tex->TexID);
    tex->SetTexID(ImTextureID_Invalid);
    tex->SetStatus(ImTextureStatus_Destroyed);
  }
}

void ui_state(const ImDrawData *data, id<MTLBuffer> buf, size_t voff, float w, float h) {
  id<MTLRenderCommandEncoder> e = s->encoder;
  [e setRenderPipelineState:s->ui_pipeline];
  [e setCullMode:MTLCullModeNone];
  [e setViewport:(MTLViewport){0, 0, w, h, 0, 1}];
  const float area[4] = {data->DisplayPos.x, data->DisplayPos.y, 2.0f / data->DisplaySize.x, 2.0f / data->DisplaySize.y};
  [e setVertexBytes:area length:sizeof area atIndex:1];
  [e setVertexBuffer:buf offset:voff atIndex:0];
  [e setFragmentSamplerState:s->ui_sampler atIndex:0];
}

void write_bmp(const std::string &path, const uint8_t *bgra, int w, int h, int pitch) {
  if (SDL_Surface *f = SDL_CreateRGBSurfaceFrom((void *)bgra, w, h, 32, pitch, 0x00FF0000, 0x0000FF00, 0x000000FF, 0)) {
    const bool ok = SDL_SaveBMP(f, path.c_str()) == 0;
    SDL_FreeSurface(f);
    NJ_LOG << "[METAL-N] picture " << w << "x" << h << (ok ? " written: " : " NOT written: ") << path << std::endl;
  }
}

}  // namespace

bool wanted() {
  static const bool v = [] {
    const char *e = NJ_ENV("NJ_GRAPHICS");
    return (e ? backend_from_name(e) : Config::get().backend) != Backend::OpenGL;
  }();
  return v;
}
bool active() { return s != nullptr; }
bool metal4_available() {
  static const bool v = metal4_here(MTLCreateSystemDefaultDevice());
  return v;
}
bool metal4_active() { return s && s->metal4; }

static void make_queue(State *n) {
  const char *e = NJ_ENV("NJ_GRAPHICS");
  if (e ? std::strcmp(e, "metal4") == 0 : Config::get().backend == Backend::Metal4) {
    n->queue = metal4_queue(n->device, n->layer);
    n->metal4 = n->queue != nil;
    if (!n->metal4) { NJ_ERR << "[METAL-N] no Metal 4 here: native Metal is used" << std::endl; }
  }
  if (!n->queue) n->queue = [n->device newCommandQueue];
}
const char *device_name() { return s ? s->name.c_str() : ""; }

id<MTLDevice> device() { return s ? s->device : nil; }
id<MTLCommandQueue> queue() { return s ? s->queue : nil; }

bool open_offscreen() {
  @autoreleasepool {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device || ![device supportsFamily:MTLGPUFamilyMetal3]) return false;
    State *n = new State;
    n->device = device;
    n->name = device.name.UTF8String;
    make_queue(n);
    n->free_slots = dispatch_semaphore_create(kInFlight);
    s = n;
    return n->queue != nil;
  }
}

bool open(SDL_Window *window) {
  @autoreleasepool {
#ifdef NJ_DEVTOOLS
    if (NJ_ENV("NJ_METAL_FAIL")) {   // test of the fallback
      NJ_ERR << "[METAL-N] refused by NJ_METAL_FAIL" << std::endl;
      return false;
    }
#endif
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device || ![device supportsFamily:MTLGPUFamilyMetal3]) {
      NJ_ERR << "[METAL-N] no Metal 3 device" << std::endl;
      return false;
    }
    SDL_MetalView view = SDL_Metal_CreateView(window);
    CAMetalLayer *layer = view ? (__bridge CAMetalLayer *)SDL_Metal_GetLayer(view) : nil;
    if (!layer) {
      NJ_ERR << "[METAL-N] no layer: " << SDL_GetError() << std::endl;
      if (view) SDL_Metal_DestroyView(view);
      return false;
    }
    State *n = new State;
    n->view = view;
    n->layer = layer;
    n->device = device;
    n->name = device.name.UTF8String;
    n->free_slots = dispatch_semaphore_create(kInFlight);
    layer.device = device;
    layer.pixelFormat = kLayerFormat;
    layer.framebufferOnly = NO;   // read back by request_shot()
    layer.opaque = YES;
    layer.maximumDrawableCount = 3;
    layer.displaySyncEnabled = YES;
    make_queue(n);
    s = n;
    if (!n->queue || !make_ui_pipeline()) {
      close();
      return false;
    }
    SDL_DisplayMode mode{};
    const int display = SDL_GetWindowDisplayIndex(window);
    if (SDL_GetCurrentDisplayMode(display >= 0 ? display : 0, &mode) == 0 && mode.refresh_rate > 0)
      pace().refresh_ms = 1000.0 / mode.refresh_rate;
    NJ_LOG << "[METAL-N] " << n->name << " | Metal 3 yes, Metal 4 " << (n->metal4 ? "in use" : metal4_here(device) ? "available" : "no") << " | layer "
           << layer.drawableSize.width << "x" << layer.drawableSize.height << " | display " << mode.refresh_rate << " Hz"
           << std::endl;
    return true;
  }
}

void close() {
  if (!s) return;
  State *n = s;
  if (n->encoder) [n->encoder endEncoding];
  n->encoder = nil;
  n->commands = nil;
  n->drawable = nil;
  // The view belongs to the window: gone before it, once the GPU has finished.
  if (n->queue) {
    id<MTLCommandBuffer> last = [n->queue commandBuffer];
    [last commit];
    [last waitUntilCompleted];
  }
  s = nullptr;
  n->layer = nil;
  SDL_Metal_DestroyView(n->view);
  // `n` itself is left: a handler of the last picture may still signal its semaphore.
}

void set_vsync(bool on) {
  if (!s) return;
  s->vsync = on;
  s->layer.displaySyncEnabled = on;
  NJ_LOG << "[METAL-N] vsync " << (on ? "on" : "off") << std::endl;
}

bool begin(float r, float g, float b) {
  if (!s || s->encoder) return false;
  @autoreleasepool {
    const auto t = Clock::now();
    dispatch_semaphore_wait(s->free_slots, DISPATCH_TIME_FOREVER);
    if (s->vsync) display_wait_tick();   // then take the drawable as late as possible: nothing piles up in the layer
    s->drawable = [s->layer nextDrawable];
    s_wait_ms += ms_since(t);
    if (!s->drawable) {
      ++s_no_drawable;
      dispatch_semaphore_signal(s->free_slots);
      report();
      return false;
    }
    s->slot = (s->slot + 1) % kInFlight;
    s->slots[s->slot].used = 0;
    s->commands = [s->queue commandBuffer];
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = s->drawable.texture;
    p.colorAttachments[0].loadAction = MTLLoadActionClear;
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    p.colorAttachments[0].clearColor = MTLClearColorMake(r, g, b, 1);
    s->encoder = [s->commands renderCommandEncoderWithDescriptor:p];
    return true;
  }
}

static id<MTLRenderPipelineState> make_game_pipeline() {
  static const char *src = R"(#include <metal_stdlib>
using namespace metal;
struct U { float4 src; float2 size; float gain; };
struct V { float4 pos [[position]]; float2 uv; };
vertex V v(uint i [[vertex_id]]) {
  float2 p = float2(float((i << 1) & 2), float(i & 2));
  return { float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1), p };
}
fragment float4 f(V in [[stage_in]], constant U &u [[buffer(0)]], texture2d<float> t [[texture(0)]]) {
  constexpr sampler smooth(filter::linear, address::clamp_to_edge);
  float2 span = u.src.zw - u.src.xy, p = u.src.xy + in.uv * span, fp = abs(span) / u.size;
  float2 size = float2(t.get_width(), t.get_height());
  if (fp.x <= 1 && fp.y <= 1) return float4(t.sample(smooth, p / size).rgb * u.gain, 1);
  fp = max(fp, 1.0f);
  float2 lo = p - 0.5f * fp, hi = p + 0.5f * fp;
  int2 a = int2(floor(lo)), b = int2(ceil(hi)) - 1, last = int2(size) - 1;
  float3 sum = 0;
  float total = 0;
  for (int y = a.y; y <= b.y && y <= a.y + 15; ++y) {
    float wy = min(hi.y, float(y + 1)) - max(lo.y, float(y));
    for (int x = a.x; x <= b.x && x <= a.x + 15; ++x) {
      float w = wy * (min(hi.x, float(x + 1)) - max(lo.x, float(x)));
      sum += w * pow(t.read(uint2(clamp(int2(x, y), int2(0), last))).rgb, 2.2f);
      total += w;
    }
  }
  return float4(pow(sum / max(total, 1e-6f), 1 / 2.2f) * u.gain, 1);
})";
  NSError *err = nil;
  id<MTLLibrary> lib = [s->device newLibraryWithSource:@(src) options:nil error:&err];
  MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
  d.vertexFunction = [lib newFunctionWithName:@"v"];
  d.fragmentFunction = [lib newFunctionWithName:@"f"];
  d.colorAttachments[0].pixelFormat = s->layer.pixelFormat;
  id<MTLRenderPipelineState> p = lib ? [s->device newRenderPipelineStateWithDescriptor:d error:&err] : nil;
  if (!p) { NJ_ERR << "[METAL-N] window shader refused: " << (err ? err.localizedDescription.UTF8String : "?") << std::endl; }
  return p;
}

// What the window shows of the game, to draw it again for the menu.
struct Shown {
  id<MTLTexture> tex = nil;
  float src[4] = {}, dst[4] = {}, gain = 1;
};
static Shown &shown() {
  static Shown *p = new Shown;
  return *p;
}

static void draw_shown(id<MTLRenderCommandEncoder> e, bool upside_down) {
  const Shown &g = shown();
  float u[8] = {g.src[0], g.src[1], g.src[2], g.src[3], g.dst[2], g.dst[3], g.gain, 0};
  if (upside_down) std::swap(u[1], u[3]);
  [e setCullMode:MTLCullModeNone];
  [e setViewport:(MTLViewport){g.dst[0], g.dst[1], g.dst[2], g.dst[3], 0, 1}];
  [e setFragmentBytes:u length:sizeof u atIndex:0];
  [e setFragmentTexture:g.tex atIndex:0];
  [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

static void draw_picture(id<MTLTexture> t, const float src[4], const float dst[4], float gain) {
  if (!s || !s->encoder || dst[2] <= 0 || dst[3] <= 0) return;
  @autoreleasepool {
    if (!t) return;
    static bool tried = false;
    if (!tried) {
      tried = true;
      s->game_pipeline = make_game_pipeline();
    }
    if (!s->game_pipeline) return;
    Shown &g = shown();
    g.tex = t;
    std::copy_n(src, 4, g.src);
    std::copy_n(dst, 4, g.dst);
    g.gain = gain;
    [s->encoder setRenderPipelineState:s->game_pipeline];
    draw_shown(s->encoder, false);
  }
}

void draw_game(const float src[4], const float dst[4], float gain) { draw_picture(efb_color(), src, dst, gain); }

void draw_movie(const uint8_t *rgba, int w, int h, const float src[4], const float dst[4], float gain) {
  if (!s || !s->encoder || w <= 0 || h <= 0) return;
  static id<MTLTexture> __strong frames[kInFlight];   // one for each picture in flight
  __strong id<MTLTexture> &t = frames[s->slot];
  if (!t || (int)t.width != w || (int)t.height != h) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                 width:(NSUInteger)w
                                                                                height:(NSUInteger)h
                                                                             mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModeShared;
    t = [s->device newTextureWithDescriptor:d];
  }
  [t replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)w, (NSUInteger)h) mipmapLevel:0 withBytes:rgba bytesPerRow:(NSUInteger)w * 4];
  draw_picture(t, src, dst, gain);
}

bool capture(uint64_t &made, int w, int h) {
  if (!s || !shown().tex || !s->game_pipeline || w <= 0 || h <= 0) return false;
  @autoreleasepool {
    id<MTLTexture> t = made ? (__bridge id<MTLTexture>)(void *)(uintptr_t)made : nil;
    if (!t || (int)t.width != w || (int)t.height != h) {
      if (t) drop_texture(made);
      MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:s->layer.pixelFormat
                                                                                   width:(NSUInteger)w
                                                                                  height:(NSUInteger)h
                                                                               mipmapped:NO];
      d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      d.storageMode = MTLStorageModePrivate;
      t = [s->device newTextureWithDescriptor:d];
      if (!t) {
        made = 0;
        return false;
      }
      made = (uint64_t)(uintptr_t)CFBridgingRetain(t);
    }
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = t;
    p.colorAttachments[0].loadAction = MTLLoadActionClear;
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    p.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    id<MTLCommandBuffer> c = [s->queue commandBuffer];   // sent before the picture that shows it
    id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:s->game_pipeline];
    // The menu expects the rows of OpenGL, from the bottom: the same picture, mirrored with its place.
    Shown &g = shown();
    const float y = g.dst[1];
    g.dst[1] = (float)h - y - g.dst[3];
    draw_shown(e, true);
    g.dst[1] = y;
    [e endEncoding];
    [c commit];
    return true;
  }
}

void imgui(ImDrawData *data) {
  if (!s || !data) return;
  @autoreleasepool {
    if (data->Textures)   // also when nothing can be drawn: the requests would pile up
      for (ImTextureData *tex : *data->Textures)
        if (tex->Status != ImTextureStatus_OK) update_texture(tex);
    if (!s->encoder || data->TotalIdxCount == 0) return;
    const float w = (float)s->drawable.texture.width, h = (float)s->drawable.texture.height;
    const ImVec2 scale = data->FramebufferScale, off = data->DisplayPos;
    if (data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return;

    const size_t vbytes = (size_t)data->TotalVtxCount * sizeof(ImDrawVert);
    const size_t ibytes = (size_t)data->TotalIdxCount * sizeof(ImDrawIdx);
    size_t base = 0;
    id<MTLBuffer> buf = reserve(vbytes + 256 + ibytes, base);
    if (!buf) return;
    const size_t ibase = (base + vbytes + 255) & ~(size_t)255;
    auto *vdst = (uint8_t *)buf.contents + base, *idst = (uint8_t *)buf.contents + ibase;

    ui_state(data, buf, base, w, h);
    id<MTLRenderCommandEncoder> e = s->encoder;
    size_t vfirst = 0, ifirst = 0;
    for (const ImDrawList *list : data->CmdLists) {
      std::memcpy(vdst + vfirst * sizeof(ImDrawVert), list->VtxBuffer.Data, (size_t)list->VtxBuffer.Size * sizeof(ImDrawVert));
      std::memcpy(idst + ifirst * sizeof(ImDrawIdx), list->IdxBuffer.Data, (size_t)list->IdxBuffer.Size * sizeof(ImDrawIdx));
      for (const ImDrawCmd &c : list->CmdBuffer) {
        if (c.UserCallback) {   // none of our menus uses one: any request means "your state again"
          ui_state(data, buf, base, w, h);
          continue;
        }
        const float x0 = std::max(0.0f, (c.ClipRect.x - off.x) * scale.x), y0 = std::max(0.0f, (c.ClipRect.y - off.y) * scale.y);
        const float x1 = std::min(w, (c.ClipRect.z - off.x) * scale.x), y1 = std::min(h, (c.ClipRect.w - off.y) * scale.y);
        if (x1 <= x0 || y1 <= y0 || c.ElemCount == 0) continue;
        const NSUInteger sx = (NSUInteger)x0, sy = (NSUInteger)y0, sw = (NSUInteger)x1 - sx, sh = (NSUInteger)y1 - sy;
        if (!sw || !sh) continue;
        const ImTextureID tex = c.GetTexID();
        if (!tex) continue;
        [e setScissorRect:(MTLScissorRect){sx, sy, sw, sh}];
        [e setFragmentTexture:(__bridge id<MTLTexture>)(void *)(uintptr_t)tex atIndex:0];
        [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                      indexCount:c.ElemCount
                       indexType:sizeof(ImDrawIdx) == 2 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32
                     indexBuffer:buf
               indexBufferOffset:ibase + (ifirst + c.IdxOffset) * sizeof(ImDrawIdx)
                   instanceCount:1
                      baseVertex:(NSInteger)(vfirst + c.VtxOffset)
                    baseInstance:0];
      }
      vfirst += (size_t)list->VtxBuffer.Size;
      ifirst += (size_t)list->IdxBuffer.Size;
    }
  }
}

void present() {
  if (!s || !s->encoder) return;
  @autoreleasepool {
    [s->encoder endEncoding];
    s->encoder = nil;

    id<MTLBuffer> copy = nil;
    std::string path;
    id<MTLTexture> tex = s->drawable.texture;
    const int w = (int)tex.width, h = (int)tex.height, pitch = (w * 4 + 255) & ~255;
    if (!s->shot.empty()) {
      path.swap(s->shot);
      copy = [s->device newBufferWithLength:(NSUInteger)pitch * h options:MTLResourceStorageModeShared];
      id<MTLBlitCommandEncoder> b = [s->commands blitCommandEncoder];
      [b copyFromTexture:tex
                       sourceSlice:0
                       sourceLevel:0
                      sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake(w, h, 1)
                          toBuffer:copy
                 destinationOffset:0
            destinationBytesPerRow:pitch
          destinationBytesPerImage:(NSUInteger)pitch * h];
      [b endEncoding];
    }

    const float due = perf::take_new();
    static const bool unseen = NJ_ENV("NJ_HIDDENWINDOW") != nullptr;   // tests: nothing reaches the display
    const double sent_at = unseen ? CACurrentMediaTime() : 0;
    [s->drawable addPresentedHandler:^(id<MTLDrawable> d) {
      on_shown(d.presentedTime);
      if (d.presentedTime > 0 || sent_at > 0) perf::picture_shown(d.presentedTime > 0 ? d.presentedTime : sent_at, due);
    }];
    [s->commands presentDrawable:s->drawable];
    dispatch_semaphore_t slots = s->free_slots;
    [s->commands addCompletedHandler:^(id<MTLCommandBuffer> c) {
      {
        Pace &p = pace();
        std::lock_guard<std::mutex> l(p.m);
        p.gpu_ms += (c.GPUEndTime - c.GPUStartTime) * 1000.0;
        ++p.gpu_n;
        perf::gpu_time((c.GPUEndTime - c.GPUStartTime) * 1000.0, true);
        if (c.status == MTLCommandBufferStatusError && ++p.errors <= 5) {
          NJ_ERR << "[METAL-N] GPU error: " << c.error.localizedDescription.UTF8String << std::endl;
        }
      }
      dispatch_semaphore_signal(slots);
    }];
    id<MTLCommandBuffer> sent = s->commands;
    [sent commit];
    s->commands = nil;
    s->drawable = nil;
    ++s_presented;
    if (copy) {
      [sent waitUntilCompleted];
      write_bmp(path, (const uint8_t *)copy.contents, w, h, pitch);
    }
    report();
  }
}

void request_shot(const std::string &path) {
  if (s) s->shot = path;
}

uint64_t make_texture(int w, int h, const uint8_t *rgba) {
  if (!s) return 0;
  @autoreleasepool {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                 width:(NSUInteger)w
                                                                                height:(NSUInteger)h
                                                                             mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead;
    d.storageMode = s->device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
    id<MTLTexture> t = [s->device newTextureWithDescriptor:d];
    if (!t) return 0;
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:rgba bytesPerRow:(NSUInteger)w * 4];
    return (uint64_t)(uintptr_t)CFBridgingRetain(t);
  }
}

void drop_texture(uint64_t id) {
  if (id) CFRelease((CFTypeRef)(uintptr_t)id);   // pictures in flight hold their own reference
}

}  // namespace nj::runtime::metal_native
