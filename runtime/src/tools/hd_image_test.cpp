// HD pictures without a window: known hashes, names, and files given on the command line converted and read back.
//   HdImageTest [picture.dds|png ...] [-o folder]
#include "runtime/hd_image.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

using namespace nj::hd;
static int bad = 0;
static void check(bool ok, const char *what) { if (!ok) { ++bad; std::printf("FAILED: %s\n", what); } }

int main(int argc, char **argv) {
    std::vector<uint8_t> seq(101);
    for (size_t i = 0; i < seq.size(); ++i) seq[i] = (uint8_t)i;
    check(xxh64(nullptr, 0) == 0xEF46DB3751D8E999ull, "hash of nothing");
    check(xxh64((const uint8_t *)"abc", 3) == 0x44BC2CF5AD770999ull, "hash of abc");
    check(xxh64((const uint8_t *)"Nobody inspects the spammish repetition", 39) == 0xFBCEA83C8A378BF1ull, "hash of 39 bytes");
    std::string k;
    bool m = false;
    check(parse_name("tex1_256x128_m_1d4c938cf7e8a1af_14", k, m) && m && k == "256x128_14_1d4c938cf7e8a1af", "name with levels");
    check(parse_name("tex1_100x37_FD93207e2007316a_601f190d2b492c3d_8", k, m) && !m && k == "100x37_8_fd93207e2007316a_601f190d2b492c3d", "name with palette");
    check(!parse_name("tex1_512x256_01d9af6cc776ba89_14 - Copy", k, m) && !parse_name("tex1_256x256_m__1a45134e5b871ed5_14", k, m) &&
          !parse_name("tex1_64x64_0123456789abcdef_14_mip1", k, m) && !parse_name("desktop", k, m), "names to refuse");
    std::string out;
    for (int i = 1; i + 1 < argc; ++i) if (!std::strcmp(argv[i], "-o")) out = argv[i + 1];
    size_t in_bytes = 0, out_bytes = 0, files = 0;
    double ms = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "-o")) { ++i; continue; }
        std::ifstream f(argv[i], std::ios::binary);
        const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), {});
        std::vector<uint8_t> dds;
        const auto t = std::chrono::steady_clock::now();
        const bool ok = convert(raw.data(), raw.size(), 4096, dds);
        ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        check(ok, argv[i]);
        if (!ok) continue;
        ++files; in_bytes += raw.size(); out_bytes += dds.size();
        const std::string name = std::string(argv[i]).substr(std::string(argv[i]).find_last_of('/') + 1);
        const std::string to = (out.empty() ? std::string(".") : out) + "/" + name.substr(0, name.find_last_of('.')) + ".dds";
        if (!out.empty()) std::ofstream(to, std::ios::binary).write((const char *)dds.data(), (std::streamsize)dds.size());
        Image im;
        if (!out.empty()) check(load_dds(to, 2048, im) && !im.levels.empty() && im.levels.back().w <= 4 && im.levels.back().h <= 4, "read back with its levels");
        check(!convert(raw.data(), raw.size() / 2, 4096, dds) || raw.size() < 200 || raw[0] == 0x89, "half a file is refused");
    }
    std::printf("%zu files, %.1f MB -> %.1f MB, %.0f ms, %d failures\n", files, in_bytes / 1e6, out_bytes / 1e6, ms, bad);
    return bad != 0;
}
