// The game's picture drawn with Metal (docs/METAL_NATIVE.md). Compiled with ARC.
//
// Same reading of the GX state as renderer_gl.cpp, command by command, so that the two can be compared on the same recording
// (tools/compare_renderers.py).
//
// The EFB is kept with its first line at the top, as the console does; OpenGL keeps it upside down.
#include "../../core/metal_internal.h"
#include "../../core/metal_native.h"
#include "../../core/perf_figures.h"
#include "smooth_mesh.h"
#include "tev_msl.h"
#include "zstd.h"

#include "../../launcher/host.h"
#include "runtime/cpu_context.h"
#include "runtime/env.h"
#include "runtime/gfx_settings.h"
#include "runtime/gx/efb_peek.h"
#include "runtime/gx/fifo_parser.h"
#include "runtime/gx/tev_shader_gen.h"
#include "runtime/gx/tex_decode.h"
#include "runtime/gx_state.h"
#include "runtime/log.h"
#include "runtime/perf_journal.h"
#include "runtime/texture_cache_gl.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

void gx_clear_rgba(unsigned char rgba[4]);
extern std::atomic<bool> g_gx_framelog_request;

namespace nj::runtime { extern GuestCpu *g_guest; }
namespace nj::runtime::hle { extern uint64_t g_tex_frame; }

namespace nj::runtime::gx {
namespace {

using Clock = std::chrono::steady_clock;
constexpr MTLPixelFormat kColor = MTLPixelFormatRGBA8Unorm, kDepth = MTLPixelFormatDepth32Float;
constexpr int kInFlight = 3;

// The pipelines of a whole tour of the game, for the first day of a player (tools/make_effects_list.py; same format as metal_pipelines.bin).
extern "C" const uint8_t nj_metal_effects[], nj_metal_effects_end[];
__asm__(".section __TEXT,__const\n.globl _nj_metal_effects\n.p2align 4\n_nj_metal_effects:\n.incbin \"" NJ_METAL_EFFECTS "\"\n"
        ".globl _nj_metal_effects_end\n_nj_metal_effects_end:\n.byte 0\n.text\n");

// ---- layouts shared with tev_msl.cpp ---------------------------------------------------------------------------------
struct Vertex {
  float pos[3], color[4], uv[2], nrm[3], obj_pos[3], obj_nrm[3];
  uint8_t tidx[8];
};
static_assert(sizeof(Vertex) == 80, "VertexIn in tev_msl.cpp");
struct VertexU {
  float mvp[16], bank[64][4], post[24][4], mat[2][4], amb[2][4];
  int32_t ctrl[4];
  float light_col[8][4], light_pos[8][4], light_dir[8][4], light_cos[8][4], light_dist[8][4];
};
struct DrawU {
  float pos[16], nrm[12];   // columns
};
struct FragmentU {
  float mvp[16], alpha_ref[4], ind[6][4], tex_size[8][4], color[4][4], konst[4][4], fog_f[4];
  int32_t fog_i[4];
  float fog_color[4], bias[8], detail[4];
};

// ---- memory written for one picture ----------------------------------------------------------------------------------
struct Blocks {
  std::vector<id<MTLBuffer>> all;
  size_t block = 0, used = 0;
};
struct Piece {
  id<MTLBuffer> buf;
  size_t at;
};

struct Pipeline {
  std::atomic<int> state{0};   // 0 not made yet, 1 ready, -1 refused
  std::atomic<bool> taken{false};   // a thread is making it, or has made it
  id<MTLRenderPipelineState> pso = nil;
  Pipeline *plain = nullptr;   // the same without the finer textures of the improved characters: drawn while this one is made
};

// Copies of the EFB (docs/METAL_NATIVE.md, 5). Every reduction is done in one pass: OpenGL halves the picture several times
// through textures, here the fragment averages the same pixels.
const char *kCopyShader = R"(#include <metal_stdlib>
using namespace metal;
struct U { float4 src; float2 dst; int halvings; int shift; };   // src: x, y, w, h in pixels of the EFB
vertex float4 v(uint i [[vertex_id]]) { return float4(float((i << 1) & 2) * 2 - 1, float(i & 2) * 2 - 1, 0, 1); }
static float4 block(texture2d<float> t, float2 at, int halvings) {   // mean of a square of 2^halvings pixels
  if (halvings == 0) return t.read(uint2(at));
  constexpr sampler s(coord::pixel, filter::linear, address::clamp_to_edge);
  const int n = 1 << (halvings - 1);
  float4 sum = 0;
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) sum += t.sample(s, at + float2(2 * x + 1, 2 * y + 1));
  return round(sum / float(n * n) * 255) / 255;   // OpenGL's smaller pictures hold 8 bits per channel
}
fragment float4 color(float4 pos [[position]], constant U &u [[buffer(0)]], texture2d<float> t [[texture(0)]]) {
  const float size = float(1 << u.halvings);
  const float2 small = floor(u.src.zw / size), q = pos.xy * small / u.dst - 0.5, b = floor(q), f = q - b;
  float4 sum = 0;
  for (int k = 0; k < 4; ++k) {
    const float2 o = float2(k & 1, k >> 1), w = mix(1 - f, f, o);
    if (w.x * w.y > 0) sum += w.x * w.y * block(t, u.src.xy + clamp(b + o, float2(0), small - 1) * size, u.halvings);
  }
  return sum;
}
fragment float4 z(float4 pos [[position]], constant U &u [[buffer(0)]], depth2d<float> t [[texture(0)]]) {
  const float2 at = pos.xy * u.src.zw / u.dst;
  // On the line between two pixels OpenGL, whose picture is upside down, takes the right one and the upper one.
  const float d = clamp(t.read(uint2(u.src.xy + float2(floor(at.x + 0.01f), ceil(at.y - 0.01f) - 1))), 0.0f, 1.0f);
  const uint z = uint(d * 16777215.0f + 0.5f);   // high, middle, low byte, as OpenGL writes them
  return float4(float((z >> 16) & 255), float((z >> 8) & 255), float(z & 255), 255) / 255;
}
fragment float4 palette(float4 pos [[position]], constant U &u [[buffer(0)]], constant uint *colors [[buffer(1)]],
                        texture2d<float> t [[texture(0)]]) {
  return unpack_unorm4x8_to_float(colors[uint(t.read(uint2(pos.xy)).r * 255 + 0.5f) >> u.shift]);
})";
struct CopyU {
  float src[4], dst[2];
  int32_t halvings, shift;
};

// A texture written by copies. The game copies to one address in several sizes in the same picture: each size is kept.
struct CopyTarget {
  std::unordered_map<uint32_t, id<MTLTexture>> sizes;
  id<MTLTexture> tex = nil, view = nil;   // view: channels as the copied format gives them

  void use(id<MTLDevice> dev, NSUInteger w, NSUInteger h, MTLTextureSwizzleChannels channels) {
    const uint32_t key = (uint32_t)(w << 16 | h);
    if (sizes.size() > 8 && !sizes.count(key)) sizes.clear();
    __strong id<MTLTexture> &t = sizes[key];
    if (!t) {
      MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kColor width:w height:h mipmapped:NO];
      d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
      d.storageMode = MTLStorageModePrivate;
      t = [dev newTextureWithDescriptor:d];
    }
    if (tex == t && std::memcmp(&channels, &now, sizeof now) == 0) return;
    tex = t;
    now = channels;
    view = [t newTextureViewWithPixelFormat:kColor
                                textureType:MTLTextureType2D
                                     levels:NSMakeRange(0, 1)
                                     slices:NSMakeRange(0, 1)
                                    swizzle:channels];
  }

private:
  MTLTextureSwizzleChannels now{};
};
struct Copy {
  CopyTarget small, sharp, colored;   // GameCube size; same at the internal resolution, for draws in perspective; through a palette
  bool has_sharp = false, has_colored = false;
  uint32_t palette = 0;
};
MTLTextureSwizzleChannels same_channels() {
  return MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleGreen, MTLTextureSwizzleBlue, MTLTextureSwizzleAlpha);
}

// Everything one batch needs. Kept apart from what the encoder already has: only the differences are sent.
struct Bindings {
  Pipeline *pipeline = nullptr;
  id<MTLDepthStencilState> depth = nil;
  int cull = 0;   // GEN_MODE: 0 none, 1 back, 2 front, 3 all
  float const_alpha = 0;
  MTLViewport view{};
  id<MTLTexture> tex[8] = {};
  id<MTLSamplerState> smp[8] = {};
  float point_size = 1;
};

enum : uint32_t { kTex = 1, kPe = 2, kOther = 4 };

int topology(uint8_t prim) { return prim == 0xB8 ? 2 : (prim == 0xA8 || prim == 0xB0) ? 1 : 0; }
bool perspective() { return g_gxregs.proj.set && g_gxregs.proj.type == 0; }

void unpack_rgba8(uint32_t c, float *out) {
  for (int k = 0; k < 4; ++k) out[k] = (float)((c >> (24 - 8 * k)) & 0xFF) / 255.f;
}
// TEV colour: two registers, signed 11 bit components.
void tev_pair(uint32_t ra, uint32_t bg, float *rgba) {
  auto part = [](uint32_t reg, int shift) {
    int v = (int)((reg >> shift) & 0x7FF);
    return (float)(v & 0x400 ? v - 0x800 : v) / 255.0f;
  };
  rgba[0] = part(ra, 0);
  rgba[1] = part(bg, 12);
  rgba[2] = part(bg, 0);
  rgba[3] = part(ra, 12);
}

