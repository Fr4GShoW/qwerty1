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

} // namespace app
