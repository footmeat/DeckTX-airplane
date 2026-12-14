/* SPDX-License-Identifier: GPL-3.0-or-later
 * Flight instruments drawn over the FPV video: artificial horizon with pitch ladder and bank scale, heading tape,
 * speed and altitude tapes, and climb rate. Each part is drawn only when its data is available.
 */
#pragma once

#include <optional>

#include <imgui.h>

namespace ui {
struct InstrumentData {
    std::optional<float> pitchDegrees; //!< Nose up is positive.
    std::optional<float> rollDegrees; //!< Right wing down is positive.
    std::optional<float> headingDegrees; //!< Clockwise from north.
    std::optional<float> speedMph;
    std::optional<float> altitudeFeet; //!< Height above home.
    std::optional<float> climbFeetPerMinute;
};

void DrawFlightInstruments(const ImGuiViewport* viewport, const InstrumentData& data);
} // namespace ui
