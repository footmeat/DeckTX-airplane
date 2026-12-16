/* SPDX-License-Identifier: GPL-3.0-or-later
 * DeckTX's look: colours, fonts, spacing, and the small widgets the app is built from (cards, status pills,
 * buttons, channel bars). Icons come from Font Awesome Free (SIL OFL 1.1), merged into every font.
 */
#pragma once

#include <imgui.h>

// Font Awesome 6 solid icons, as UTF-8. Always put them in their own string literal next to text, e.g.
// ICON_PLANE " DeckTX", so a hex escape can't swallow the first letter of the text.
#define ICON_PLANE "\xef\x81\xb2"
#define ICON_GAMEPAD "\xef\x84\x9b"
#define ICON_VIDEO "\xef\x80\xbd"
#define ICON_LOCATION_DOT "\xef\x8f\x85"
#define ICON_HOUSE "\xef\x80\x95"
#define ICON_SATELLITE_DISH "\xef\x9f\x80"
#define ICON_BATTERY_FULL "\xef\x89\x80"
#define ICON_BATTERY_HALF "\xef\x89\x82"
#define ICON_BATTERY_QUARTER "\xef\x89\x83"
#define ICON_SIGNAL "\xef\x80\x92"
#define ICON_CIRCLE_CHECK "\xef\x81\x98"
#define ICON_WARNING "\xef\x81\xb1"
#define ICON_DOWNLOAD "\xef\x80\x99"
#define ICON_ROTATE "\xef\x8b\xb1"
#define ICON_POWER_OFF "\xef\x80\x91"
#define ICON_PLUG "\xef\x87\xa6"
#define ICON_LINK "\xef\x83\x81"
#define ICON_GAUGE "\xef\x98\xa5"
#define ICON_CROSSHAIRS "\xef\x81\x9b"
#define ICON_COMPASS "\xef\x85\x8e"
#define ICON_ARROW_UP "\xef\x81\xa2"
#define ICON_MAP "\xef\x89\xb9"
#define ICON_QRCODE "\xef\x80\xa9"
#define ICON_COPY "\xef\x83\x85"
#define ICON_EYE "\xef\x81\xae"
#define ICON_EYE_SLASH "\xef\x81\xb0"
#define ICON_SLIDERS "\xef\x87\x9e"
#define ICON_MICROCHIP "\xef\x8b\x9b"
#define ICON_TOWER_BROADCAST "\xef\x94\x99"
#define ICON_LOCATION_ARROW "\xef\x84\xa4"
#define ICON_MOUNTAIN "\xef\x9b\xbc"
#define ICON_SATELLITE "\xef\x9e\xbf"
#define ICON_BOLT "\xef\x83\xa7"
#define ICON_SHIELD "\xef\x8f\xad"
#define ICON_LOCK "\xef\x80\xa3"
#define ICON_LOCK_OPEN "\xef\x8f\x81"
#define ICON_XMARK "\xef\x80\x8d"
#define ICON_PLAY "\xef\x81\x8b"
#define ICON_CIRCLE_INFO "\xef\x81\x9a"
#define ICON_GEAR "\xef\x80\x93"
#define ICON_ARROWS_ROTATE "\xef\x80\xa1"
#define ICON_CIRCLE "\xef\x84\x91"
#define ICON_STOP "\xef\x81\x8d"
#define ICON_ROUTE "\xef\x93\x97"
#define ICON_EXTERNAL "\xef\x82\x8e"
#define ICON_WIFI "\xef\x87\xab"
#define ICON_RULER_VERTICAL "\xef\x95\x88"
#define ICON_PLANE_UP "\xee\x88\xad"
#define ICON_HOUSE_SIGNAL "\xee\x80\x92"
#define ICON_MAGNIFYING_GLASS "\xef\x80\x82"
#define ICON_CHECK "\xef\x80\x8c"
#define ICON_ARROW_RIGHT "\xef\x81\xa1"
#define ICON_TOGGLE_ON "\xef\x88\x85"
#define ICON_DISPLAY "\xef\x8e\x90"
#define ICON_STOPWATCH "\xef\x8b\xb2"
#define ICON_ROCKET "\xef\x84\xb5"
#define ICON_LIST_CHECK "\xef\x82\xae"
#define ICON_VOLUME_HIGH "\xef\x80\xa8"
#define ICON_VOLUME_XMARK "\xef\x9a\xa9"
#define ICON_BOOK "\xef\x80\xad"
#define ICON_FOLDER_OPEN "\xef\x81\xbc"
#define ICON_FILM "\xef\x80\x88"
#define ICON_CARET_LEFT "\xef\x83\x99"
#define ICON_CARET_RIGHT "\xef\x83\x9a"
#define ICON_CARET_UP "\xef\x83\x98"
#define ICON_CARET_DOWN "\xef\x83\x97"
#define ICON_CIRCLE_DOT "\xef\x86\x92"
#define ICON_SQUARE "\xef\x83\x88"
#define ICON_BELL "\xef\x83\xb3"
#define ICON_BATTERY_THREE_QUARTERS "\xef\x89\x81"
#define ICON_BATTERY_EMPTY "\xef\x89\x84"
#define ICON_FLAG_CHECKERED "\xef\x84\x9e"
#define ICON_CHEVRON_LEFT "\xef\x81\x93"
#define ICON_CHEVRON_RIGHT "\xef\x81\x94"
#define ICON_FAN "\xef\xa1\xa3"
#define ICON_CIRCLE_USER "\xef\x8a\xbd"

