#pragma once

// Characters with a rounder outline: every triangle of a skinned model becomes a small curved patch (point-normal triangles), cut in
// kCut x kCut. An edge is bent from its two ends only, so two triangles that share it still meet; the edges at the border of a batch stay
// straight, whatever its neighbour does. Nothing is kept: vertices in, vertices out.

#include <algorithm>
#include <cmath>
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
  return (a * 2 + b - na * (dot(b - a, na) * k)) * (1.0f / 3);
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

// Vertex: pos, nrm, color, uv, obj_pos, obj_nrm (floats). `index` holds triangles of `v` from `first_index` on; replaced by the finer ones.
template <typename Vertex>
void refine(std::vector<Vertex> &v, std::vector<uint32_t> &index, size_t first_index, uint32_t first_vertex) {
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

  const auto edge = [&](uint32_t i, uint32_t j) -> uint32_t & {
    i = same[i - first_vertex], j = same[j - first_vertex];
    return edges.at((uint64_t)std::min(i, j) << 32 | std::max(i, j), 0);
  };
  edges.start(in.size());
  for (size_t t = 0; t + 2 < in.size(); t += 3)
    for (int k = 0; k < 3; ++k) ++edge(in[t + k], in[t + (k + 1) % 3]);

  for (size_t t = 0; t + 2 < in.size(); t += 3) {
    if (same[in[t] - first_vertex] == same[in[t + 1] - first_vertex] || same[in[t + 1] - first_vertex] == same[in[t + 2] - first_vertex] ||
        same[in[t] - first_vertex] == same[in[t + 2] - first_vertex]) continue;   // the joints of the strips
    const Vertex a = v[in[t]], b = v[in[t + 1]], c = v[in[t + 2]];
    const V3 p[3] = {load(a.pos), load(b.pos), load(c.pos)};
    const V3 m[3] = {normal[in[t] - first_vertex], normal[in[t + 1] - first_vertex], normal[in[t + 2] - first_vertex]};
    V3 bent[3][2];   // ab, bc, ca, from each end
    for (int k = 0; k < 3; ++k) {
      const int l = (k + 1) % 3;
      const bool inside = edge(in[t + k], in[t + l]) > 1;
      bent[k][0] = inside ? third(p[k], m[k], p[l], m[l]) : (p[k] * 2 + p[l]) * (1.0f / 3);
      bent[k][1] = inside ? third(p[l], m[l], p[k], m[k]) : (p[l] * 2 + p[k]) * (1.0f / 3);
    }
    const V3 ab = bent[0][0], ba = bent[0][1], bc = bent[1][0], cb = bent[1][1], ca = bent[2][0], ac = bent[2][1];
    const V3 e = (ab + ba + bc + cb + ca + ac) * (1.0f / 6), mid = e + (e - (p[0] + p[1] + p[2]) * (1.0f / 3)) * 0.5f;
    const uint32_t base = (uint32_t)v.size();
    for (int i = 0; i <= kCut; ++i)
      for (int j = 0; j <= i; ++j) {
        const float w = (float)j / kCut, u = 1 - (float)i / kCut, s = 1 - u - w;   // u: a, s: b, w: c
        Vertex q = a;
        const auto lerp = [&](float *to, const float *x, const float *y, const float *z, int k) {
          for (int l = 0; l < k; ++l) to[l] = x[l] * u + y[l] * s + z[l] * w;
        };
        store(q.pos, p[0] * (u * u * u) + p[1] * (s * s * s) + p[2] * (w * w * w) + ab * (3 * u * u * s) + ba * (3 * u * s * s) + bc * (3 * s * s * w) +
                         cb * (3 * s * w * w) + ca * (3 * w * w * u) + ac * (3 * u * u * w) + mid * (6 * u * s * w));
        lerp(q.nrm, a.nrm, b.nrm, c.nrm, 3);
        store(q.nrm, unit(load(q.nrm)));
        lerp(q.color, a.color, b.color, c.color, 4);
        lerp(q.uv, a.uv, b.uv, c.uv, 2);
        lerp(q.obj_pos, a.obj_pos, b.obj_pos, c.obj_pos, 3);
        lerp(q.obj_nrm, a.obj_nrm, b.obj_nrm, c.obj_nrm, 3);
        v.push_back(q);
      }
    const auto at = [&](int i, int j) { return base + (uint32_t)(i * (i + 1) / 2 + j); };
    for (int i = 0; i < kCut; ++i)
      for (int j = 0; j <= i; ++j) {
        for (uint32_t k : {at(i, j), at(i + 1, j), at(i + 1, j + 1)}) index.push_back(k);
        if (j < i)
          for (uint32_t k : {at(i, j), at(i + 1, j + 1), at(i, j + 1)}) index.push_back(k);
      }
  }
}

}  // namespace nj::runtime::gx::smooth
