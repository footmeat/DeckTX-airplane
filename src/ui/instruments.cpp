/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruments.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>
#include <string>

#include <fmt/format.h>

#include "theme.h"

namespace ui {
namespace {
// White lines with a dark outline stay readable over any video.
const ImU32 Line{IM_COL32(255, 255, 255, 235)};
const ImU32 Outline{IM_COL32(0, 0, 0, 150)};
const ImU32 Backing{IM_COL32(10, 12, 16, 110)};

float Radians(float degrees) {
    return degrees * std::numbers::pi_v<float> / 180.0f;
}

ImVec2 Rotate(ImVec2 point, ImVec2 center, float angle) {
    const float c{std::cos(angle)}, s{std::sin(angle)};
    const float x{point.x - center.x}, y{point.y - center.y};
    return ImVec2(center.x + x * c - y * s, center.y + x * s + y * c);
}

void OutlinedLine(ImDrawList* draw, ImVec2 a, ImVec2 b, float thickness, ImU32 color = Line) {
    draw->AddLine(a, b, Outline, thickness + 2.0f * Scale());
    draw->AddLine(a, b, color, thickness);
}

void OutlinedText(ImDrawList* draw, ImFont* font, float size, ImVec2 position, ImU32 color, const char* text) {
    const float o{1.0f * Scale()};
    for (ImVec2 offset : {ImVec2(-o, 0), ImVec2(o, 0), ImVec2(0, -o), ImVec2(0, o)})
        draw->AddText(font, size, ImVec2(position.x + offset.x, position.y + offset.y), Outline, text);
    draw->AddText(font, size, position, color, text);
}

/**
 * @brief The horizon line and pitch ladder, which tilt with the bank and slide with the pitch, under a fixed
 * aircraft symbol, with the bank scale above.
 */
void DrawHorizon(ImDrawList* draw, ImVec2 center, float radius, float pitch, float roll) {
    const float scale{Scale()};
    const float pixelsPerDegree{radius / 22.0f};
    const float angle{-Radians(roll)}; // Banking right tilts the world left.
    ImFont* font{fonts.bold};
    const float fontSize{font->FontSize * 0.85f};

    draw->PushClipRect(ImVec2(center.x - radius * 1.25f, center.y - radius), ImVec2(center.x + radius * 1.25f, center.y + radius), true);
    for (int step{-18}; step <= 18; step++) {
        const float degrees{step * 5.0f};
        const float offset{(pitch - degrees) * pixelsPerDegree}; // Nose up moves the horizon down.
        if (std::abs(offset) > radius * 1.2f)
            continue;
        if (step == 0) {
            const ImVec2 left{Rotate(ImVec2(center.x - radius * 1.25f, center.y + offset), center, angle)};
            const ImVec2 right{Rotate(ImVec2(center.x + radius * 1.25f, center.y + offset), center, angle)};
            OutlinedLine(draw, left, right, 2.5f * scale);
            continue;
        }
        const bool major{step % 2 == 0};
        const float half{radius * (major ? 0.32f : 0.16f)};
        const float y{center.y + offset};
        if (degrees > 0) {
            OutlinedLine(draw, Rotate(ImVec2(center.x - half, y), center, angle), Rotate(ImVec2(center.x + half, y), center, angle), 1.5f * scale);
        } else {
            // Below the horizon: dashed, so up and down can't be confused.
            const int dashes{major ? 6 : 3};
            const float dash{half * 2.0f / (dashes * 2 - 1)};
            for (int i{}; i < dashes; i++) {
                const float x0{center.x - half + i * 2 * dash};
                OutlinedLine(draw, Rotate(ImVec2(x0, y), center, angle), Rotate(ImVec2(x0 + dash, y), center, angle), 1.5f * scale);
            }
        }
        if (major) {
            const std::string label{fmt::format("{}", static_cast<int>(std::abs(degrees)))};
            const ImVec2 size{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label.c_str())};
            for (float side : {-1.0f, 1.0f}) {
                ImVec2 at{Rotate(ImVec2(center.x + side * (half + 8 * scale + size.x / 2), y), center, angle)};
                OutlinedText(draw, font, fontSize, ImVec2(at.x - size.x / 2, at.y - size.y / 2), Line, label.c_str());
            }
        }
    }
    draw->PopClipRect();

