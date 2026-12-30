#include "runtime/hd_pack.h"

#include "runtime/hd_image.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__APPLE__) && defined(__MACH__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#define NJ_PACKS 1
#include <csignal>
#include <cerrno>
#include <fcntl.h>
#include <pthread.h>
#include <pthread/spawn.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#endif

namespace fs = std::filesystem;

namespace nj::hd {

bool is_pack_archive(const std::string &path) {
    char b[8] = {};
    std::ifstream(path, std::ios::binary).read(b, sizeof b);
    return !std::memcmp(b, "Rar!\x1A\x07", 6) || !std::memcmp(b, "7z\xBC\xAF\x27\x1C", 6);
}

#ifndef NJ_PACKS
bool pack_supported() { return false; }
bool unpack(const std::string &, const std::string &, PackProgress &, int &, std::string &error) {
    error = "Texture packs can only be installed on a Mac for now.";
    return false;
}
#else
namespace {

constexpr const char *kTar = "/usr/bin/bsdtar";   // part of macOS; reads RAR 5 and 7z
constexpr uint64_t kBiggestPicture = 512ull << 20;
constexpr int kFewest = 300;   // fewer pictures than this: not a pack
constexpr int kSide = 4096;

// The system's bsdtar, its output read through a pipe. Arguments go to it as they are: no shell in between.
class Tar {
public:
    explicit Tar(std::vector<std::string> args) {
        int p[2];
        if (pipe(p)) return;
        fcntl(p[0], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t a;
        posix_spawn_file_actions_init(&a);
        posix_spawn_file_actions_addopen(&a, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&a, p[1], 1);
        posix_spawn_file_actions_addopen(&a, 2, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addclose(&a, p[1]);
        args.insert(args.begin(), kTar);
        std::vector<char *> v;
        for (std::string &s : args) v.push_back(s.data());
        v.push_back(nullptr);
        char locale[] = "LC_ALL=en_US.UTF-8";
        char *env[] = {locale, nullptr};
        posix_spawnattr_t at;   // the game may be running meanwhile
        posix_spawnattr_init(&at);
        posix_spawnattr_set_qos_class_np(&at, QOS_CLASS_UTILITY);
        if (posix_spawn(&pid_, kTar, &a, &at, v.data(), env)) pid_ = -1;
        posix_spawnattr_destroy(&at);
        posix_spawn_file_actions_destroy(&a);
        close(p[1]);
        in_ = fdopen(p[0], "rb");
    }
    ~Tar() { finish(true); }
    bool started() const { return pid_ > 0 && in_; }
    FILE *in() { return in_; }
    bool finish(bool stop = false) {   // true: it read the whole archive without errors
        if (in_) std::fclose(in_);
        in_ = nullptr;
        if (pid_ <= 0) return false;
        if (stop) kill(pid_, SIGTERM);
        int st = 0;
        while (waitpid(pid_, &st, 0) < 0 && errno == EINTR) {}
        pid_ = -1;
        return WIFEXITED(st) && WEXITSTATUS(st) == 0;
    }

private:
    pid_t pid_ = -1;
    FILE *in_ = nullptr;
};

// "…/G4BE08/tex1_….dds" -> "tex1_….dds" as we write it; empty: not a picture of the pack (extras are left out).
std::string picture_name(const std::string &path) {
    if (path.find("/Extra/") != std::string::npos || path.compare(0, 6, "Extra/") == 0) return {};
    const std::string file = path.substr(path.find_last_of('/') + 1);
    const size_t dot = file.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = file.substr(dot + 1), key;
    for (char &c : ext) c = (char)std::tolower((unsigned char)c);
    bool mips = false;
    if ((ext != "dds" && ext != "png") || !parse_name(file.substr(0, dot), key, mips)) return {};
    const size_t a = key.find('_'), b = key.find('_', a + 1);   // "256x128_14_<texels>[_<palette>]"
    return "tex1_" + key.substr(0, a) + (mips ? "_m" : "") + key.substr(b) + key.substr(a, b - a) + ".dds";
}

// Folder named like a GameCube disc.
std::string game_of(const std::string &path) {
    for (size_t s = 0; s < path.size();) {
        const size_t e = path.find('/', s);
        if (e == std::string::npos) break;
        const std::string d = path.substr(s, e - s);
        if (d.size() == 6 && d[0] == 'G' && d.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == std::string::npos) return d;
        s = e + 1;
    }
    return {};
}

bool read_all(FILE *f, void *to, size_t n) { return std::fread(to, 1, n, f) == n; }
bool skip(FILE *f, uint64_t n) {
    char b[65536];
    for (; n; n -= std::min<uint64_t>(n, sizeof b))
        if (!read_all(f, b, (size_t)std::min<uint64_t>(n, sizeof b))) return false;
    return true;
}

struct Work {
    std::string name;
    std::vector<uint8_t> file;
};

}  // namespace

bool pack_supported() { return access(kTar, X_OK) == 0; }

bool unpack(const std::string &archive, const std::string &folder, PackProgress &pr, int &pictures, std::string &error) {
    error.clear();
    pictures = 0;
    std::error_code ec;
    const std::string from = fs::absolute(archive, ec).string();
    uint64_t total = 0;
    struct Picture { std::string file; uint64_t size; };
    std::unordered_map<std::string, Picture> expected;
    bool other_game = false;
    {   // what is inside, before anything is written
        Tar t({"-tvf", from});
        if (!t.started()) { error = "Couldn't start the system's archive reader."; return false; }
        char *line = nullptr;
        size_t room = 0;
        for (ssize_t n; (n = getline(&line, &room, t.in())) > 0 && !pr.cancel;) {
            // -rw-r--r--  0 0  0  1048704 May 27  2023 folder/name with spaces.dds
            int at = 0;
            unsigned long long size = 0;
            if (line[0] != '-' || std::sscanf(line, "%*s %*s %*s %*s %llu %*s %*s %*s %n", &size, &at) < 1 || at <= 0) continue;
            std::string path(line + at);
            while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            const std::string name = picture_name(path);
            if (name.empty() || size > kBiggestPicture || !expected.try_emplace(name, Picture{path.substr(path.find_last_of('/') + 1), size}).second) continue;
            const std::string game = game_of(path);
            if (!game.empty() && game.compare(0, 3, "G4B")) other_game = true;
            total += size;
        }
        std::free(line);
        if (pr.cancel) return false;
        if (!t.finish()) { error = "This archive is damaged or incomplete. Download it again."; return false; }
    }
    if ((int)expected.size() < kFewest || other_game) { error = "This archive is not a Resident Evil 4 texture pack for GameCube."; return false; }
    pr.total = total;

    fs::create_directories(folder, ec);
    uint64_t have = 0;
    for (fs::directory_iterator d(folder, ec), end; !ec && d != end; d.increment(ec)) have += d->file_size(ec);
    const auto space = fs::space(folder, ec);
    const uint64_t need = total - std::min(total, have) + (2ull << 30);   // and 2 GB left for the Mac
    if (!ec && space.available < need) {
        error = "Not enough free space on the disk for the textures (12 GB).";
        return false;
    }

    // Pictures of an installation cut short: the readers are told to jump over them.
    int kept = 0;
    const fs::path list = fs::path(folder).parent_path() / "kept.txt";
    {
        std::ofstream o(list, std::ios::binary | std::ios::trunc);
        for (const auto &[name, p] : expected)
            if (fs::exists(fs::path(folder) / name, ec)) {
                o << "*/" << p.file << "\n";
                pr.done += p.size;
                ++kept;
            }
    }

    std::mutex mu;
    std::condition_variable more, room;
    std::deque<Work> queue;
    size_t waiting = 0;
    bool closed = false;
    std::atomic<bool> failed{false};
    std::atomic<int> done{0}, unread{0};
    auto worker = [&] {
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
        std::vector<uint8_t> dds;
        for (;;) {
            Work w;
            {
                std::unique_lock<std::mutex> lk(mu);
                more.wait(lk, [&] { return closed || !queue.empty(); });
                if (queue.empty()) return;
                w = std::move(queue.front());
                queue.pop_front();
            }
            if (!failed && !pr.cancel) {
                if (!convert(w.file.data(), w.file.size(), kSide, dds)) ++unread;
                else {
                    const fs::path to = fs::path(folder) / w.name, part = to.string() + ".part";
                    std::ofstream o(part, std::ios::binary | std::ios::trunc);
                    o.write((const char *)dds.data(), (std::streamsize)dds.size());
                    o.close();
                    std::error_code e;
                    if (o) fs::rename(part, to, e);
                    if (!o || e) failed = true;
                    else ++done;
                }
            }
            pr.done += w.file.size();
            {
                std::lock_guard<std::mutex> lk(mu);
                waiting -= w.file.size();
            }
            room.notify_all();
        }
    };
    std::vector<std::thread> workers;
    const int n = std::clamp((int)std::thread::hardware_concurrency() - 3, 1, 5);
    for (int i = 0; i < n; ++i) workers.emplace_back(worker);

    // One reader takes minutes: four of them, each with the pictures whose last digit is in its group. In these archives every
    // file is packed on its own, so a reader jumps over the others.
    std::atomic<int> whole{0};
    auto reader = [&](const std::string &group) {
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
        Tar t({"-cf", "-", "--format", "ustar", "--include", "*[" + group + "]_[0-9].???", "--include", "*[" + group + "]_[0-9][0-9].???", "--include", "*[" + group + "]_[0-9]_arb.???",
               "--include", "*[" + group + "]_[0-9][0-9]_arb.???", "-X", list.string(), "@" + from});
        std::unordered_set<std::string> seen;
        uint8_t h[512];
        while (t.started() && !failed && !pr.cancel && read_all(t.in(), h, sizeof h)) {
            if (!h[0]) {   // end: what is left of the last block, so that it can finish by itself
                char b[4096];
                while (std::fread(b, 1, sizeof b, t.in()) > 0) {}
                if (t.finish()) ++whole;
                return;
            }
            auto text = [&](int at, int len) { return std::string((const char *)h + at, strnlen((const char *)h + at, (size_t)len)); };
            const uint64_t size = std::strtoull(text(124, 12).c_str(), nullptr, 8), padded = (size + 511) & ~511ull;
            const std::string prefix = text(345, 155), path = prefix.empty() ? text(0, 100) : prefix + "/" + text(0, 100);
            const std::string name = h[156] == '0' || !h[156] ? picture_name(path) : std::string();
            std::error_code e;
            if (name.empty() || size > kBiggestPicture || !seen.insert(name).second || fs::exists(fs::path(folder) / name, e)) {
                if (!skip(t.in(), padded)) return;
                continue;
            }
            Work w{name, std::vector<uint8_t>((size_t)size)};
            if (!read_all(t.in(), w.file.data(), w.file.size()) || !skip(t.in(), padded - size)) return;
            std::unique_lock<std::mutex> lk(mu);
            room.wait(lk, [&] { return waiting < (192u << 20); });
            waiting += w.file.size();
            queue.push_back(std::move(w));
            more.notify_one();
        }
    };
    static const char *const kGroups[] = {"0-3", "4-7", "89a-bA-B", "c-fC-F"};
    std::vector<std::thread> readers;
    for (const char *g : kGroups) readers.emplace_back(reader, g);
    for (std::thread &t : readers) t.join();
    {
        std::lock_guard<std::mutex> lk(mu);
        closed = true;
    }
    more.notify_all();
    for (std::thread &t : workers) t.join();
    fs::remove(list, ec);
    pictures = done + kept;
    if (pr.cancel) return false;
    if (failed) { error = "Couldn't write the textures (disk full?)."; return false; }
    if (whole != (int)std::size(kGroups) || pictures + unread != (int)expected.size() || pictures < kFewest) { error = "This archive is damaged or incomplete. Download it again."; return false; }
    return true;
}
#endif

}  // namespace nj::hd
