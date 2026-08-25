#include "slack_client.hpp"
#include "config.hpp"
#include "common.hpp"
#include "util.hpp"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <iomanip>

namespace app {

SlackClient slack_client;

namespace {
size_t write_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* buf = static_cast<std::string*>(userp);
    buf->append(static_cast<char*>(contents), size * nmemb);
    return size * nmemb;
}
size_t write_bin_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    auto* buf = static_cast<std::vector<uint8_t>*>(userp);
    auto* p = static_cast<uint8_t*>(contents);
    buf->insert(buf->end(), p, p + size * nmemb);
    return size * nmemb;
}

std::string url_encode(CURL* curl, const std::string& s) {
    char* out = curl_easy_escape(curl, s.c_str(), (int)s.size());
    std::string r = out ? out : "";
    if (out) curl_free(out);
    return r;
}

std::string ts_to_time_str(const std::string& ts) {
    double d = std::atof(ts.c_str());
    std::time_t t = (std::time_t)d;
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::ostringstream os;
    os << std::put_time(&tmv, "%Y-%m-%d %H:%M");
    return os.str();
}

// Applies settings every curl handle in this file should share: a
// reasonable timeout default and — critically — pointing at our own
// bundled CA certificate bundle when one is present next to the
// executable. Without this, some libcurl builds (particularly MSYS2/MinGW
// ones linked against OpenSSL) fail with CURLE_SSL_CACERT_BADFILE
// ("Problem with the SSL CA cert") because they were compiled with a
// default CA path from the build machine that doesn't exist once the .exe
// is copied elsewhere. Harmless to set even when the active backend is
// Windows Schannel (which uses the OS trust store and simply ignores it) or
// a Linux/macOS build (whose system CA store is already fine)
void apply_common_opts(CURL* curl) {
    static const fs::path ca = bundled_ca_bundle_path();
    if (!ca.empty()) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, ca.string().c_str());
    }
}
} // anonymous namespace

void SlackClient::force_rescan() {
    token_.clear();
    loaded_ = false;
}

void SlackClient::refresh_token() {
    if (loaded_ && !token_.empty()) return;
    const char* env = std::getenv("SLACK_BOT_TOKEN");
    if (env && *env) {
        token_ = app::util::trim(env);
        loaded_ = true;
        return;
    }
    auto cfg = load_config();
    if (cfg.contains("slack_bot_token") && cfg["slack_bot_token"].is_string())
        // Trim defensively: a stray trailing \r/\n/space from pasting the
        // token into config.json (common when editing on Windows in
        // Notepad or similar) silently corrupts the "Authorization: Bearer
        // <token>" header, and Slack just rejects it — with no obvious clue
        // that whitespace, not the token itself, was the problem.
        token_ = app::util::trim(cfg["slack_bot_token"].get<std::string>());
    loaded_ = true;
}

SlackAuthStatus SlackClient::validate_format() {
    refresh_token();
    SlackAuthStatus s;
    if (token_.empty()) {
        s.error = "No Slack bot token configured (add \"slack_bot_token\" to config.json, "
                  "or set the SLACK_BOT_TOKEN environment variable).";
        return s;
    }
    // Real Slack bot tokens look like: xoxb-<numbers>-<numbers>-<alphanumeric>
    if (token_.rfind("xoxb-", 0) != 0) {
        s.error = "Token does not look like a Slack bot token - it should start with \"xoxb-\". "
                  "Double-check you copied the Bot User OAuth Token, not a different one.";
        return s;
    }
    if (token_.size() < 20) {
        s.error = "Token is too short to be a real Slack bot token.";
        return s;
    }
    s.format_ok = true;
    return s;
}

SlackAuthStatus SlackClient::test_auth() {
    SlackAuthStatus s = validate_format();
    if (!s.format_ok) return s; // no point making a network call with a malformed token
    s.checked_live = true;

    CURL* curl = curl_easy_init();
    if (!curl) { s.error = "Could not initialize HTTP client."; return s; }

    std::string response;
    struct curl_slist* headers = nullptr;
    std::string auth = "Authorization: Bearer " + token_;
    headers = curl_slist_append(headers, auth.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, "https://slack.com/api/auth.test");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    apply_common_opts(curl);
    CURLcode rc = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        s.error = std::string("Network error contacting Slack: ") + curl_easy_strerror(rc);
        return s;
    }
    try {
        auto data = nlohmann::json::parse(response);
        if (!data.value("ok", false)) {
            s.error = "Slack rejected this token: " + data.value("error", std::string("unknown_error"));
            return s;
        }
        s.live_ok = true;
        s.team = data.value("team", "");
        s.bot_user = data.value("user", "");
    } catch (const std::exception& e) {
        std::string snippet = response.substr(0, std::min<size_t>(120, response.size()));
        s.error = "Slack returned something unexpected (not JSON) - this usually means a proxy, "
                  "firewall, or network policy is blocking api.slack.com rather than Slack itself "
                  "rejecting the token. Response started with: \"" + snippet + "\"";
    }
    return s;
}

