/* SPDX-License-Identifier: GPL-3.0-or-later
 * The pre-flight checklist. Some checks DeckTX can see for itself (controller, link, battery, video); the rest are
 * ticked by hand. While connected, it can be required before the first arm of each battery: once it's done, skipped,
 * or the throttle has been armed, arming works freely until the next battery or connection, so a disarm in the air
 * can always be undone.
 */
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "battery.h"

namespace checklist {

enum class State {
    Pass, //!< Checked and fine.
    Warn, //!< Worth a look, but it doesn't stop a flight.
    Fail, //!< Must be fixed (or skipped) before the first arm.
    Todo, //!< A check to tick by hand.
    Done, //!< Ticked by hand.
};

struct ManualItem {
    const char* key;
    const char* text;
    const char* hint;
};

inline constexpr std::array<ManualItem, 5> ManualItems{{
    {"prop", "Propeller tight, nothing loose", "Wiggle the prop, wings and tail. Hatch shut."},
    {"balance", "Battery strapped in, balance point checked", "Lifted at the balance marks, it sits level or a little nose down."},
    {"surfaces", "Control surfaces move the right way", "Roll right: right aileron up. Pull back: elevator up."},
    {"failsafe", "Failsafe works", "Prop off, motor running, disconnect DeckTX: the motor stops."},
    {"field", "Field clear, spotter ready", "Nobody in the way, and someone watching the sky."},
}};
inline constexpr size_t ManualCount{ManualItems.size()};

/**
 * @brief What DeckTX can see for itself.
 */
struct Inputs {
    bool controller{};
    bool connected{};
    std::optional<int> linkQuality; //!< In percent, while the receiver is talking.
    BatteryMonitor::Kind batteryKind{BatteryMonitor::Kind::None};
    std::optional<float> batteryVolts;
    int cells{};
    bool videoDevice{}; //!< A video receiver is plugged in.
    bool videoRecent{}; //!< Its picture is coming in.
};

struct Row {
    std::string text;
    std::string detail;
    State state;
    int manualIndex{-1}; //!< Which hand-ticked item this is, or -1.
};

class Checklist {
  public:
    std::array<bool, ManualCount> ticked{};

    /**
     * @brief Starts over, for a new battery or connection.
     */
    void Reset() {
        ticked = {};
        skipped = false;
        satisfied = false;
    }

    void Skip() {
        skipped = true;
    }

    bool Skipped() const {
        return skipped;
    }

    /**
     * @brief Arming worked: arming stays free until the next reset.
     */
    void MarkArmed() {
        satisfied = true;
    }

    bool Satisfied() const {
        return satisfied || skipped;
    }

    std::vector<Row> Rows(const Inputs& in) const {
        std::vector<Row> rows;
        rows.push_back({"Controller connected", in.controller ? "" : "Plug in or pair a controller", in.controller ? State::Pass : State::Fail});
        rows.push_back({"TX module connected", in.connected ? "" : "Connect in the Transmitter card", in.connected ? State::Pass : State::Fail});
        if (!in.connected)
            rows.push_back({"Receiver linked", "Connect first", State::Fail});
        else if (!in.linkQuality || *in.linkQuality == 0)
            rows.push_back({"Receiver linked", "No link: is the plane's battery plugged in?", State::Fail});
        else
            rows.push_back({"Receiver linked", fmt::format("Link quality {}%", *in.linkQuality), *in.linkQuality >= 70 ? State::Pass : State::Warn});

        if (in.batteryKind == BatteryMonitor::Kind::Pack && in.batteryVolts && in.cells > 0) {
            const float perCell{*in.batteryVolts / static_cast<float>(in.cells)};
            const std::string detail{fmt::format("{:.1f} V, {}S, {:.2f} V per cell", *in.batteryVolts, in.cells, perCell)};
            if (perCell >= 4.0f)
                rows.push_back({"Plane battery charged", detail, State::Pass});
            else if (perCell >= 3.8f)
                rows.push_back({"Plane battery not full", detail + " - fine for a short flight", State::Warn});
            else
                rows.push_back({"Plane battery low", detail + " - charge it first", State::Fail});
        } else if (in.batteryKind == BatteryMonitor::Kind::ReceiverSupply) {
            rows.push_back({"Plane battery", "Only the receiver's 5 V shows: check the pack with your battery checker", State::Warn});
        } else if (in.connected) {
            rows.push_back({"Plane battery", "No voltage reading: check the pack with your battery checker", State::Warn});
        }

        if (in.videoDevice)
            rows.push_back({"FPV picture", in.videoRecent ? "" : "No picture: check the camera's power and channel", in.videoRecent ? State::Pass : State::Warn});

        for (size_t i{}; i < ManualCount; i++)
            rows.push_back({ManualItems[i].text, ManualItems[i].hint, ticked[i] ? State::Done : State::Todo, static_cast<int>(i)});
        return rows;
    }

    /**
     * @return How many rows still stop the first arm: failed checks and unticked items.
     */
    static int Remaining(const std::vector<Row>& rows) {
        int count{};
        for (const Row& row : rows)
            if (row.state == State::Fail || row.state == State::Todo)
                count++;
        return count;
    }

    /**
     * @return Whether arming is allowed now.
     * @param required The setting that makes the checklist come before the first arm.
     */
    bool ArmAllowed(bool required, bool connected, const std::vector<Row>& rows) const {
        return !required || !connected || Satisfied() || Remaining(rows) == 0;
    }

  private:
    bool skipped{};
    bool satisfied{};
};

} // namespace checklist
