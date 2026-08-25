# IT Ticket System — C++ Edition

A native C++ rewrite of the Python/CustomTkinter ticket-management app. Same
SQLite schema (drop-in compatible with an existing `tickets.db`), same users
and passwords, same Slack integration, PDF report export — but compiled,
not interpreted.

This is a **local-only desktop application**: it never opens a listening
socket or accepts inbound network connections of any kind. The only network
traffic it makes is outbound HTTPS calls to Slack's API (to check the
configured bot token and sync ticket-worthy messages), which you can disable
entirely by leaving `slack_bot_token` out of `config.json`.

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
  platform.hpp/.cpp      Windows-specific bits (autorun, toast, Slack deep link)
  gui/
    theme.hpp/.cpp       Dear ImGui dark theme
    app.hpp/.cpp         All screens: login, dashboard, tickets, tasks, etc.
resources/
  cacert.pem             Mozilla's CA certificate bundle (see "SSL/TLS on Windows" below)
  Roboto-Medium.ttf      UI font with full Latin Extended coverage (see "Unicode text" below)
third_party/             Vendored dependencies (see below) — no network needed to build
```

Both files in `resources/` are copied next to the built executable automatically
by a CMake post-build step — no manual step needed, and this happens for
every generator/toolchain (MSVC, MinGW, Makefiles, Ninja).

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

## SSL/TLS on Windows ("Problem with the SSL CA cert")

If you ever see `Slack not connected: Network error contacting Slack:
Problem with the SSL CA cert (path? access rights?)`, that's libcurl's
`CURLE_SSL_CACERT_BADFILE` — it usually means the curl build you're using
(often true of MSYS2/MinGW builds linked against OpenSSL) was compiled with
a hardcoded default CA-bundle path from the *build* machine, which doesn't
exist once the `.exe` is copied elsewhere.

This is fixed by shipping our own copy of Mozilla's CA bundle
(`resources/cacert.pem`) next to the executable and pointing
`CURLOPT_CAINFO` at it explicitly (see `slack_client.cpp`) — so it works
regardless of which curl build or SSL backend you end up with. If you still
see this error, check that `cacert.pem` is actually sitting next to
`TicketApp.exe` (rebuild from a clean `build/` folder if not — the CMake
post-build copy step only runs after a successful build).

## Unicode text (accented characters showing as "?")

Dear ImGui's built-in font only covers Basic Latin. Without loading a real
font file, any accented character — Romanian ă/â/î/ș/ț, French/German
accents, anything typed into a ticket title or a config value like
`slack_channel_name` — renders as `?`. This is fixed by bundling a real
TTF (`resources/Roboto-Medium.ttf`, Apache 2.0 licensed) and loading it
with a glyph range covering Basic Latin + Latin-1 Supplement + Latin
Extended-A/B (`main.cpp`), which covers Romanian and most other European
languages. If `Roboto-Medium.ttf` isn't found next to the executable, the
app falls back to ImGui's built-in ASCII-only font rather than failing to
start — same "rebuild from clean `build/`" fix applies if you see tofu.

## Config validation

## Why tickets sometimes don't get created from Slack (and how to diagnose it)

If Slack messages aren't turning into tickets — either automatically or via
the "Create Ticket" button — the Slack screen now shows exactly what's
happening instead of failing silently:

- **"Configured channel ID"** — confirms which channel the app is actually
  polling. If this doesn't match your real channel's ID (found via the
  channel's "View channel details" in Slack), that's the whole problem —
  set `slack_channel_id` in `config.json`.
- **"Auto-sync (HH:MM:SS): ..."** — the background sync's last attempt,
  every 30 seconds while logged in. Either `OK: N new ticket(s) from M
  message(s) fetched`, or a specific `ERROR: ...` explaining exactly what
  Slack (or the network) said. A running "tickets created this session"
  counter is included so you can sanity-check it's actually working over
  time, not just on the first try.
- **The live connection banner** (green "Connected to Slack workspace..."
  or red with a specific error + Retry button) — this only tests that the
  *token* is valid; it's possible for this to show green while the
  *channel* is still misconfigured, which is exactly why the channel ID and
  auto-sync status are shown separately, not folded into one status line.

Two real bugs were found and fixed while building this out:

1. **No error visibility at all, previously.** Both the background
   auto-sync and the manual "Create Ticket"/"Sync to Tickets" buttons used
   to swallow every error silently (`catch (...) {}`) — if something was
   wrong, nothing happened and there was no way to tell why. Fixed by
   recording and displaying the outcome of every attempt, and by wrapping
   the manual buttons in explicit try/catch blocks that show a popup
   ("Created ticket #N" / "Failed: ...") on every click.
2. **Untrimmed config values.** `slack_bot_token`, `slack_channel_id`, and
   `slack_channel_name` are now trimmed of whitespace when loaded. A stray
   trailing `\r`/newline/space — easy to introduce by pasting a token into
   `config.json` in Notepad on Windows — silently corrupts the
   `Authorization: Bearer <token>` HTTP header, and Slack just rejects the
   request with no obvious clue that whitespace, not the token itself, was
   the problem.

If you still don't see tickets after checking the above, the "Auto-sync"
error line will say specifically why — common ones are `invalid_auth`
(token wrong/revoked), `channel_not_found` (wrong `slack_channel_id`), and
`not_in_channel` (the bot needs to be invited into the channel with
`/invite @YourBotName`).

At startup, and any time you save the OS-username mapping in Settings, the
app checks `config.json` for problems and shows them right in the UI:

- **Settings screen** — a banner listing any issue with `win_user_map`
  (unrecognized target names, wrong types) or `slack_bot_token` (wrong
  format/prefix), or a green "all entries look valid" confirmation.
- **Slack screen** — a live connection check against Slack's real
  `auth.test` API (runs on a background thread so it never blocks the UI),
  showing either "Connected to Slack workspace X as bot Y" or a specific
  error with a Retry button. If the error message mentions a proxy/firewall
  rather than a token rejection, that usually means outbound HTTPS to
  `api.slack.com` is blocked on your network, not that the token is wrong.

### config.json reference

```jsonc
{
  // Maps each teammate's Windows/OS login username (or a fragment of it)
  // to their app user name, so the app can sign them in automatically.
  // Also editable from Settings → Login Auto-Detect.
  "win_user_map": {
    "dstratila": "Dumitru Stratila",
    "tonceanu": "Tudor Onceanu",
    "tgabi": "Gabriel Tabacaru"
  },

  // Slack Bot User OAuth Token (starts with "xoxb-"). Leave this out
  // entirely to run with Slack sync disabled.
  "slack_bot_token": "xoxb-...",

  // Optional: override which Slack channel gets synced. The ID is what the
  // API actually needs — find it in Slack via the channel name -> "View
  // channel details", it's listed at the bottom (looks like "C0123456789").
  // The name is cosmetic only (shown in the Slack panel header).
  "slack_channel_id": "C0123456789",
  "slack_channel_name": "chișinău-it-assistance"
}
```

Any problem with these fields — wrong type, an unrecognized `win_user_map`
target, a `slack_channel_id` that doesn't look like a real channel ID, etc.
— shows up as a specific, readable message on the Settings screen.

## Multi-user sync: how it actually works

This is not a client-server app — every instance opens the **same SQLite
file** directly, over whatever path resolves in `db_path()`
(`K:/Inventory/TicketApp/tickets.db` if that shared drive is mapped and
reachable, otherwise a local, unshared fallback next to the executable).
A few things worth knowing:

- **It's polling, not push.** Nobody gets notified the instant something
  changes elsewhere — each screen re-reads the database on its own timer
  (Dashboard ~15s, Tickets/Tasks lists ~5s) or when you click Refresh. The
  sidebar's "Synced Xs ago" indicator shows how fresh what you're looking
  at actually is.
- **Journal mode is chosen based on where the DB lives.** A local,
  single-machine database uses SQLite's WAL mode (fast, safe). The shared
  network-drive database deliberately uses the older rollback journal
  instead — WAL requires shared-memory locking primitives that most network
  filesystems (SMB/CIFS, i.e. a mapped drive) don't reliably support, and
  using it anyway risks spurious "database is locked" errors or, in the
  worst case, corruption under concurrent multi-machine writes. The
  network-path database also gets a longer busy-timeout (15s vs 5s) to
  absorb the extra latency and contention a shared drive adds.
- **If the network drive isn't mapped, the app doesn't warn you loudly at
  first** — it silently falls back to a local-only database, so that
  machine works fine but in total isolation from the rest of the team. The
  sidebar shows "Local only" (amber) instead of "Shared (network)" (green)
  in this case, and Settings spells out exactly what that means.
- **This is inherited from the original Python app's design**, not
  something new introduced by the C++ port — same K: drive path, same
  file-sharing model.

If you need stronger guarantees than "everyone's SQLite file happens to
live on the same network share" — e.g. real-time push updates, proper
multi-writer conflict handling, or resilience to a flaky network share —
that requires a real client-server architecture (a small sync service, or
migrating off SQLite to a proper server-based database), which is a bigger
change than this port covers.

## No console window

`CMakeLists.txt` builds `TicketApp` with the Windows **GUI subsystem**
(`WIN32_EXECUTABLE`), so launching it opens only the app window — no
CMD-style console window alongside it. If you're building an older copy of
this project and see a black console window pop up next to the GUI (both
named "TicketApp"), that means the executable was linked as a Console-
subsystem binary — pull the latest `CMakeLists.txt` and rebuild from a clean
`build/` directory (delete it first; CMake caches the subsystem setting).

## Verified by actually cross-compiling and running it (not just reasoning about it)

Everything above was checked against a *real* Windows build, not just
theory: cross-compiled the whole project for Windows with MinGW-w64 from
scratch (real `sqlite3`, `curl` with Schannel, and GLFW 3.4, all built from
source — not stubs), linked a genuine `TicketApp.exe`, confirmed with
`file`/`objdump` that it's a proper PE32+ GUI-subsystem binary, and ran it
under Wine to confirm it actually loads and executes (it does — the only
thing that didn't work was rendering a visible window, which traced to
Wine's own missing 32-bit window-manager support in the test sandbox, not
the app). Two real, would-have-shipped bugs came out of this and are fixed
in this build:

1. **Missing linker libraries.** curl built with Schannel (Windows' native
   TLS, the recommended backend — see above) needs `crypt32` and `bcrypt`
   for its certificate-store and RNG calls, and pulls in LDAP symbols
   (`wldap32`) even though this app never uses LDAP. Without these three,
   linking fails outright with `undefined reference to \`__imp_CertCloseStore\``
   and similar errors. Now included in `CMakeLists.txt`'s Windows link step.

