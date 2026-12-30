#include "runtime/hd_image.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "../input/touch/stb_image.h"

namespace nj::hd {
namespace {

constexpr int kLargest = 16384;
constexpr size_t kHeader = 128;

uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
constexpr uint32_t four(char a, char b, char c, char d) { return (uint32_t)a | (uint32_t)b << 8 | (uint32_t)c << 16 | (uint32_t)d << 24; }

struct Header {
    int w = 0, h = 0, levels = 1;
    Format format = Format::RGBA8;
    uint32_t mask[4] = {};   // red, green, blue, alpha of 32-bit colour
};

bool read_header(const uint8_t *p, size_t n, Header &o) {
    if (n < kHeader || rd32(p) != four('D', 'D', 'S', ' ') || rd32(p + 4) != 124) return false;
    o.h = (int)rd32(p + 12);
    o.w = (int)rd32(p + 16);
    if (o.w <= 0 || o.h <= 0 || o.w > kLargest || o.h > kLargest) return false;
    int full = 1;
    for (int m = std::max(o.w, o.h); m > 1; m >>= 1) ++full;
    o.levels = std::clamp((int)std::min(rd32(p + 28), 32u), 1, full);
    const uint32_t code = rd32(p + 84);
    if (code == four('D', 'X', 'T', '1')) o.format = Format::BC1;
    else if (code == four('D', 'X', 'T', '5')) o.format = Format::BC3;
    else if (code == 0 && rd32(p + 88) == 32) {
        o.format = Format::RGBA8;
        for (int i = 0; i < 4; ++i) o.mask[i] = rd32(p + 92 + 4 * i);
        for (int i = 0; i < 4; ++i) {   // whole bytes only
            const uint32_t m = o.mask[i];
            if (m != 0xFFu && m != 0xFF00u && m != 0xFF0000u && m != 0xFF000000u && !(i == 3 && m == 0)) return false;
        }
    } else return false;
    return true;
}

void to_rgba(uint8_t *px, size_t count, const uint32_t mask[4]) {
    if (mask[0] == 0xFFu && mask[1] == 0xFF00u && mask[2] == 0xFF0000u && mask[3] == 0xFF000000u) return;
    int at[4];
    for (int i = 0; i < 4; ++i) at[i] = mask[i] == 0 ? -1 : mask[i] == 0xFFu ? 0 : mask[i] == 0xFF00u ? 1 : mask[i] == 0xFF0000u ? 2 : 3;
    for (size_t k = 0; k < count; ++k, px += 4) {
        const uint8_t s[4] = {px[0], px[1], px[2], px[3]};
        for (int i = 0; i < 4; ++i) px[i] = at[i] < 0 ? 255 : s[at[i]];
    }
}

// ---- blocks of 4x4 -------------------------------------------------------------------------------------------------------

using Block = std::array<uint8_t, 64>;

void color_565(uint16_t c, int *o) {
    const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    o[0] = r << 3 | r >> 2;
    o[1] = g << 2 | g >> 4;
    o[2] = b << 3 | b >> 2;
}

void read_color(const uint8_t *s, Block &o, bool bc1) {
    const uint16_t a = (uint16_t)(s[0] | s[1] << 8), b = (uint16_t)(s[2] | s[3] << 8);
    int c[4][4];
    color_565(a, c[0]);
    color_565(b, c[1]);
    c[0][3] = c[1][3] = c[2][3] = c[3][3] = 255;
    const bool four_colors = !bc1 || a > b;
    for (int i = 0; i < 3; ++i) {
        c[2][i] = four_colors ? (2 * c[0][i] + c[1][i]) / 3 : (c[0][i] + c[1][i]) / 2;
        c[3][i] = four_colors ? (c[0][i] + 2 * c[1][i]) / 3 : 0;
    }
    if (!four_colors) c[3][3] = 0;
    const uint32_t bits = rd32(s + 4);
    for (int i = 0; i < 16; ++i) {
        const int *v = c[(bits >> (2 * i)) & 3];
        for (int k = 0; k < (bc1 ? 4 : 3); ++k) o[(size_t)(i * 4 + k)] = (uint8_t)v[k];
    }
}

void read_alpha(const uint8_t *s, Block &o) {
    int v[8] = {s[0], s[1]};
    if (v[0] > v[1]) for (int i = 1; i < 7; ++i) v[i + 1] = ((7 - i) * v[0] + i * v[1]) / 7;
    else {
        for (int i = 1; i < 5; ++i) v[i + 1] = ((5 - i) * v[0] + i * v[1]) / 5;
        v[6] = 0;
        v[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= (uint64_t)s[2 + i] << (8 * i);
    for (int i = 0; i < 16; ++i) o[(size_t)(i * 4 + 3)] = (uint8_t)v[(bits >> (3 * i)) & 7];
}

uint16_t pack_565(const float *c) {
    auto q = [](float v, int top) { return (int)std::clamp(v * (float)top / 255.0f + 0.5f, 0.0f, (float)top); };
    return (uint16_t)(q(c[0], 31) << 11 | q(c[1], 63) << 5 | q(c[2], 31));
}

// Nearest of the four colours for each pixel; returns the squared error.
int pick(const Block &b, uint16_t c0, uint16_t c1, uint32_t &bits) {
    int c[4][3];
    color_565(c0, c[0]);
    color_565(c1, c[1]);
    for (int i = 0; i < 3; ++i) {
        c[2][i] = (2 * c[0][i] + c[1][i]) / 3;
        c[3][i] = (c[0][i] + 2 * c[1][i]) / 3;
    }
    int error = 0;
    bits = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 1 << 30, k = 0;
        for (int j = 0; j < 4; ++j) {
            const int r = b[(size_t)i * 4] - c[j][0], g = b[(size_t)i * 4 + 1] - c[j][1], l = b[(size_t)i * 4 + 2] - c[j][2];
            const int e = r * r + g * g + l * l;
            if (e < best) { best = e; k = j; }
        }
        bits |= (uint32_t)k << (2 * i);
        error += best;
    }
    return error;
}

void write_color(const Block &b, uint8_t *o) {
    float mean[3] = {}, cov[6] = {};
    for (int i = 0; i < 16; ++i) for (int k = 0; k < 3; ++k) mean[k] += b[(size_t)(i * 4 + k)] / 16.0f;
    for (int i = 0; i < 16; ++i) {
        const float r = b[(size_t)i * 4] - mean[0], g = b[(size_t)i * 4 + 1] - mean[1], l = b[(size_t)i * 4 + 2] - mean[2];
        cov[0] += r * r; cov[1] += r * g; cov[2] += r * l; cov[3] += g * g; cov[4] += g * l; cov[5] += l * l;
    }
    float ax[3] = {1, 1, 1};   // direction along which the colours vary most
    for (int n = 0; n < 6; ++n) {
        const float x = cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2], y = cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2],
                    z = cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2], m = std::max({std::fabs(x), std::fabs(y), std::fabs(z)});
        if (m < 1e-4f) break;
        ax[0] = x / m; ax[1] = y / m; ax[2] = z / m;
    }
    const float len = ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2];
    float lo = 0, hi = 0;
    for (int i = 0; i < 16; ++i) {
        const float t = ((b[(size_t)i * 4] - mean[0]) * ax[0] + (b[(size_t)i * 4 + 1] - mean[1]) * ax[1] + (b[(size_t)i * 4 + 2] - mean[2]) * ax[2]) / len;
        lo = std::min(lo, t);
        hi = std::max(hi, t);
    }
    float e0[3], e1[3];
    for (int k = 0; k < 3; ++k) { e0[k] = mean[k] + hi * ax[k]; e1[k] = mean[k] + lo * ax[k]; }
    uint16_t c0 = pack_565(e0), c1 = pack_565(e1);
    uint32_t bits = 0;
    int error = pick(b, c0, c1, bits);
    for (int pass = 0; pass < 2 && error; ++pass) {   // the two ends that fit best the choice just made
        static constexpr float kWeight[4] = {1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f};
        float aa = 0, ab = 0, bb = 0, xa[3] = {}, xb[3] = {};
        for (int i = 0; i < 16; ++i) {
            const float w = kWeight[(bits >> (2 * i)) & 3], v = 1.0f - w;
            aa += w * w; ab += w * v; bb += v * v;
            for (int k = 0; k < 3; ++k) { xa[k] += w * b[(size_t)(i * 4 + k)]; xb[k] += v * b[(size_t)(i * 4 + k)]; }
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-4f) break;
        for (int k = 0; k < 3; ++k) { e0[k] = (xa[k] * bb - xb[k] * ab) / det; e1[k] = (xb[k] * aa - xa[k] * ab) / det; }
        const uint16_t n0 = pack_565(e0), n1 = pack_565(e1);
        uint32_t nb = 0;
        const int ne = pick(b, n0, n1, nb);
        if (ne >= error) break;
        error = ne; c0 = n0; c1 = n1; bits = nb;
    }
    if (c0 < c1) { std::swap(c0, c1); bits ^= 0x55555555u; }   // four colours need the larger one first
    if (c0 == c1) bits = 0;
    o[0] = (uint8_t)c0; o[1] = (uint8_t)(c0 >> 8); o[2] = (uint8_t)c1; o[3] = (uint8_t)(c1 >> 8);
    wr32(o + 4, bits);
}

