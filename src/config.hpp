// config.hpp — per-user JSON config, ported from load_config()/save_config()
#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace app {

nlohmann::json load_config();
void save_config(const nlohmann::json& cfg);

// Validates config.json's structure against what the app actually
// understands, without changing anything. Returns one human-readable
// message per problem found — e.g. an unrecognized "win_user_map" target
// name, an empty OS-username key, or a malformed Slack token shape.
// An empty result means the config looks correct.
// (Live Slack token validation is a separate, network-calling check — see
// SlackClient::test_auth() — since it needs to actually contact Slack.)
std::vector<std::string> validate_config(const nlohmann::json& cfg);

} // namespace app
