#pragma once
// HD pictures of texture packs: reading and writing DDS files (BC1, BC3 or RGBA8, with their smaller levels), and the names
// Dolphin gives to the game's textures, which those packs use for their files.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nj::hd {

enum class Format : uint32_t { RGBA8 = 0, BC1 = 1, BC3 = 3 };

struct Level {
    int w = 0, h = 0;
    size_t at = 0, size = 0;   // bytes in Image::data
};
struct Image {
    Format format = Format::RGBA8;
    std::vector<Level> levels;
    std::vector<uint8_t> data;
};

size_t level_bytes(Format f, int w, int h);

// Reads one of our DDS files, or any DDS in BC1, BC3 or 32-bit colour. Levels wider or higher than max_side are not read.
bool load_dds(const std::string &path, int max_side, Image &out);

// Brings a DDS or PNG of a pack to a DDS the graphics card reads as it is: compressed, with every smaller level, no side over
// max_side. Compressed pictures that already have their levels are copied without touching their pixels.
bool convert(const uint8_t *file, size_t size, int max_side, std::vector<uint8_t> &dds);

// For graphics cards that cannot read BC1 / BC3: the same levels in RGBA8.
void decompress(Image &im);

uint64_t xxh64(const uint8_t *p, size_t n);

// "tex1_256x128_m_<texels>[_<palette>]_14" -> "256x128_14_<texels>[_<palette>]"; false when it is not such a name.
bool parse_name(const std::string &stem, std::string &key, bool &mips);

// The same key for a texture in memory. `size`: bytes of the largest level; `pal`: the whole palette (formats 8 and 9).
std::string texture_key(const uint8_t *p, uint32_t size, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t *pal, uint32_t pal_bytes);

}  // namespace nj::hd