void write_alpha(const Block &b, uint8_t *o) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) { lo = std::min<int>(lo, b[(size_t)i * 4 + 3]); hi = std::max<int>(hi, b[(size_t)i * 4 + 3]); }
    o[0] = (uint8_t)hi;
    o[1] = (uint8_t)lo;
    uint64_t bits = 0;
    if (hi > lo)
        for (int i = 0; i < 16; ++i) {
            const int k = ((hi - b[(size_t)i * 4 + 3]) * 7 + (hi - lo) / 2) / (hi - lo);   // 0: hi, 7: lo
            bits |= (uint64_t)(k == 0 ? 0 : k == 7 ? 1 : k + 1) << (3 * i);
        }
    for (int i = 0; i < 6; ++i) o[2 + i] = (uint8_t)(bits >> (8 * i));
}

struct Pixels {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
};

void unpack(Format f, const uint8_t *s, Pixels &o) {
    o.px.resize((size_t)o.w * o.h * 4);
    Block b;
    b.fill(255);
    for (int y = 0; y < o.h; y += 4)
        for (int x = 0; x < o.w; x += 4) {
            if (f == Format::BC3) { read_alpha(s, b); read_color(s + 8, b, false); s += 16; }
            else { read_color(s, b, true); s += 8; }
            for (int j = 0; j < 4 && y + j < o.h; ++j)
                std::memcpy(&o.px[((size_t)(y + j) * o.w + x) * 4], &b[(size_t)j * 16], (size_t)std::min(4, o.w - x) * 4);
        }
}

