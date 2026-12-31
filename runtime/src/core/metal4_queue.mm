// Metal 4 (macOS 26, test): a command queue that takes the calls the native Metal renderer already makes and carries them out with the
// commands of Metal 4: allocators that are used again, argument tables instead of one binding at a time, one list of the memory the GPU
// may touch, and barriers written by hand. The shaders, the pipelines and the picture are those of native Metal; nothing else changes.
// Only what renderer_metal.mm, metal_textures.mm and metal_native.mm call is here. Compiled with ARC.
#include "metal_internal.h"
#include "runtime/log.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#if __has_include(<Metal/MTL4CommandQueue.h>)
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

namespace {

// What one command buffer writes with; used again once the GPU has finished with it.
struct API_AVAILABLE(macos(26.0)) Room {
  id<MTL4CommandAllocator> allocator = nil;
  id<MTL4CommandBuffer> buffer = nil;
  id<MTLBuffer> bytes = nil;   // for set...Bytes
  size_t used = 0;
};

struct API_AVAILABLE(macos(26.0)) Core {
  id<MTLDevice> device = nil;
  id<MTL4CommandQueue> queue = nil;
  id<MTL4ArgumentTable> vertex = nil, fragment = nil;   // a draw takes what they hold at that moment
  id<MTLResidencySet> memory = nil;
  struct Used {
    id<MTLAllocation> what = nil;   // held: the command buffers of Metal 4 hold nothing
    uint64_t last = 0;
  };
  std::unordered_map<void *, Used> used;
  bool changed = false;
  uint64_t sent = 1;                    // number of the command buffer being written
  std::atomic<uint64_t> finished{0};
  std::mutex m;
  std::vector<Room *> free;

  void use(id<MTLResource> r) {
    if (!r) return;
    Used &u = used[(__bridge void *)r];
    if (!u.what) {
      u.what = r;
      [memory addAllocation:r];
      changed = true;
    }
    u.last = sent;
  }
  void use_texture(id<MTLTexture> t) {
    use(t);
    if (id<MTLTexture> whole = t.parentTexture) use(whole);
  }
  void tidy() {   // forgotten by the game and by the GPU
    if (sent % 64 == 0) {
      const uint64_t done = finished.load();
      for (auto it = used.begin(); it != used.end();) {
        if (it->second.last + 120 < sent && it->second.last < done) {
          [memory removeAllocation:it->second.what];
          changed = true;
          it = used.erase(it);
        } else {
          ++it;
        }
      }
    }
    if (changed) [memory commit];
    changed = false;
  }
  Room *room() {
    Room *r = nullptr;
    {
      std::lock_guard<std::mutex> l(m);
      if (!free.empty()) {
        r = free.back();
        free.pop_back();
      }
    }
    if (!r) {
      r = new Room;
      r->allocator = [device newCommandAllocator];
      r->buffer = [device newCommandBuffer];
    }
    [r->allocator reset];
    r->used = 0;
    return r;
  }
  MTLGPUAddress put(Room *r, const void *data, size_t n) {
    size_t at = (r->used + 255) & ~(size_t)255;
    if (!r->bytes || at + n > r->bytes.length) {   // the full one is held by `used` until the GPU is done
      r->bytes = [device newBufferWithLength:std::max<size_t>(n, 64 << 10) options:MTLResourceStorageModeShared];
      at = 0;
    }
    use(r->bytes);
    std::memcpy((uint8_t *)r->bytes.contents + at, data, n);
    r->used = at + n;
    return r->bytes.gpuAddress + at;
  }
};

}  // namespace

