#pragma once

// Characters with a rounder outline: every triangle of a skinned model becomes a small curved patch (point-normal triangles), cut in
// kCut x kCut. An edge is bent from its two ends only, so two triangles that share it still meet; the edges at the border of a batch stay
// straight, whatever its neighbour does. Nothing is kept: vertices in, vertices out.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nj::runtime::gx::smooth {

constexpr int kCut = 3;

struct V3 {
  float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 load(const float *p) { return {p[0], p[1], p[2]}; }
inline void store(float *p, V3 v) { p[0] = v.x, p[1] = v.y, p[2] = v.z; }
inline V3 unit(V3 a) {
  const float l = std::sqrt(dot(a, a));
  return l > 1e-8f ? a * (1 / l) : V3{};
}

// The third of the way from a to b, on the plane of a. Little or not at all where the surface is folded, not curved.
inline V3 third(V3 a, V3 na, V3 b, V3 nb) {
  const float k = std::clamp((dot(na, nb) + 0.1f) / 0.5f, 0.0f, 1.0f);
  const V3 way = b - a;
  const float up = dot(way, na) * k, most = 0.3f * std::sqrt(dot(way, way));   // a sharp tip stays as it is
  return (a * 2 + b - na * std::clamp(up, -most, most)) * (1.0f / 3);
}

// What each corner and each point of the edges gives to the vertices of the finer triangle: always the same.
constexpr int kFine = (kCut + 1) * (kCut + 2) / 2;
struct Shares {
  float corner[kFine][3], curve[kFine][10];   // curve: the corners, ab ba bc cb ca ac, the middle
};
inline Shares shares() {
  Shares r;
  int n = 0;
  for (int i = 0; i <= kCut; ++i)
    for (int j = 0; j <= i; ++j, ++n) {
      const float w = (float)j / kCut, u = 1 - (float)i / kCut, s = 1 - u - w;   // u: a, s: b, w: c
      const float corner[3] = {u, s, w};
      const float curve[10] = {u * u * u, s * s * s, w * w * w, 3 * u * u * s, 3 * u * s * s, 3 * s * s * w, 3 * s * w * w, 3 * w * w * u, 3 * u * u * w, 6 * u * s * w};
      std::copy_n(corner, 3, r.corner[n]);
      std::copy_n(curve, 10, r.curve[n]);
    }
  return r;
}

// Numbers given to keys, in the order they come.
class Table {
public:
  void start(size_t most) {
    size_t size = 64;
    while (size < most * 2) size *= 2;
    if (slots_.size() < size) slots_.assign(size, {}), turn_ = 0;
    ++turn_;
  }
  uint32_t &at(uint64_t key, uint32_t fresh) {   // `fresh` if the key is new
    size_t i = (size_t)((key ^ (key >> 31)) * 0x9E3779B97F4A7C15ull >> 20) & (slots_.size() - 1);
    while (slots_[i].turn == turn_ && slots_[i].key != key) i = (i + 1) & (slots_.size() - 1);
    if (slots_[i].turn != turn_) slots_[i] = {key, turn_, fresh};
    return slots_[i].value;
  }

private:
  struct Slot {
    uint64_t key = 0;
    uint32_t turn = 0, value = 0;
  };
  std::vector<Slot> slots_;
  uint32_t turn_ = 0;
};

// Vertex: pos, nrm, color, uv, obj_pos, obj_nrm (floats), tidx. `index` holds triangles of `v` from `first_index` on; replaced by the finer ones.
template <typename Vertex>
void refine(std::vector<Vertex> &v, std::vector<uint32_t> &index, size_t first_index, uint32_t first_vertex) {
  constexpr size_t kNumbers = offsetof(Vertex, tidx) / 4;
  static_assert(offsetof(Vertex, pos) == 0 && kNumbers == 18);
  static thread_local std::vector<uint32_t> in;
  static thread_local std::vector<V3> normal;
  static thread_local Table place, edges;
  in.assign(index.begin() + (ptrdiff_t)first_index, index.end());
  index.resize(first_index);
  // One normal for the shape at each place: a seam of the texture or of the light must not open.
  const uint32_t n = (uint32_t)v.size() - first_vertex;
  normal.assign(n, {});
  place.start(n);
  static thread_local std::vector<uint32_t> same;
  same.resize(n);
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t b[3];
    std::memcpy(b, v[first_vertex + i].pos, 12);
    const uint64_t key = ((uint64_t)b[0] * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)b[1] * 0xC2B2AE3D27D4EB4Full) ^ ((uint64_t)b[2] * 0x165667B19E3779F9ull);
    same[i] = place.at(key, i);
    normal[same[i]] = normal[same[i]] + unit(load(v[first_vertex + i].nrm));
  }
  for (uint32_t i = 0; i < n; ++i) normal[i] = same[i] == i ? unit(normal[i]) : normal[same[i]];

  static thread_local std::vector<uint32_t> side, uses;   // the edge at each side of the triangles, and how many triangles have it
  side.resize(in.size());
  uses.clear();
  edges.start(in.size());
  size_t whole = 0;
  for (size_t t = 0; t + 2 < in.size(); t += 3) {
    const uint32_t c[3] = {same[in[t] - first_vertex], same[in[t + 1] - first_vertex], same[in[t + 2] - first_vertex]};
    whole += c[0] != c[1] && c[1] != c[2] && c[0] != c[2];
    for (int k = 0; k < 3; ++k) {
      const uint32_t i = c[k], j = c[(k + 1) % 3], next = (uint32_t)uses.size();
      const uint32_t e = edges.at((uint64_t)std::min(i, j) << 32 | std::max(i, j), next);
      if (e == next) uses.push_back(0);
      ++uses[e];
      side[t + k] = e;
    }
  }

  static const Shares give = shares();
  size_t base = v.size(), out = index.size();
  v.resize(base + whole * kFine);
  index.resize(out + whole * kCut * kCut * 3);
  for (size_t t = 0; t + 2 < in.size(); t += 3) {
    const uint32_t i0 = same[in[t] - first_vertex], i1 = same[in[t + 1] - first_vertex], i2 = same[in[t + 2] - first_vertex];
    if (i0 == i1 || i1 == i2 || i0 == i2) continue;   // the joints of the strips
    const Vertex &a = v[in[t]], &b = v[in[t + 1]], &c = v[in[t + 2]];
    const V3 m[3] = {normal[i0], normal[i1], normal[i2]};
    V3 p[10] = {load(a.pos), load(b.pos), load(c.pos)};
    for (int k = 0; k < 3; ++k) {   // ab, bc, ca, from each end
      const int l = (k + 1) % 3;
      const bool inside = uses[side[t + k]] > 1;
      p[3 + 2 * k] = inside ? third(p[k], m[k], p[l], m[l]) : (p[k] * 2 + p[l]) * (1.0f / 3);
      p[4 + 2 * k] = inside ? third(p[l], m[l], p[k], m[k]) : (p[l] * 2 + p[k]) * (1.0f / 3);
    }
    const V3 e = (p[3] + p[4] + p[5] + p[6] + p[7] + p[8]) * (1.0f / 6);
    p[9] = e + (e - (p[0] + p[1] + p[2]) * (1.0f / 3)) * 0.5f;
    // All the numbers of a vertex at once, one after the other in memory; then its place and its normal again, as they are bent.
    alignas(16) float from[3][20] = {}, curve[10][4] = {};
    std::memcpy(from[0], a.pos, kNumbers * 4);
    std::memcpy(from[1], b.pos, kNumbers * 4);
    std::memcpy(from[2], c.pos, kNumbers * 4);
    for (int k = 0; k < 10; ++k) store(curve[k], p[k]);
    for (int n = 0; n < kFine; ++n) {
      const float *g = give.corner[n], *h = give.curve[n];
      alignas(16) float to[20], place_to[4] = {};
      for (int l = 0; l < 20; ++l) to[l] = from[0][l] * g[0] + from[1][l] * g[1] + from[2][l] * g[2];
      for (int k = 0; k < 10; ++k)
        for (int l = 0; l < 4; ++l) place_to[l] += curve[k][l] * h[k];
      Vertex &q = v[base + n];
      std::memcpy(q.pos, to, kNumbers * 4);
      std::memcpy(q.pos, place_to, 12);
      store(q.nrm, unit(load(q.nrm)));
      std::memcpy(q.tidx, a.tidx, sizeof q.tidx);
    }
    const auto at = [&](int i, int j) { return (uint32_t)base + (uint32_t)(i * (i + 1) / 2 + j); };
    for (int i = 0; i < kCut; ++i)
      for (int j = 0; j <= i; ++j) {
        for (uint32_t k : {at(i, j), at(i + 1, j), at(i + 1, j + 1)}) index[out++] = k;
        if (j < i)
          for (uint32_t k : {at(i, j), at(i + 1, j + 1), at(i, j + 1)}) index[out++] = k;
      }
    base += kFine;
  }
}

}  // namespace nj::runtime::gx::smooth
