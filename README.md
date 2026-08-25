# IT Ticket System — C++ Edition

A native C++ rewrite of the Python/CustomTkinter ticket-management app. Same
SQLite schema (drop-in compatible with an existing `tickets.db`), same users
and passwords, same Slack integration, PDF report export, and mobile
companion web server — but compiled, not interpreted.

## What's inside

```
CMakeLists.txt          Build configuration
src/
  main.cpp              Window bootstrap (GLFW + OpenGL3 + Dear ImGui)
  common.hpp/.cpp        Shared constants (users, colors) + path resolution
  util.hpp/.cpp          Password hashing (SHA-256), timestamps, workplace-code regex
  config.hpp/.cpp        JSON config file (~/TicketApp/config.json)
  db.hpp/.cpp            SQLite data layer — the whole schema and business logic
  slack_client.hpp/.cpp  Slack Web API client (libcurl)
  pdf_writer.hpp/.cpp    Dependency-free PDF generator (monthly report export)
  web_server.hpp/.cpp    Mobile companion HTTP server (port 8765)
  platform.hpp/.cpp      Windows-specific bits (autorun, toast, Slack deep link)
  gui/
    theme.hpp/.cpp       Dear ImGui dark theme
    app.hpp/.cpp         All screens: login, dashboard, tickets, tasks, etc.
third_party/             Vendored dependencies (see below) — no network needed to build
```

## Dependencies

Vendored in `third_party/` already (no download needed):
Dear ImGui, cpp-httplib, nlohmann/json, tinyfiledialogs, stb_image.

Must be installed on your system:
- CMake ≥ 3.15
- A C++17 compiler (GCC/Clang on Linux/macOS, MSVC on Windows)
- SQLite3 development headers
- libcurl development headers
- GLFW3 + OpenGL development headers

---

## Build on Linux (Ubuntu/Debian)

```bash
# 1. Install build tools and dependencies
sudo apt-get update
sudo apt-get install -y build-essential cmake pkg-config \
    libsqlite3-dev libcurl4-openssl-dev libglfw3-dev libgl1-mesa-dev

# 2. Configure and build (Release = optimized, -O3 -flto)
cd TicketAppCpp
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j"$(nproc)"

# 3. Run it
./TicketApp
```

The compiled binary is `build/TicketApp` — copy it anywhere and run it
directly; no installer needed. It's a single executable (ImGui/SQLite/etc.
are statically linked; only system libs like libc, libcurl, libsqlite3,
libGL, libglfw are dynamically linked).

## Build on Windows

**Option A — MSYS2/MinGW (easiest, no Visual Studio needed)**

```bash
# In an MSYS2 MinGW64 shell:
pacman -S --needed mingw-w64-x86_64-toolchain mingw-w64-x86_64-cmake \
    mingw-w64-x86_64-sqlite3 mingw-w64-x86_64-curl mingw-w64-x86_64-glfw

cd TicketAppCpp
mkdir build && cd build
cmake .. -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build . -j4

# Run it (from the same MSYS2 shell, or double-click in Explorer once
# the required DLLs — libcurl, sqlite3, glfw3 — are next to the .exe or on PATH)
./TicketApp.exe
```

**Option B — Visual Studio + vcpkg**

```powershell
# 1. Install vcpkg (once): https://github.com/microsoft/vcpkg
git clone https://github.com/microsoft/vcpkg
.\vcpkg\bootstrap-vcpkg.bat

# 2. Install dependencies
.\vcpkg\vcpkg install sqlite3:x64-windows curl:x64-windows glfw3:x64-windows

# 3. Configure and build
cd TicketAppCpp
mkdir build; cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=C:\path\to\vcpkg\scripts\buildsystems\vcpkg.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release

# 4. Run it
.\Release\TicketApp.exe
```

If you use vcpkg's dynamic (default) triplet, copy the resulting DLLs next
to `TicketApp.exe`, or switch to `x64-windows-static` for a single
self-contained .exe:
```powershell
.\vcpkg\vcpkg install sqlite3:x64-windows-static curl:x64-windows-static glfw3:x64-windows-static
cmake .. -DCMAKE_TOOLCHAIN_FILE=...\vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static -DCMAKE_BUILD_TYPE=Release
```

## Build on macOS

```bash
brew install cmake sqlite3 curl glfw pkg-config
cd TicketAppCpp
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j"$(sysctl -n hw.ncpu)"
./TicketApp
```

---

## Continuous Integration

`.github/workflows/build.yml` builds the app on every push/PR to `main` (and
on demand from the Actions tab) for **Linux, Windows, and macOS**, and
uploads each as a downloadable artifact. Push this repo to GitHub as-is and
it works with no configuration — dependencies are installed fresh in each
job (apt / MSYS2 pacman / Homebrew), matching the commands in this README.

Note on optimization flags: Release builds use `-O3 -flto` by default, which
is portable. There's also a `TICKETAPP_NATIVE_ARCH` CMake option (off by
default) that adds `-march=native` for an extra speed boost — only turn that
on for a binary you build and run on the *same* machine, since a
`-march=native` binary can crash with "illegal instruction" on different
hardware. **Never enable it in CI**, since the artifact would be tuned for
the GitHub Actions runner's CPU, not whoever downloads it.

```bash
# Local-machine-only build with native CPU tuning:
cmake -B build -DCMAKE_BUILD_TYPE=Release -DTICKETAPP_NATIVE_ARCH=ON
```

## Data locations

- **Config**: `~/TicketApp/config.json` (per-user; add `"slack_bot_token": "xoxb-..."`
  here, or set the `SLACK_BOT_TOKEN` environment variable, to enable Slack sync)
- **Database**: `K:/Inventory/TicketApp/tickets.db` if that path exists
  (shared network drive, matching the original app), otherwise a local
  `tickets.db` next to the executable.
- **Monthly PDF exports**: saved into `~/TicketApp/`

## Default logins

| User             | Password    | Role       |
|------------------|-------------|------------|
| Dumitru Stratila | leader123   | Team Leader (also the only Task creator) |
| Tudor Onceanu    | tudor123    | IT Support |
| Gabriel Tabacaru | gabriel123  | IT Support |

Change these from **Settings → Change Password** after first login.

## What changed vs. the Python version (by design)

- **PDF export** uses a small built-in generator instead of `reportlab` —
  no extra dependency, plainer formatting (no cell shading).
- **Emoji/typography**: Dear ImGui's default font doesn't include emoji or
  most Unicode punctuation, so status icons and dashes are plain ASCII
  (`[+]`, `[x]`, `-`) instead of emoji/em-dash.
- **Windows-only features** (autorun registry entry, balloon notifications,
  Slack desktop deep link) only do something on Windows; they're harmless
  no-ops elsewhere, same as the original app was implicitly Windows-only
  for these.
- **A pre-existing schema bug was fixed**: the original `tickets.updated_at`
  column is `NOT NULL` with no default, but nothing ever wrote to it on
  ticket creation — harmless only because your live database predates that
  constraint. This build (and, if you want, a one-line fix to the Python
  source) writes it explicitly so fresh databases don't hit a constraint
  violation.

## Performance notes

Compared to the Python/CustomTkinter/Tkinter original: no interpreter
overhead, no per-frame Tkinter widget object churn, direct SQLite C API
calls with prepared statements, a single static optimized binary
(`-O3 -flto`), and background polling (notifications, Slack sync, daily
autosave) runs on dedicated threads instead of blocking the UI's event loop.