API_AVAILABLE(macos(26.0))
@interface NJ4Render : NSObject
@end
@implementation NJ4Render {
@public
  Core *_c;
  Room *_r;
  id<MTL4RenderCommandEncoder> _e;
}
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p { [_e setRenderPipelineState:p]; }
- (void)setDepthStencilState:(id<MTLDepthStencilState>)d { [_e setDepthStencilState:d]; }
- (void)setDepthClipMode:(MTLDepthClipMode)m { [_e setDepthClipMode:m]; }
- (void)setDepthStoreAction:(MTLStoreAction)a { [_e setDepthStoreAction:a]; }
- (void)setCullMode:(MTLCullMode)m { [_e setCullMode:m]; }
- (void)setFrontFacingWinding:(MTLWinding)w { [_e setFrontFacingWinding:w]; }
- (void)setViewport:(MTLViewport)v { [_e setViewport:v]; }
- (void)setScissorRect:(MTLScissorRect)r { [_e setScissorRect:r]; }
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a { [_e setBlendColorRed:r green:g blue:b alpha:a]; }
- (void)setVertexBuffer:(id<MTLBuffer>)b offset:(NSUInteger)at atIndex:(NSUInteger)i {
  _c->use(b);
  [_c->vertex setAddress:b.gpuAddress + at atIndex:i];
}
- (void)setFragmentBuffer:(id<MTLBuffer>)b offset:(NSUInteger)at atIndex:(NSUInteger)i {
  _c->use(b);
  [_c->fragment setAddress:b.gpuAddress + at atIndex:i];
}
- (void)setVertexBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i { [_c->vertex setAddress:_c->put(_r, p, n) atIndex:i]; }
- (void)setFragmentBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i { [_c->fragment setAddress:_c->put(_r, p, n) atIndex:i]; }
- (void)setFragmentTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {
  if (!t) return;
  _c->use_texture(t);
  [_c->fragment setTexture:t.gpuResourceID atIndex:i];
}
- (void)setFragmentSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i { [_c->fragment setSamplerState:s.gpuResourceID atIndex:i]; }
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)a vertexCount:(NSUInteger)n {
  [_e drawPrimitives:t vertexStart:a vertexCount:n];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t
                   indexCount:(NSUInteger)n
                    indexType:(MTLIndexType)type
                  indexBuffer:(id<MTLBuffer>)b
            indexBufferOffset:(NSUInteger)at {
  _c->use(b);
  [_e drawIndexedPrimitives:t indexCount:n indexType:type indexBuffer:b.gpuAddress + at indexBufferLength:b.length - at];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t
                   indexCount:(NSUInteger)n
                    indexType:(MTLIndexType)type
                  indexBuffer:(id<MTLBuffer>)b
            indexBufferOffset:(NSUInteger)at
                instanceCount:(NSUInteger)many
                   baseVertex:(NSInteger)base
                 baseInstance:(NSUInteger)first {
  _c->use(b);
  [_e drawIndexedPrimitives:t
                 indexCount:n
                  indexType:type
                indexBuffer:b.gpuAddress + at
          indexBufferLength:b.length - at
              instanceCount:many
                 baseVertex:base
               baseInstance:first];
}
- (void)endEncoding { [_e endEncoding]; }
@end

API_AVAILABLE(macos(26.0))
@interface NJ4Copy : NSObject
@end
@implementation NJ4Copy {
@public
  Core *_c;
  id<MTL4ComputeCommandEncoder> _e;
}
- (void)copyFromTexture:(id<MTLTexture>)t
                 sourceSlice:(NSUInteger)slice
                 sourceLevel:(NSUInteger)level
                sourceOrigin:(MTLOrigin)from
                  sourceSize:(MTLSize)size
                    toBuffer:(id<MTLBuffer>)b
           destinationOffset:(NSUInteger)at
      destinationBytesPerRow:(NSUInteger)row
    destinationBytesPerImage:(NSUInteger)image {
  _c->use_texture(t);
  _c->use(b);
  [_e copyFromTexture:t
                   sourceSlice:slice
                   sourceLevel:level
                  sourceOrigin:from
                    sourceSize:size
                      toBuffer:b
             destinationOffset:at
        destinationBytesPerRow:row
      destinationBytesPerImage:image];
}
- (void)generateMipmapsForTexture:(id<MTLTexture>)t {
  _c->use_texture(t);
  [_e generateMipmapsForTexture:t];
}
- (void)endEncoding { [_e endEncoding]; }
@end

API_AVAILABLE(macos(26.0))
@interface NJ4Commands : NSObject
@property(readonly) MTLCommandBufferStatus status;
@property(readonly) CFTimeInterval GPUStartTime, GPUEndTime;
@property(readonly) NSError *error;
@end
@implementation NJ4Commands {
@public
  Core *_c;
  Room *_r;
  id<CAMetalDrawable> _drawable;
  NSMutableArray *_handlers;
  dispatch_group_t _running;
}
- (instancetype)initWith:(Core *)c {
  if ((self = [super init])) {
    _c = c;
    _r = c->room();
    _handlers = [NSMutableArray new];
    _running = dispatch_group_create();
    _status = MTLCommandBufferStatusNotEnqueued;
    [_r->buffer beginCommandBufferWithAllocator:_r->allocator];
  }
  return self;
}
- (id)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)p {
  MTL4RenderPassDescriptor *d = [MTL4RenderPassDescriptor new];
  d.colorAttachments[0] = p.colorAttachments[0];
  _c->use_texture(p.colorAttachments[0].texture);
  if (p.depthAttachment.texture) {
    d.depthAttachment = p.depthAttachment;
    _c->use_texture(p.depthAttachment.texture);
  }
  NJ4Render *e = [NJ4Render new];
  e->_c = _c;
  e->_r = _r;
  e->_e = [_r->buffer renderCommandEncoderWithDescriptor:d];
  // Nothing follows what depends on what any more: what earlier passes and copies wrote is finished before this one looks at it. The
  // vertices only come from the processor and need not wait.
  [e->_e barrierAfterQueueStages:MTLStageFragment | MTLStageBlit | MTLStageDispatch
                    beforeStages:MTLStageFragment
               visibilityOptions:MTL4VisibilityOptionDevice];
  [e->_e setArgumentTable:_c->vertex atStages:MTLRenderStageVertex];
  [e->_e setArgumentTable:_c->fragment atStages:MTLRenderStageFragment];
  return e;
}
- (id)blitCommandEncoder {
  NJ4Copy *e = [NJ4Copy new];
  e->_c = _c;
  e->_e = [_r->buffer computeCommandEncoder];
  [e->_e barrierAfterQueueStages:MTLStageFragment | MTLStageBlit | MTLStageDispatch
                    beforeStages:MTLStageBlit | MTLStageDispatch
               visibilityOptions:MTL4VisibilityOptionDevice];
  return e;
}
- (void)addCompletedHandler:(void (^)(id<MTLCommandBuffer>))h { [_handlers addObject:[h copy]]; }
- (void)presentDrawable:(id<CAMetalDrawable>)d { _drawable = d; }
- (void)commit {
  Core *c = _c;
  Room *r = _r;
  [r->buffer endCommandBuffer];
  c->tidy();
  const uint64_t number = c->sent++;
  dispatch_group_enter(_running);
  MTL4CommitOptions *o = [MTL4CommitOptions new];
  [o addFeedbackHandler:^(id<MTL4CommitFeedback> f) {
    self->_GPUStartTime = f.GPUStartTime;
    self->_GPUEndTime = f.GPUEndTime;
    self->_error = f.error;
    self->_status = f.error ? MTLCommandBufferStatusError : MTLCommandBufferStatusCompleted;
    for (void (^h)(id<MTLCommandBuffer>) in self->_handlers) h((id<MTLCommandBuffer>)(id)self);
    [self->_handlers removeAllObjects];
    uint64_t before = c->finished.load();
    while (before < number && !c->finished.compare_exchange_weak(before, number)) {}
    {
      std::lock_guard<std::mutex> l(c->m);
      c->free.push_back(r);
    }
    dispatch_group_leave(self->_running);
  }];
  _status = MTLCommandBufferStatusCommitted;
  if (_drawable) [c->queue waitForDrawable:_drawable];
  [c->queue commit:&r->buffer count:1 options:o];
  if (_drawable) {
    [c->queue signalDrawable:_drawable];
    [_drawable present];
    _drawable = nil;
  }
}
- (void)waitUntilCompleted { dispatch_group_wait(_running, DISPATCH_TIME_FOREVER); }
@end

API_AVAILABLE(macos(26.0))
@interface NJ4Queue : NSObject
@end
@implementation NJ4Queue {
@public
  Core *_c;
}
- (id)commandBuffer { return [[NJ4Commands alloc] initWith:_c]; }
@end

namespace nj::runtime::metal_native {

bool metal4_here(id<MTLDevice> device) {
  if (@available(macOS 26.0, *)) return device && [device supportsFamily:MTLGPUFamilyMetal4];
  return false;
}

id<MTLCommandQueue> metal4_queue(id<MTLDevice> device, CAMetalLayer *layer) {
  if (!metal4_here(device)) return nil;
  if (@available(macOS 26.0, *)) {
    NSError *err = nil;
    Core *c = new Core;   // never destroyed: the GPU may still answer at exit
    c->device = device;
    c->queue = [device newMTL4CommandQueue];
    MTL4ArgumentTableDescriptor *t = [MTL4ArgumentTableDescriptor new];
    t.initializeBindings = YES;
    t.maxBufferBindCount = 4;
    c->vertex = [device newArgumentTableWithDescriptor:t error:&err];
    t.maxTextureBindCount = 8;
    t.maxSamplerStateBindCount = 8;
    c->fragment = [device newArgumentTableWithDescriptor:t error:&err];
    MTLResidencySetDescriptor *m = [MTLResidencySetDescriptor new];
    m.initialCapacity = 2048;
    c->memory = [device newResidencySetWithDescriptor:m error:&err];
    if (!c->queue || !c->vertex || !c->fragment || !c->memory) {
      NJ_ERR << "[METAL-N] Metal 4 refused: " << (err ? err.localizedDescription.UTF8String : "?") << std::endl;
      return nil;
    }
    [c->queue addResidencySet:c->memory];
    if (layer) [c->queue addResidencySet:layer.residencySet];
    NJ4Queue *q = [NJ4Queue new];
    q->_c = c;
    return (id<MTLCommandQueue>)(id)q;
  }
  return nil;
}

}  // namespace nj::runtime::metal_native

#else   // made with an SDK older than macOS 26

namespace nj::runtime::metal_native {
bool metal4_here(id<MTLDevice>) { return false; }
id<MTLCommandQueue> metal4_queue(id<MTLDevice>, CAMetalLayer *) { return nil; }
}  // namespace nj::runtime::metal_native

#endif