void pack(Format f, const Pixels &p, uint8_t *o) {
    Block b;
    for (int y = 0; y < p.h; y += 4)
        for (int x = 0; x < p.w; x += 4) {
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    std::memcpy(&b[(size_t)(j * 4 + i) * 4], &p.px[((size_t)std::min(y + j, p.h - 1) * p.w + std::min(x + i, p.w - 1)) * 4], 4);
            if (f == Format::BC3) { write_alpha(b, o); write_color(b, o + 8); o += 16; }
            else { write_color(b, o); o += 8; }
        }
}

// Half the size; colours count as much as they are opaque, so that hidden ones do not darken the edges.
Pixels half(const Pixels &s) {
    Pixels o;
    o.w = std::max(1, s.w / 2);
    o.h = std::max(1, s.h / 2);
    o.px.resize((size_t)o.w * o.h * 4);
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x) {
            const int x0 = std::min(2 * x, s.w - 1), x1 = std::min(2 * x + 1, s.w - 1), y0 = std::min(2 * y, s.h - 1), y1 = std::min(2 * y + 1, s.h - 1);
            const uint8_t *q[4] = {&s.px[((size_t)y0 * s.w + x0) * 4], &s.px[((size_t)y0 * s.w + x1) * 4], &s.px[((size_t)y1 * s.w + x0) * 4],
                                   &s.px[((size_t)y1 * s.w + x1) * 4]};
            const int a = q[0][3] + q[1][3] + q[2][3] + q[3][3];
            uint8_t *d = &o.px[((size_t)y * o.w + x) * 4];
            for (int k = 0; k < 3; ++k)
                d[k] = (uint8_t)(a ? (q[0][k] * q[0][3] + q[1][k] * q[1][3] + q[2][k] * q[2][3] + q[3][k] * q[3][3] + a / 2) / a
                                   : (q[0][k] + q[1][k] + q[2][k] + q[3][k] + 2) / 4);
            d[3] = (uint8_t)((a + 2) / 4);
        }
    return o;
}

