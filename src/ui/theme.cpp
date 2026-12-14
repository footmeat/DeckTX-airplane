/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "theme.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "font_data.h"

namespace ui {
namespace {
float uiScale{1.0f};

/**
 * @brief Adds Inter at a size, with the icons merged in so text and icons can share a string.
 */
ImFont* AddFont(const unsigned char* data, unsigned int size, float pixels) {
    ImGuiIO& io{ImGui::GetIO()};
    static const ImWchar TextRanges[]{0x0020, 0x00FF, 0x2000, 0x206F, 0x2191, 0x2193, 0x2212, 0x2212, 0};
    ImFontConfig textConfig{};
    textConfig.FontDataOwnedByAtlas = false; // The data is compiled in.
    textConfig.OversampleH = 2;
    textConfig.OversampleV = 2;
    ImFont* font{io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(size), pixels, &textConfig, TextRanges)};

    static const ImWchar IconRanges[]{0xE000, 0xF8FF, 0};
    ImFontConfig iconConfig{};
    iconConfig.FontDataOwnedByAtlas = false;
    iconConfig.MergeMode = true;
    iconConfig.PixelSnapH = true;
    iconConfig.GlyphMinAdvanceX = pixels * 1.15f; // Icons line up in columns.
    iconConfig.GlyphOffset = ImVec2(0.0f, pixels * 0.02f);
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(fontdata::IconsSolid), static_cast<int>(fontdata::IconsSolidSize), pixels * 0.86f, &iconConfig, IconRanges);
    return font;
}
} // namespace

float Scale() {
    return uiScale;
}

void Setup(float scale) {
    uiScale = std::clamp(scale, 1.0f, 3.0f);
    ImGuiIO& io{ImGui::GetIO()};
    io.Fonts->Clear();
    fonts.body = AddFont(fontdata::InterRegular, fontdata::InterRegularSize, 18.0f * uiScale);
    fonts.bold = AddFont(fontdata::InterSemiBold, fontdata::InterSemiBoldSize, 18.0f * uiScale);
    fonts.title = AddFont(fontdata::InterSemiBold, fontdata::InterSemiBoldSize, 24.0f * uiScale);
    fonts.hud = AddFont(fontdata::InterSemiBold, fontdata::InterSemiBoldSize, 25.0f * uiScale);
    io.FontDefault = fonts.body;

    ImGuiStyle& style{ImGui::GetStyle()};
    style = ImGuiStyle{};
    style.WindowPadding = ImVec2(18, 16);
    style.FramePadding = ImVec2(12, 8);
    style.ItemSpacing = ImVec2(10, 10);
    style.ItemInnerSpacing = ImVec2(8, 6);
    style.IndentSpacing = 18;
    style.ScrollbarSize = 14;
    style.GrabMinSize = 14;
    style.WindowRounding = 12;
    style.ChildRounding = 14;
    style.FrameRounding = 8;
    style.PopupRounding = 10;
    style.ScrollbarRounding = 8;
    style.GrabRounding = 8;
    style.TabRounding = 8;
    style.WindowBorderSize = 0;
    style.ChildBorderSize = 1;
    style.PopupBorderSize = 1;
    style.FrameBorderSize = 0;
    style.SeparatorTextBorderSize = 1;
    style.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    style.ScaleAllSizes(uiScale);

    using namespace color;
    ImVec4* colors{style.Colors};
    colors[ImGuiCol_Text] = Text;
    colors[ImGuiCol_TextDisabled] = TextDim;
    colors[ImGuiCol_WindowBg] = Background;
    colors[ImGuiCol_ChildBg] = Card;
    colors[ImGuiCol_PopupBg] = FromHex(0x1A2029);
    colors[ImGuiCol_Border] = CardBorder;
    colors[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_FrameBg] = Field;
    colors[ImGuiCol_FrameBgHovered] = FieldHover;
    colors[ImGuiCol_FrameBgActive] = FieldActive;
    colors[ImGuiCol_TitleBg] = Card;
    colors[ImGuiCol_TitleBgActive] = Card;
    colors[ImGuiCol_TitleBgCollapsed] = Card;
    colors[ImGuiCol_MenuBarBg] = Card;
    colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_ScrollbarGrab] = FromHex(0x2C3441);
    colors[ImGuiCol_ScrollbarGrabHovered] = FromHex(0x3A4455);
    colors[ImGuiCol_ScrollbarGrabActive] = FromHex(0x485468);
    colors[ImGuiCol_CheckMark] = Accent;
    colors[ImGuiCol_SliderGrab] = Accent;
    colors[ImGuiCol_SliderGrabActive] = AccentActive;
    colors[ImGuiCol_Button] = Field;
    colors[ImGuiCol_ButtonHovered] = FieldHover;
    colors[ImGuiCol_ButtonActive] = FieldActive;
    colors[ImGuiCol_Header] = FromHex(0x4C8DFF, 0.18f);
    colors[ImGuiCol_HeaderHovered] = FromHex(0x4C8DFF, 0.28f);
    colors[ImGuiCol_HeaderActive] = FromHex(0x4C8DFF, 0.38f);
    colors[ImGuiCol_Separator] = CardBorder;
    colors[ImGuiCol_SeparatorHovered] = Accent;
    colors[ImGuiCol_SeparatorActive] = Accent;
    colors[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_ResizeGripHovered] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_ResizeGripActive] = ImVec4(0, 0, 0, 0);
    colors[ImGuiCol_Tab] = Field;
    colors[ImGuiCol_TabHovered] = FieldHover;
    colors[ImGuiCol_PlotLines] = Accent;
    colors[ImGuiCol_PlotHistogram] = Accent;
    colors[ImGuiCol_PlotHistogramHovered] = AccentHover;
    colors[ImGuiCol_TextSelectedBg] = FromHex(0x4C8DFF, 0.35f);
    colors[ImGuiCol_NavHighlight] = Accent;
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.6f);
}