class MetalRenderer final : public FrameRenderer {
public:
  MetalRenderer() : dev_(metal_native::device()), queue_(metal_native::queue()) {
    slots_ = dispatch_semaphore_create(kInFlight);
    compile_ = dispatch_queue_create("metal pipelines", dispatch_queue_attr_make_with_qos_class(
                                                            DISPATCH_QUEUE_CONCURRENT, QOS_CLASS_USER_INITIATED, 0));
    prepare_ = dispatch_queue_create("metal pipelines of other days", dispatch_queue_attr_make_with_qos_class(
                                                                          DISPATCH_QUEUE_CONCURRENT, QOS_CLASS_UTILITY, 0));
    metal_native::textures_install();
    const uint8_t black[4] = {0, 0, 0, 255};   // what OpenGL gives for a unit without a texture
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kColor width:1 height:1 mipmapped:NO];
    d.storageMode = MTLStorageModeShared;
    no_texture_ = [dev_ newTextureWithDescriptor:d];
    [no_texture_ replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:black bytesPerRow:4];
    NSError *err = nil;
    id<MTLLibrary> lib = [dev_ newLibraryWithSource:@(kCopyShader) options:nil error:&err];
    if (!lib) { NJ_ERR << "[METAL-N] copy shader: " << err.localizedDescription.UTF8String << std::endl; }
    for (int i = 0; lib && i < 3; ++i) {
      MTLRenderPipelineDescriptor *c = [MTLRenderPipelineDescriptor new];
      c.vertexFunction = [lib newFunctionWithName:@"v"];
      c.fragmentFunction = [lib newFunctionWithName:i == 0 ? @"color" : i == 1 ? @"z" : @"palette"];
      c.colorAttachments[0].pixelFormat = kColor;
      copy_pipelines_[i] = [dev_ newRenderPipelineStateWithDescriptor:c error:&err];
      if (!copy_pipelines_[i]) { NJ_ERR << "[METAL-N] copy pipeline: " << err.localizedDescription.UTF8String << std::endl; }
    }
    for (int i = 0; i < 8; ++i) {
      want_.tex[i] = no_texture_;
      want_.smp[i] = sampler(0, 0, 1, false, true);
    }
  }

  void attach(void *) override {}

  id<MTLTexture> color() const { return color_; }

  void clear(const float rgba[4], float depth) {
    ensure_efb();
    std::copy_n(rgba, 4, clear_color_);
    clear_depth_ = depth;
    load_color_ = load_depth_ = MTLLoadActionClear;
  }

  bool read(std::vector<uint8_t> &out, int &w, int &h) {
    @autoreleasepool {
      if (!color_) return false;
      w = (int)color_.width;
      h = (int)color_.height;
      const NSUInteger pitch = (NSUInteger)w * 4;
      if (load_color_ == MTLLoadActionClear) {   // cleared, and nothing drawn since
        begin_picture();
        pass();
        end_picture();
      }
      id<MTLBuffer> copy = [dev_ newBufferWithLength:pitch * (NSUInteger)h options:MTLResourceStorageModeShared];
      id<MTLCommandBuffer> c = [queue_ commandBuffer];
      id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
      [b copyFromTexture:color_
                       sourceSlice:0
                       sourceLevel:0
                      sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake((NSUInteger)w, (NSUInteger)h, 1)
                          toBuffer:copy
                 destinationOffset:0
            destinationBytesPerRow:pitch
          destinationBytesPerImage:pitch * (NSUInteger)h];
      [b endEncoding];
      [c commit];
      [c waitUntilCompleted];
      if (c.status != MTLCommandBufferStatusCompleted) return false;
      out.assign((const uint8_t *)copy.contents, (const uint8_t *)copy.contents + pitch * (NSUInteger)h);
      return true;
    }
  }

  void draw_frame(const std::vector<GxOp> &commands) override {
    ++drawn_;
    @autoreleasepool {
      const auto t0 = Clock::now();
      ++hle::g_tex_frame;
      ensure_efb();
      part_[1] = part_[2] = part_[3] = 0;
      kept_now_ = 0;
      begin_picture();
      part_[0] = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
      if (!recipes_read_) prepare(false);
      tidy_kept();
      waited_ms_ = 0;
      new_pipelines_ = 0;
      if (const uint32_t room = nj::perf::g_room_serial.load(std::memory_order_relaxed); room != room_) {
        room_ = room;
        loading_until_ = picture_ + 200;
      }
      ++picture_;
      load_depth_ = MTLLoadActionClear;
      dirty_ = kTex | kPe | kOther;
      if (g_gxregs.clear_pending) {   // left by the copy that ended the previous picture
        g_gxregs.clear_pending = false;
        clear_copy_rect();
      }
      dump_ = (g_gx_framelog_request.exchange(false) || NJ_ENV("NJ_NOBUDGET")) && NJ_ENV("NJ_DUMPCOPIES");
      int draw = 0;
      static const int first = env_int("NJ_DRAWSTART", 0), stop = env_int("NJ_DRAWSTOP", -1);
      for (const GxOp &c : commands) {
        switch (c.type) {
        case GxOpKind::CPRegister: break;
        case GxOpKind::XFRegister:
          if (!xf_same(c)) {
            close_batch(kOther);
            write_xf(c);
          }
          break;
        case GxOpKind::BPRegister: bp(c); break;
        case GxOpKind::DrawPrimitive:
          if (const int i = draw++; i < first || (stop >= 0 && i >= stop)) close_batch(kOther);
          else primitive(c);
          break;
        }
      }
      close_batch(kOther);
      pass();   // a picture without any draw still has its clears
      end_picture();
      stat_.draws += (unsigned)draw;
      const double took = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
      stat_.cpu_ms += took;
      // A picture that took long says where the time went (the journal of a game played for real is the best test there is).
      static const int least = env_int("NJ_SLOW_MS", 14);
      if (took > least && !(least >= 14 && slow_logged_ && picture_ < slow_logged_ + 15)) {
        slow_logged_ = picture_;
        NJ_LOG << "[SLOW] picture=" << picture_ << " ms=" << took << " gpu_slot=" << part_[0] << " textures=" << part_[1] << " shapes=" << part_[2] << " (" << kept_now_
               << " vertices) pipelines=" << waited_ms_ << " smooth=" << part_[3] << " draws=" << draw << std::endl;
      }
      report();
    }
  }

