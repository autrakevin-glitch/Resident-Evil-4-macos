#include "host.h"
#include "i18n.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace nj::launcher::host {

namespace {
std::string g_picked;
int g_pick_state = 0;  // 0 en curso, 1 elegido, -1 cancelado

std::string saved_file_path(int disc) {
    return data_dir() + "/disc" + std::to_string(disc) + ".txt";
}
}  // namespace

bool https_get(const std::string &, int &status, std::string &body) {
    status = 0; body.clear(); return false;
}
bool https_request(const std::string &, const std::string &, const std::string &,
                   const std::string &, int &status, std::string &out) {
    status = 0; out.clear(); return false;
}

bool secret_save(const std::string &) { return false; }
std::string secret_load() { return ""; }
std::string device_id() { return ""; }

bool auth_open(const std::string &, const std::string &, bool) { return false; }
bool auth_poll(std::string &uri) { uri.clear(); return false; }

void import_begin() {}
int import_poll(std::string &path) { path.clear(); return -1; }
void export_begin(const std::string &, const std::string &) {}
int export_poll() { return -1; }
bool share(const std::string &, const std::vector<std::string> &) { return false; }
bool restart_app() { return false; }

void open_folder(const std::string &dir) {
    if (!dir.empty()) {
        std::string cmd = "open \"" + dir + "\"";
        std::system(cmd.c_str());
    }
}

std::string data_dir() {
    const char *home = std::getenv("HOME");
    std::string base = home ? std::string(home) : ".";
    std::string path = base + "/Library/Application Support/Nightjar";
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    return path;
}

void begin_pick(int disc) {
    g_picked.clear();
    g_pick_state = 0;
    char prompt_text[256];
    std::snprintf(prompt_text, sizeof prompt_text, nj::runtime::i18n::tr("Choose Disc %d (.iso, .gcm or .rvz)"), disc);
    std::string prompt = prompt_text;
    std::replace_if(prompt.begin(), prompt.end(), [](char c) { return c == '\'' || c == '"' || c == '\\'; }, ' ');   // it goes inside a command
    std::string cmd =
        "osascript -e 'POSIX path of (choose file of type {\"iso\",\"gcm\",\"rvz\",\"public.data\"} "
        "with prompt \"" + prompt + "\")' 2>/dev/null";
    FILE *pipe = popen(cmd.c_str(), "r");
    if (!pipe) { g_pick_state = -1; return; }
    char buf[4096];
    if (fgets(buf, sizeof(buf), pipe)) {
        g_picked = buf;
        while (!g_picked.empty() && (g_picked.back() == '\n' || g_picked.back() == '\r'))
            g_picked.pop_back();
    }
    int rc = pclose(pipe);
    g_pick_state = (rc == 0 && !g_picked.empty()) ? 1 : -1;
}

int poll_pick(std::string &path) {
    if (g_pick_state == 1) {
        path = g_picked;
        g_pick_state = 0;
        return 1;
    }
    if (g_pick_state == -1) {
        path.clear();
        g_pick_state = 0;
        return -1;
    }
    return 0;
}

std::string saved_disc(int disc) {
    std::ifstream f(saved_file_path(disc));
    if (!f) return "";
    std::string p;
    std::getline(f, p);
    if (!p.empty() && std::filesystem::exists(p)) return p;
    return "";
}

void save_disc(const std::string &path, int disc) {
    std::ofstream f(saved_file_path(disc), std::ios::trunc);
    if (f) f << path;
}

}  // namespace nj::launcher::host
