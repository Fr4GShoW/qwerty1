#include "platform.hpp"
#include <cstdlib>
#include <cstdio>
#include <iostream>

#if defined(_WIN32)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <shellapi.h>
#endif

namespace app::platform {

void launch_slack_channel(const std::string& workspace, const std::string& channel) {
    std::string url = "slack://channel?team=" + workspace + "&id=" + channel;
#if defined(_WIN32)
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    std::string cmd = "open \"" + url + "\" >/dev/null 2>&1 &";
    (void)std::system(cmd.c_str());
#else
    std::string cmd = "xdg-open \"" + url + "\" >/dev/null 2>&1 &";
    (void)std::system(cmd.c_str());
#endif
}

void show_toast(const std::string& title, const std::string& body) {
#if defined(_WIN32)
    // Lightweight balloon notification via a hidden tray icon, mirroring the
    // Python app's PowerShell NotifyIcon approach but done natively.
    NOTIFYICONDATAA nid = {};
    nid.cbSize = sizeof(nid);
    nid.uFlags = NIF_INFO | NIF_ICON | NIF_MESSAGE;
    nid.hIcon = LoadIconA(nullptr, IDI_APPLICATION);
    nid.dwInfoFlags = NIIF_INFO;
    strncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    strncpy_s(nid.szInfo, body.c_str(), _TRUNCATE);
    // A visible window handle is required for a persistent tray icon; for a
    // one-shot toast we simply attempt Shell_NotifyIcon best-effort.
    Shell_NotifyIconA(NIM_ADD, &nid);
    Shell_NotifyIconA(NIM_DELETE, &nid);
#else
    std::cerr << "[notify] " << title << ": " << body << "\n";
#endif
}

#if defined(_WIN32)
static const char* RUN_KEY_PATH = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const char* RUN_VALUE_NAME = "TicketApp";
#endif

bool is_autorun_enabled() {
#if defined(_WIN32)
    HKEY key;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, RUN_KEY_PATH, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    char buf[512];
    DWORD size = sizeof(buf);
    bool exists = RegQueryValueExA(key, RUN_VALUE_NAME, nullptr, nullptr,
                                   reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return exists;
#else
    return false;
#endif
}

bool set_autorun_enabled(bool enabled) {
#if defined(_WIN32)
    HKEY key;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, RUN_KEY_PATH, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return false;
    bool ok;
    if (enabled) {
        char exe[MAX_PATH];
        GetModuleFileNameA(nullptr, exe, MAX_PATH);
        std::string cmd = std::string("\"") + exe + "\"";
        ok = RegSetValueExA(key, RUN_VALUE_NAME, 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             (DWORD)cmd.size() + 1) == ERROR_SUCCESS;
    } else {
        LONG rc = RegDeleteValueA(key, RUN_VALUE_NAME);
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(key);
    return ok;
#else
    (void)enabled;
    return false; // not applicable outside Windows
#endif
}

std::string current_os_username() {
#if defined(_WIN32)
    const char* u = std::getenv("USERNAME");
#else
    const char* u = std::getenv("USER");
    if (!u) u = std::getenv("LOGNAME");
#endif
    return u ? std::string(u) : std::string();
}

} // namespace app::platform
