/* SPDX-License-Identifier: GPL-3.0-or-later
 * The flight timer and logbook. A flight starts when the throttle is armed and ends once it has stayed disarmed for
 * half a minute (so a quick disarm and re-arm in the air is still one flight), or when DeckTX disconnects. While it
 * lasts, the controls and telemetry are written ten times a second to a CSV file, like a black box. Flights with
 * real throttle use go in the logbook; bench tests with the propeller off are thrown away.
 */
#pragma once

#include <chrono>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

class FlightLog {
  public:
    using Clock = std::chrono::steady_clock;

    static constexpr auto EndAfterDisarmed{std::chrono::seconds{30}};
    static constexpr double MinArmedSeconds{20.0}; //!< Shorter flights don't go in the logbook.
    static constexpr float MinMaxThrottle{0.3f}; //!< Nor do ones that never went past 30% throttle.

    /**
     * @brief One moment of a flight, written as a row of the flight's CSV file.
     */
    struct Sample {
        bool armed{};
        float throttle{}, roll{}, pitch{}, yaw{}; //!< As sent: throttle 0 to 1, the others -1 to 1.
        std::optional<int> linkQuality, rssiDbm;
        std::optional<float> batteryVolts;
        std::optional<double> latitude, longitude, altitude, speedKmh;
        std::optional<int> satellites;
        bool lowRates{}, launching{}, videoOk{}, recording{};
    };

    /**
     * @brief A finished flight, as kept in the logbook.
     */
    struct Entry {
        std::time_t start{};
        double armedSeconds{};
        int maxThrottlePercent{};
        std::optional<float> startVolts, minVolts, endVolts;
        std::optional<int> minLinkQuality;
        int signalLosses{};
        std::string logFile, videoFile; //!< File names, without folders.
    };

    explicit FlightLog(std::filesystem::path folder);
    ~FlightLog();

    /**
     * @brief Follows the plane; call every frame. Starts, records and ends flights.
     * @return The flight that just ended and went in the logbook, if one did.
     */
    std::optional<Entry> Update(const Sample& sample, Clock::time_point now);

    /**
     * @brief Ends the flight in progress now, such as on disconnecting or closing DeckTX.
     */
    std::optional<Entry> Finish();

    /**
     * @brief Notes the video file recorded during this flight, for the logbook.
     */
    void SetVideoFile(const std::string& name);

    bool InFlight() const {
        return flight.has_value();
    }

    /**
     * @return Time armed in the current flight, or in the last one until the next starts.
     */
    double ArmedSeconds() const;

    /**
     * @return Whether the timer is counting now.
     */
    bool Counting() const {
        return flight && flight->armedSince.has_value();
    }

    const std::deque<Entry>& Recent() const {
        return recent;
    }
    int TotalFlights() const {
        return totalFlights;
    }
    double TotalSeconds() const {
        return totalSeconds;
    }
    const std::filesystem::path& Folder() const {
        return folder;
    }

  private:
    struct Flight {
        Entry entry;
        Clock::time_point start;
        std::optional<Clock::time_point> armedSince, disarmedSince;
        double armedBefore{}; //!< Armed time from earlier stretches of this flight.
        float maxThrottle{};
        bool linkLost{};
        std::ofstream csv;
        std::filesystem::path csvPath;
        Clock::time_point lastRow{};
        Clock::time_point lastFlush{}; //!< Rows reach the disk every second, so a crash or flat battery loses little.
        Clock::time_point lastUpdate{}; //!< The latest Update(), for the timer.
    };

    void Begin(const Sample& sample, Clock::time_point now);
    std::optional<Entry> End(Clock::time_point now);
    void LoadLogbook();
    void AppendToLogbook(const Entry& entry);

    std::filesystem::path folder;
    std::optional<Flight> flight;
    double lastFlightSeconds{};
    std::deque<Entry> recent; //!< Newest first, a handful.
    int totalFlights{};
    double totalSeconds{};
};