    // Bank scale: ticks along an arc above the horizon, with a pointer that turns with the bank.
    const float arc{radius * 1.02f};
    for (int degrees : {-60, -45, -30, -20, -10, 0, 10, 20, 30, 45, 60}) {
        const float a{Radians(static_cast<float>(degrees)) - std::numbers::pi_v<float> / 2};
        const float length{(degrees % 30 == 0 ? 14.0f : 8.0f) * scale};
        OutlinedLine(draw, ImVec2(center.x + std::cos(a) * arc, center.y + std::sin(a) * arc), ImVec2(center.x + std::cos(a) * (arc + length), center.y + std::sin(a) * (arc + length)), 1.5f * scale);
    }
    const float pointer{Radians(-roll) - std::numbers::pi_v<float> / 2};
    const ImVec2 tip{center.x + std::cos(pointer) * (arc - 2 * scale), center.y + std::sin(pointer) * (arc - 2 * scale)};
    const ImVec2 baseLeft{Rotate(ImVec2(tip.x - 8 * scale, tip.y + 13 * scale), tip, pointer + std::numbers::pi_v<float> / 2)};
    const ImVec2 baseRight{Rotate(ImVec2(tip.x + 8 * scale, tip.y + 13 * scale), tip, pointer + std::numbers::pi_v<float> / 2)};
    draw->AddTriangleFilled(tip, baseLeft, baseRight, color::U32(color::Amber));

    // The aircraft symbol stays fixed in the middle.
    const ImU32 symbol{color::U32(color::Amber)};
    const float wing{radius * 0.42f}, gap{radius * 0.12f};
    OutlinedLine(draw, ImVec2(center.x - wing, center.y), ImVec2(center.x - gap, center.y), 3.5f * scale, symbol);
    OutlinedLine(draw, ImVec2(center.x - gap, center.y), ImVec2(center.x - gap * 0.5f, center.y + gap * 0.6f), 3.5f * scale, symbol);
    OutlinedLine(draw, ImVec2(center.x + gap, center.y), ImVec2(center.x + wing, center.y), 3.5f * scale, symbol);
    OutlinedLine(draw, ImVec2(center.x + gap, center.y), ImVec2(center.x + gap * 0.5f, center.y + gap * 0.6f), 3.5f * scale, symbol);
    draw->AddCircleFilled(center, 4.0f * scale, Outline);
    draw->AddCircleFilled(center, 3.0f * scale, symbol);
}

/**
 * @brief A compass strip across the top: ticks every 5 degrees, the cardinal points, and the heading in a box.
 */
void DrawHeadingTape(ImDrawList* draw, ImVec2 topCenter, float width, float heading) {
    const float scale{Scale()};
    const float height{34 * scale}, pixelsPerDegree{width / 90.0f};
    ImFont* font{fonts.bold};
    const float fontSize{font->FontSize};
    const ImVec2 topLeft{topCenter.x - width / 2, topCenter.y};
    draw->AddRectFilled(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), Backing, 8 * scale);
    draw->PushClipRect(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), true);
    const int first{static_cast<int>(std::floor((heading - 50) / 5)) * 5};
    for (int degrees{first}; degrees <= heading + 50; degrees += 5) {
        const float x{topCenter.x + (degrees - heading) * pixelsPerDegree};
        const int normalized{((degrees % 360) + 360) % 360};
        const bool labelled{normalized % 30 == 0};
        OutlinedLine(draw, ImVec2(x, topLeft.y + height), ImVec2(x, topLeft.y + height - (labelled ? 10 : 5) * scale), 1.5f * scale);
        if (labelled) {
            static constexpr const char* Cardinal[]{"N", nullptr, nullptr, "E", nullptr, nullptr, "S", nullptr, nullptr, "W", nullptr, nullptr};
            const char* name{Cardinal[normalized / 30]};
            const std::string label{name ? std::string{name} : std::to_string(normalized)};
            const ImVec2 size{font->CalcTextSizeA(fontSize * 0.85f, FLT_MAX, 0.0f, label.c_str())};
            if (x - size.x / 2 > topLeft.x + 4 * scale && x + size.x / 2 < topLeft.x + width - 4 * scale)
                OutlinedText(draw, font, fontSize * 0.85f, ImVec2(x - size.x / 2, topLeft.y + 3 * scale), name ? color::U32(color::Amber) : Line, label.c_str());
        }
    }
    draw->PopClipRect();
    const std::string value{fmt::format("{:03}", static_cast<int>(std::lround(heading)) % 360)};
    const ImVec2 size{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, value.c_str())};
    const ImVec2 boxTopLeft{topCenter.x - size.x / 2 - 8 * scale, topLeft.y + height + 3 * scale};
    draw->AddRectFilled(boxTopLeft, ImVec2(topCenter.x + size.x / 2 + 8 * scale, boxTopLeft.y + size.y + 4 * scale), IM_COL32(10, 12, 16, 200), 6 * scale);
    draw->AddText(font, fontSize, ImVec2(topCenter.x - size.x / 2, boxTopLeft.y + 2 * scale), Line, value.c_str());
    draw->AddTriangleFilled(ImVec2(topCenter.x, topLeft.y + height - 1 * scale), ImVec2(topCenter.x - 6 * scale, topLeft.y + height + 3 * scale), ImVec2(topCenter.x + 6 * scale, topLeft.y + height + 3 * scale), color::U32(color::Amber));
}

/**
 * @brief A vertical tape with the current value in a box, for speed (scale on the left) or altitude (on the right).
 */