// Compressed pictures need sides that are multiples of 4: stretched to the next one.
Pixels stretch(const Pixels &s, int w, int h) {
    Pixels o;
    o.w = w;
    o.h = h;
    o.px.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) {
        const float fy = std::clamp((y + 0.5f) * s.h / h - 0.5f, 0.0f, (float)(s.h - 1));
        const int y0 = (int)fy, y1 = std::min(y0 + 1, s.h - 1);
        for (int x = 0; x < w; ++x) {
            const float fx = std::clamp((x + 0.5f) * s.w / w - 0.5f, 0.0f, (float)(s.w - 1)), tx = fx - (int)fx, ty = fy - y0;
            const int x0 = (int)fx, x1 = std::min(x0 + 1, s.w - 1);
            for (int k = 0; k < 4; ++k) {
                auto at = [&](int i, int j) { return (float)s.px[((size_t)j * s.w + i) * 4 + k]; };
                o.px[((size_t)y * w + x) * 4 + k] = (uint8_t)((at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty + 0.5f);
            }
        }
    }
    return o;
}

bool opaque(const Pixels &p) {
    for (size_t i = 3; i < p.px.size(); i += 4) if (p.px[i] != 255) return false;
    return true;
}

void start_file(std::vector<uint8_t> &o, Format f, int w, int h) {
    o.assign(kHeader, 0);
    wr32(&o[0], four('D', 'D', 'S', ' '));
    wr32(&o[4], 124);
    wr32(&o[8], 0x000A1007u);   // size, format, levels and bytes of the first one are given
    wr32(&o[12], (uint32_t)h);
    wr32(&o[16], (uint32_t)w);
    wr32(&o[20], (uint32_t)level_bytes(f, w, h));
    wr32(&o[76], 32);
    wr32(&o[108], 0x00401008u);
    if (f == Format::RGBA8) {
        wr32(&o[80], 0x41);
        wr32(&o[88], 32);
        wr32(&o[92], 0xFFu); wr32(&o[96], 0xFF00u); wr32(&o[100], 0xFF0000u); wr32(&o[104], 0xFF000000u);
    } else {
        wr32(&o[80], 4);
        wr32(&o[84], f == Format::BC1 ? four('D', 'X', 'T', '1') : four('D', 'X', 'T', '5'));
    }
}

void add_level(std::vector<uint8_t> &o, Format f, const Pixels &p) {
    const size_t at = o.size();
    o.resize(at + level_bytes(f, p.w, p.h));
    if (f == Format::RGBA8) std::memcpy(&o[at], p.px.data(), p.px.size());
    else pack(f, p, &o[at]);
}

void add_smaller(std::vector<uint8_t> &o, Format f, Pixels p) {
    uint32_t levels = 1;
    for (; p.w > 1 || p.h > 1; ++levels) {
        p = half(p);
        add_level(o, f, p);
    }
    wr32(&o[28], levels);
}

}  // namespace

size_t level_bytes(Format f, int w, int h) {
    if (f == Format::RGBA8) return (size_t)w * h * 4;
    return (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4) * (f == Format::BC1 ? 8 : 16);
}

bool load_dds(const std::string &path, int max_side, Image &out) {
    std::ifstream f(path, std::ios::binary);
    uint8_t raw[kHeader];
    Header h;
    if (!f.read((char *)raw, sizeof raw) || !read_header(raw, sizeof raw, h)) return false;
    size_t skip = 0, total = 0;
    out.format = h.format;
    out.levels.clear();
    for (int i = 0, w = h.w, v = h.h; i < h.levels; ++i, w = std::max(1, w / 2), v = std::max(1, v / 2)) {
        const size_t n = level_bytes(h.format, w, v);
        // a smaller first level must still be made of whole blocks
        const bool drop = out.levels.empty() && std::max(w, v) > max_side && i + 1 < h.levels && (h.format == Format::RGBA8 || (w % 8 == 0 && v % 8 == 0));
        if (drop) { skip += n; continue; }
        out.levels.push_back({w, v, total, n});
        total += n;
    }
    out.data.resize(total);
    f.seekg((std::streamoff)(kHeader + skip));
    if (!f.read((char *)out.data.data(), (std::streamsize)total)) return false;
    if (h.format == Format::RGBA8) to_rgba(out.data.data(), total / 4, h.mask);
    return true;
}

