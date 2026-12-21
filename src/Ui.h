#pragma once

#include <imgui.h>

#include <algorithm>
#include <string>

namespace RLA::Ui {
inline constexpr ImVec4 MouseA{0.32f, 0.73f, 1.0f, 1};
inline constexpr ImVec4 MouseB{1.0f, 0.63f, 0.32f, 1};
inline constexpr ImVec4 Accent{0.32f, 0.88f, 0.76f, 1};
inline constexpr ImVec4 Danger{1.0f, 0.49f, 0.48f, 1};

inline float Em(float units = 1.0f) { return ImGui::GetFontSize() * units; }

inline void PushHeading() {
    // Renderer loads the heading after the body. Tests and fallback atlases can have just one font.
    const auto& fonts = ImGui::GetIO().Fonts->Fonts;
    ImGui::PushFont(fonts.Size > 1 ? fonts[1] : fonts[0]);
}

inline float ButtonWidth(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
}

// ImGui starts a new row by default. Keep the next control on this row only if it fits.
inline void ContinueRow(float width) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
        ImGui::SameLine();
}

inline void NextButton(const char* label) { ContinueRow(ButtonWidth(label)); }
inline void NextCheckbox(const char* label) {
    ContinueRow(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
}

inline bool Action(const char* label, bool stop = false) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.035f, 0.08f, 0.11f, 1));
    ImGui::PushStyleColor(ImGuiCol_Button, stop ? Danger : Accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, stop ? ImVec4(1, 0.62f, 0.6f, 1) : ImVec4(0.49f, 0.97f, 0.85f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, stop ? ImVec4(0.89f, 0.36f, 0.36f, 1) : ImVec4(0.24f, 0.75f, 0.65f, 1));
    const bool clicked = ImGui::Button(label);
    ImGui::PopStyleColor(4);
    return clicked;
}

inline void FitText(const std::string& text) {
    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::CalcTextSize(text.c_str()).x <= width) {
        ImGui::TextUnformatted(text.c_str());
        return;
    }
    const char* end = nullptr;
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), (std::max)(1.0f, width - ImGui::CalcTextSize("...").x),
        0, text.c_str(), nullptr, &end);
    ImGui::Text("%.*s...", static_cast<int>(end - text.c_str()), text.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text.c_str());
}
} // namespace RLA::Ui
