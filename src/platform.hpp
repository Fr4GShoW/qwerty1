// platform.hpp — OS-specific bits ported from the Python app.
// On Windows these use the real Win32 APIs (registry autorun, balloon
// notification, shell deep-link). On other platforms they degrade
// gracefully (no-ops / xdg-open) since the original app's K:\ share,
// Windows startup registry, and Slack desktop deep link are Windows-only
// concepts to begin with.
#pragma once
#include <string>

namespace app::platform {

// Opens the Slack desktop app to the IT-assistance channel via deep link.
void launch_slack_channel(const std::string& workspace, const std::string& channel);

// Windows balloon/toast notification. No-op (logged to stderr) elsewhere.
void show_toast(const std::string& title, const std::string& body);

// HKCU\...\Run autorun entry named "TicketApp". Returns false off Windows.
bool is_autorun_enabled();
bool set_autorun_enabled(bool enabled);

// Best-effort current OS login username (Windows: %USERNAME%, else $USER).
std::string current_os_username();

} // namespace app::platform