bool convert(const uint8_t *file, size_t size, int max_side, std::vector<uint8_t> &dds) {
    Header h;
    Pixels p;
    if (read_header(file, size, h)) {
        size_t at = kHeader;
        int w = h.w, v = h.h, first = 0;
        for (int i = 0; i < h.levels; ++i) {   // a file cut short is refused
            if (at + level_bytes(h.format, std::max(1, w >> i), std::max(1, v >> i)) > size) return false;
            at += level_bytes(h.format, std::max(1, w >> i), std::max(1, v >> i));
        }
        at = kHeader;
        const bool chain = std::max(std::max(1, w >> (h.levels - 1)), std::max(1, v >> (h.levels - 1))) <= 4;   // down to a block, or further
        if (h.format != Format::RGBA8 && w % 4 == 0 && v % 4 == 0) {
            while (chain && std::max(w, v) > max_side && first + 1 < h.levels && w % 8 == 0 && v % 8 == 0) {
                at += level_bytes(h.format, w, v);
                w /= 2;
                v /= 2;
                ++first;
            }
            if (chain && std::max(w, v) <= max_side) {
                start_file(dds, h.format, w, v);
                wr32(&dds[28], (uint32_t)(h.levels - first));
                size_t n = 0;
                for (int i = 0; i < h.levels - first; ++i) n += level_bytes(h.format, std::max(1, w >> i), std::max(1, v >> i));
                dds.insert(dds.end(), file + at, file + at + n);
                return true;
            }
        }
        p.w = h.w;
        p.h = h.h;
        if (h.format == Format::RGBA8) {
            p.px.assign(file + kHeader, file + kHeader + (size_t)p.w * p.h * 4);
            to_rgba(p.px.data(), (size_t)p.w * p.h, h.mask);
        } else {
            unpack(h.format, file + kHeader, p);
            // Only the smaller levels are missing: the first one stays as its author made it.
            if (p.w % 4 == 0 && p.h % 4 == 0 && std::max(p.w, p.h) <= max_side && (h.format == Format::BC3 || opaque(p))) {
                const size_t n = level_bytes(h.format, p.w, p.h);
                start_file(dds, h.format, p.w, p.h);
                dds.insert(dds.end(), file + kHeader, file + kHeader + n);
                add_smaller(dds, h.format, std::move(p));
                return true;
            }
        }
    } else {
        int w = 0, v = 0, n = 0;
        if (size > (1u << 30) || !stbi_info_from_memory(file, (int)size, &w, &v, &n) || w <= 0 || v <= 0 || w > kLargest || v > kLargest) return false;
        uint8_t *px = stbi_load_from_memory(file, (int)size, &w, &v, &n, 4);
        if (!px) return false;
        p.w = w;
        p.h = v;
        p.px.assign(px, px + (size_t)w * v * 4);
        stbi_image_free(px);
    }
    while (std::max(p.w, p.h) > max_side) p = half(p);
    // Small pictures of the interface keep every colour: they cost little and compression shows on flat drawings.
    Format f = opaque(p) ? Format::BC1 : Format::BC3;
    if ((size_t)p.w * p.h <= 512u * 512u) f = Format::RGBA8;
    if (f != Format::RGBA8 && (p.w % 4 || p.h % 4)) p = stretch(p, (p.w + 3) & ~3, (p.h + 3) & ~3);
    start_file(dds, f, p.w, p.h);
    add_level(dds, f, p);
    add_smaller(dds, f, std::move(p));
    return true;
}

void decompress(Image &im) {
    if (im.format == Format::RGBA8) return;
    std::vector<uint8_t> all;
    for (Level &l : im.levels) {
        Pixels p;
        p.w = l.w;
        p.h = l.h;
        unpack(im.format, &im.data[l.at], p);
        l.at = all.size();
        l.size = p.px.size();
        all.insert(all.end(), p.px.begin(), p.px.end());
    }
    im.data.swap(all);
    im.format = Format::RGBA8;
}

