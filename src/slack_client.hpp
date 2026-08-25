// slack_client.hpp — ported from Python's `class SlackClient`.
// Talks directly to the Slack Web API over HTTPS using a Bot User OAuth
// Token (xoxb-...). Configure via config.json { "slack_bot_token": "..." }
// or the SLACK_BOT_TOKEN environment variable.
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

class SlackClient {
public:
    void force_rescan(); // reload token from config/env next call
    std::vector<SlackMessage> get_messages(int limit = 20);
    std::vector<uint8_t> download_file(const std::string& url);

private:
    void refresh_token();
    std::string token_;
    bool loaded_ = false;
};

extern SlackClient slack_client;

} // namespace app