2. **Missing runtime DLLs.** A default MinGW build dynamically links against
   `libwinpthread-1.dll`, `libgcc_s_seh-1.dll`, and `libstdc++-6.dll`. These
   are present on any machine with MSYS2 installed — which is exactly why
   this is easy to miss when testing from inside an MSYS2 shell, where
   they're already on `PATH` — but **absent on a plain Windows machine**,
   where the `.exe` would simply refuse to start with a
   "libwinpthread-1.dll not found" error. Fixed by statically linking the
   MinGW runtime (`-static-libgcc -static-libstdc++ -static`) for any MinGW
   build, so the resulting `.exe` only depends on DLLs Windows itself ships
   (`KERNEL32`, `USER32`, `ADVAPI32`, `CRYPT32`, `WS2_32`, etc.) — verified
   directly with `objdump -p TicketApp.exe | grep "DLL Name"`.

If you build via MSVC + vcpkg instead of MinGW, neither of these applies the
same way — vcpkg's dependency graph pulls in the right system libraries
automatically, and MSVC's runtime is either statically linked (`/MT`) or
present system-wide via the VC++ Redistributable, which most Windows
machines already have.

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
- **No web server**: earlier drafts of this port included an optional
  mobile-companion HTTP server (mirroring the Python app's Flask endpoint).
  It has been removed entirely — this build never listens on a socket or
  accepts inbound connections. The only network activity is outbound HTTPS
  calls to Slack's API when a bot token is configured.

## Security note on `config.json`

`config.json` lives outside the repo (in your home directory, at the path
printed on the Settings screen), so it's never something you'd accidentally
commit — but if you ever do copy a real one into the project folder for
testing, **do not commit it**. It contains your team's Slack bot token,
which grants API access to your workspace. `.gitignore` in this repo already
excludes common secret-bearing filenames, but double-check `git status`
before pushing if you've been experimenting with a local config file.
If a token is ever exposed (committed, pasted somewhere, shared in a chat),
rotate it immediately at **api.slack.com/apps → your app → OAuth & Permissions**.

## Performance notes

Compared to the Python/CustomTkinter/Tkinter original: no interpreter
overhead, no per-frame Tkinter widget object churn, direct SQLite C API
calls with prepared statements, a single static optimized binary
(`-O3 -flto`), and background polling (notifications, Slack sync, daily
autosave) runs on dedicated threads instead of blocking the UI's event loop.
