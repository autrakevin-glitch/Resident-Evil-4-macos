#pragma once
// Texture packs made for Dolphin, read from the archive the player downloaded (.rar, .7z): recognised by what is inside,
// converted while they are read, never run or written anywhere under a name the archive chose.
#include <atomic>
#include <cstdint>
#include <string>

namespace nj::hd {

struct PackProgress {
    std::atomic<uint64_t> done{0}, total{0};   // bytes of pictures
    std::atomic<bool> cancel{false};
};

bool pack_supported();                         // the system can open these archives
bool is_pack_archive(const std::string &path);   // .rar or .7z by its first bytes

// Fills `folder` with one .dds per picture. Pictures already there are kept: an installation cut short goes on where it was.
// `error` is empty when it was cancelled.
bool unpack(const std::string &archive, const std::string &folder, PackProgress &progress, int &pictures, std::string &error);

}  // namespace nj::hd
