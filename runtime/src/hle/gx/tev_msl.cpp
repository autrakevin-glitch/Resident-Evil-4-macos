#include "tev_msl.h"

namespace nj::runtime::gx {
namespace {

// Layouts shared with renderer_metal.mm (Vertex, VertexU, DrawU, FragmentU).
const char *kWords = R"(#include <metal_stdlib>
using namespace metal;
typedef float2 vec2; typedef float3 vec3; typedef float4 vec4; typedef int4 ivec4;
typedef float3x3 mat3; typedef float4x4 mat4;
template <typename T> T mod(T x, float y) { return x - y * floor(x / y); }   // GLSL rounds down, fmod toward zero
#define main gl_main
)";

const char *kVertexHead = R"(
struct VertexIn { packed_float3 pos; packed_float4 color; packed_float2 uv; packed_float3 nrm, obj_pos, obj_nrm; uchar tidx[8]; };
struct VertexU {
  float4x4 mvp; float4 uTMBank[64]; float4 uTGPost[24]; float4 uMatColor[2]; float4 uAmbColor[2]; int uChanCtrl[4];
  float4 uLightCol[8]; float4 uLightPos[8]; float4 uLightDir[8]; float4 uLightCosAtt[8]; float4 uLightDistAtt[8];
};
struct DrawU { float4x4 uPosMtx; float3x3 uNrmMtx; };
struct Out {
  float4 position [[position, invariant]]; float clip [[clip_distance]] [2]; float size [[point_size]];
  float4 c0 [[user(c0)]]; float4 c1 [[user(c1)]];
  float3 t0 [[user(t0)]]; float3 t1 [[user(t1)]]; float3 t2 [[user(t2)]]; float3 t3 [[user(t3)]];
  float3 t4 [[user(t4)]]; float3 t5 [[user(t5)]]; float3 t6 [[user(t6)]]; float3 t7 [[user(t7)]];
};
#define mvp (_vu->mvp)
#define uTMBank (_vu->uTMBank)
#define uTGPost (_vu->uTGPost)
#define uMatColor (_vu->uMatColor)
#define uAmbColor (_vu->uAmbColor)
#define uChanCtrl (_vu->uChanCtrl)
#define uLightCol (_vu->uLightCol)
#define uLightPos (_vu->uLightPos)
#define uLightDir (_vu->uLightDir)
#define uLightCosAtt (_vu->uLightCosAtt)
#define uLightDistAtt (_vu->uLightDistAtt)
#define uPosMtx (_du->uPosMtx)
#define uNrmMtx (_du->uNrmMtx)
struct Program {
constant VertexU *_vu; constant DrawU *_du;
vec3 aPos; vec4 aColor; vec2 aTex0; vec3 aNrm; vec3 aObjPos; vec3 aObjNrm; vec4 aTexMtxIdxA; vec4 aTexMtxIdxB;
vec4 gl_Position; float gl_ClipDistance[2];
vec4 vColor0; vec4 vColor1; vec3 vTex0; vec3 vTex1; vec3 vTex2; vec3 vTex3; vec3 vTex4; vec3 vTex5; vec3 vTex6; vec3 vTex7;
)";
const char *kVertexTail = R"(
};
vertex Out vmain(uint id [[vertex_id]], const device VertexIn *vertices [[buffer(0)]], constant VertexU &vu [[buffer(1)]],
                 constant DrawU &du [[buffer(2)]], constant float &point_size [[buffer(3)]]) {
  const device VertexIn &v = vertices[id];
  Program p;
  p._vu = &vu; p._du = &du;
  p.aPos = float3(v.pos); p.aColor = float4(v.color); p.aTex0 = float2(v.uv); p.aNrm = float3(v.nrm);
  p.aObjPos = float3(v.obj_pos); p.aObjNrm = float3(v.obj_nrm);
  p.aTexMtxIdxA = float4(v.tidx[0], v.tidx[1], v.tidx[2], v.tidx[3]);
  p.aTexMtxIdxB = float4(v.tidx[4], v.tidx[5], v.tidx[6], v.tidx[7]);
  p.gl_main();
  Out o;
  o.position = p.gl_Position;
  o.position.z = (p.gl_Position.z + p.gl_Position.w) * 0.5;   // OpenGL's depth goes from -w to w, Metal's from 0 to w
  o.clip[0] = p.gl_ClipDistance[0]; o.clip[1] = p.gl_ClipDistance[1];
  o.size = point_size;
  o.c0 = p.vColor0; o.c1 = p.vColor1;
  o.t0 = p.vTex0; o.t1 = p.vTex1; o.t2 = p.vTex2; o.t3 = p.vTex3;
  o.t4 = p.vTex4; o.t5 = p.vTex5; o.t6 = p.vTex6; o.t7 = p.vTex7;
  return o;
}
)";