void BeginCard(const char* id, const char* icon, const char* title, const char* subtitle) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18 * uiScale, 16 * uiScale));
    ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    ImGui::PushFont(fonts.bold);
    ImGui::TextColored(color::Accent, "%s", icon);
    ImGui::SameLine();
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (subtitle) {
        ImGui::SameLine(0, 10 * uiScale);
        ImGui::TextColored(color::TextDim, "%s", subtitle);
    }
    ImGui::Dummy(ImVec2(0, 2 * uiScale));
}

void EndCard() {
    ImGui::EndChild();
    ImGui::Dummy(ImVec2(0, 4 * uiScale));
}

void Pill(const char* text, ImVec4 color, bool filled) {
    ImGui::PushFont(fonts.bold);
    const ImVec2 padding{10 * uiScale, 4 * uiScale};
    const ImVec2 textSize{ImGui::CalcTextSize(text)};
    const ImVec2 size{textSize.x + padding.x * 2, textSize.y + padding.y * 2};
    const ImVec2 origin{ImGui::GetCursorScreenPos()};
    const float frameHeight{ImGui::GetFrameHeight()};
    const ImVec2 topLeft{origin.x, origin.y + std::max(0.0f, (frameHeight - size.y) / 2)}; // Lines up with buttons.
    ImDrawList* draw{ImGui::GetWindowDrawList()};
    const ImVec2 bottomRight{topLeft.x + size.x, topLeft.y + size.y};
    if (filled) {
        draw->AddRectFilled(topLeft, bottomRight, color::U32(color), size.y / 2);
        draw->AddText(ImVec2(topLeft.x + padding.x, topLeft.y + padding.y), color::U32(color::Background), text);
    } else {
        draw->AddRectFilled(topLeft, bottomRight, color::U32(color, 0.14f), size.y / 2);
        draw->AddRect(topLeft, bottomRight, color::U32(color, 0.45f), size.y / 2, 0, 1.0f * uiScale);
        draw->AddText(ImVec2(topLeft.x + padding.x, topLeft.y + padding.y), color::U32(color), text);
    }
    ImGui::Dummy(ImVec2(size.x, std::max(size.y, frameHeight)));
    ImGui::PopFont();
}

