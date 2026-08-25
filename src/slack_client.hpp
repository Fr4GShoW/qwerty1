// slack_client.hpp — ported from Python's `class SlackClient`.
// Talks directly to the Slack Web API over HTTPS using a Bot User OAuth
// Token (xoxb-...). Configure via config.json { "slack_bot_token": "..." }
// or the SLACK_BOT_TOKEN environment variable.
//
// This is an outbound-only HTTPS client — the app never listens on any
// port or accepts inbound connections of any kind.
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace app {

struct SlackFile {
    std::string name;
    std::string url;
    std::string mimetype;
};

struct SlackMessage {
    std::string ts;
    std::string user;   // resolved app user name, or raw Slack id / "Bot/System"
    std::string text;
    std::string time;   // "YYYY-MM-DD HH:MM"
    std::vector<SlackFile> files;
};

// Result of validating a Slack bot token, either offline (format only) or
// live (an actual call to Slack's auth.test endpoint).
struct SlackAuthStatus {
    bool format_ok = false;   // starts with "xoxb-" and has a plausible length
    bool checked_live = false;
    bool live_ok = false;
    std::string team;         // populated on a successful live check
    std::string bot_user;     // populated on a successful live check
    std::string error;        // populated when format_ok or live_ok is false
};

class SlackClient {
public:
    void force_rescan(); // reload token from config/env next call

    // Format-only check: does the configured token look like a bot token at
    // all? Never makes a network call. Safe to call every frame.
    SlackAuthStatus validate_format();

    // Live check: calls https://slack.com/api/auth.test with the configured
    // token. Makes a real (outbound) network request — call from a
    // background thread, not the UI thread.
    SlackAuthStatus test_auth();

    std::vector<SlackMessage> get_messages(int limit = 20);
    std::vector<uint8_t> download_file(const std::string& url);

private:
    void refresh_token();
    std::string token_;
    bool loaded_ = false;
};

extern SlackClient slack_client;

} // namespace app