// XXH64, seed 0 (Yann Collet's public description of the algorithm).
uint64_t xxh64(const uint8_t *p, size_t n) {
    constexpr uint64_t A = 0x9E3779B185EBCA87ull, B = 0xC2B2AE3D27D4EB4Full, C = 0x165667B19E3779F9ull, D = 0x85EBCA77C2B2AE63ull, E = 0x27D4EB2F165667C5ull;
    auto rot = [](uint64_t v, int r) { return v << r | v >> (64 - r); };
    auto r64 = [](const uint8_t *q) { uint64_t v; std::memcpy(&v, q, 8); return v; };
    auto step = [&](uint64_t acc, uint64_t v) { return rot(acc + v * B, 31) * A; };
    const uint8_t *const end = p + n;
    uint64_t h;
    if (n >= 32) {
        uint64_t v[4] = {A + B, B, 0, 0 - A};
        for (; end - p >= 32; p += 32)
            for (int i = 0; i < 4; ++i) v[i] = step(v[i], r64(p + 8 * i));
        h = rot(v[0], 1) + rot(v[1], 7) + rot(v[2], 12) + rot(v[3], 18);
        for (uint64_t x : v) h = (h ^ step(0, x)) * A + D;
    } else h = E;
    h += n;
    for (; end - p >= 8; p += 8) h = rot(h ^ step(0, r64(p)), 27) * A + D;
    if (end - p >= 4) { h = rot(h ^ (uint64_t)rd32(p) * A, 23) * B + C; p += 4; }
    for (; p < end; ++p) h = rot(h ^ *p * E, 11) * A;
    h = (h ^ h >> 33) * B;
    h = (h ^ h >> 29) * C;
    return h ^ h >> 32;
}

bool parse_name(const std::string &stem, std::string &key, bool &mips) {
    std::vector<std::string> part;
    for (size_t s = 0; s <= stem.size();) {
        const size_t e = std::min(stem.find('_', s), stem.size());
        part.push_back(stem.substr(s, e - s));
        s = e + 1;
    }
    if (part.size() < 4 || part[0] != "tex1") return false;
    if (part.back() == "arb") part.pop_back();
    unsigned w = 0, h = 0, fmt = 0;
    char rest = 0;
    if (std::sscanf(part[1].c_str(), "%ux%u%c", &w, &h, &rest) != 2 || !w || !h || w > 1024 || h > 1024) return false;
    size_t i = 2;
    mips = part[i] == "m";
    if (mips) ++i;
    if (part.size() != i + 2 && part.size() != i + 3) return false;
    if (std::sscanf(part.back().c_str(), "%u%c", &fmt, &rest) != 1 || fmt > 14) return false;
    key = std::to_string(w) + "x" + std::to_string(h) + "_" + std::to_string(fmt);
    for (; i + 1 < part.size(); ++i) {
        std::string x = part[i];
        for (char &c : x) c = (char)std::tolower((unsigned char)c);
        if (x != "$" && (x.size() != 16 || x.find_first_not_of("0123456789abcdef") != std::string::npos)) return false;
        key += "_" + x;
    }
    return true;
}

std::string texture_key(const uint8_t *p, uint32_t size, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t *pal, uint32_t pal_bytes) {
    char b[96];
    int n = std::snprintf(b, sizeof b, "%ux%u_%u_%016llx", w, h, fmt, (unsigned long long)xxh64(p, size));
    if ((fmt == 8 || fmt == 9) && pal) {   // only the colours between the lowest and the highest index count
        uint32_t lo = 255, hi = 0;
        for (uint32_t i = 0; i < size; ++i) {
            const uint32_t x = fmt == 8 ? p[i] & 15u : p[i], y = fmt == 8 ? p[i] >> 4 : p[i];
            lo = std::min({lo, x, y});
            hi = std::max({hi, x, y});
        }
        if (2 * (hi + 1) <= pal_bytes) std::snprintf(b + n, sizeof b - (size_t)n, "_%016llx", (unsigned long long)xxh64(pal + 2 * lo, 2 * (hi + 1 - lo)));
    }
    return b;
}

}  // namespace nj::hd