private:
  static int env_int(const char *name, int otherwise) {
    const char *e = std::getenv(name);
    return e ? std::atoi(e) : otherwise;
  }

  // ---- EFB and passes ------------------------------------------------------------------------------------------------
  void ensure_efb() {
    const NSUInteger w = (NSUInteger)gfx::efb_w(), h = (NSUInteger)gfx::efb_h();
    if (color_ && color_.width == w && color_.height == h) return;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:kColor width:w height:h mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModePrivate;
    color_ = [dev_ newTextureWithDescriptor:d];
    d.pixelFormat = kDepth;
    depth_ = [dev_ newTextureWithDescriptor:d];
    load_color_ = load_depth_ = MTLLoadActionClear;
  }

  void begin_picture() {
    dispatch_semaphore_wait(slots_, DISPATCH_TIME_FOREVER);
    slot_ = (slot_ + 1) % kInFlight;
    mem_[slot_].block = mem_[slot_].used = 0;
    commands_ = [queue_ commandBuffer];
    vertex_u_ = draw_u_ = fragment_u_ = {};
  }
  void end_picture() {
    end_pass(MTLStoreActionDontCare);   // the next picture clears the depth
    if (soft_n_) {
      const auto t0 = Clock::now();
      dispatch_group_wait(soft_group_, DISPATCH_TIME_FOREVER);
      soft_n_ = 0;
      part_[3] = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();   // the wait
      stat_.smooth_ms += part_[3];
    }
    dispatch_semaphore_t slots = slots_;
    Shared *sh = shared_;
    [commands_ addCompletedHandler:^(id<MTLCommandBuffer> c) {
      {
        std::lock_guard<std::mutex> l(sh->m);
        sh->gpu_ms += (c.GPUEndTime - c.GPUStartTime) * 1000.0;
        ++sh->pictures;
        perf::gpu_time((c.GPUEndTime - c.GPUStartTime) * 1000.0, false);
        if (c.status == MTLCommandBufferStatusError && ++sh->errors <= 5) {
          NJ_ERR << "[METAL-N] GPU error in the game's picture: " << c.error.localizedDescription.UTF8String << std::endl;
        }
      }
      dispatch_semaphore_signal(slots);
    }];
    [commands_ commit];
    commands_ = nil;
  }

  void end_pass(MTLStoreAction depth = MTLStoreActionStore) {
    if (!enc_) return;
    [enc_ setDepthStoreAction:depth];
    [enc_ endEncoding];
    enc_ = nil;
  }

  // The pass drawing into the EFB, opened on demand.
  id<MTLRenderCommandEncoder> pass() {
    if (enc_) return enc_;
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = color_;
    p.colorAttachments[0].loadAction = load_color_;
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    p.colorAttachments[0].clearColor = MTLClearColorMake(clear_color_[0], clear_color_[1], clear_color_[2], clear_color_[3]);
    p.depthAttachment.texture = depth_;
    p.depthAttachment.loadAction = load_depth_;
    p.depthAttachment.storeAction = MTLStoreActionUnknown;   // end_pass() says
    p.depthAttachment.clearDepth = clear_depth_;
    load_color_ = load_depth_ = MTLLoadActionLoad;
    enc_ = [commands_ renderCommandEncoderWithDescriptor:p];
    [enc_ setDepthClipMode:MTLDepthClipModeClamp];   // the GX clamps the depth, it does not cut
    ++stat_.passes;
    has_ = {};
    has_valid_ = false;
    return enc_;
  }

  // Room for this picture; the memory is used again when the GPU has finished with it.
  Piece put(const void *data, size_t bytes, size_t align) {
    Blocks &m = mem_[slot_];
    size_t at = (m.used + align - 1) & ~(align - 1);
    while (m.block < m.all.size() && at + bytes > m.all[m.block].length) {
      ++m.block;
      at = 0;
    }
    if (m.block == m.all.size())
      m.all.push_back([dev_ newBufferWithLength:std::max<size_t>(bytes, 8u << 20)
                                        options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined]);
    if (data) std::memcpy((uint8_t *)m.all[m.block].contents + at, data, bytes);
    m.used = at + bytes;
    return {m.all[m.block], at};
  }

  // ---- EFB copies ----------------------------------------------------------------------------------------------------
  void run_copy(int pipeline, id<MTLTexture> from, id<MTLTexture> to, const CopyU &u, const uint32_t *colors = nullptr) {
    end_pass();
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = to;
    p.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [commands_ renderCommandEncoderWithDescriptor:p];
    [e setRenderPipelineState:copy_pipelines_[pipeline]];
    [e setFragmentBytes:&u length:sizeof u atIndex:0];
    if (colors) [e setFragmentBytes:colors length:256 * 4 atIndex:1];
    [e setFragmentTexture:from atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
  }

  // The channels a format keeps of the EFB (bits 3-6 of the trigger): RE4 copies its depth of field as alpha only.
  static MTLTextureSwizzleChannels copied_channels(uint32_t val) {
    const uint32_t f = (val >> 3) & 0xF;
    auto all = [](MTLTextureSwizzle s) { return MTLTextureSwizzleChannelsMake(s, s, s, s); };
    MTLTextureSwizzleChannels c = same_channels();
    switch (f / 2 + (f & 1) * 8) {
    case 0: case 1: case 8: return all(MTLTextureSwizzleRed);
    case 2: case 3: c.green = c.blue = MTLTextureSwizzleRed; return c;
    case 4: c.alpha = MTLTextureSwizzleOne; return c;
    case 7: return all(MTLTextureSwizzleAlpha);
    case 9: return all(MTLTextureSwizzleGreen);
    case 10: return all(MTLTextureSwizzleBlue);
    default: return c;
    }
  }

  void copy_efb(uint32_t val) {
    static const bool off = NJ_ENV("NJ_METAL_NOCOPY") != nullptr;   // to see that the comparison notices
    const auto &c = g_gxregs.copy;
    const long s = gfx::g_scale, x = c.x * s, y = c.y * s;
    const long w = std::min<long>(c.w * s, (long)color_.width - x), h = std::min<long>(c.h * s, (long)color_.height - y);
    if (off || w <= 0 || h <= 0) return;
    const bool half = val & 0x200;
    const long tw = half ? std::max<long>(1, c.w / 2) : c.w, th = half ? std::max<long>(1, c.h / 2) : c.h;
    auto &cache = hle::TexCache::get();
    GLuint name = cache.efb_slot(c.dest);
    if (!name) glGenTextures(1, &name);
    Copy &to = copies_[name];
    to.has_sharp = to.has_colored = false;
    const auto channels = copied_channels(val);
    to.small.use(dev_, (NSUInteger)tw, (NSUInteger)th, channels);
    CopyU u{{(float)x, (float)y, (float)w, (float)h}, {(float)tw, (float)th}, 0, 0};
    if ((g_gxregs.bp[0x43] & 7) == 3) {   // the EFB holds a 24 bit depth: that is what is copied
      run_copy(1, depth_, to.small.tex, u);
      ++stat_.z_copies;
    } else {
      auto halvings = [&](long to_w, long to_h) {
        int n = 0;
        while (w >> (n + 1) >= to_w && h >> (n + 1) >= to_h) ++n;
        return n;
      };
      if (s > 1) {
        CopyU v = u;
        v.halvings = halvings(tw * s, th * s);
        v.dst[0] = (float)(w >> v.halvings);
        v.dst[1] = (float)(h >> v.halvings);
        to.sharp.use(dev_, (NSUInteger)v.dst[0], (NSUInteger)v.dst[1], channels);
        run_copy(0, color_, to.sharp.tex, v);
        to.has_sharp = true;
      }
      u.halvings = halvings(tw, th);
      run_copy(0, color_, to.small.tex, u);
    }
    if (dump_) dump(to.small.tex, val, c.dest);
    cache.register_efb_texture(c.dest, name, (uint32_t)tw, (uint32_t)th, (uint32_t)tw, (uint32_t)th);
    ++stat_.copies;
  }

  // NJ_DUMPCOPIES=<folder>: every copy of the logged picture (F12) as TGA, named and stored as the OpenGL renderer does.
  void dump(id<MTLTexture> t, uint32_t val, uint32_t dest) {
    const NSUInteger w = t.width, h = t.height;
    id<MTLBuffer> out = [dev_ newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> b = [commands_ blitCommandEncoder];
    [b copyFromTexture:t
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(w, h, 1)
                        toBuffer:out
               destinationOffset:0
          destinationBytesPerRow:w * 4
        destinationBytesPerImage:w * h * 4];
    [b endEncoding];
    const uint32_t f = (val >> 3) & 0xF;
    char name[512];
    std::snprintf(name, sizeof name, "%s/copy_%03d_%dx%d_f%u_%08X.tga", NJ_ENV("NJ_DUMPCOPIES"), dumped_++, (int)w, (int)h,
                  (unsigned)(f / 2 + (f & 1) * 8), (unsigned)dest);
    const std::string path = name;
    [commands_ addCompletedHandler:^(id<MTLCommandBuffer>) {
      FILE *file = std::fopen(path.c_str(), "wb");
      if (!file) return;
      const uint8_t head[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 32, 8};
      uint8_t *px = (uint8_t *)out.contents;
      for (size_t i = 0; i < w * h * 4; i += 4) std::swap(px[i], px[i + 2]);
      std::fwrite(head, 1, sizeof head, file);
      std::fwrite(px, 1, w * h * 4, file);
      std::fclose(file);
    }];
  }

  // A copy read as indices into a palette (depth of field). OpenGL reads it back and converts it on the processor.
  id<MTLTexture> colored(Copy &c, const TexUnit &u) {
    const uint32_t entries = u.format == 8 ? 16 : 256;
    uint32_t colors[256] = {};
    const auto &mem = g_gxregs.tlut.mem;
    for (uint32_t i = 0; i < entries; ++i) {
      const uint32_t at = u.tlut_addr + i * 2;
      const Texel t = at + 1 < sizeof mem ? palette_entry((uint16_t)(mem[at] << 8 | mem[at + 1]), u.tlut_fmt) : Texel{255, 0, 255, 255};
      std::memcpy(&colors[i], &t, 4);
    }
    uint32_t key = 2166136261u ^ entries;
    for (uint32_t v : colors) key = (key ^ v) * 16777619u;
    if (c.has_colored && c.palette == key) return c.colored.view;
    c.colored.use(dev_, c.small.tex.width, c.small.tex.height, same_channels());
    CopyU p{};
    p.shift = u.format == 8 ? 4 : 0;
    run_copy(2, c.small.view, c.colored.tex, p, colors);
    ++stat_.palettes;
    c.has_colored = true;
    c.palette = key;
    return c.colored.view;
  }

  // Depth the game asked for (is a light hidden?), on the finished scene. It gets it a picture later, as with OpenGL.
  void read_depth() {
    std::vector<std::pair<int, int>> pts;
    if (peek::rank_mode() || !peek::frame_points(pts)) return;
    end_pass();
    id<MTLBuffer> out = [dev_ newBufferWithLength:pts.size() * 4 options:MTLResourceStorageModeShared];
    id<MTLBlitCommandEncoder> b = [commands_ blitCommandEncoder];
    const long s = gfx::g_scale;
    for (size_t i = 0; i < pts.size(); ++i) {
      const long x = std::clamp<long>(pts[i].first * s + s / 2, 0, (long)depth_.width - 1);
      const long y = std::clamp<long>(pts[i].second * s + s / 2, 0, (long)depth_.height - 1);
      [b copyFromTexture:depth_
                       sourceSlice:0
                       sourceLevel:0
                      sourceOrigin:MTLOriginMake((NSUInteger)x, (NSUInteger)y, 0)
                        sourceSize:MTLSizeMake(1, 1, 1)
                          toBuffer:out
                 destinationOffset:i * 4
            destinationBytesPerRow:4
          destinationBytesPerImage:4];
    }
    [b endEncoding];
    [commands_ addCompletedHandler:^(id<MTLCommandBuffer>) {
      const float *d = (const float *)out.contents;
      peek::render_store(-1, pts, std::vector<float>(d, d + pts.size()));
    }];
    stat_.depth_reads += (unsigned)pts.size();
  }

  // Clear that goes with an EFB copy: its rectangle, and only what may be written.
  void clear_copy_rect() {
    const uint32_t mode = g_gxregs.bp[0x41];
    const bool rgb = mode & 0x08, alpha = (mode & 0x10) && (g_gxregs.bp[0x43] & 7) == 1, z = g_gxregs.bp[0x40] & 0x10;
    if (!rgb && !alpha && !z) return;
    const long s = gfx::g_scale, w = (long)color_.width, h = (long)color_.height;
    const auto &c = g_gxregs.copy;
    const long x0 = std::min<long>(c.x * s, w), y0 = std::min<long>(c.y * s, h);
    const long x1 = std::min<long>((c.x + c.w) * s, w), y1 = std::min<long>((c.y + c.h) * s, h);
    if (x1 <= x0 || y1 <= y0) return;
    id<MTLRenderCommandEncoder> e = pass();
    uint8_t rgba[4];
    ::gx_clear_rgba(rgba);
    struct { float color[4], depth, pad[3]; } u = {{rgba[0] / 255.f, rgba[1] / 255.f, rgba[2] / 255.f, rgba[3] / 255.f}, clear_depth_, {}};
    [e setRenderPipelineState:clear_pipeline(rgb, alpha)];
    [e setDepthStencilState:depth_state(7, z)];
    [e setCullMode:MTLCullModeNone];
    [e setViewport:(MTLViewport){0, 0, (double)w, (double)h, 0, 1}];
    [e setScissorRect:(MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0)}];
    [e setVertexBytes:&u length:sizeof u atIndex:0];
    [e setFragmentBytes:&u length:sizeof u atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e setScissorRect:(MTLScissorRect){0, 0, (NSUInteger)w, (NSUInteger)h}];
    has_valid_ = false;
  }

  id<MTLRenderPipelineState> clear_pipeline(bool rgb, bool alpha) {
    __strong id<MTLRenderPipelineState> &p = clear_[(rgb ? 1 : 0) | (alpha ? 2 : 0)];
    if (p) return p;
    static const char *src = R"(#include <metal_stdlib>
using namespace metal;
struct U { float4 color; float depth; };
vertex float4 v(uint i [[vertex_id]], constant U &u [[buffer(0)]]) {
  return float4(float((i << 1) & 2) * 2 - 1, float(i & 2) * 2 - 1, u.depth, 1);
}
fragment float4 f(constant U &u [[buffer(0)]]) { return u.color; })";
    NSError *err = nil;
    id<MTLLibrary> lib = [dev_ newLibraryWithSource:@(src) options:nil error:&err];
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"v"];
    d.fragmentFunction = [lib newFunctionWithName:@"f"];
    d.colorAttachments[0].pixelFormat = kColor;
    d.colorAttachments[0].writeMask = write_mask(rgb, alpha);
    d.depthAttachmentPixelFormat = kDepth;
    p = [dev_ newRenderPipelineStateWithDescriptor:d error:&err];
    if (!p) { NJ_ERR << "[METAL-N] clear pipeline: " << err.localizedDescription.UTF8String << std::endl; }
    return p;
  }

  static MTLColorWriteMask write_mask(bool rgb, bool alpha) {
    return (rgb ? MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue : MTLColorWriteMaskNone) |
           (alpha ? MTLColorWriteMaskAlpha : MTLColorWriteMaskNone);
  }

  // ---- registers -----------------------------------------------------------------------------------------------------
  // Writing what is already there changes nothing: the batch goes on.
  static bool xf_same(const GxOp &c) {
    const PayloadVec &w = c.payload;
    if (w.empty()) return false;
    for (size_t k = 0; k < w.size(); ++k) {
      const int a = (int)c.reg + (int)k;
      const void *cur;
      if (a < 0x100) cur = &g_gxregs.xfm.pos[a];
      else if (a >= 0x400 && a < 0x460) cur = &g_gxregs.xfm.nrm[a - 0x400];
      else if (a >= 0x500 && a < 0x600) cur = &g_gxregs.xfm.post[a - 0x500];
      else if (a >= 0x600 && a < 0x680) cur = &g_gxregs.xfm.light[(a - 0x600) / 16][(a - 0x600) % 16];
      else if (a >= 0x1000 && a < 0x1100) cur = &g_gxregs.xf[(size_t)(a - 0x1000)];
      else return false;
      if (std::memcmp(&w[k], cur, 4) != 0) return false;
    }
    return true;
  }

  void write_xf(const GxOp &c) {
    const PayloadVec &w = c.payload;
    for (size_t k = 0; k < w.size(); ++k) {
      const int a = (int)c.reg + (int)k;
      const float v = w[k];
      if (a < 0x100) {
        g_gxregs.xfm.pos[a] = v;
        bank_dirty_ = true;
      } else if (a >= 0x400 && a < 0x460) {
        g_gxregs.xfm.nrm[a - 0x400] = v;
      } else if (a >= 0x500 && a < 0x600) {
        g_gxregs.xfm.post[a - 0x500] = v;
      } else if (a >= 0x600 && a < 0x680) {
        g_gxregs.xfm.light[(a - 0x600) / 16][(a - 0x600) % 16] = v;
        ++g_gxregs.xf_gen;
      } else if (a >= 0x1000 && a < 0x1100) {
        std::memcpy(&g_gxregs.xf[(size_t)(a - 0x1000)], &v, 4);
        if (a >= 0x100A && a <= 0x1011) ++g_gxregs.xf_gen;
        if (a >= 0x1020 && a <= 0x1026) {
          g_gxregs.proj.m[a - 0x1020] = v;
          if (a == 0x1026) std::memcpy(&g_gxregs.proj.type, &v, 4);
          g_gxregs.proj.set = true;
        }
      }
    }
  }

  static bool bp_same(uint8_t r, uint32_t val) {   // registers that only hold a state: no copy, clear, token or loading
    const bool pure = r == 0x00 || (r >= 0x06 && r <= 0x0E) || (r >= 0x10 && r <= 0x44) || r == 0x59 || r == 0x5A ||
                      (r >= 0x80 && r <= 0xBB) || (r >= 0xC0 && r <= 0xDF) || (r >= 0xE8 && r <= 0xFD);
    return pure && g_gxregs.bp[r] == val;
  }

  void bp(const GxOp &c) {
    const uint8_t r = (uint8_t)c.reg;
    if (bp_same(r, c.val)) return;
    uint32_t what = kOther;
    if ((r >= 0x80 && r <= 0xBB) || r == 0x64 || r == 0x65) what = kTex;
    else if (r >= 0x40 && r <= 0x42) what = kPe;
    else if (r == 0x0F || (r >= 0x30 && r <= 0x3F)) what = 0;
    close_batch(what);
    if (r == 0x52 && (c.val & 0x4000)) read_depth();
    bp_apply(r, c.val);
    if (r != 0x52) return;
    if (c.val & 0x4000) {   // the picture is finished
      peek::render_xfb_copy();
    } else if (g_gxregs.copy.dest && g_gxregs.copy.w && g_gxregs.copy.h && g_gxregs.copy.w <= 1024 && g_gxregs.copy.h <= 1024) {
      copy_efb(c.val);
      if (c.val & 0x800) {
        clear_copy_rect();
        g_gxregs.clear_pending = false;
      }
    }
  }

  // ---- batches -------------------------------------------------------------------------------------------------------
  void close_batch(uint32_t what) {
    dirty_ |= what;
    if (open_) flush();
    open_ = false;
  }

  void primitive(const GxOp &c) {
    if (c.verts().empty()) return;
    const int topo = topology(c.prim_type);
    if (g_gxregs.xf[0x10] & 0x41 || g_gxregs.xf[0x11] & 0x41) {   // alpha of the vertices
      const auto &v = c.verts();
      const bool ones = std::all_of(v.begin(), v.end(), [](const GxVertex &q) { return q.color[3] == 1.0f; });
      if (ones != ones_) {
        close_batch(kPe);
        ones_ = ones;
      }
    }
    const bool moved = std::memcmp(pos_, c.xf_pos, sizeof pos_) != 0 || std::memcmp(nrm_, c.xf_nrm, sizeof nrm_) != 0;
    if (!open_ || topo != topo_ || moved) {
      if (open_) flush();
      if (moved || !draw_u_.buf) {
        std::memcpy(pos_, c.xf_pos, sizeof pos_);
        std::memcpy(nrm_, c.xf_nrm, sizeof nrm_);
        DrawU u{};
        for (int col = 0; col < 4; ++col)
          for (int row = 0; row < 3; ++row) u.pos[col * 4 + row] = pos_[row * 4 + col];
        u.pos[15] = 1.f;
        for (int col = 0; col < 3; ++col)
          for (int row = 0; row < 3; ++row) u.nrm[col * 4 + row] = nrm_[row * 3 + col];
        draw_u_ = put(&u, sizeof u, 256);
      }
      topo_ = topo;
      const bool soft = topo == 0 && character(c);
      if (soft != soft_) dirty_ |= kOther;
      soft_ = soft;
      bind_state();
      open_ = true;
    }
    if (!ready(want_.pipeline)) {
      ++stat_.skipped;
      return;
    }
    const uint32_t kept = soft_ ? kNone : resident(c);
    if ((kept != kNone) != kept_) {   // the other vertices: same state, another buffer
      flush();
      kept_ = kept != kNone;
    }
    if (kept_) triangles(c.prim_type, kept, (uint32_t)c.verts().size());
    else push(c);
  }

  void flush() {
    if (indices_.empty()) {
      vertices_.clear();
      return;
    }
    static const bool apart = NJ_ENV("NJ_METAL_SMOOTHHERE") == nullptr;
    if (apart && soft_ && !kept_ && want_.cull != 3 && near()) {
      soften();
      return;
    }
    if (soft_ && want_.cull != 3 && near()) {
      const auto t0 = Clock::now();
      stat_.smooth_vertices += (uint32_t)vertices_.size();
      smooth::refine(vertices_, indices_, 0, 0);
      stat_.smooth_ms += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }
    if (want_.cull != 3) {
      id<MTLRenderCommandEncoder> e = pass();
      send_state(e);
      const Piece v = kept_ ? Piece{kept_buf_, 0} : put(vertices_.data(), vertices_.size() * sizeof(Vertex), 16);
      const Piece i = put(indices_.data(), indices_.size() * 4, 4);
      [e setVertexBuffer:v.buf offset:v.at atIndex:0];
      [e drawIndexedPrimitives:topo_ == 0 ? MTLPrimitiveTypeTriangle : topo_ == 1 ? MTLPrimitiveTypeLine : MTLPrimitiveTypePoint
                    indexCount:indices_.size()
                     indexType:MTLIndexTypeUInt32
                   indexBuffer:i.buf
             indexBufferOffset:i.at];
      ++stat_.batches;
    }
    vertices_.clear();
    indices_.clear();
  }

  // The curved triangles are made by other cores while this one goes on with the picture: the draw is written now, with room for the most
  // there can be, and end_picture() waits for the vertices before the GPU gets them. What is left of the room is triangles without a surface.
  struct Soft {
    std::vector<Vertex> v;
    std::vector<uint32_t> i;
    Vertex *to_v = nullptr;
    uint32_t *to_i = nullptr;
    size_t most_i = 0;
  };
  void soften() {
    stat_.smooth_vertices += (uint32_t)vertices_.size();
    if (soft_n_ == softs_.size()) softs_.push_back(std::make_unique<Soft>());
    Soft *job = softs_[soft_n_++].get();
    const size_t triangles = indices_.size() / 3, most_v = vertices_.size() + triangles * smooth::kFine;
    job->v.assign(vertices_.begin(), vertices_.end());   // not swapped: each list would end up as large as the largest, hundreds of megabytes
    job->i.assign(indices_.begin(), indices_.end());
    vertices_.clear();
    indices_.clear();
    job->most_i = triangles * smooth::kCut * smooth::kCut * 3;
    const Piece v = put(nullptr, most_v * sizeof(Vertex), 16);
    const Piece i = put(nullptr, job->most_i * 4, 4);
    job->to_v = (Vertex *)((uint8_t *)v.buf.contents + v.at);
    job->to_i = (uint32_t *)((uint8_t *)i.buf.contents + i.at);
    id<MTLRenderCommandEncoder> e = pass();
    send_state(e);
    [e setVertexBuffer:v.buf offset:v.at atIndex:0];
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:job->most_i indexType:MTLIndexTypeUInt32 indexBuffer:i.buf indexBufferOffset:i.at];
    ++stat_.batches;
    dispatch_group_async(soft_group_, soft_queue_, ^{
      static thread_local std::vector<Vertex> fine;   // the finer triangles only on their way to the GPU
      static thread_local std::vector<uint32_t> index;
      fine.assign(job->v.begin(), job->v.end());
      index.assign(job->i.begin(), job->i.end());
      smooth::refine(fine, index, 0, 0);
      std::memcpy(job->to_v, fine.data(), fine.size() * sizeof(Vertex));
      std::memcpy(job->to_i, index.data(), index.size() * 4);
      std::memset(job->to_i + index.size(), 0, (job->most_i - index.size()) * 4);
    });
  }
  std::vector<std::unique_ptr<Soft>> softs_;
  size_t soft_n_ = 0;
  dispatch_group_t soft_group_ = dispatch_group_create();
  dispatch_queue_t soft_queue_ =
      dispatch_queue_create("nightjar.smooth", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_CONCURRENT, QOS_CLASS_USER_INTERACTIVE, 0));

  void send_state(id<MTLRenderCommandEncoder> e) {
    const Bindings &w = want_;
    const bool all = !has_valid_;
    if (all || has_.pipeline != w.pipeline) [e setRenderPipelineState:w.pipeline->pso];
    if (all || has_.depth != w.depth) [e setDepthStencilState:w.depth];
    if (all || has_.cull != w.cull) {
      [e setCullMode:w.cull == 0 ? MTLCullModeNone : MTLCullModeBack];
      [e setFrontFacingWinding:w.cull == 2 ? MTLWindingCounterClockwise : MTLWindingClockwise];
    }
    if (all || has_.const_alpha != w.const_alpha) [e setBlendColorRed:0 green:0 blue:0 alpha:w.const_alpha];
    if (all || std::memcmp(&has_.view, &w.view, sizeof w.view) != 0) [e setViewport:w.view];
    if (all || has_.point_size != w.point_size) [e setVertexBytes:&w.point_size length:4 atIndex:3];
    for (NSUInteger i = 0; i < 8; ++i) {
      if (all || has_.tex[i] != w.tex[i]) [e setFragmentTexture:w.tex[i] atIndex:i];
      if (all || has_.smp[i] != w.smp[i]) [e setFragmentSamplerState:w.smp[i] atIndex:i];
    }
    [e setVertexBuffer:vertex_u_.buf offset:vertex_u_.at atIndex:1];
    [e setVertexBuffer:draw_u_.buf offset:draw_u_.at atIndex:2];
    [e setFragmentBuffer:fragment_u_.buf offset:fragment_u_.at atIndex:0];
    has_ = w;
    has_valid_ = true;
  }

  // ---- vertices ------------------------------------------------------------------------------------------------------
  // ---- vertices that stay --------------------------------------------------------------------------------------------
  // The rooms are drawn again and again with the same vertices: they are written once and stay with the GPU. Known by their content, only for
  // those that the shader transforms (they depend on nothing else) and that nobody changes (shared by the cache of the decoder).
  static constexpr uint32_t kNone = ~0u, kKeptVertices = (64u << 20) / sizeof(Vertex);
  struct Kept {
    uint64_t seen = 0;   // last picture
    uint32_t count = 0, first = kNone, times = 0;
  };
  uint32_t resident(const GxOp &c) {
    static const bool off = NJ_ENV("NJ_METAL_NOKEEP") != nullptr;
    if (off || !kept_buf_ || !c.geom_hash || !c.shared_vertices) return kNone;
    const auto &src = *c.shared_vertices;
    const uint32_t n = (uint32_t)src.size();
    if (!n || !src[0].pretransformed) return kNone;
    Kept &k = kept_at_[c.geom_hash];
    if (k.count != n) k = {0, n, kNone, 0};
    if (k.first != kNone) return k.seen = picture_, k.first;
    if (k.seen != picture_) k.seen = picture_, ++k.times;
    if (k.times < 3) return kNone;   // a shape that changes is drawn in two pictures at most
    if (kept_used_ + n > kept_room()) return kept_full_ = true, kNone;
    const auto t0 = Clock::now();
    Vertex *to = (Vertex *)kept_buf_.contents + kept_used_;
    for (uint32_t i = 0; i < n; ++i) {
      Vertex v{};
      vertex(src[i], v);
      to[i] = v;
    }
    k.first = kept_used_;
    kept_used_ += n;
    kept_now_ += n;
    part_[2] += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return k.first;
  }
  // Before a picture. A full buffer is left to the pictures that still use it.
  void tidy_kept() {
    if (!kept_buf_ || kept_full_) {
      kept_buf_ = [dev_ newBufferWithLength:kKeptVertices * sizeof(Vertex) options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
      kept_at_.clear();
      kept_used_ = 0;
      kept_full_ = false;
    } else if (kept_at_.size() > kept_most_) {
      for (auto it = kept_at_.begin(); it != kept_at_.end();) it = it->second.first == kNone && it->second.seen + 4 < picture_ ? kept_at_.erase(it) : std::next(it);
      kept_most_ = kept_at_.size() + 20000;
    }
  }
  static uint32_t kept_room() {
    static const uint32_t most = std::min<uint32_t>(kKeptVertices, (uint32_t)env_int("NJ_KEPT_VERTICES", (int)kKeptVertices));   // tests: fills up sooner
    return most;
  }
  double part_[4] = {};   // of this picture, in ms: wait for the GPU, textures, shapes written to stay, wait for the smooth characters
  uint32_t kept_now_ = 0;
  uint64_t slow_logged_ = 0;
  std::unordered_map<uint64_t, Kept> kept_at_;
  id<MTLBuffer> kept_buf_ = nil;
  uint32_t kept_used_ = 0;
  size_t kept_most_ = 20000;
  bool kept_ = false, kept_full_ = false;

  void push(const GxOp &c) {
    const uint8_t prim = c.prim_type;
    if (prim < 0x80 || prim > 0xB8 || (prim & 7) != 0 || prim == 0x88) return;
    const auto &src = c.verts();
    const uint32_t n = (uint32_t)src.size(), first = (uint32_t)vertices_.size();
    vertices_.resize(first + n);
    for (uint32_t i = 0; i < n; ++i) vertex(src[i], vertices_[first + i]);
    triangles(prim, first, n);
  }

  void triangles(uint8_t prim, uint32_t first, uint32_t n) {
    if (prim < 0x80 || prim > 0xB8 || (prim & 7) != 0 || prim == 0x88) return;
    const size_t had = indices_.size();
    indices_.resize(had + (size_t)n * 3);
    uint32_t *const start = indices_.data() + had, *to = start;
    const auto add = [&](uint32_t a, uint32_t b, uint32_t c) { to[0] = first + a, to[1] = first + b, to[2] = first + c, to += 3; };
    switch (prim) {
    case 0x80: for (uint32_t q = 0; q + 3 < n; q += 4) add(q, q + 1, q + 2), add(q + 2, q + 3, q); break;
    case 0x90: for (uint32_t t = 0; t + 2 < n; t += 3) add(t, t + 1, t + 2); break;
    case 0x98:
      for (uint32_t k = 2; k < n; ++k) k % 2 ? add(k - 1, k - 2, k) : add(k - 2, k - 1, k);
      break;
    case 0xA0: for (uint32_t k = 2; k < n; ++k) add(0, k - 1, k); break;
    case 0xA8: for (uint32_t k = 0; k + 1 < n; k += 2) *to++ = first + k, *to++ = first + k + 1; break;
    case 0xB0: for (uint32_t k = 1; k < n; ++k) *to++ = first + k - 1, *to++ = first + k; break;
    default: for (uint32_t k = 0; k < n; ++k) *to++ = first + k; break;
    }
    indices_.resize(had + (size_t)(to - start));
  }

  // Characters, "improved": the triangles are cut only where one could see it, some eight metres away.
  bool near() const {
    const float *p = vertices_[0].pos;
    return -(pos_[8] * p[0] + pos_[9] * p[1] + pos_[10] * p[2] + pos_[11]) < 8000.0f;
  }
  // The game bends its characters by itself: their vertices are not the same from one picture to the next, those of a room are. Asked for the
  // first strip of a batch, known by its size and its place on the texture.
  bool character(const GxOp &c) {
    if (!gfx::g_characters || !perspective()) return false;
    const auto &v = c.verts();
    if (!v[0].has_nrm || !v[0].has_pos || !v[0].has_tex[0]) return false;
    const size_t at[3] = {0, v.size() / 2, v.size() - 1};
    uint64_t key = v.size(), shape = 1469598103934665603ull;
    const auto mix = [](uint64_t h, float f) {
      uint32_t b;
      std::memcpy(&b, &f, 4);
      return (h ^ b ^ (h >> 29)) * 1099511628211ull;
    };
    for (const size_t i : at) {
      for (int k = 0; k < 2; ++k) key = mix(key, v[i].tex[0][k]);
      for (int k = 0; k < 3; ++k) shape = mix(shape, v[i].pos[k]);
    }
    if (shapes_.size() > 20000) shapes_.clear();
    Shape &s = shapes_[key];
    if (s.picture != drawn_) {   // over the last pictures, those where none of these was as in the one before
      if (s.now && s.fresh) ++s.moved;
      if (++s.seen >= (s.most > 1 ? 24 : 5)) {
        if (s.moved * 3 >= s.seen) s.soft = true;
        s.seen = s.moved = 0;
      }
      s.before = std::min(s.now, 4);
      s.turn = 1 - s.turn;   // the older ones are at 1 - turn
      s.now = 0;
      s.fresh = s.before > 0;
      s.picture = drawn_;
    }
    for (int i = 0; i < s.before; ++i) s.fresh = s.fresh && s.shape[1 - s.turn][i] != shape;
    if (s.now < 4) s.shape[s.turn][s.now] = shape;
    s.most = std::max(s.most, ++s.now);
    return s.soft;
  }
  struct Shape {
    uint64_t shape[2][4] = {}, picture = 0;   // of up to four pieces that look the same, in this picture and the one before
    int turn = 0, now = 0, before = 0, most = 0, seen = 0, moved = 0;
    bool fresh = false, soft = false;
  };
  std::unordered_map<uint64_t, Shape> shapes_;
  bool soft_ = false;
  bool ones_ = false;   // the vertices of the batch have an alpha of 1
  float solid_ = 0;     // so has all it draws: the alpha to write
  uint64_t drawn_ = 0;
  static void vertex(const GxVertex &s, Vertex &v) {   // v is zero
    if (s.has_color) std::copy_n(s.color, 4, v.color);
    else std::fill_n(v.color, 4, 1.f);
    if (s.has_nrm) {
      const int nb = 3 * (s.posMtxIdx & 31);
      const bool xf = !s.pretransformed && nb + 9 <= 96;
      for (int k = 0; k < 3; ++k) {
        const float *r = g_gxregs.xfm.nrm + nb + k * 3;
        v.nrm[k] = xf ? s.norm[0] * r[0] + s.norm[1] * r[1] + s.norm[2] * r[2] : s.norm[k];
      }
      std::copy_n(s.obj_norm, 3, v.obj_nrm);
    }
    if (s.has_tex[0]) std::copy_n(s.tex[0], 2, v.uv);
    std::copy_n(s.obj_pos, 3, v.obj_pos);
    std::memcpy(v.tidx, s.texMtxIdx, 8);
    const int pb = 4 * s.posMtxIdx;
    const bool xf = !s.pretransformed && s.has_pos && pb + 12 <= 256;
    for (int k = 0; k < 3; ++k) {
      const float *r = g_gxregs.xfm.pos + pb + k * 4;
      v.pos[k] = xf ? s.pos[0] * r[0] + s.pos[1] * r[1] + s.pos[2] * r[2] + r[3] : s.pos[k];
    }
  }

  // ---- state of a batch ----------------------------------------------------------------------------------------------
  void bind_state() {
    const uint32_t d = dirty_;
    dirty_ = 0;
    if (d & (kTex | kOther)) {
      const auto t0 = Clock::now();
      bind_textures();
      part_[1] += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }
    if (d & (kPe | kOther)) want_.depth = depth_state((g_gxregs.bp[0x40] & 1) ? (g_gxregs.bp[0x40] >> 1) & 7 : 7,
                                                     (g_gxregs.bp[0x40] & 0x11) == 0x11);
    if (d & kOther) {
      program_ = program();
      set_viewport();
      want_.cull = g_gxregs.cull;
      const float ps = (float)((g_gxregs.bp[0x22] >> 8) & 0xFF) / 6.0f * (float)gfx::g_scale;
      want_.point_size = std::max(ps, 1.0f);
      vertex_uniforms();
    }
    if (d & (kPe | kOther)) want_.pipeline = pipeline();
    if ((d & (kTex | kOther)) || !fragment_u_.buf || solid_ != fu_sent_.detail[2]) fragment_uniforms();
    if (!vertex_u_.buf) vertex_uniforms();
  }

  void set_viewport() {
    float v[6];
    std::memcpy(v, &g_gxregs.xf[0x1A], sizeof v);
    if (v[0] == 0.0f || v[1] == 0.0f) {   // never set: all of the EFB
      want_.view = {0, 0, (double)color_.width, (double)color_.height, 0, 1};
      return;
    }
    float x = v[3] - v[0] - 342.0f, y = v[4] + v[1] - 342.0f, w = 2.0f * v[0], h = -2.0f * v[1];
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    const float s = (float)gfx::g_scale;
    // Rounded as the OpenGL renderer does, from the bottom.
    const long gx = std::lround(x * s), gy = std::lround((480.0f - (y + h)) * s), gw = std::lround(w * s), gh = std::lround(h * s);
    auto unit = [](float z) { return (double)std::clamp(z / 16777215.0f, 0.0f, 1.0f); };
    want_.view = {(double)gx, (double)((long)color_.height - gy - gh), (double)gw, (double)gh, unit(v[5] - v[2]), unit(v[5])};
  }

  id<MTLDepthStencilState> depth_state(uint32_t fn, bool write) {
    __strong id<MTLDepthStencilState> &st = depth_states_[fn * 2 + (write ? 1 : 0)];
    if (!st) {
      static const MTLCompareFunction k[8] = {MTLCompareFunctionNever,        MTLCompareFunctionLess,
                                              MTLCompareFunctionEqual,        MTLCompareFunctionLessEqual,
                                              MTLCompareFunctionGreater,      MTLCompareFunctionNotEqual,
                                              MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways};
      MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
      d.depthCompareFunction = k[fn];
      d.depthWriteEnabled = write;
      st = [dev_ newDepthStencilStateWithDescriptor:d];
    }
    return st;
  }

  id<MTLSamplerState> sampler(uint32_t tm0, uint32_t tm1, uint32_t levels, bool hd, bool efb) {
    const uint64_t key = ((uint64_t)(tm0 & 0x1FF) << 32) | (tm1 & 0xFFFF) | ((uint64_t)(levels > 1) << 48) |
                         ((uint64_t)hd << 49) | ((uint64_t)efb << 50) | ((uint64_t)gfx::g_aniso << 51);
    __strong id<MTLSamplerState> &st = samplers_[key];
    if (st) return st;
    MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
    auto wrap = [](uint32_t m) {
      return m == 0 ? MTLSamplerAddressModeClampToEdge : m == 2 ? MTLSamplerAddressModeMirrorRepeat : MTLSamplerAddressModeRepeat;
    };
    d.sAddressMode = efb ? MTLSamplerAddressModeClampToEdge : wrap(tm0 & 3);
    d.tAddressMode = efb ? MTLSamplerAddressModeClampToEdge : wrap((tm0 >> 2) & 3);
    d.magFilter = (tm0 >> 4) & 1 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    const uint32_t min = (tm0 >> 5) & 7, mips = min & 3;
    bool linear = min & 4;
    d.mipFilter = MTLSamplerMipFilterNotMipmapped;
    if (hd) {
      linear = true;
      d.mipFilter = MTLSamplerMipFilterLinear;
    } else if (mips && levels > 1) {
      d.mipFilter = mips == 1 ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
      d.lodMinClamp = (float)(tm1 & 0xFF) / 16.0f;
      d.lodMaxClamp = std::max(d.lodMinClamp, (float)((tm1 >> 8) & 0xFF) / 16.0f);
    }
    d.minFilter = linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    const bool no_aniso = efb || (!linear && d.mipFilter != MTLSamplerMipFilterLinear);
    d.maxAnisotropy = no_aniso ? 1 : (NSUInteger)std::clamp(gfx::g_aniso, 1, 16);
    return st = [dev_ newSamplerStateWithDescriptor:d];
  }

  void bind_textures() {
    if (!g_guest) return;
    uint32_t used = 0;
    const int stages = g_gxregs.n_tev ? g_gxregs.n_tev : 1;
    for (int s = 0; s < stages && s < 16; ++s)
      if (g_gxregs.tev[s].tex_map != 0xFF) used |= 1u << (g_gxregs.tev[s].tex_map & 7);
    const int indirect = (int)((g_gxregs.bp[0x00] >> 16) & 7);
    for (int k = 0; k < indirect && k < 4; ++k) used |= 1u << ((g_gxregs.bp[0x27] >> (6 * k)) & 7);
    auto &cache = hle::TexCache::get();
    for (int i = 0; i < 8; ++i) {
      const TexUnit &u = g_gxregs.tex_units[(size_t)i];
      if (!(used & (1u << i)) || !u.data_addr || !u.width || !u.height) continue;
      const uint32_t tm0 = g_gxregs.bp[(size_t)((i < 4 ? 0x80 : 0xA0) + (i & 3))];
      const uint32_t tm1 = g_gxregs.bp[(size_t)((i < 4 ? 0x84 : 0xA4) + (i & 3))];
      uint32_t levels = 1;
      if ((tm0 >> 5) & 3) {
        uint32_t full = 1;
        for (uint32_t m = std::max(u.width, u.height); m > 1; m >>= 1) ++full;
        levels = std::min(full, 1u + (uint32_t)((float)((tm1 >> 8) & 0xFF) / 16.0f));
      }
      if (const GLuint copy = cache.find_efb_texture(u.data_addr)) {
        Copy &c = copies_[copy];
        const bool indexed = u.format == 8 || u.format == 9;
        want_.tex[i] = indexed ? colored(c, u) : c.has_sharp && perspective() ? c.sharp.view : c.small.view;
        want_.smp[i] = sampler(tm0, tm1, 1, false, !indexed);
        bias_[i] = 0;
        continue;
      }
      const uint32_t name = cache.get_texture(*g_guest, u, levels);
      id<MTLTexture> t = metal_native::texture_named(name);
      if (!t) {
        want_.tex[i] = no_texture_;
        continue;
      }
      const uint32_t have = cache.levels_of(name);
      want_.tex[i] = t;
      want_.smp[i] = sampler(tm0, tm1, have, cache.is_hd(name), false);
      static const bool no_bias = NJ_ENV("NJ_METAL_NOBIAS") != nullptr;   // ANGLE has none: to compare with it
      bias_[i] = have > 1 && !no_bias ? (float)(int8_t)((tm0 >> 9) & 0xFF) / 32.0f : 0.0f;
    }
  }

  // ---- uniforms ------------------------------------------------------------------------------------------------------
  // GX depth goes from -1 to 0: stretched to OpenGL's -1..1 here, and brought to Metal's 0..1 at the end of the vertex program,
  // so that the program reads the same matrix in both.
  static void projection(float *m) {
    const Projection &pr = g_gxregs.proj;
    const float *c = pr.m;
    std::fill_n(m, 16, 0.f);
    m[0] = m[5] = m[10] = m[15] = 1.f;
    if (!pr.set) return;
    const bool persp = pr.type == 0;
    m[0] = c[0];
    m[5] = c[2];
    m[persp ? 8 : 12] = c[1];
    m[persp ? 9 : 13] = c[3];
    m[10] = persp ? 2.0f * c[4] - 1.0f : 2.0f * c[4];
    m[14] = persp ? 2.0f * c[5] : 2.0f * c[5] + 1.0f;
    m[11] = persp ? -1.0f : 0.0f;
    m[15] = persp ? 0.0f : 1.0f;
  }

  static bool loaded(const float *m, int n) {
    return std::any_of(m, m + n, [](float v) { return v != 0.0f; });
  }
  static void identity(float *rows) {
    std::fill_n(rows, 12, 0.f);
    rows[0] = rows[5] = rows[10] = 1.f;
  }

  void vertex_uniforms() {
    VertexU &u = vu_;
    projection(u.mvp);
    if (bank_dirty_) {   // position matrices and matrices never loaded are read as identity by the texture generators
      bank_dirty_ = false;
      std::memcpy(u.bank, g_gxregs.xfm.pos, sizeof u.bank);
      for (int i = 0; i + 3 <= 64; i += 3)
        if (i < 30 || !loaded(&g_gxregs.xfm.pos[i * 4], 12)) identity(u.bank[i]);
    }
    const int gens = std::min<int>(g_gxregs.n_texgen, 8);
    for (int i = 0; i < 8; ++i) {
      identity(u.post[i * 3]);
      const uint32_t at = (g_gxregs.xf[(size_t)(0x50 + i)] & 0x3F) * 4;
      if (i < gens && at + 12 <= 256 && loaded(&g_gxregs.xfm.post[at], 12))
        std::memcpy(u.post[i * 3], &g_gxregs.xfm.post[at], 12 * sizeof(float));
    }
    if (xf_gen_ != g_gxregs.xf_gen) {
      xf_gen_ = g_gxregs.xf_gen;
      for (int i = 0; i < 2; ++i) {
        unpack_rgba8(g_gxregs.xf[(size_t)(0x0A + i)], u.amb[i]);
        unpack_rgba8(g_gxregs.xf[(size_t)(0x0C + i)], u.mat[i]);
      }
      for (int i = 0; i < 4; ++i) u.ctrl[i] = (int32_t)g_gxregs.xf[(size_t)(0x0E + i)];
      for (int l = 0; l < 8; ++l) {
        const float *s = g_gxregs.xfm.light[l];
        uint32_t rgba;
        std::memcpy(&rgba, &s[3], 4);
        unpack_rgba8(rgba, u.light_col[l]);
        std::copy_n(s + 4, 3, u.light_cos[l]);
        std::copy_n(s + 7, 3, u.light_dist[l]);
        std::copy_n(s + 10, 3, u.light_pos[l]);
        std::copy_n(s + 13, 3, u.light_dir[l]);
      }
    }
    if (!vertex_u_.buf || std::memcmp(&u, &vu_sent_, sizeof u) != 0) {
      vertex_u_ = put(&u, sizeof u, 256);
      vu_sent_ = u;
    }
  }

  void fragment_uniforms() {
    FragmentU u{};
    if (soft_) u.detail[0] = 1.0f, u.detail[1] = 1.1f;
    u.detail[2] = solid_;
    projection(u.mvp);
    u.alpha_ref[0] = (float)g_gxregs.atest.ref[0] / 255.0f;
    u.alpha_ref[1] = (float)g_gxregs.atest.ref[1] / 255.0f;
    for (int m = 0; m < 3; ++m) {   // indirect matrices: signed 11 bit elements, a common exponent
      const uint32_t r[3] = {g_gxregs.bp[(size_t)(6 + m * 3)], g_gxregs.bp[(size_t)(7 + m * 3)], g_gxregs.bp[(size_t)(8 + m * 3)]};
      auto s11 = [](uint32_t v) {
        const int x = (int)(v & 0x7FF);
        return (float)(x & 0x400 ? x - 0x800 : x) / 1024.0f;
      };
      for (int k = 0; k < 3; ++k) {
        u.ind[m * 2][k] = s11(r[k]);
        u.ind[m * 2 + 1][k] = s11(r[k] >> 11);
      }
      u.ind[m * 2][3] = std::ldexp(1.0f, (int)(((r[0] >> 22) & 3) | (((r[1] >> 22) & 3) << 2) | (((r[2] >> 22) & 3) << 4)) - 17);
    }
    for (int t = 0; t < 8; ++t) {
      const TexUnit &s = g_gxregs.tex_units[(size_t)t];
      u.tex_size[t][0] = s.width ? (float)s.width : 1.0f;
      u.tex_size[t][1] = s.height ? (float)s.height : 1.0f;
      uint32_t w = 0, h = 0;
      const bool copy = s.width && s.height && hle::TexCache::get().efb_dims(s.data_addr, w, h) && w && h;
      u.tex_size[t][2] = copy ? (float)s.width / (float)w : 1.0f;
      u.tex_size[t][3] = copy ? (float)s.height / (float)h : 1.0f;
    }
    for (int r = 0; r < 4; ++r) {
      tev_pair(g_gxregs.tev_reg[r * 2], g_gxregs.tev_reg[r * 2 + 1], u.color[r]);
      tev_pair(g_gxregs.tev_konst[r * 2], g_gxregs.tev_konst[r * 2 + 1], u.konst[r]);
    }
    const uint32_t f0 = g_gxregs.bp[0xEE], f3 = g_gxregs.bp[0xF1], fc = g_gxregs.bp[0xF2];
    auto fog_float = [](uint32_t reg) {
      const uint32_t bits = (((reg >> 19) & 1u) << 31) | (((reg >> 11) & 0xFFu) << 23) | ((reg & 0x7FFu) << 12);
      float f;
      std::memcpy(&f, &bits, 4);
      return f;
    };
    u.fog_f[0] = fog_float(f0);
    u.fog_f[1] = fog_float(f3);
    if (((f0 >> 11) & 0xFF) == 255 && ((f3 >> 11) & 0xFF) == 255) {
      u.fog_f[0] = 0.0f;
      u.fog_f[1] = (!((f0 >> 19) & 1) && !((f3 >> 19) & 1)) ? -1e30f : 1e30f;
    }
    u.fog_i[1] = (int32_t)(g_gxregs.bp[0xEF] & 0xFFFFFF);
    u.fog_i[3] = (int32_t)(g_gxregs.bp[0xF0] & 0x1F);
    for (int k = 0; k < 3; ++k) u.fog_color[k] = (float)((fc >> (16 - 8 * k)) & 0xFF) / 255.f;
    u.fog_color[3] = 1.0f;
    if (perspective_fog()) u.fog_f[2] = u.fog_f[0] * std::exp2((float)u.fog_i[3]) / (-0.5f * u.mvp[14]);
    std::copy_n(bias_, 8, u.bias);
    if (!fragment_u_.buf || std::memcmp(&u, &fu_sent_, sizeof u) != 0) {
      fragment_u_ = put(&u, sizeof u, 256);
      fu_sent_ = u;
    }
  }

  // ---- programs and pipelines ----------------------------------------------------------------------------------------
  struct Program {
    std::string vs, fs;   // Metal source
    uint64_t key = 0;
    std::string glsl_vs, glsl_fs;   // what it comes from, for the list on disk
    bool saved = false;
    const bool foggy = fs.find("#ifndef FLAT") != std::string::npos;
  };

  Program *program() {
    const uint64_t state = g_gxregs.GetShaderHash(0);
    if (const auto it = by_state_.find(state); it != by_state_.end()) return it->second;
    const ShaderPair src = build_tev_program(g_gxregs, 0);
    const std::hash<std::string> h;
    const uint64_t key = h(src.vs_text) * 1099511628211ull ^ h(src.fs_text);   // several states give the same text
    auto &p = by_source_[key];
    if (!p) {
      p = new Program{tev_vertex_msl(src.vs_text), tev_fragment_msl(src.fs_text), key, src.vs_text, src.fs_text};
      if (p->vs.empty() || p->fs.empty()) { NJ_ERR << "[METAL-N] shader text not recognised" << std::endl; }
    }
    return by_state_[state] = p;
  }

  struct Blend {
    bool on = false;
    MTLBlendFactor src = MTLBlendFactorOne, dst = MTLBlendFactorZero, src_a = MTLBlendFactorOne, dst_a = MTLBlendFactorZero;
    MTLBlendOperation op = MTLBlendOperationAdd, op_a = MTLBlendOperationAdd;
    MTLColorWriteMask mask = MTLColorWriteMaskAll;
    bool detailed = false;   // the improved characters: finer textures
    bool flat = false;       // fog without perspective
    bool solid = false;      // the alpha is 1 everywhere: no test
  };

  static bool perspective_fog() { return perspective() && g_gxregs.proj.m[5] != 0.0f; }

  // ---- what the game blends though nothing shows through ----------------------------------------------------------------
  // The game asks for blending nearly everywhere, and so the GPU has to work out every hidden surface too. Where the alpha can only be 1
  // the result of the blend is the colour itself: without it, the picture is the same and what is hidden costs nothing.
  struct Range { float lo, hi; };

  // The alpha of colour channel `ch` (gx_channel in the vertex shader). `one`: that of all the vertices is 1.
  static Range channel_alpha(int ch, bool one) {
    const uint32_t cc = g_gxregs.xf[(size_t)(0x0E + ch)], ac = g_gxregs.xf[(size_t)(0x10 + ch)];
    const auto full = [&](bool vertex, size_t reg) { return vertex ? one : (g_gxregs.xf[reg] & 0xFF) == 0xFF; };
    if (!full(ac & 1, (size_t)(0x0C + ch)) || ((ac & 2) && !full(ac & 0x40, (size_t)(0x0A + ch)))) return {0, 1};
    if (cc & 2) {   // the lights add to it: they must not take away
      const uint32_t dif = (cc >> 7) & 3, att = (cc >> 9) & 3, mask = ((cc >> 2) & 15) | (((cc >> 11) & 15) << 4);
      for (int l = 0; l < 8; ++l) {
        if (!(mask >> l & 1)) continue;
        const float *p = g_gxregs.xfm.light[l];
        uint32_t rgba;
        std::memcpy(&rgba, &p[3], 4);
        if (!(rgba & 0xFF)) continue;
        if (dif == 1 || ((att & 1) && !(p[7] >= 0 && p[8] >= 0 && p[9] >= 0))) return {0, 1};
      }
    }
    return {1, 1};
  }

  static Range tev_alpha(bool one) {   // what comes out of the last stage, whatever the textures hold
    const Range any{0, 1};
    const Range chan[3] = {channel_alpha(0, one), channel_alpha(1, one), {1, 1}};
    Range reg[4];
    float c[4];
    for (int i = 0; i < 4; ++i) {
      tev_pair(g_gxregs.tev_reg[i * 2], g_gxregs.tev_reg[i * 2 + 1], c);
      reg[i] = {c[3], c[3]};
    }
    const auto alpha_kept = [](uint32_t table) {   // the swizzle leaves alpha where it is (tev_shader_gen.cpp)
      const uint32_t lo = g_gxregs.bp[(size_t)(0xF6 + 2 * table)], hi = g_gxregs.bp[(size_t)(0xF7 + 2 * table)];
      return !((lo | hi) & 0x80000000u) || ((hi >> 2) & 3) == 3;
    };
    const int stages = g_gxregs.n_tev ? g_gxregs.n_tev : 1;
    for (int i = 0; i < stages && i < 16; ++i) {
      const TevStage &s = g_gxregs.tev[i];
      const Range ras = s.chan >= 2 ? chan[2] : alpha_kept(g_gxregs.bp[(size_t)(0xC1 + 2 * i)] & 3) ? chan[s.chan] : any;
      Range in[4];
      for (int k = 0; k < 4; ++k) {
        const int sel = s.alpha.in[k];
        in[k] = sel < 4 ? reg[sel] : sel == 4 ? any : sel == 5 ? ras : Range{0, 0};
        if (sel != 6) continue;
        const uint32_t konst = (g_gxregs.bp[(size_t)(0xF6 + i / 2)] >> ((i % 2 ? 14 : 4) + 5)) & 0x1F;
        float v = konst <= 7 ? (float)(8 - konst) / 8.0f : 0.0f;
        if (konst >= 16) {
          const size_t which = (konst - 16) % 4;
          tev_pair(g_gxregs.tev_konst[which * 2], g_gxregs.tev_konst[which * 2 + 1], c);
          v = c[(konst - 16) / 4];
        }
        in[k] = {v, v};
      }
      Range m{1e9f, -1e9f};   // mix(a, b, c): its extremes are at theirs
      for (int k = 0; k < 8; ++k) {
        const float a = k & 1 ? in[0].hi : in[0].lo, b = k & 2 ? in[1].hi : in[1].lo, t = k & 4 ? in[2].hi : in[2].lo, v = a + (b - a) * t;
        m = {std::min(m.lo, v), std::max(m.hi, v)};
      }
      const float bias = s.alpha.bias == 1 ? 0.5f : s.alpha.bias == 2 ? -0.5f : 0.0f;
      const float scale = s.alpha.scale == 1 ? 2.0f : s.alpha.scale == 2 ? 4.0f : s.alpha.scale == 3 ? 0.5f : 1.0f;
      Range out = s.alpha.op == 1 ? Range{in[3].lo - m.hi, in[3].hi - m.lo} : Range{in[3].lo + m.lo, in[3].hi + m.hi};
      out = {(out.lo + bias) * scale, (out.hi + bias) * scale};
      if (s.alpha.clamp == 1) out = {std::clamp(out.lo, 0.0f, 1.0f), std::clamp(out.hi, 0.0f, 1.0f)};
      reg[s.alpha.dest & 3] = out;
    }
    return reg[0];
  }

  static bool solid(bool one) {
    const Range a = tev_alpha(one);
    if (a.lo != 1.0f || a.hi != 1.0f) return false;
    const auto pass = [](int cmp, uint8_t ref) {
      const float r = (float)ref / 255.0f;
      return cmp == 1 ? 1.0f < r : cmp == 2 ? 1.0f == r : cmp == 3 ? 1.0f <= r : cmp == 4 ? 1.0f > r : cmp == 5 ? 1.0f != r : cmp == 6 ? 1.0f >= r : cmp == 7;
    };
    const AlphaCmp &t = g_gxregs.atest;
    const bool p = pass(t.cmp[0], t.ref[0]), q = pass(t.cmp[1], t.ref[1]);
    return t.op == 0 ? p && q : t.op == 1 ? p || q : t.op == 2 ? p != q : p == q;
  }

  Pipeline *pipeline() {
    static const MTLBlendFactor kSrc[8] = {MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorDestinationColor,
                                           MTLBlendFactorOneMinusDestinationColor, MTLBlendFactorSourceAlpha,
                                           MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationAlpha,
                                           MTLBlendFactorOneMinusDestinationAlpha};
    static const MTLBlendFactor kDst[8] = {MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorSourceColor,
                                           MTLBlendFactorOneMinusSourceColor, MTLBlendFactorSourceAlpha,
                                           MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationAlpha,
                                           MTLBlendFactorOneMinusDestinationAlpha};
    const uint32_t c0 = g_gxregs.bp[0x41], c1 = g_gxregs.bp[0x42];
    const bool blend = c0 & 1, sub = (c0 >> 11) & 1;
    const bool write_a = ((c0 >> 4) & 1) && (g_gxregs.bp[0x43] & 7) == 1, const_a = ((c1 >> 8) & 1) && write_a;
    Blend b;
    b.mask = write_mask((c0 >> 3) & 1, write_a);
    b.on = blend || const_a;
    b.detailed = soft_;
    b.flat = !perspective_fog() && program_->foggy;
    if (blend && sub) {
      b.dst = MTLBlendFactorOne;
      b.op = MTLBlendOperationReverseSubtract;
    } else if (blend) {
      b.src = kSrc[(c0 >> 8) & 7];
      b.dst = kDst[(c0 >> 5) & 7];
    }
    b.src_a = b.src;
    b.dst_a = b.dst;
    b.op_a = b.op;
    if (const_a) {   // the alpha written is a constant
      b.src_a = MTLBlendFactorBlendAlpha;
      b.dst_a = MTLBlendFactorZero;
      b.op_a = MTLBlendOperationAdd;
      want_.const_alpha = (float)(c1 & 0xFF) / 255.f;
    }
    solid_ = 0;
    static const bool off = env_int("NJ_SOLID", 1) == 0;
    if (!off && blend && !sub && b.src == MTLBlendFactorSourceAlpha && b.dst == MTLBlendFactorOneMinusSourceAlpha && solid(ones_)) {
      b.solid = true;
      solid_ = const_a ? want_.const_alpha : 1.0f;
      b.on = false;
      b.src = b.src_a = MTLBlendFactorOne;
      b.dst = b.dst_a = MTLBlendFactorZero;
      b.op = b.op_a = MTLBlendOperationAdd;
    }
    Pipeline *&p = pipelines_[pipeline_key(program_, b)];
    if (p) {
      if (!p->taken) start(compile_, program_, b, p);   // still waiting in the list of other days: now
      return usable(p);
    }
    Pipeline *const made = p = new Pipeline;
    if (++new_pipelines_ == 4) loading_until_ = std::max(loading_until_, picture_ + 60);   // a new scene, not an object that comes into view
    save_recipe(program_, b);
    static const bool alone = env_int("NJ_STANDIN", 1) == 0;
    if (b.detailed && !alone) {
      Blend plain = b;
      plain.detailed = false;
      if (const auto it = pipelines_.find(pipeline_key(program_, plain)); it != pipelines_.end()) made->plain = it->second;
    }
    // Replays compile everything at once: same picture every time.
    static const bool now = NJ_ENV("NJ_NOBUDGET") != nullptr;
    if (now) {
      p->taken = true;
      make(program_, b, p);
    } else {
      start(compile_, program_, b, p);
    }
    return usable(made);
  }

  static Pipeline *usable(Pipeline *p) {
    return p->plain && p->state.load(std::memory_order_acquire) == 0 && p->plain->state.load(std::memory_order_acquire) == 1 ? p->plain : p;
  }

  // `b` by value: a block would keep the address of a reference.
  void start(dispatch_queue_t queue, const Program *prog, Blend b, Pipeline *out) {
    dispatch_async(queue, ^{
      if (out->taken.exchange(true)) return;
      @autoreleasepool { make(prog, b, out); }
    });
  }

  // A pipeline is made by other threads. macOS keeps what it compiled before, then it takes a millisecond: waiting for it is
  // better than a missing object. While a room loads the wait has no limit, as with OpenGL; in play it is a few
  // milliseconds for each picture, and what is not ready by then appears at a later one.
  bool ready(const Pipeline *p) {
    if (!p) return false;
    if (const int s = p->state.load(std::memory_order_acquire)) return s == 1;
    const bool loading = picture_ < loading_until_;
    if (!loading && waited_ms_ >= kWaitMs) return false;
    const auto t0 = Clock::now();
    {
      std::unique_lock<std::mutex> l(shared_->m);
      shared_->done.wait_for(l, std::chrono::duration<double, std::milli>(loading ? 2000.0 : kWaitMs - waited_ms_),
                             [&] { return p->state.load(std::memory_order_acquire) != 0; });
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    waited_ms_ += ms;
    stat_.wait_ms += ms;
    stat_.wait_max = std::max(stat_.wait_max, waited_ms_);
    return p->state.load(std::memory_order_acquire) == 1;
  }

  static uint64_t pipeline_key(const Program *prog, const Blend &b) {
    uint64_t key = prog->key;
    for (uint64_t v : {(uint64_t)b.on, (uint64_t)b.src, (uint64_t)b.dst, (uint64_t)b.op, (uint64_t)b.src_a, (uint64_t)b.dst_a,
                       (uint64_t)b.op_a, (uint64_t)b.mask | (uint64_t)b.detailed << 8 | (uint64_t)b.flat << 9 | (uint64_t)b.solid << 10})
      key = (key ^ v) * 0x100000001B3ull;
    return key;
  }

  // ---- the pipelines known before they are needed --------------------------------------------------------------------------
  // Two lists: the one of this player (metal_pipelines.bin: what the game asked for on other days) and the one that comes with the port.
  // They hold the text of the shaders, not what Metal makes of them: macOS keeps that itself and makes it again after an update of the system,
  // so a list is never wrong, only useless when it was made by another version of the generator. main.cpp shows the progress when there is
  // much to make (metal_native::prepare_*). NJ_METALPRE=0: no list; =own: only the player's; =record: also written by replays; =all: replays use them too.
  struct Recipe {
    uint32_t magic, vs, fs, blend[8];   // vs = fs = 0: the program of an earlier recipe
    uint64_t program;
  };
  static constexpr uint32_t kRecipe = 0x314C504Eu;
  static constexpr size_t kMaxRecipes = 6000;

  static std::string recipes_path() { return nj::launcher::host::data_dir() + "/metal_pipelines.bin"; }

  struct Job { const Program *p; Blend b; Pipeline *out; };
  struct Work {   // shared with the compiling threads
    std::vector<Job> jobs;
    std::atomic<size_t> next{0}, done{0};
    std::atomic<bool> fast{false};
    Clock::time_point t0 = Clock::now();
  };

  static bool possible(const Recipe &h) {   // a damaged file must not reach Metal, which stops the program on values it does not know
    for (int i : {1, 2, 4, 5})
      if (h.blend[i] > MTLBlendFactorOneMinusBlendAlpha) return false;
    return h.blend[0] < 16 && h.blend[3] <= MTLBlendOperationMax && h.blend[6] <= MTLBlendOperationMax && h.blend[7] <= MTLColorWriteMaskAll;
  }

  // Reads one list; returns how much of it was good.
  size_t read_list(const uint8_t *data, size_t size, bool own, std::vector<Job> &jobs) {
    std::unordered_map<uint64_t, Program *> programs;
    size_t at = 0;
    Recipe h;
    while (at + sizeof h <= size && (!own || recipes_ < kMaxRecipes)) {
      std::memcpy(&h, data + at, sizeof h);
      if (h.magic != kRecipe || h.vs >= (1u << 20) || h.fs >= (1u << 20) || size - at - sizeof h < (size_t)h.vs + h.fs || !possible(h)) break;
      const char *text = (const char *)data + at + sizeof h;
      const std::string vs(text, h.vs), fs(text + h.vs, h.fs);
      const std::hash<std::string> hash;
      const uint64_t key = hash(vs) * 1099511628211ull ^ hash(fs);
      if (own && (h.vs || h.fs) && key != h.program) break;   // the text is not the one that was written
      at += sizeof h + h.vs + h.fs;
      if (own) ++recipes_;
      Program *&p = programs[h.program];
      if (h.vs || h.fs) {
        Program *&known = by_source_[key];
        if (!known) known = new Program{tev_vertex_msl(vs), tev_fragment_msl(fs), key, vs, fs};
        known->saved |= own;
        p = known;
      }
      if (!p || p->vs.empty() || p->fs.empty()) continue;
      Blend b;
      b.on = h.blend[0] & 1;
      b.detailed = h.blend[0] & 2;
      b.flat = h.blend[0] & 4;
      b.solid = h.blend[0] & 8;
      b.src = (MTLBlendFactor)h.blend[1];
      b.dst = (MTLBlendFactor)h.blend[2];
      b.op = (MTLBlendOperation)h.blend[3];
      b.src_a = (MTLBlendFactor)h.blend[4];
      b.dst_a = (MTLBlendFactor)h.blend[5];
      b.op_a = (MTLBlendOperation)h.blend[6];
      b.mask = (MTLColorWriteMask)h.blend[7];
      Pipeline *&out = pipelines_[pipeline_key(p, b)];
      if (out) continue;
      out = new Pipeline;
      jobs.push_back({p, b, out});
    }
    return at;
  }

  void read_own_list(std::vector<Job> &jobs) {
    std::vector<uint8_t> data;
    {
      std::ifstream f(recipes_path(), std::ios::binary);
      if (f) data.assign(std::istreambuf_iterator<char>(f), {});
    }
    const size_t good = read_list(data.data(), data.size(), true, jobs);
    if (good == data.size() || recipes_ >= kMaxRecipes) return;
    NJ_LOG << "[METAL-N] list of pipelines damaged after " << recipes_ << ": the rest is dropped" << std::endl;
    std::error_code ec;   // a recipe cut short by a crash would hide the ones written after it
    std::filesystem::resize_file(recipes_path(), (std::uintmax_t)good, ec);
  }

public:
  // Starts making everything that is known. `fast`: somebody is waiting for it (a screen shows the progress).
  void prepare(bool fast) {
    if (recipes_read_) return;
    recipes_read_ = true;
    const char *e = NJ_ENV("NJ_METALPRE");
    const std::string mode = e ? e : "";
    const bool replay = NJ_ENV("NJ_NOBUDGET") != nullptr;
    keep_recipes_ = mode != "0" && (!replay || mode == "record" || mode == "all");
    for (int i = 0; i < 4; ++i) clear_pipeline(i & 1, i & 2);
    if (!keep_recipes_) return;
    auto work = std::make_shared<Work>();
    read_own_list(work->jobs);
    const size_t own = work->jobs.size();
    if (mode != "own" && mode != "record") {
      const size_t packed = (size_t)(nj_metal_effects_end - nj_metal_effects);
      const unsigned long long size = ZSTD_getFrameContentSize(nj_metal_effects, packed);
      if (size && size < (64u << 20)) {
        std::vector<uint8_t> data((size_t)size);
        if (ZSTD_decompress(data.data(), data.size(), nj_metal_effects, packed) == size) read_list(data.data(), data.size(), false, work->jobs);
      }
    }
    NJ_LOG << "[METAL-N] pipelines known: " << own << " of other days, " << work->jobs.size() - own << " that come with the port, read in "
           << (int)std::chrono::duration<double, std::milli>(Clock::now() - work->t0).count() << " ms" << std::endl;
    if (work->jobs.empty()) return;
    // One of each program first: the others then find its shaders made, and no thread waits for another.
    std::unordered_set<const Program *> met;
    std::stable_partition(work->jobs.begin(), work->jobs.end(), [&](const Job &j) { return met.insert(j.p).second; });
    work_ = work;
    work->fast = fast;
    sharing_ = true;
    if (@available(macOS 13.3, *)) dev_.shouldMaximizeConcurrentCompilation = fast;
    if (!fast) return prepare_quietly();
    const int threads = env_int("NJ_PREPARE_THREADS", std::clamp((int)std::thread::hardware_concurrency() - 2, 2, 8));
    for (int i = 0; i < threads; ++i)
      dispatch_async(compile_, ^{ labour(work, true); });
  }

  // The game starts: what is left goes on behind it, a few at a time and after everything else.
  void prepare_quietly() {
    if (!work_) return;
    work_->fast = false;
    if (@available(macOS 13.3, *)) dev_.shouldMaximizeConcurrentCompilation = NO;
    auto work = work_;
    for (int i = 0; i < 3; ++i)
      dispatch_async(prepare_, ^{ labour(work, false); });
  }

  void prepare_progress(unsigned &done, unsigned &total) const {
    done = work_ ? (unsigned)work_->done.load() : 0;
    total = work_ ? (unsigned)work_->jobs.size() : 0;
  }

private:
  void labour(const std::shared_ptr<Work> &work, bool fast) {
    while (!fast || work->fast) {
      const size_t k = work->next.fetch_add(1);
      if (k >= work->jobs.size()) return;
      const Job &job = work->jobs[k];
      @autoreleasepool {
        if (!job.out->taken.exchange(true)) make(job.p, job.b, job.out);
      }
      if (work->done.fetch_add(1) + 1 < work->jobs.size()) continue;
      NJ_LOG << "[METAL-N] pipelines of other days: " << work->jobs.size() << " ready after "
             << (int)std::chrono::duration<double, std::milli>(Clock::now() - work->t0).count() << " ms" << std::endl;
      sharing_ = false;
      std::lock_guard<std::mutex> l(functions_m_);
      functions_.clear();
    }
  }

  void save_recipe(Program *p, const Blend &b) {
    if (!keep_recipes_ || recipes_ >= kMaxRecipes) return;
    std::ofstream f(recipes_path(), std::ios::binary | std::ios::app);
    if (!f) return;
    const bool text = !p->saved;
    const Recipe h = {kRecipe,
                      text ? (uint32_t)p->glsl_vs.size() : 0,
                      text ? (uint32_t)p->glsl_fs.size() : 0,
                      {(uint32_t)b.on | (uint32_t)b.detailed << 1 | (uint32_t)b.flat << 2 | (uint32_t)b.solid << 3, (uint32_t)b.src, (uint32_t)b.dst,
                       (uint32_t)b.op, (uint32_t)b.src_a, (uint32_t)b.dst_a, (uint32_t)b.op_a,
                       (uint32_t)b.mask},
                      p->key};
    f.write((const char *)&h, sizeof h);
    if (text) {
      f.write(p->glsl_vs.data(), (std::streamsize)h.vs);
      f.write(p->glsl_fs.data(), (std::streamsize)h.fs);
      p->saved = true;
    }
    ++recipes_;
  }

  // While the lists are made, pipelines with the same shaders share them: several differ only in the blending.
  struct Function {
    std::once_flag once;
    id<MTLFunction> fn = nil;
  };
  id<MTLFunction> function(const std::string &src, NSString *name) {
    if (!sharing_) return compile(src, name);
    std::shared_ptr<Function> f;
    {
      std::lock_guard<std::mutex> l(functions_m_);
      auto &known = functions_[src];
      if (!known) known = std::make_shared<Function>();
      f = known;
    }
    std::call_once(f->once, [&] { f->fn = compile(src, name); });
    return f->fn;
  }

  id<MTLFunction> compile(const std::string &src, NSString *name) {
    MTLCompileOptions *o = [MTLCompileOptions new];
    o.languageVersion = MTLLanguageVersion3_0;
    // Positions must be the same in every pass that draws a surface again. For the colours the safe mode costs 40 % of the GPU's time
    // and changes nothing that can be seen.
    const bool vertex = [name isEqualToString:@"vmain"];
    o.preserveInvariance = vertex;
    if (@available(macOS 15.0, *)) o.mathMode = vertex ? MTLMathModeSafe : MTLMathModeRelaxed;
    NSError *err = nil;
    NSString *text = @(src.c_str());
    if (!text) return nil;
    // Tests: names never seen before, so that macOS has nothing of them in its cache, as on the first day.
    if (static const char *cold = NJ_ENV("NJ_METAL_COLD"); cold) {
      NSString *other = [NSString stringWithFormat:@"%@_%s", name, cold];
      text = [text stringByReplacingOccurrencesOfString:name withString:other];
      name = other;
    }
    id<MTLLibrary> lib = [dev_ newLibraryWithSource:text options:o error:&err];
    if (!lib) {
      static std::atomic<int> said{0};
      if (said++ < 3) { NJ_ERR << "[METAL-N] shader refused: " << err.localizedDescription.UTF8String << std::endl; }
      if (const char *dir = NJ_ENV("NJ_METAL_DUMP"))
        [@(src.c_str()) writeToFile:[NSString stringWithFormat:@"%s/%@.metal", dir, name] atomically:YES encoding:NSUTF8StringEncoding error:nil];
    }
    return [lib newFunctionWithName:name];
  }

  void make(const Program *p, const Blend &b, Pipeline *out) {
    const auto t0 = Clock::now();
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = function(p->vs, @"vmain");
    d.fragmentFunction = function(std::string(b.detailed ? "#define DETAILED\n" : "") + (b.flat ? "#define FLAT\n" : "") + (b.solid ? "#define SOLID\n" : "") + p->fs, @"fmain");
    MTLRenderPipelineColorAttachmentDescriptor *c = d.colorAttachments[0];
    c.pixelFormat = kColor;
    c.writeMask = b.mask;
    c.blendingEnabled = b.on;
    c.sourceRGBBlendFactor = b.src;
    c.destinationRGBBlendFactor = b.dst;
    c.rgbBlendOperation = b.op;
    c.sourceAlphaBlendFactor = b.src_a;
    c.destinationAlphaBlendFactor = b.dst_a;
    c.alphaBlendOperation = b.op_a;
    d.depthAttachmentPixelFormat = kDepth;
    NSError *err = nil;
    for (int i = 0; i < 2 && !out->pso && d.vertexFunction && d.fragmentFunction; ++i)   // the system's compiler may be interrupted
      out->pso = [dev_ newRenderPipelineStateWithDescriptor:d error:&err];
    if (!out->pso && err) { NJ_ERR << "[METAL-N] pipeline refused: " << err.localizedDescription.UTF8String << std::endl; }
    {
      std::lock_guard<std::mutex> l(shared_->m);
      out->state.store(out->pso ? 1 : -1, std::memory_order_release);
      ++(out->pso ? shared_->made : shared_->refused);
      shared_->compile_ms += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }
    shared_->done.notify_all();
  }

  // ---- measures ------------------------------------------------------------------------------------------------------
  void report() {
    ++stat_.pictures;
    static const bool each = NJ_ENV("NJ_NOBUDGET") != nullptr;   // replays: every picture
    if (!each && std::chrono::duration<double>(Clock::now() - said_).count() < 5.0) return;
    said_ = Clock::now();
    std::lock_guard<std::mutex> l(shared_->m);
    const double n = stat_.pictures;
    NJ_PRINTF("[METAL-R] pictures=%u draws=%.0f batches=%.0f passes=%.1f skipped=%u copies=%.1f z_copies=%.1f palettes=%.1f depth_reads=%.1f cpu_ms=%.2f smooth_ms=%.2f smooth_vertices=%.0f "
              "gpu_ms=%.2f pipelines=%u refused=%u compile_ms=%.0f waited_ms=%.0f waited_max=%.1f errors=%u\n",
              stat_.pictures, stat_.draws / n, stat_.batches / n, stat_.passes / n, stat_.skipped, stat_.copies / n, stat_.z_copies / n, stat_.palettes / n, stat_.depth_reads / n,
              stat_.cpu_ms / n, stat_.smooth_ms / n, stat_.smooth_vertices / n, shared_->pictures ? shared_->gpu_ms / shared_->pictures : 0, shared_->made, shared_->refused,
              shared_->compile_ms, stat_.wait_ms, stat_.wait_max, shared_->errors);
    stat_ = {};
    shared_->gpu_ms = 0;
    shared_->pictures = 0;
  }

  struct Shared {   // also written by completion handlers and compiling threads: never destroyed
    std::mutex m;
    std::condition_variable done;   // a pipeline was made
    double gpu_ms = 0, compile_ms = 0;
    unsigned pictures = 0, made = 0, refused = 0, errors = 0;
  };
  struct Stat {
    unsigned pictures = 0, draws = 0, batches = 0, passes = 0, skipped = 0, copies = 0, z_copies = 0, palettes = 0, depth_reads = 0;
    double cpu_ms = 0, smooth_ms = 0, smooth_vertices = 0, wait_ms = 0, wait_max = 0;
  };

  id<MTLDevice> dev_;
  id<MTLCommandQueue> queue_;
  dispatch_semaphore_t slots_;
  dispatch_queue_t compile_, prepare_;
  static constexpr double kWaitMs = 8.0;
  double waited_ms_ = 0;   // for pipelines, in this picture
  uint32_t new_pipelines_ = 0, picture_ = 0, room_ = 0, loading_until_ = 1500;
  bool recipes_read_ = false, keep_recipes_ = false;
  size_t recipes_ = 0;
  std::shared_ptr<Work> work_;
  std::atomic<bool> sharing_{false};
  std::mutex functions_m_;
  std::unordered_map<std::string, std::shared_ptr<Function>> functions_;
  Shared *shared_ = new Shared;
  Stat stat_;
  Clock::time_point said_ = Clock::now();

  id<MTLTexture> color_ = nil, depth_ = nil, no_texture_ = nil;
  MTLLoadAction load_color_ = MTLLoadActionClear, load_depth_ = MTLLoadActionClear;
  float clear_color_[4] = {0, 0, 0, 0}, clear_depth_ = 1.0f;

  Blocks mem_[kInFlight];
  int slot_ = 0;
  id<MTLCommandBuffer> commands_ = nil;
  id<MTLRenderCommandEncoder> enc_ = nil;

  int dumped_ = 0;
  bool dump_ = false, open_ = false, bank_dirty_ = true, has_valid_ = false;
  uint32_t dirty_ = kTex | kPe | kOther;
  int topo_ = 0;
  float pos_[12] = {}, nrm_[9] = {};
  std::vector<Vertex> vertices_;
  std::vector<uint32_t> indices_;
  Bindings want_, has_;
  float bias_[8] = {};
  VertexU vu_{}, vu_sent_{};
  FragmentU fu_sent_{};
  uint32_t xf_gen_ = 0;
  Piece vertex_u_{}, draw_u_{}, fragment_u_{};

  Program *program_ = nullptr;
  std::unordered_map<uint64_t, Program *> by_state_;
  std::unordered_map<uint64_t, Program *> by_source_;
  std::unordered_map<uint64_t, Pipeline *> pipelines_;
  std::unordered_map<uint64_t, id<MTLSamplerState>> samplers_;
  id<MTLDepthStencilState> depth_states_[16] = {};
  id<MTLRenderPipelineState> clear_[4] = {}, copy_pipelines_[3] = {};
  std::unordered_map<uint32_t, Copy> copies_;
};

MetalRenderer &renderer() {
  static MetalRenderer *r = new MetalRenderer;   // never destroyed at exit: the GPU and compiling threads may still use it
  return *r;
}

struct Handle final : FrameRenderer {
  void attach(void *w) override { renderer().attach(w); }
  void draw_frame(const std::vector<GxOp> &c) override { renderer().draw_frame(c); }
};
bool s_made = false;

}  // namespace
}  // namespace nj::runtime::gx

namespace nj::runtime::metal_native {

std::unique_ptr<gx::FrameRenderer> make_renderer() {
  gx::s_made = true;
  gx::renderer();
  return std::make_unique<gx::Handle>();
}
void prepare_start() {
  gx::s_made = true;
  gx::renderer().prepare(true);
}
void prepare_progress(unsigned &done, unsigned &total) { gx::renderer().prepare_progress(done, total); }
void prepare_quietly() { gx::renderer().prepare_quietly(); }
void efb_clear(const float rgba[4], float depth) {
  gx::s_made = true;
  gx::renderer().clear(rgba, depth);
}
bool efb_read(std::vector<uint8_t> &rgba, int &w, int &h) { return gx::s_made && gx::renderer().read(rgba, w, h); }
id<MTLTexture> efb_color() { return gx::s_made ? gx::renderer().color() : nil; }

}  // namespace nj::runtime::metal_native
