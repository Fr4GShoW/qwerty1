// util.hpp — ported from ticket_app.py: hashing, timestamps, workplace parsing
#pragma once
#include <string>

namespace app::util {

// SHA-256 hex digest, equivalent to Python's hashlib.sha256(pw.encode()).hexdigest()
std::string hash_pw(const std::string& pw);

// "YYYY-MM-DDTHH:MM:SS.ffffff" — equivalent to datetime.now().isoformat()
std::string now_iso();

// "YYYY-MM-DD" — equivalent to date.today().isoformat()
std::string today_date();

// "YYYY-MM" — equivalent to datetime.now().strftime("%Y-%m")
std::string current_month();

// "%A, %B %d %Y" e.g. "Monday, August 24 2026"
std::string today_long();

// "%B %Y" e.g. "August 2026"
std::string month_year_long();

// Human readable elapsed time between two ISO timestamps (end="" -> now)
std::string elapsed_str(const std::string& start_iso, const std::string& end_iso = "");

// Extract full workplace prefix from a title, e.g. "OP12-2 freeze" -> "OP12-2"
std::string detect_workplace_from_title(const std::string& title);

// Strip the workplace prefix from a title, leaving only the problem description.
std::string clean_ticket_title(const std::string& title);

std::string to_lower(std::string s);
std::string trim(const std::string& s);

} // namespace app::util
