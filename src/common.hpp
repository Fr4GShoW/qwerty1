// common.hpp — shared constants ported 1:1 from ticket_app.py
#pragma once
#include <string>
#include <vector>
#include <array>
#include <map>
#include <filesystem>

namespace app {

namespace fs = std::filesystem;

struct UserInfo {
    std::string role;   // "leader" | "it_support"
    std::string color;  // hex string, e.g. "#2563EB"
};

// Ordered list preserves the same iteration order as the Python dict literal.
inline const std::vector<std::pair<std::string, UserInfo>>& users_ordered() {
    static const std::vector<std::pair<std::string, UserInfo>> v = {
        {"Dumitru Stratila", {"leader",     "#2563EB"}},
        {"Tudor Onceanu",    {"it_support", "#16A34A"}},
        {"Gabriel Tabacaru", {"it_support", "#D97706"}},
    };
    return v;
}

inline const UserInfo* find_user(const std::string& name) {
    for (auto& [n, info] : users_ordered())
        if (n == name) return &info;
    return nullptr;
}

inline const std::map<std::string, std::string>& default_passwords() {
    static const std::map<std::string, std::string> m = {
        {"Dumitru Stratila", "leader123"},
        {"Tudor Onceanu",    "tudor123"},
        {"Gabriel Tabacaru", "gabriel123"},
    };
    return m;
}

inline constexpr const char* SLACK_CHANNEL   = "C06D2A9MYUR";
inline constexpr const char* SLACK_WORKSPACE = "T026Z2RLULA";
inline constexpr const char* TASK_MANAGER    = "Dumitru Stratila"; // only this user can create tasks

// Slack channel ID/display-name, overridable via config.json so nobody has
// to recompile just because their workspace's channel differs from the
// defaults above ({"slack_channel_id": "...", "slack_channel_name": "..."}).
// The API call needs the *ID*; the name is cosmetic (shown in the Slack
// panel header) since Slack's API doesn't return a channel's display name
// from conversations.history.
std::string configured_slack_channel_id();
std::string configured_slack_channel_name();

inline const std::vector<std::string>& workplace_prefixes() {
    static const std::vector<std::string> v = {"OP", "AH", "AC", "SF", "MN", "LA", "HR"};
    return v;
}

struct SlackUserInfo { std::string name; std::string app_user; };
inline const std::map<std::string, SlackUserInfo>& slack_users() {
    static const std::map<std::string, SlackUserInfo> m = {
        {"U0B0R03JUPM", {"gtabacaru", "Gabriel Tabacaru"}},
        {"U05V2GLD0MT", {"dstratila", "Dumitru Stratila"}},
        {"U0BFGTVCE0Z", {"tonceanu",  "Tudor Onceanu"}},
    };
    return m;
}

inline std::string status_color(const std::string& s) {
    if (s == "open") return "#EF4444";
    if (s == "in_progress") return "#F59E0B";
    if (s == "closed") return "#22C55E";
    return "#9CA3AF";
}
inline std::string task_status_color(const std::string& s) {
    if (s == "pending") return "#6B7280";
    if (s == "in_progress") return "#F59E0B";
    if (s == "done") return "#22C55E";
    return "#9CA3AF";
}

// Windows login username fragment -> app user, mirrors Python's _WIN_USER_MAP.
inline const std::vector<std::pair<std::string, std::string>>& win_user_map_defaults() {
    static const std::vector<std::pair<std::string, std::string>> v = {
        {"dstratila", "Dumitru Stratila"},
        {"sbratunov", "Gabriel Tabacaru"},
        {"tgabi",     "Gabriel Tabacaru"},
        {"tonceanu",  "Tudor Onceanu"},
    };
    return v;
}

// ---------------------------------------------------------------------------
// Paths (mirrors the Python _resolve_exe_dir / APP_DIR / DB_PATH logic)
// ---------------------------------------------------------------------------
fs::path exe_dir();
fs::path app_dir();          // ~/TicketApp (per-user config)
fs::path config_path();      // ~/TicketApp/config.json
fs::path db_path();          // shared DB: K:/Inventory/TicketApp/tickets.db, else fallback next to exe

// True when `p` is the shared multi-user database path (K:/Inventory/...)
// rather than the local single-machine fallback. Used to pick a safe
// SQLite journal mode: WAL requires shared-memory locking primitives that
// most network filesystems (SMB/CIFS — i.e. a mapped network drive) don't
// reliably support, so the shared DB deliberately uses the more
// conservative rollback journal instead.
bool is_network_db_path(const fs::path& p);

// Path to a bundled Mozilla CA certificate bundle shipped next to the
// executable (resources/cacert.pem, copied there by the build). Returns an
// empty path if it isn't present. Needed because some libcurl builds on
// Windows (notably MSYS2/MinGW ones linked against OpenSSL) are compiled
// with a hardcoded default CA-bundle path from the *build* machine, which
// doesn't exist once the .exe is copied elsewhere — causing
// CURLE_SSL_CACERT_BADFILE ("Problem with the SSL CA cert"). Pointing
// CURLOPT_CAINFO at our own bundled copy sidesteps that entirely, on any
// platform or curl build.
fs::path bundled_ca_bundle_path();

// Path to a bundled Unicode-capable TTF (resources/Roboto-Medium.ttf),
// copied next to the executable by the build. Dear ImGui's built-in default
// font only covers Basic Latin, so without loading a real font file, any
// non-ASCII text (Romanian ă/â/î/ș/ț, other accented Latin, etc.) renders as
// "?" — this affects ticket titles, descriptions, config-driven labels,
// anything a user types. Returns an empty path if the font isn't present
// (the app falls back to ImGui's built-in font, ASCII-only, rather than
// failing to start).
fs::path bundled_font_path();

} // namespace app
