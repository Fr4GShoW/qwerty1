#include "config.hpp"
#include "common.hpp"
#include <fstream>
#include <algorithm>

namespace app {

nlohmann::json load_config() {
    fs::path p = config_path();
    if (fs::exists(p)) {
        std::ifstream f(p);
        try {
            nlohmann::json j;
            f >> j;
            return j;
        } catch (...) {
            return nlohmann::json::object();
        }
    }
    return nlohmann::json::object();
}

void save_config(const nlohmann::json& cfg) {
    std::ofstream f(config_path());
    f << cfg.dump(2);
}

std::vector<std::string> validate_config(const nlohmann::json& cfg) {
    std::vector<std::string> problems;
    if (!cfg.is_object()) {
        problems.push_back("config.json does not contain a JSON object at the top level.");
        return problems;
    }

    // ── win_user_map: { "<os-username-fragment>": "<app user full name>" } ──
    if (cfg.contains("win_user_map")) {
        if (!cfg["win_user_map"].is_object()) {
            problems.push_back("\"win_user_map\" should be a JSON object mapping OS usernames to app user names.");
        } else {
            for (auto it = cfg["win_user_map"].begin(); it != cfg["win_user_map"].end(); ++it) {
                std::string key = it.key();
                if (key.empty()) {
                    problems.push_back("\"win_user_map\" has an empty OS-username key.");
                    continue;
                }
                if (!it.value().is_string()) {
                    problems.push_back("\"win_user_map\"[\"" + key + "\"] should be a string (an app user's full name).");
                    continue;
                }
                std::string target = it.value().get<std::string>();
                if (!find_user(target)) {
                    problems.push_back("\"win_user_map\"[\"" + key + "\"] = \"" + target +
                                        "\" is not a recognized app user. Valid users: Dumitru Stratila, "
                                        "Tudor Onceanu, Gabriel Tabacaru.");
                }
            }
        }
    }

    // ── slack_bot_token: format only here; live check needs a network call ──
    if (cfg.contains("slack_bot_token")) {
        if (!cfg["slack_bot_token"].is_string()) {
            problems.push_back("\"slack_bot_token\" should be a string.");
        } else {
            std::string token = cfg["slack_bot_token"].get<std::string>();
            if (token.empty()) {
                problems.push_back("\"slack_bot_token\" is present but empty.");
            } else if (token.rfind("xoxb-", 0) != 0) {
                problems.push_back("\"slack_bot_token\" doesn't start with \"xoxb-\" — it doesn't look like "
                                    "a Slack Bot User OAuth Token.");
            } else if (token.size() < 20) {
                problems.push_back("\"slack_bot_token\" looks too short to be a real Slack token.");
            }
        }
    }

    // ── slack_channel_id / slack_channel_name: optional overrides ────────
    if (cfg.contains("slack_channel_id")) {
        if (!cfg["slack_channel_id"].is_string()) {
            problems.push_back("\"slack_channel_id\" should be a string (a Slack channel ID like \"C0123456789\").");
        } else {
            std::string cid = cfg["slack_channel_id"].get<std::string>();
            if (cid.empty()) {
                problems.push_back("\"slack_channel_id\" is present but empty.");
            } else if (cid[0] != 'C' && cid[0] != 'G' && cid[0] != 'D') {
                // C = public channel, G = private channel, D = DM — the three valid prefixes.
                problems.push_back("\"slack_channel_id\" = \"" + cid + "\" doesn't look like a Slack "
                                    "channel ID (these start with \"C\", \"G\", or \"D\", e.g. \"C0123456789\"). "
                                    "Find it in Slack via the channel's \"View channel details\" panel.");
            }
        }
    }
    if (cfg.contains("slack_channel_name") && !cfg["slack_channel_name"].is_string()) {
        problems.push_back("\"slack_channel_name\" should be a string (just used as a label in the UI).");
    }

    // ── unknown top-level keys: flagged as a heads-up, not an error ──
    static const std::vector<std::string> known_keys = {
        "win_user_map", "slack_bot_token", "slack_channel_id", "slack_channel_name"};
    for (auto it = cfg.begin(); it != cfg.end(); ++it) {
        if (std::find(known_keys.begin(), known_keys.end(), it.key()) == known_keys.end())
            problems.push_back("Unrecognized config key \"" + it.key() + "\" (ignored).");
    }

    return problems;
}

} // namespace app
