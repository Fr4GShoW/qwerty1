#include "common.hpp"
#include "config.hpp"
#include <cstdlib>
#include <cctype>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace app {

fs::path exe_dir() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n > 0) return fs::path(buf).parent_path();
    return fs::current_path();
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
    return fs::current_path();
#endif
}

static fs::path home_dir() {
#if defined(_WIN32)
    const char* up = std::getenv("USERPROFILE");
    if (up) return fs::path(up);
    const char* hd = std::getenv("HOMEDRIVE");
    const char* hp = std::getenv("HOMEPATH");
    if (hd && hp) return fs::path(std::string(hd) + hp);
    return fs::current_path();
#else
    const char* h = std::getenv("HOME");
    return h ? fs::path(h) : fs::current_path();
#endif
}

fs::path app_dir() {
    fs::path p = home_dir() / "TicketApp";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p;
}

fs::path config_path() {
    return app_dir() / "config.json";
}

fs::path db_path() {
    // Shared DB on mapped network drive K:\Inventory\TicketApp\tickets.db (Windows only).
    // Falls back to a copy next to the executable when the share isn't reachable
    // (e.g. on Linux/macOS or when K: isn't mapped).
    fs::path shared_dir = fs::path("K:/Inventory/TicketApp");
    std::error_code ec;
    fs::create_directories(shared_dir, ec);
    if (!ec && fs::exists(shared_dir)) {
        return shared_dir / "tickets.db";
    }
    return exe_dir() / "tickets.db";
}

bool is_network_db_path(const fs::path& p) {
    // Deliberately not using fs::path::root_name() here: on POSIX platforms
    // (Linux/macOS), std::filesystem parses paths with POSIX grammar, where
    // "K:/..." has no concept of a drive letter and root_name() is always
    // empty — so that check would silently never fire outside of an actual
    // Windows build. Since we control the exact string db_path() produces,
    // a direct string check is both portable and unambiguous.
    std::string s = p.string();
    for (auto& c : s) if (c == '\\') c = '/';
    if (s.size() < 2) return false;
    char drive = (char)std::toupper((unsigned char)s[0]);
    return drive == 'K' && s[1] == ':';
}

fs::path bundled_ca_bundle_path() {
    fs::path p = exe_dir() / "cacert.pem";
    std::error_code ec;
    if (fs::exists(p, ec) && !ec) return p;
    return fs::path();
}

fs::path bundled_font_path() {
    fs::path p = exe_dir() / "Roboto-Medium.ttf";
    std::error_code ec;
    if (fs::exists(p, ec) && !ec) return p;
    return fs::path();
}

std::string configured_slack_channel_id() {
    auto cfg = load_config();
    if (cfg.contains("slack_channel_id") && cfg["slack_channel_id"].is_string()) {
        std::string raw = cfg["slack_channel_id"].get<std::string>();
        std::string v;
        for (char c : raw) if (!std::isspace((unsigned char)c)) v += c; // strip all whitespace incl. \r\n
        if (!v.empty()) return v;
    }
    return SLACK_CHANNEL;
}

std::string configured_slack_channel_name() {
    auto cfg = load_config();
    if (cfg.contains("slack_channel_name") && cfg["slack_channel_name"].is_string()) {
        std::string raw = cfg["slack_channel_name"].get<std::string>();
        size_t a = raw.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) return "it-assistance";
        size_t b = raw.find_last_not_of(" \t\r\n");
        std::string v = raw.substr(a, b - a + 1);
        if (!v.empty()) return v;
    }
    return "it-assistance";
}

} // namespace app
