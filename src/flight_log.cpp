/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "flight_log.h"

#include <algorithm>
#include <cmath>
#include <sstream>

#include <fmt/format.h>

namespace {

constexpr int RecentCount{8};
constexpr const char* LogbookHeader{"start_time,start_unix,armed_seconds,max_throttle_percent,start_volts,min_volts,end_volts,min_link_percent,signal_losses,log_file,video_file"};

std::string LocalTime(std::time_t time, const char* format) {
    std::tm* local{std::localtime(&time)};
    char text[64]{};
    if (local)
        std::strftime(text, sizeof(text), format, local);
    return text;
}

template <typename T>
std::string Optional(const std::optional<T>& value, const char* format) {
    return value ? fmt::format(fmt::runtime(format), *value) : std::string{};
}

std::vector<std::string> SplitCsv(const std::string& line) {
    std::vector<std::string> fields;
    std::stringstream stream{line};
    std::string field;
    while (std::getline(stream, field, ','))
        fields.push_back(field);
    if (!line.empty() && line.back() == ',')
        fields.emplace_back();
    return fields;
}

template <typename T>
std::optional<T> Parse(const std::string& text) {
    if (text.empty())
        return std::nullopt;
    try {
        if constexpr (std::is_same_v<T, int>)
            return std::stoi(text);
        else if constexpr (std::is_same_v<T, float>)
            return std::stof(text);
        else
            return static_cast<T>(std::stod(text));
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace

FlightLog::FlightLog(std::filesystem::path folder)
    : folder{std::move(folder)} {
    LoadLogbook();
}

FlightLog::~FlightLog() {
    Finish();
}

double FlightLog::ArmedSeconds() const {
    if (!flight)
        return lastFlightSeconds;
    double seconds{flight->armedBefore};
    if (flight->armedSince)
        seconds += std::chrono::duration<double>(flight->lastUpdate - *flight->armedSince).count();
    return seconds;
}

void FlightLog::SetVideoFile(const std::string& name) {
    if (flight && flight->entry.videoFile.empty())
        flight->entry.videoFile = name;
}

void FlightLog::Begin(const Sample& sample, Clock::time_point now) {
    Flight& started{flight.emplace()};
    started.start = now;
    started.lastUpdate = now;
    started.entry.start = std::time(nullptr);
    std::error_code error;
    std::filesystem::create_directories(folder / "flights", error);
    started.csvPath = folder / "flights" / fmt::format("flight {}.csv", LocalTime(started.entry.start, "%Y-%m-%d %H-%M-%S"));
    started.csv.open(started.csvPath, std::ios::trunc);
    if (started.csv)
        started.csv << "time_s,armed,throttle_pct,roll_pct,pitch_pct,yaw_pct,link_quality_pct,rssi_dbm,battery_v,low_rates,launch,latitude,longitude,altitude_m,speed_kmh,satellites,video,recording\n";
    started.lastRow = now - std::chrono::seconds{1};
    (void)sample;
}

std::optional<FlightLog::Entry> FlightLog::Update(const Sample& sample, Clock::time_point now) {
    if (!flight) {
        if (!sample.armed)
            return std::nullopt;
        Begin(sample, now);
    }
    Flight& current{*flight};
    current.lastUpdate = now;

    if (sample.armed) {
        if (!current.armedSince)
            current.armedSince = now;
        current.disarmedSince.reset();
    } else {
        if (current.armedSince) {
            current.armedBefore += std::chrono::duration<double>(now - *current.armedSince).count();
            current.armedSince.reset();
        }
        if (!current.disarmedSince)
            current.disarmedSince = now;
    }

    current.maxThrottle = std::max(current.maxThrottle, sample.armed ? sample.throttle : 0.0f);
    Entry& entry{current.entry};
    if (sample.batteryVolts) {
        if (!entry.startVolts)
            entry.startVolts = sample.batteryVolts;
        entry.minVolts = entry.minVolts ? std::min(*entry.minVolts, *sample.batteryVolts) : *sample.batteryVolts;
        entry.endVolts = sample.batteryVolts;
    }
    const bool linked{sample.linkQuality && *sample.linkQuality > 0};
    if (sample.linkQuality)
        entry.minLinkQuality = entry.minLinkQuality ? std::min(*entry.minLinkQuality, *sample.linkQuality) : *sample.linkQuality;
    if (!linked && !current.linkLost && sample.armed)
        entry.signalLosses++;
    current.linkLost = !linked;

    if (current.csv && now - current.lastRow >= std::chrono::milliseconds{100}) {
        current.lastRow = now;
        auto percent{[](float value) { return static_cast<int>(std::lround(value * 100.0f)); }};
        current.csv << fmt::format("{:.2f},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\n", std::chrono::duration<double>(now - current.start).count(), static_cast<int>(sample.armed),
            percent(sample.throttle), percent(sample.roll), percent(sample.pitch), percent(sample.yaw), Optional(sample.linkQuality, "{}"), Optional(sample.rssiDbm, "{}"),
            Optional(sample.batteryVolts, "{:.2f}"), static_cast<int>(sample.lowRates), static_cast<int>(sample.launching), Optional(sample.latitude, "{:.7f}"),
            Optional(sample.longitude, "{:.7f}"), Optional(sample.altitude, "{:.1f}"), Optional(sample.speedKmh, "{:.1f}"), Optional(sample.satellites, "{}"),
            static_cast<int>(sample.videoOk), static_cast<int>(sample.recording));
        if (now - current.lastFlush >= std::chrono::seconds{1}) {
            current.lastFlush = now;
            current.csv.flush();
        }
    }

    if (current.disarmedSince && now - *current.disarmedSince >= EndAfterDisarmed)
        return End(now);
    return std::nullopt;
}

std::optional<FlightLog::Entry> FlightLog::Finish() {
    if (!flight)
        return std::nullopt;
    return End(Clock::now());
}

std::optional<FlightLog::Entry> FlightLog::End(Clock::time_point now) {
    Flight& current{*flight};
    if (current.armedSince)
        current.armedBefore += std::chrono::duration<double>(now - *current.armedSince).count();
    current.entry.armedSeconds = current.armedBefore;
    current.entry.maxThrottlePercent = static_cast<int>(std::lround(current.maxThrottle * 100.0f));
    current.csv.close();
    lastFlightSeconds = current.armedBefore;

    std::optional<Entry> kept;
    if (current.armedBefore >= MinArmedSeconds && current.maxThrottle >= MinMaxThrottle) {
        current.entry.logFile = current.csvPath.filename().string();
        AppendToLogbook(current.entry);
        recent.push_front(current.entry);
        while (recent.size() > RecentCount)
            recent.pop_back();
        totalFlights++;
        totalSeconds += current.armedBefore;
        kept = current.entry;
    } else {
        std::error_code ignored;
        std::filesystem::remove(current.csvPath, ignored); // A bench test, not a flight.
    }
    flight.reset();
    return kept;
}

void FlightLog::AppendToLogbook(const Entry& entry) {
    std::error_code ignored;
    std::filesystem::create_directories(folder, ignored);
    const std::filesystem::path path{folder / "logbook.csv"};
    const bool fresh{!std::filesystem::exists(path)};
    std::ofstream file{path, std::ios::app};
    if (!file)
        return;
    if (fresh)
        file << LogbookHeader << "\n";
    file << fmt::format("{},{},{:.1f},{},{},{},{},{},{},{},{}\n", LocalTime(entry.start, "%Y-%m-%d %H:%M:%S"), static_cast<long long>(entry.start), entry.armedSeconds,
        entry.maxThrottlePercent, Optional(entry.startVolts, "{:.2f}"), Optional(entry.minVolts, "{:.2f}"), Optional(entry.endVolts, "{:.2f}"), Optional(entry.minLinkQuality, "{}"),
        entry.signalLosses, entry.logFile, entry.videoFile);
}

void FlightLog::LoadLogbook() {
    std::ifstream file{folder / "logbook.csv"};
    std::string line;
    std::vector<Entry> all;
    while (std::getline(file, line)) {
        if (line.empty() || line.starts_with("start_time"))
            continue;
        const std::vector<std::string> fields{SplitCsv(line)};
        if (fields.size() < 9)
            continue;
        Entry entry;
        entry.start = static_cast<std::time_t>(Parse<double>(fields[1]).value_or(0));
        entry.armedSeconds = Parse<double>(fields[2]).value_or(0);
        entry.maxThrottlePercent = Parse<int>(fields[3]).value_or(0);
        entry.startVolts = Parse<float>(fields[4]);
        entry.minVolts = Parse<float>(fields[5]);
        entry.endVolts = Parse<float>(fields[6]);
        entry.minLinkQuality = Parse<int>(fields[7]);
        entry.signalLosses = Parse<int>(fields[8]).value_or(0);
        if (fields.size() > 9)
            entry.logFile = fields[9];
        if (fields.size() > 10)
            entry.videoFile = fields[10];
        all.push_back(entry);
    }
    totalFlights = static_cast<int>(all.size());
    totalSeconds = 0;
    for (const Entry& entry : all)
        totalSeconds += entry.armedSeconds;
    for (auto it{all.rbegin()}; it != all.rend() && recent.size() < RecentCount; ++it)
        recent.push_back(*it);
}
