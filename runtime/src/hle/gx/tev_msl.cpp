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
  float4 uFogF; int4 uFogI; float4 uFogColor; float bias[8]; float4 detail;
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
#ifdef DETAILED
#define texture(unit, uv) detailed(unit, uv)
#else
#define texture(unit, uv) _tex[unit].sample(_smp[unit], uv, bias(_fu->bias[unit]))
#endif
#ifdef SOLID   // the GPU can leave out what is hidden only if nothing is discarded
#define discard
#else
#define discard discard_fragment()
#endif
struct Program {
constant FragmentU *_fu; array<texture2d<float>, 8> _tex; array<sampler, 8> _smp;
#ifdef DETAILED   // a second version of the shader: even unused, this costs every other pixel a third of its time
// detail.x: how much of a rounder and sharper enlargement (Catmull-Rom, its overshoot held back), detail.y: the relief that light from above
// would show. Both come from the texture itself, and only where it is seen enlarged.
float4 detailed(int unit, float2 uv) {   // colours in half: ample for eight bits, and half the work
  const float4 c = _tex[unit].sample(_smp[unit], uv, bias(_fu->bias[unit]));
  const float2 size = float2(_tex[unit].get_width(), _tex[unit].get_height()), dx = dfdx(uv), dy = dfdy(uv);
  const float2 tx = dx * size, ty = dy * size;
  const float wide = max(dot(tx, tx), dot(ty, ty));
  if (wide >= 2.25) return c;
  const half near = half(clamp(1.5 - sqrt(wide), 0.0, 1.0));
#define at(x, y) half3(_tex[unit].sample(_smp[unit], float2(x, y), level(0)).rgb)
  const float2 q = uv * size, mid = floor(q - 0.5) + 0.5, s = 1.0 / size;
  const half2 f = half2(q - mid);
  const half2 w0 = f * (-0.5h + f * (1.0h - 0.5h * f)), w1 = 1.0h + f * f * (-2.5h + 1.5h * f), w2 = f * (0.5h + f * (2.0h - 1.5h * f)), w3 = f * f * (-0.5h + 0.5h * f), w = w1 + w2;
  const float2 a = (mid - 1) * s, b = (mid + float2(w2 / w)) * s, d = (mid + 2) * s;
  const half3 here = at(b.x, b.y), k = half3(c.rgb);
  const half up = w.x * w0.y, left = w0.x * w.y, center = w.x * w.y, right = w3.x * w.y, down = w.x * w3.y;
  const half3 fine = (at(b.x, a.y) * up + at(a.x, b.y) * left + here * center + at(d.x, b.y) * right + at(b.x, d.y) * down) / (up + left + center + right + down);
  const half3 r = at(uv.x + s.x, uv.y), l = at(uv.x - s.x, uv.y), g = at(uv.x, uv.y + s.y), h = at(uv.x, uv.y - s.y), luma = half3(0.3h, 0.59h, 0.11h);
#undef at
  const half2 slope = half2(dot(r - l, luma), dot(g - h, luma)), sky = half2(normalize(dy + 1e-9));   // the picture's y goes down
  const half3 low = min(min(min(r, l), min(g, h)), k), high = max(max(max(r, l), max(g, h)), k);
  half3 to = clamp(fine + (k - (r + l + g + h) * 0.25h) * 0.35h, low, high);
  to *= 1.0h + clamp(dot(slope, sky) * half(_fu->detail.y), -0.25h, 0.25h);
  return float4(float3(clamp(mix(k, to, near), 0.0h, 1.0h)), c.a);
}
#endif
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
#ifdef SOLID
  p.FragColor.a = fu.detail.z;   // what the game wants to find there
#endif
  return p.FragColor;
}
)";

std::string wrap(const std::string &glsl, const char *first, const char *head, const char *tail) {
  const size_t at = glsl.find(first);
  return at == std::string::npos ? std::string() : std::string(kWords) + head + glsl.substr(at) + tail;
}

}  // namespace

std::string tev_vertex_msl(const std::string &glsl) { return wrap(glsl, "vec4 gx_channel(", kVertexHead, kVertexTail); }
std::string tev_fragment_msl(const std::string &glsl) {
  std::string t = wrap(glsl, "void main()", kFragmentHead, kFragmentTail);
  auto all = [&t](const std::string &from, const std::string &to) {
    for (size_t at = 0; (at = t.find(from, at)) != std::string::npos; at += to.size()) t.replace(at, from.size(), to);
  };
  // Fog covers the screen dozens of times: the same sums, with what does not change from one pixel to the next made beforehand
  // (uFogF.z), and a version of its own for flat pictures, FLAT. A text that is not the one expected stays as it is.
  const std::string test = "        if (mvp[2][3] != 0.0 && mvp[3][2] != 0.0)\n",
                    deep = "            ze = uFogF.x * exp2(float(uFogI.w)) * (1.0 / gl_FragCoord.w) / (-0.5 * mvp[3][2]);\n",
                    flat = "            ze = (uFogF.x * 16777216.0) / float(uFogI.y - (z24 >> uFogI.w));\n", depth = "        int z24 = int(gl_FragCoord.z * 16777216.0);\n";
  all(depth + "        float ze;\n" + test + deep + "        else\n" + flat,
          "        float ze;\n#ifndef FLAT\n            ze = uFogF.z / gl_FragCoord.w;\n#else\n" + depth + flat + "#endif\n");
  all("pow(2.0, ", "exp2(");
  return t;
}

}  // namespace nj::runtime::gx