std::vector<uint8_t> SlackClient::download_file(const std::string& url) {
    refresh_token();
    if (token_.empty()) throw std::runtime_error("No Slack bot token configured");

    CURL* curl = curl_easy_init();
    std::vector<uint8_t> data;
    if (!curl) return data;
    struct curl_slist* headers = nullptr;
    std::string auth = "Authorization: Bearer " + token_;
    headers = curl_slist_append(headers, auth.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_bin_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &data);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    apply_common_opts(curl);
    curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return data;
}

std::vector<SlackMessage> SlackClient::get_messages(int limit) {
    refresh_token();
    std::vector<SlackMessage> out;
    if (token_.empty()) {
        SlackMessage m;
        m.ts = "0"; m.user = "Slack";
        m.text = "Slack bot token not configured. Add 'slack_bot_token' to config.json.";
        out.push_back(m);
        return out;
    }

    CURL* curl = curl_easy_init();
    if (!curl) return out;

    std::string channel_id = configured_slack_channel_id();
    std::string body = "channel=" + url_encode(curl, channel_id) +
                        "&limit=" + std::to_string(limit);
    std::string response;
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/x-www-form-urlencoded");
    std::string auth = "Authorization: Bearer " + token_;
    headers = curl_slist_append(headers, auth.c_str());

    curl_easy_setopt(curl, CURLOPT_URL, "https://slack.com/api/conversations.history");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    apply_common_opts(curl);
    CURLcode rc = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK) {
        SlackMessage m;
        m.ts = "0"; m.user = "Error"; m.text = curl_easy_strerror(rc);
        out.push_back(m);
        return out;
    }

    try {
        auto data = nlohmann::json::parse(response);
        if (!data.value("ok", false)) {
            std::string err = data.value("error", "unknown");
            SlackMessage m;
            m.ts = "0"; m.user = "Slack Error";
            if (err == "channel_not_found") {
                m.text = "Slack channel not found (id: \"" + channel_id + "\"). Set the correct "
                         "channel ID in config.json as \"slack_channel_id\" (Slack channel IDs "
                         "look like \"C0123456789\" - right-click the channel in Slack, "
                         "\"View channel details\", it's at the bottom).";
            } else if (err == "not_in_channel") {
                m.text = "The bot isn't a member of this channel yet. In Slack, open the channel "
                         "and type \"/invite @YourBotName\".";
            } else {
                m.text = "Cannot load messages: " + err + ". Make sure Slack is running.";
            }
            out.push_back(m);
            return out;
        }
        for (auto& m : data.value("messages", nlohmann::json::array())) {
            if (m.value("type", "") != "message") continue;
            if (m.contains("subtype")) continue;
            std::string uid = m.value("user", "");
            std::string user_str;
            auto it = slack_users().find(uid);
            user_str = (it != slack_users().end()) ? it->second.app_user
                                                    : (uid.empty() ? "Bot/System" : uid);
            SlackMessage sm;
            sm.ts = m.value("ts", "0");
            sm.user = user_str;
            sm.text = m.value("text", "");
            sm.time = ts_to_time_str(sm.ts);
            if (m.contains("files")) {
                for (auto& f : m["files"]) {
                    std::string url = f.value("url_private_download", "");
                    if (url.empty()) url = f.value("url_private", "");
                    if (url.empty()) continue;
                    SlackFile sf;
                    sf.name = f.value("name", "file");
                    sf.url = url;
                    sf.mimetype = f.value("mimetype", "");
                    sm.files.push_back(sf);
                }
            }
            out.push_back(sm);
        }
    } catch (const std::exception&) {
        std::string snippet = response.substr(0, std::min<size_t>(120, response.size()));
        SlackMessage m;
        m.ts = "0"; m.user = "Error";
        m.text = "Slack returned something unexpected (not JSON) - this usually means a proxy, "
                 "firewall, or network policy is blocking api.slack.com. Response started with: \"" +
                 snippet + "\"";
        out.push_back(m);
    }
    return out;
}

} // namespace app
