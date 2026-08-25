// theme.hpp — ImGui dark theme matching the original app's color palette
// (slate/blue Tailwind-style colors: #0F172A background, #1E293B panels,
// #2563EB primary accent, etc).
#pragma once
#include "imgui.h"
#include <string>

namespace app::gui {

void apply_dark_theme();

// Small color helpers: hex string "#RRGGBB" -> ImVec4, and named status colors.
ImVec4 hex_to_imvec4(const char* hex, float alpha = 1.0f);
ImVec4 status_color_vec(const std::string& status);
ImVec4 priority_color_vec(const std::string& priority);

} // namespace app::gui