const char *kFragmentHead = R"(
struct FragmentU {
  float4x4 mvp; float4 uAlphaRef; float4 uIndMtx[6]; float4 uTexSize[8]; float4 uTevColor[4]; float4 uTevKColor[4];
  float4 uFogF; int4 uFogI; float4 uFogColor; float bias[8];
};
struct In {
  float4 position [[position]];
  float4 c0 [[user(c0)]]; float4 c1 [[user(c1)]];
  float3 t0 [[user(t0)]]; float3 t1 [[user(t1)]]; float3 t2 [[user(t2)]]; float3 t3 [[user(t3)]];
  float3 t4 [[user(t4)]]; float3 t5 [[user(t5)]]; float3 t6 [[user(t6)]]; float3 t7 [[user(t7)]];
};
#define mvp (_fu->mvp)
#define uAlphaRef (_fu->uAlphaRef)
#define uIndMtx (_fu->uIndMtx)
#define uTexSize (_fu->uTexSize)
#define uTevColor (_fu->uTevColor)
#define uTevKColor (_fu->uTevKColor)
#define uFogF (_fu->uFogF)
#define uFogI (_fu->uFogI)
#define uFogColor (_fu->uFogColor)
#define uTex0 0
#define uTex1 1
#define uTex2 2
#define uTex3 3
#define uTex4 4
#define uTex5 5
#define uTex6 6
#define uTex7 7
#define texture(unit, uv) _tex[unit].sample(_smp[unit], uv, bias(_fu->bias[unit]))
#define discard discard_fragment()
struct Program {
constant FragmentU *_fu; array<texture2d<float>, 8> _tex; array<sampler, 8> _smp;
vec4 gl_FragCoord; vec4 FragColor; vec4 reg[4]; vec4 texel; vec4 ras;
vec4 vColor0; vec4 vColor1; vec3 vTex0; vec3 vTex1; vec3 vTex2; vec3 vTex3; vec3 vTex4; vec3 vTex5; vec3 vTex6; vec3 vTex7;
)";
const char *kFragmentTail = R"(
};
#undef texture
fragment float4 fmain(In in [[stage_in]], constant FragmentU &fu [[buffer(0)]], array<texture2d<float>, 8> tex [[texture(0)]],
                      array<sampler, 8> smp [[sampler(0)]]) {
  Program p;
  p._fu = &fu; p._tex = tex; p._smp = smp;
  p.gl_FragCoord = in.position;
  p.vColor0 = in.c0; p.vColor1 = in.c1;
  p.vTex0 = in.t0; p.vTex1 = in.t1; p.vTex2 = in.t2; p.vTex3 = in.t3;
  p.vTex4 = in.t4; p.vTex5 = in.t5; p.vTex6 = in.t6; p.vTex7 = in.t7;
  p.gl_main();
  return p.FragColor;
}
)";

std::string wrap(const std::string &glsl, const char *first, const char *head, const char *tail) {
  const size_t at = glsl.find(first);
  return at == std::string::npos ? std::string() : std::string(kWords) + head + glsl.substr(at) + tail;
}

}  // namespace

std::string tev_vertex_msl(const std::string &glsl) { return wrap(glsl, "vec4 gx_channel(", kVertexHead, kVertexTail); }
std::string tev_fragment_msl(const std::string &glsl) { return wrap(glsl, "void main()", kFragmentHead, kFragmentTail); }

}  // namespace nj::runtime::gx
