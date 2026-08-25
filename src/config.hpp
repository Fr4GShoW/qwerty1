// config.hpp — per-user JSON config, ported from load_config()/save_config()
#pragma once
#include <nlohmann/json.hpp>

namespace app {

nlohmann::json load_config();
void save_config(const nlohmann::json& cfg);

} // namespace app
