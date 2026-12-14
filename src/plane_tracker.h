/* SPDX-License-Identifier: GPL-3.0-or-later
 * Keeps track of where the plane is from the GPS telemetry its flight controller sends.
 */
#pragma once

#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

namespace nav {
constexpr double EarthRadiusMeters{6371000.0};
constexpr double MetersToFeet{3.28084};
constexpr double KmhToMph{0.621371};
constexpr double FaaHeightLimitFeet{400.0}; //!< The FAA's height limit for recreational flying.

struct Position {
    double latitude{}, longitude{}; //!< Degrees.
};

constexpr double ToRadians(double degrees) {
    return degrees * std::numbers::pi / 180.0;
}

/**
 * @return The distance between two positions in meters, along the earth's surface.
 */
inline double DistanceMeters(Position from, Position to) {
    double deltaLatitude{ToRadians(to.latitude - from.latitude)}, deltaLongitude{ToRadians(to.longitude - from.longitude)};
    double a{std::sin(deltaLatitude / 2) * std::sin(deltaLatitude / 2) + std::cos(ToRadians(from.latitude)) * std::cos(ToRadians(to.latitude)) * std::sin(deltaLongitude / 2) * std::sin(deltaLongitude / 2)};
    return EarthRadiusMeters * 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

/**
 * @return The direction to head from one position to reach another, in degrees clockwise from north (0 to 360).
 */
inline double BearingDegrees(Position from, Position to) {
    double fromLatitude{ToRadians(from.latitude)}, toLatitude{ToRadians(to.latitude)}, deltaLongitude{ToRadians(to.longitude - from.longitude)};
    double y{std::sin(deltaLongitude) * std::cos(toLatitude)};
    double x{std::cos(fromLatitude) * std::sin(toLatitude) - std::sin(fromLatitude) * std::cos(toLatitude) * std::cos(deltaLongitude)};
    double bearing{std::atan2(y, x) * 180.0 / std::numbers::pi};
    return std::fmod(bearing + 360.0, 360.0);
}

/**
 * @return The compass point nearest to a bearing, such as "NE".
 */
inline const char* CompassPoint(double bearingDegrees) {
    static constexpr const char* Names[]{"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    double normalized{std::fmod(std::fmod(bearingDegrees, 360.0) + 360.0, 360.0)};
    return Names[static_cast<int>((normalized + 22.5) / 45.0) % 8];
}

/**
 * @return A distance for display, in feet when short and miles when long.
 */
inline std::string FormatDistance(double meters) {
    double feet{meters * MetersToFeet};
    if (feet < 1000.0)
        return fmt::format("{:.0f} ft", feet);
    return fmt::format("{:.2f} mi", feet / 5280.0);
}

/**
 * @return How long ago something happened, such as "12 s ago" or "3 min ago".
 */
inline std::string FormatAgo(std::chrono::steady_clock::duration age) {
    auto seconds{std::chrono::duration_cast<std::chrono::seconds>(age).count()};
    if (seconds < 0)
        seconds = 0;
    if (seconds < 90)
        return fmt::format("{} s ago", seconds);
    if (seconds < 90 * 60)
        return fmt::format("{} min ago", (seconds + 30) / 60);
    return fmt::format("{:.1f} hours ago", static_cast<double>(seconds) / 3600.0);
}

/**
 * @return A link that opens a position in Google Maps, on a phone or a computer.
 */
inline std::string MapLink(Position position) {
    return fmt::format("https://maps.google.com/?q={:.7f},{:.7f}", position.latitude, position.longitude);
}

enum class ModeKind {
    Normal, //!< The pilot is flying, with or without stabilization.
    Autopilot, //!< The flight controller is flying the plane.
    Warning, //!< Not ready to fly yet.
    Danger, //!< Failsafe: the flight controller lost the pilot's signal.
};

struct FlightModeName {
    std::string name;
    ModeKind kind;
};

/**
 * @return A plain name for a flight mode code from INAV, ArduPilot or Betaflight, such as "ANGLE" for "ANGL".
 */
inline FlightModeName DescribeFlightMode(std::string_view code) {
    while (!code.empty() && (code.back() == '*' || code.back() == ' '))
        code.remove_suffix(1); // Betaflight and ArduPilot add '*' while disarmed.
    struct Entry {
        std::string_view code, name;
        ModeKind kind;
    };
    static constexpr Entry Entries[]{
        // INAV
        {"MANU", "MANUAL", ModeKind::Normal},
        {"ANGL", "ANGLE (self-level)", ModeKind::Normal},
        {"HOR", "HORIZON", ModeKind::Normal},
        {"ANGH", "ANGLE HOLD", ModeKind::Normal},
        {"ACRO", "ACRO", ModeKind::Normal},
        {"AIR", "ACRO", ModeKind::Normal},
        {"RTH", "RETURNING HOME", ModeKind::Autopilot},
        {"HOLD", "LOITER (circling)", ModeKind::Autopilot},
        {"CRUZ", "CRUISE", ModeKind::Autopilot},
        {"CRSH", "COURSE HOLD", ModeKind::Autopilot},
        {"WP", "WAYPOINT MISSION", ModeKind::Autopilot},
        {"AH", "ALTITUDE HOLD", ModeKind::Autopilot},
        {"LAUN", "AUTO LAUNCH", ModeKind::Autopilot},
        {"!FS!", "FAILSAFE", ModeKind::Danger},
        {"WAIT", "WAITING FOR GPS", ModeKind::Warning},
        {"!ERR", "NOT READY TO ARM", ModeKind::Warning},
        {"OK", "READY", ModeKind::Normal},
        // ArduPilot
        {"FBWA", "FLY BY WIRE A (self-level)", ModeKind::Normal},
        {"FBWB", "FLY BY WIRE B", ModeKind::Normal},
        {"STAB", "STABILIZE", ModeKind::Normal},
        {"TRAN", "TRAINING", ModeKind::Normal},
        {"CRUS", "CRUISE", ModeKind::Autopilot},
        {"RTL", "RETURNING HOME", ModeKind::Autopilot},
        {"AUTO", "AUTO MISSION", ModeKind::Autopilot},
        {"LOIT", "LOITER (circling)", ModeKind::Autopilot},
        {"CIRC", "CIRCLE", ModeKind::Autopilot},
        {"TKOF", "AUTO TAKEOFF", ModeKind::Autopilot},
        {"GUID", "GUIDED", ModeKind::Autopilot},
        {"INIT", "STARTING UP", ModeKind::Warning},
    };
    for (const Entry& entry : Entries)
        if (entry.code == code)
            return {std::string{entry.name}, entry.kind};
    return {std::string{code}, ModeKind::Normal};
}

/**
 * @brief One GPS report from the plane.
 */
struct GpsFix {
    Position position;
    float altitude{}; //!< Meters, relative to the arming point on INAV and Betaflight, above sea level on ArduPilot.
    float groundSpeedKmh{};
    float headingDegrees{}; //!< Direction of travel, clockwise from north.
    int satellites{};

    /**
     * @return If this holds a usable position, flight controllers send all zeroes before the GPS gets a fix.
     */
    bool HasFix() const {
        return satellites >= 4 && (position.latitude != 0.0 || position.longitude != 0.0);
    }
};

/**
 * @brief Keeps track of where the plane is: where home is, how far away and in which direction it is, and the last
 * place it was seen. The last known location is saved to disk so it survives the app closing or crashing, since it's
 * what you need to find a plane that went down.
 * @note Home is where the plane was when it was armed, like INAV does it. If it had no GPS fix then, home is taken from
 * its first fix while it's still on the ground. Arming again while flying keeps the old home.
 */
class PlaneTracker {
  public:
    static constexpr float OnGroundSpeedKmh{10.0f}; //!< Slower than this, the plane is taken to be on the ground or in hand.
    static constexpr float HeadingSpeedKmh{5.0f}; //!< Slower than this, the GPS direction of travel isn't reliable.
    static constexpr auto SignalLostAfter{std::chrono::seconds{3}}; //!< No GPS report for this long means the signal is lost.
    static constexpr auto SaveInterval{std::chrono::seconds{2}};
    static constexpr double TrackSpacingMeters{2.0}; //!< The flight path keeps a point every this many meters.
    static constexpr size_t MaxTrackPoints{20000}; //!< About 40 km of flying; the oldest half is dropped past this.

    struct LastKnown {
        Position position;
        std::time_t time{}; //!< Wall-clock time it was seen.
        bool fromEarlierSession{}; //!< Loaded from disk, from before the app was last started.
    };

  private:
    std::optional<GpsFix> report; //!< The latest report, with or without a fix.
    std::chrono::steady_clock::time_point reportTime{};
    std::optional<GpsFix> lastFix; //!< The latest report with a fix.
    std::chrono::steady_clock::time_point lastFixTime{};
    std::optional<Position> home;
    float homeAltitude{};
    std::vector<Position> track; //!< The flight path since the last arming on the ground, oldest first.
    bool wasArmed{};
    bool homePending{}; //!< Armed without a GPS fix: take home from the first fix while still on the ground.
    std::optional<LastKnown> lastKnown;
    std::filesystem::path savePath;
    std::chrono::steady_clock::time_point lastSaveTime{};
    bool unsaved{};

    void SetHome(const GpsFix& fix) {
        home = fix.position;
        homeAltitude = fix.altitude;
        homePending = false;
    }

    void Load() {
        if (savePath.empty())
            return;
        std::ifstream file{savePath};
        std::string heading;
        double latitude{}, longitude{};
        long long time{};
        if (std::getline(file, heading) && (file >> latitude >> longitude >> time) && (latitude != 0.0 || longitude != 0.0))
            lastKnown = LastKnown{.position = {latitude, longitude}, .time = static_cast<std::time_t>(time), .fromEarlierSession = true};
    }

  public:
    explicit PlaneTracker(std::filesystem::path savePath = {})
        : savePath{std::move(savePath)} {
        Load();
    }

    ~PlaneTracker() {
        if (unsaved)
            Save();
    }

    PlaneTracker(const PlaneTracker&) = delete;
    PlaneTracker& operator=(const PlaneTracker&) = delete;

    /**
     * @brief Writes the last known location to disk now.
     */
    void Save() {
        unsaved = false;
        if (savePath.empty() || !lastKnown)
            return;
        std::error_code error;
        std::filesystem::create_directories(savePath.parent_path(), error);
        std::filesystem::path temporaryPath{savePath};
        temporaryPath += ".tmp";
        {
            std::ofstream file{temporaryPath, std::ios::trunc};
            if (!file)
                return;
            file << "DeckTX last known plane location (latitude longitude unix-time)\n"
                 << fmt::format("{:.7f} {:.7f} {}\n", lastKnown->position.latitude, lastKnown->position.longitude, static_cast<long long>(lastKnown->time));
            if (!file)
                return;
        }
        std::filesystem::rename(temporaryPath, savePath, error); // Replacing in one step means a crash can't leave half a file.
    }

    /**
     * @brief Feeds in the latest telemetry, call this every frame.
     * @param newReport The latest GPS report from the plane, if any has arrived.
     * @param newReportTime When that report arrived, reports already seen are skipped.
     * @param armed If the throttle is armed, which marks the start of a flight.
     */
    void Update(const std::optional<GpsFix>& newReport, std::chrono::steady_clock::time_point newReportTime, bool armed, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
        if (newReport && newReportTime != reportTime) {
            report = newReport;
            reportTime = newReportTime;
            if (newReport->HasFix()) {
                if (track.empty() || DistanceMeters(track.back(), newReport->position) >= TrackSpacingMeters) {
                    track.push_back(newReport->position);
                    if (track.size() > MaxTrackPoints)
                        track.erase(track.begin(), track.begin() + static_cast<std::ptrdiff_t>(track.size() / 2));
                }
                lastFix = newReport;
                lastFixTime = newReportTime;
                lastKnown = LastKnown{.position = newReport->position, .time = std::time(nullptr), .fromEarlierSession = false};
                unsaved = true;
            }
        }

        bool liveFix{HasLiveFix(now)};
        bool onGround{liveFix && lastFix->groundSpeedKmh < OnGroundSpeedKmh};
        if (armed && !wasArmed) {
            if (onGround) {
                SetHome(*lastFix); // A new flight starts here.
                track.assign(1, lastFix->position);
            }
            else if (!home)
                homePending = true;
        }
        if (!home && onGround && (homePending || !armed))
            SetHome(*lastFix);
        wasArmed = armed;

        if (unsaved && now - lastSaveTime >= SaveInterval) {
            lastSaveTime = now;
            Save();
        }
    }

    /**
     * @brief Sets home to where the plane is now, for when the automatic home is wrong.
     */
    void SetHomeHere() {
        if (lastFix)
            SetHome(*lastFix);
    }

    /**
     * @brief Forgets the current GPS signal, used when the TX module is disconnected. The last known location stays.
     */
    void ForgetSignal() {
        report.reset();
        reportTime = {};
    }

    bool GpsSeen() const {
        return report.has_value();
    }

    const std::optional<GpsFix>& LatestReport() const {
        return report;
    }

    /**
     * @return If a GPS report with a fix arrived recently.
     */
    bool HasLiveFix(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const {
        return lastFix && report && report->HasFix() && now - reportTime < SignalLostAfter;
    }

    /**
     * @return If GPS reports were coming in this session but have stopped.
     */
    bool SignalLost(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const {
        return report && now - reportTime >= SignalLostAfter;
    }

    const std::optional<GpsFix>& LastFix() const {
        return lastFix;
    }

    /**
     * @return How long ago the last fix arrived.
     */
    std::chrono::steady_clock::duration LastFixAge(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const {
        return now - lastFixTime;
    }

    const std::optional<Position>& Home() const {
        return home;
    }

    /**
     * @return The flight path since the plane was last armed on the ground, oldest point first.
     */
    const std::vector<Position>& Track() const {
        return track;
    }

    const std::optional<LastKnown>& GetLastKnown() const {
        return lastKnown;
    }

    /**
     * @return How far the plane is from home, in meters.
     */
    std::optional<double> DistanceFromHome() const {
        if (!lastFix || !home)
            return std::nullopt;
        return DistanceMeters(*home, lastFix->position);
    }

    /**
     * @return The compass direction from home to the plane, in degrees.
     */
    std::optional<double> BearingFromHome() const {
        if (!lastFix || !home)
            return std::nullopt;
        return BearingDegrees(*home, lastFix->position);
    }

    /**
     * @return Which way home is from the plane's point of view, in degrees clockwise from straight ahead, while it's
     * moving fast enough for the GPS to know which way it's heading.
     */
    std::optional<double> HomeDirectionFromNose() const {
        if (!lastFix || !home || lastFix->groundSpeedKmh < HeadingSpeedKmh || DistanceMeters(lastFix->position, *home) < 1.0)
            return std::nullopt;
        double relative{BearingDegrees(lastFix->position, *home) - lastFix->headingDegrees};
        return std::fmod(std::fmod(relative, 360.0) + 360.0, 360.0);
    }

    /**
     * @return The plane's height above home in meters, or its reported altitude without a home.
     */
    std::optional<double> HeightAboveHome() const {
        if (!lastFix)
            return std::nullopt;
        return lastFix->altitude - (home ? homeAltitude : 0.0f);
    }
};
} // namespace nav