namespace {
bool ColoredButton(const char* label, const ImVec2& size, ImVec4 base, ImVec4 hover, ImVec4 active, ImVec4 text) {
    ImGui::PushStyleColor(ImGuiCol_Button, base);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    ImGui::PushStyleColor(ImGuiCol_Text, text);
    ImGui::PushFont(fonts.bold);
    bool pressed{ImGui::Button(label, size)};
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    return pressed;
}
} // namespace

bool PrimaryButton(const char* label, const ImVec2& size) {
    return ColoredButton(label, size, color::Accent, color::AccentHover, color::AccentActive, color::FromHex(0xFFFFFF));
}

bool DangerButton(const char* label, const ImVec2& size) {
    return ColoredButton(label, size, color::FromHex(0xFF5C5C, 0.16f), color::FromHex(0xFF5C5C, 0.28f), color::FromHex(0xFF5C5C, 0.40f), color::Red);
}

void ChannelBar(const char* label, float value, bool centered, ImVec4 barColor, const char* valueText) {
    value = std::clamp(value, 0.0f, 1.0f);
    const float labelWidth{86 * uiScale}, valueWidth{64 * uiScale}, height{12 * uiScale};
    const float lineHeight{ImGui::GetTextLineHeight()};
    const ImVec2 origin{ImGui::GetCursorScreenPos()};
    const float width{ImGui::GetContentRegionAvail().x};
    ImDrawList* draw{ImGui::GetWindowDrawList()};

    draw->AddText(origin, color::U32(color::TextDim), label);
    const float barLeft{origin.x + labelWidth}, barRight{origin.x + width - valueWidth - 8 * uiScale};
    const float barTop{origin.y + (lineHeight - height) / 2};
    draw->AddRectFilled(ImVec2(barLeft, barTop), ImVec2(barRight, barTop + height), color::U32(color::Field), height / 2);
    const float barWidth{barRight - barLeft};
    if (centered) {
        const float middle{barLeft + barWidth / 2}, end{barLeft + barWidth * value};
        if (std::abs(end - middle) > 1.0f)
            draw->AddRectFilled(ImVec2(std::min(middle, end), barTop), ImVec2(std::max(middle, end), barTop + height), color::U32(barColor), height / 2);
        draw->AddLine(ImVec2(middle, barTop - 3 * uiScale), ImVec2(middle, barTop + height + 3 * uiScale), color::U32(color::TextDim, 0.6f), 1.5f * uiScale);
    } else if (value > 0.0f) {
        draw->AddRectFilled(ImVec2(barLeft, barTop), ImVec2(barLeft + std::max(height, barWidth * value), barTop + height), color::U32(barColor), height / 2);
    }
    const ImVec2 valueSize{ImGui::CalcTextSize(valueText)};
    draw->AddText(ImVec2(origin.x + width - valueSize.x, origin.y), color::U32(color::Text), valueText);
    ImGui::Dummy(ImVec2(width, lineHeight));
}

bool Checkbox(const char* label, bool* value) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * uiScale, 4 * uiScale));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6 * uiScale);
    bool changed{ImGui::Checkbox(label, value)};
    ImGui::PopStyleVar(2);
    return changed;
}

void Hint(const char* format, ...) {
    va_list args;
    va_start(args, format);
    ImGui::PushStyleColor(ImGuiCol_Text, color::TextDim);
    ImGui::TextWrappedV(format, args);
    ImGui::PopStyleColor();
    va_end(args);
}

void IconText(const char* icon, ImVec4 iconColor, const char* format, ...) {
    ImGui::TextColored(iconColor, "%s", icon);
    ImGui::SameLine();
    va_list args;
    va_start(args, format);
    ImGui::TextV(format, args);
    va_end(args);
}
} // namespace ui
