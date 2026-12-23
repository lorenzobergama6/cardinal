#pragma once
#include "imgui.h"

inline bool lightTheme() {
    return ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).x > .5f;
}

// Sampled from the red plumage in assets/cardinal.png.
inline constexpr ImU32 cardinalRed = IM_COL32(224, 1, 31, 255);

inline void applyTheme(bool light) {
    if (light)
        ImGui::StyleColorsLight();
    else
        ImGui::StyleColorsDark();
    auto &c = ImGui::GetStyle().Colors;
    const auto accent =
        ImGui::ColorConvertU32ToFloat4(light ? IM_COL32(179, 0, 27, 255) : IM_COL32(255, 108, 124, 255));
    auto tint = [&](float alpha) { return ImVec4(accent.x, accent.y, accent.z, alpha); };
    const ImVec4 neutral = light ? ImVec4(.88f, .87f, .88f, 1) : ImVec4(.18f, .17f, .20f, 1);
    c[ImGuiCol_FrameBg] = light ? ImVec4(1, 1, 1, 1) : neutral;
    c[ImGuiCol_Button] = c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = neutral;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_TabDimmedSelected] = tint(.16f);
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonHovered] = c[ImGuiCol_TabHovered] = tint(.27f);
    c[ImGuiCol_Header] = c[ImGuiCol_TabSelected] = c[ImGuiCol_TitleBgActive] = tint(.32f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonActive] = tint(.42f);
    c[ImGuiCol_HeaderActive] = tint(.55f);
    c[ImGuiCol_TextSelectedBg] = tint(.30f);
    c[ImGuiCol_ResizeGrip] = tint(.25f);
    c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_SeparatorHovered] = tint(.7f);
    for (auto role :
         {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_SeparatorActive,
          ImGuiCol_ResizeGripActive, ImGuiCol_TabSelectedOverline, ImGuiCol_TextLink, ImGuiCol_NavCursor})
        c[role] = accent;
}

inline ImVec4 errorColor() {
    return lightTheme() ? ImVec4(.72f, .12f, .10f, 1) : ImVec4(.95f, .40f, .35f, 1);
}

inline void themeButton() {
    const bool light = lightTheme();
    const float size = ImGui::GetFrameHeight();
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - size - ImGui::GetStyle().WindowPadding.x);
    const bool toggle = ImGui::InvisibleButton("##theme", {size, size});
    auto *draw = ImGui::GetWindowDrawList();
    const auto top = ImGui::GetItemRectMin();
    const ImVec2 center(top.x + size / 2, top.y + size / 2);
    const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
    const float radius = size * .29f;
    if (ImGui::IsItemHovered()) {
        draw->AddCircleFilled(center, size * .48f, ImGui::GetColorU32(ImGuiCol_HeaderHovered));
        ImGui::SetTooltip("Switch to %s mode", light ? "dark" : "light");
    }
    if (light) {
        draw->AddCircleFilled(center, radius, ink);
        draw->AddCircleFilled({center.x + radius * .4f, center.y - radius * .35f}, radius * .84f,
                              ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    } else {
        draw->AddCircle(center, radius * .58f, ink, 16, 1.5f);
        for (auto d : {ImVec2(1, 0), ImVec2(0, 1), ImVec2(.707f, .707f), ImVec2(.707f, -.707f)})
            for (float sign : {-1.f, 1.f}) {
                auto point = [&](float r) {
                    return ImVec2(center.x + sign * d.x * radius * r, center.y + sign * d.y * radius * r);
                };
                draw->AddLine(point(.85f), point(1.25f), ink, 1.5f);
            }
    }
    if (toggle)
        applyTheme(!light);
}
