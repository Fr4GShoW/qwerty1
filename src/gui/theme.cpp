#include "theme.hpp"
#include <cstdio>
#include <cstdlib>

namespace app::gui {

ImVec4 hex_to_imvec4(const char* hex, float alpha) {
    if (hex[0] == '#') hex++;
    unsigned int r = 0, g = 0, b = 0;
    std::sscanf(hex, "%02x%02x%02x", &r, &g, &b);
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, alpha);
}

ImVec4 status_color_vec(const std::string& status) {
    if (status == "open") return hex_to_imvec4("#EF4444");
    if (status == "in_progress") return hex_to_imvec4("#F59E0B");
    if (status == "closed") return hex_to_imvec4("#22C55E");
    return hex_to_imvec4("#9CA3AF");
}

ImVec4 priority_color_vec(const std::string& p) {
    if (p == "critical") return hex_to_imvec4("#7C3AED");
    if (p == "high") return hex_to_imvec4("#DC2626");
    if (p == "medium") return hex_to_imvec4("#F59E0B");
    if (p == "low") return hex_to_imvec4("#22C55E");
    return hex_to_imvec4("#9CA3AF");
}

void apply_dark_theme() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.TabRounding = 6.0f;
    style.WindowPadding = ImVec2(14, 14);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(10, 8);
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;

    ImVec4* colors = style.Colors;
    ImVec4 bg      = hex_to_imvec4("#0F172A");
    ImVec4 panel   = hex_to_imvec4("#1E293B");
    ImVec4 panel2  = hex_to_imvec4("#334155");
    ImVec4 accent  = hex_to_imvec4("#2563EB");
    ImVec4 accentH = hex_to_imvec4("#1D4ED8");
    ImVec4 text    = hex_to_imvec4("#E2E8F0");
    ImVec4 textDim = hex_to_imvec4("#94A3B8");

    colors[ImGuiCol_WindowBg]           = bg;
    colors[ImGuiCol_ChildBg]            = panel;
    colors[ImGuiCol_PopupBg]            = panel;
    colors[ImGuiCol_Border]             = panel2;
    colors[ImGuiCol_FrameBg]            = panel2;
    colors[ImGuiCol_FrameBgHovered]     = accent;
    colors[ImGuiCol_FrameBgActive]      = accentH;
    colors[ImGuiCol_TitleBg]            = panel;
    colors[ImGuiCol_TitleBgActive]      = panel;
    colors[ImGuiCol_MenuBarBg]          = panel;
    colors[ImGuiCol_ScrollbarBg]        = bg;
    colors[ImGuiCol_ScrollbarGrab]      = panel2;
    colors[ImGuiCol_ScrollbarGrabHovered] = accent;
    colors[ImGuiCol_ScrollbarGrabActive] = accentH;
    colors[ImGuiCol_CheckMark]          = accent;
    colors[ImGuiCol_SliderGrab]         = accent;
    colors[ImGuiCol_SliderGrabActive]   = accentH;
    colors[ImGuiCol_Button]             = panel2;
    colors[ImGuiCol_ButtonHovered]      = accent;
    colors[ImGuiCol_ButtonActive]       = accentH;
    colors[ImGuiCol_Header]             = accent;
    colors[ImGuiCol_HeaderHovered]      = accentH;
    colors[ImGuiCol_HeaderActive]       = accentH;
    colors[ImGuiCol_Separator]          = panel2;
    colors[ImGuiCol_Tab]                = panel;
    colors[ImGuiCol_TabHovered]         = accent;
    colors[ImGuiCol_TabActive]          = accentH;
    colors[ImGuiCol_TabUnfocused]       = panel;
    colors[ImGuiCol_TabUnfocusedActive] = panel2;
    colors[ImGuiCol_Text]               = text;
    colors[ImGuiCol_TextDisabled]       = textDim;
    colors[ImGuiCol_PlotHistogram]      = accent;
    colors[ImGuiCol_TableHeaderBg]      = panel2;
    colors[ImGuiCol_TableRowBg]         = panel;
    colors[ImGuiCol_TableRowBgAlt]      = bg;
}

} // namespace app::gui
