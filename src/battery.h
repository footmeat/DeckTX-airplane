/* SPDX-License-Identifier: GPL-3.0-or-later
 * Makes sense of the plane's battery voltage: how many cells the pack has, the voltage per cell, and whether the
 * reading is really the receiver's own 5 V supply. An ExpressLRS receiver without its voltage wire connected (such as
 * a RadioMaster ER6) reports the voltage on its servo pins instead of the flight battery.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

class BatteryMonitor {
  public:
    using Clock = std::chrono::steady_clock;

    enum class Kind {
        None, //!< No battery telemetry.
        ReceiverSupply, //!< About 5 V: the receiver's own supply, not the flight battery.
        Pack, //!< A LiPo pack, with its cell count.
    };

    static constexpr float FullCell{4.2f}, MaxCell{4.35f};
    static constexpr auto ForgetAfter{std::chrono::seconds{5}}; //!< Without readings this long, a new pack may be in.

    /**
     * @brief Takes the latest reading; call every frame. The cell count is worked out from the first reading of each
     * pack and kept, so it doesn't change as the voltage sags in flight.
     * @return Whether a new pack was just recognized (to announce its cell count).
     */
    bool Update(std::optional<float> volts, Clock::time_point now) {
        if (!volts) {
            if (lastReading && now - *lastReading > ForgetAfter) {
                kind = Kind::None;
                cells = 0;
            }
            voltage.reset();
            return false;
        }
        lastReading = now;
        voltage = volts;
        if (kind != Kind::None)
            return false;
        if (*volts >= 4.4f && *volts <= 6.2f) {
            kind = Kind::ReceiverSupply; // Between a full 1S cell and an empty 2S pack: a 5 V supply.
            return false;
        }
        if (*volts < 2.5f)
            return false; // Nothing sensible yet.
        kind = Kind::Pack;
        cells = std::clamp(static_cast<int>(std::ceil(*volts / MaxCell)), 1, 8);
        return true;
    }

    Kind GetKind() const {
        return kind;
    }

    int Cells() const {
        return cells;
    }

    std::optional<float> Voltage() const {
        return voltage;
    }

    /**
     * @return The voltage of each cell, when it's a pack and a reading is in.
     */
    std::optional<float> PerCell() const {
        if (kind != Kind::Pack || !voltage || cells <= 0)
            return std::nullopt;
        return *voltage / static_cast<float>(cells);
    }

    /**
     * @return Roughly how full a resting pack is, from its voltage per cell: 0 to 100.
     */
    static int RestingPercent(float perCell) {
        // Approximate LiPo resting voltages, from empty to full.
        constexpr float Points[][2]{{3.30f, 0}, {3.60f, 5}, {3.70f, 15}, {3.75f, 25}, {3.80f, 40}, {3.85f, 50}, {3.95f, 65}, {4.05f, 80}, {4.15f, 95}, {4.20f, 100}};
        if (perCell <= Points[0][0])
            return 0;
        for (size_t i{1}; i < std::size(Points); i++)
            if (perCell <= Points[i][0]) {
                const float share{(perCell - Points[i - 1][0]) / (Points[i][0] - Points[i - 1][0])};
                return static_cast<int>(std::lround(Points[i - 1][1] + share * (Points[i][1] - Points[i - 1][1])));
            }
        return 100;
    }

  private:
    Kind kind{Kind::None};
    int cells{};
    std::optional<float> voltage;
    std::optional<Clock::time_point> lastReading;
};