namespace ui {
/**
 * @brief The colour palette, a dark slate theme with one blue accent and status colours.
 */
namespace color {
constexpr ImVec4 FromHex(unsigned int rgb, float alpha = 1.0f) {
    return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha);
}

constexpr ImVec4 Background{FromHex(0x0E1116)};
constexpr ImVec4 Card{FromHex(0x161B22)};
constexpr ImVec4 CardBorder{FromHex(0x252C37)};
constexpr ImVec4 Field{FromHex(0x1E2530)};
constexpr ImVec4 FieldHover{FromHex(0x263041)};
constexpr ImVec4 FieldActive{FromHex(0x2D3A50)};
constexpr ImVec4 Text{FromHex(0xE6EAF0)};
constexpr ImVec4 TextDim{FromHex(0x8B95A5)};
constexpr ImVec4 Accent{FromHex(0x4C8DFF)};
constexpr ImVec4 AccentHover{FromHex(0x6AA0FF)};
constexpr ImVec4 AccentActive{FromHex(0x3A78E8)};
constexpr ImVec4 Green{FromHex(0x2FD17C)};
constexpr ImVec4 Amber{FromHex(0xF5B83D)};
constexpr ImVec4 Red{FromHex(0xFF5C5C)};
constexpr ImVec4 Cyan{FromHex(0x36D6F5)};

inline ImU32 U32(ImVec4 color, float alphaScale = 1.0f) {
    color.w *= alphaScale;
    return ImGui::ColorConvertFloat4ToU32(color);
}
} // namespace color

struct Fonts {
    ImFont* body{}; //!< Regular text.
    ImFont* bold{}; //!< Headings and values.
    ImFont* title{}; //!< The app title and big status.
    ImFont* hud{}; //!< Text over the FPV video, readable at arm's length.
};

inline Fonts fonts;

/**
 * @brief Loads the fonts and applies the theme, scaled for the display.
 */
void Setup(float scale);

/**
 * @return The UI scale chosen in Setup(), to size custom drawings.
 */
float Scale();

/**
 * @brief Starts a rounded card with an icon and a title. Always call EndCard() after, whatever this returns.
 */
void BeginCard(const char* id, const char* icon, const char* title, const char* subtitle = nullptr);
void EndCard();

/**
 * @brief A small rounded status label, such as "CONNECTED" or "Link 99%".
 */
void Pill(const char* text, ImVec4 color, bool filled = false);

/**
 * @brief Buttons with the accent (primary) or warning (danger) colour.
 */
bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0, 0));
bool DangerButton(const char* label, const ImVec2& size = ImVec2(0, 0));

/**
 * @brief A row with a label, a rounded bar and a value. Centered bars fill from the middle, for sticks.
 * @param value 0 to 1.
 */
void ChannelBar(const char* label, float value, bool centered, ImVec4 color, const char* valueText);

/**
 * @brief A checkbox sized to sit with text rather than buttons.
 */
bool Checkbox(const char* label, bool* value);

/**
 * @brief Text in the dim colour, for hints and secondary information.
 */
void Hint(const char* format, ...) IM_FMTARGS(1);

/**
 * @brief Coloured icon followed by text.
 */
void IconText(const char* icon, ImVec4 iconColor, const char* format, ...) IM_FMTARGS(3);
} // namespace ui