void DrawTape(ImDrawList* draw, ImVec2 center, float height, float value, float step, int labelEvery, bool rightSide, const char* unit) {
    const float scale{Scale()};
    const float width{74 * scale};
    const float pixelsPerUnit{height / (step * 12.0f)};
    ImFont* font{fonts.bold};
    const float fontSize{font->FontSize};
    const ImVec2 topLeft{center.x - width / 2, center.y - height / 2};
    draw->AddRectFilled(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), Backing, 8 * scale);
    draw->PushClipRect(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), true);
    const int first{static_cast<int>(std::floor((value - step * 7) / step))};
    for (int i{first}; i * step <= value + step * 7; i++) {
        const float mark{i * step};
        const float y{center.y - (mark - value) * pixelsPerUnit};
        const bool labelled{i % labelEvery == 0};
        const float edge{rightSide ? topLeft.x : topLeft.x + width};
        const float tick{(labelled ? 12.0f : 6.0f) * scale * (rightSide ? 1.0f : -1.0f)};
        OutlinedLine(draw, ImVec2(edge, y), ImVec2(edge + tick, y), 1.5f * scale);
        if (labelled) {
            const std::string label{fmt::format("{}", static_cast<int>(mark))};
            const ImVec2 size{font->CalcTextSizeA(fontSize * 0.8f, FLT_MAX, 0.0f, label.c_str())};
            const float x{rightSide ? topLeft.x + 16 * scale : topLeft.x + width - 16 * scale - size.x};
            OutlinedText(draw, font, fontSize * 0.8f, ImVec2(x, y - size.y / 2), Line, label.c_str());
        }
    }
    draw->PopClipRect();
    const std::string text{fmt::format("{}", static_cast<int>(std::lround(value)))};
    const ImVec2 size{font->CalcTextSizeA(fontSize * 1.15f, FLT_MAX, 0.0f, text.c_str())};
    const ImVec2 boxTopLeft{topLeft.x - 4 * scale, center.y - size.y / 2 - 5 * scale};
    const ImVec2 boxBottomRight{topLeft.x + width + 4 * scale, center.y + size.y / 2 + 5 * scale};
    draw->AddRectFilled(boxTopLeft, boxBottomRight, IM_COL32(10, 12, 16, 225), 6 * scale);
    draw->AddRect(boxTopLeft, boxBottomRight, color::U32(color::Amber), 6 * scale, 0, 1.5f * scale);
    draw->AddText(font, fontSize * 1.15f, ImVec2(center.x - size.x / 2, center.y - size.y / 2), Line, text.c_str());
    const ImVec2 unitSize{font->CalcTextSizeA(fontSize * 0.8f, FLT_MAX, 0.0f, unit)};
    OutlinedText(draw, font, fontSize * 0.8f, ImVec2(center.x - unitSize.x / 2, topLeft.y + height + 4 * scale), color::U32(color::TextDim), unit);
}
} // namespace

void DrawFlightInstruments(const ImGuiViewport* viewport, const InstrumentData& data) {
    ImDrawList* draw{ImGui::GetBackgroundDrawList()};
    const float scale{Scale()};
    const ImVec2 center{viewport->GetCenter()};
    const float radius{viewport->WorkSize.y * 0.24f};

    if (data.pitchDegrees && data.rollDegrees)
        DrawHorizon(draw, center, radius, std::clamp(*data.pitchDegrees, -90.0f, 90.0f), *data.rollDegrees);
    if (data.headingDegrees)
        DrawHeadingTape(draw, ImVec2(center.x, viewport->WorkPos.y + 16 * scale), std::min(viewport->WorkSize.x * 0.34f, 520 * scale), std::fmod(*data.headingDegrees + 360.0f, 360.0f));
    const float tapeHeight{radius * 1.7f}, tapeOffset{radius * 1.25f + 70 * scale};
    if (data.speedMph)
        DrawTape(draw, ImVec2(center.x - tapeOffset, center.y), tapeHeight, std::max(0.0f, *data.speedMph), 5.0f, 2, false, "mph");
    if (data.altitudeFeet) {
        DrawTape(draw, ImVec2(center.x + tapeOffset, center.y), tapeHeight, *data.altitudeFeet, 10.0f, 5, true, "ft");
        if (data.climbFeetPerMinute) {
            // Climb rate under the altitude tape, with an arrow for its direction.
            const float climb{*data.climbFeetPerMinute};
            const std::string text{std::abs(climb) < 20 ? std::string{"level"} : fmt::format("{}{} ft/min", climb > 0 ? "+" : "", static_cast<int>(std::lround(climb / 10) * 10))};
            ImFont* font{fonts.bold};
            const ImVec2 size{font->CalcTextSizeA(font->FontSize * 0.85f, FLT_MAX, 0.0f, text.c_str())};
            const ImVec2 at{center.x + tapeOffset - size.x / 2, center.y + tapeHeight / 2 + 28 * scale};
            OutlinedText(draw, font, font->FontSize * 0.85f, at, climb > 300 || climb < -600 ? color::U32(color::Amber) : Line, text.c_str());
        }
    }
}
} // namespace ui
