#include "config.hpp"
#include "common.hpp"
#include <fstream>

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

} // namespace app
