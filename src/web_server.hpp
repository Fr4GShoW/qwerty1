// web_server.hpp — embedded HTTP companion server for the Android WebView
// app, ported from the Python `_start_web_server()` Flask server.
// Serves the same single-page HTML/JS UI and the same JSON API on port 8765.
#pragma once
#include "db.hpp"

namespace app {

// Starts the server on a background thread (daemon-style); returns immediately.
void start_web_server(Database* db);

} // namespace app
