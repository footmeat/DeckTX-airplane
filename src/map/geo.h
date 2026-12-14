/* SPDX-License-Identifier: GPL-3.0-or-later
 * Web Mercator maths for map tiles: the standard scheme where zoom level z splits the world into 2^z by 2^z square
 * tiles of 256 pixels, x growing east and y growing south.
 */
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <compare>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "plane_tracker.h"

namespace map {
constexpr double TileSize{256.0};
constexpr double MaxLatitude{85.05112878}; //!< Web Mercator stops here, the map is square.

struct WorldPoint {
    double x{}, y{}; //!< Pixels from the north-west corner of the world at some zoom level.
};

struct TileId {
    int z{}, x{}, y{};
    auto operator<=>(const TileId&) const = default;
};

inline double WorldSize(double zoom) {
    return TileSize * std::exp2(zoom);
}

inline WorldPoint Project(nav::Position position, double zoom) {
    const double size{WorldSize(zoom)};
    const double latitude{std::clamp(position.latitude, -MaxLatitude, MaxLatitude)};
    const double sinLatitude{std::sin(nav::ToRadians(latitude))};
    return {
        (position.longitude + 180.0) / 360.0 * size,
        (0.5 - std::log((1.0 + sinLatitude) / (1.0 - sinLatitude)) / (4.0 * std::numbers::pi)) * size,
    };
}

inline nav::Position Unproject(WorldPoint point, double zoom) {
    const double size{WorldSize(zoom)};
    const double n{std::numbers::pi - 2.0 * std::numbers::pi * point.y / size};
    return {
        std::atan(std::sinh(n)) * 180.0 / std::numbers::pi,
        point.x / size * 360.0 - 180.0,
    };
}

/**
 * @return How many meters on the ground one map pixel covers.
 */
inline double MetersPerPixel(double latitude, double zoom) {
    return 2.0 * std::numbers::pi * nav::EarthRadiusMeters * std::cos(nav::ToRadians(latitude)) / WorldSize(zoom);
}

/**
 * @return The tiles at one zoom level that cover a circle around a position.
 */
inline std::vector<TileId> TilesAround(nav::Position center, double radiusMeters, int zoom) {
    const WorldPoint middle{Project(center, zoom)};
    const double radiusPixels{radiusMeters / MetersPerPixel(center.latitude, zoom)};
    const int last{(1 << zoom) - 1};
    const int x0{std::clamp(static_cast<int>(std::floor((middle.x - radiusPixels) / TileSize)), 0, last)};
    const int x1{std::clamp(static_cast<int>(std::floor((middle.x + radiusPixels) / TileSize)), 0, last)};
    const int y0{std::clamp(static_cast<int>(std::floor((middle.y - radiusPixels) / TileSize)), 0, last)};
    const int y1{std::clamp(static_cast<int>(std::floor((middle.y + radiusPixels) / TileSize)), 0, last)};
    std::vector<TileId> tiles;
    for (int y{y0}; y <= y1; y++)
        for (int x{x0}; x <= x1; x++)
            tiles.push_back({zoom, x, y});
    return tiles;
}

/**
 * @return A round distance in meters for a scale bar about maxMeters long or less, shown in feet or miles.
 */
inline double NiceScaleMeters(double maxMeters) {
    static constexpr double FeetSteps[]{10, 25, 50, 100, 250, 500, 1000, 2000};
    static constexpr double MileSteps[]{0.5, 1, 2, 5, 10, 20, 50, 100, 200, 500};
    double best{FeetSteps[0] / nav::MetersToFeet};
    for (double feet : FeetSteps)
        if (feet / nav::MetersToFeet <= maxMeters)
            best = feet / nav::MetersToFeet;
    for (double miles : MileSteps)
        if (miles * 1609.344 <= maxMeters)
            best = miles * 1609.344;
    return best;
}
/**
 * @return A label for a scale distance: feet below half a mile ("1000 ft"), miles from there ("1.5 mi").
 * @param inFeet Force feet, so every ring on the map uses the same unit.
 */
inline std::string FormatScale(double meters, bool inFeet) {
    const double feet{meters * nav::MetersToFeet};
    if (inFeet)
        return fmt::format("{:.0f} ft", std::round(feet / 10) * 10);
    const double miles{feet / 5280.0};
    if (std::abs(miles - std::round(miles)) < 0.05)
        return fmt::format("{:.0f} mi", std::round(miles));
    return fmt::format("{:.1f} mi", miles);
}

/**
 * @return If scale labels for this spacing read best in feet.
 */
inline bool ScaleInFeet(double spacingMeters) {
    return spacingMeters * nav::MetersToFeet < 2640.0 - 1.0;
}

/**
 * @brief Reads a latitude and longitude typed or pasted in the usual ways: "38.2098, -84.5588", "38.2098 N 84.5588 W",
 * 38°12'35.3"N 84°33'31.7"W, or a map link with "@38.2098,-84.5588" in it.
 * @return The position, or nothing if the text doesn't hold one.
 */
inline std::optional<nav::Position> ParseCoordinates(std::string_view text) {
    if (const size_t at{text.find('@')}; at != std::string_view::npos)
        text.remove_prefix(at + 1); // A map link: the position follows the '@'.

    struct Part {
        double value{};
        char hemisphere{}; //!< 'N', 'S', 'E' or 'W' when written.
    };
    std::vector<Part> parts;
    bool open{}; //!< If the last part can still take minutes or seconds.
    size_t i{};
    auto skipSpaces{[&] {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
            i++;
    }};
    while (i < text.size() && parts.size() < 3) {
        const char c{text[i]};
        const bool sign{(c == '-' || c == '+') && i + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[i + 1]))};
        if (!sign && !std::isdigit(static_cast<unsigned char>(c))) {
            if (c != ' ' && c != '\t' && c != '.')
                open = false; // A comma or anything else ends a coordinate.
            i++;
            continue;
        }
        const size_t start{i};
        if (sign)
            i++;
        while (i < text.size() && (std::isdigit(static_cast<unsigned char>(text[i])) || text[i] == '.'))
            i++;
        double value{};
        try {
            value = std::stod(std::string{text.substr(start, i - start)});
        } catch (...) {
            return std::nullopt;
        }
        // What follows the number: a degree, minute or second mark, then maybe a hemisphere letter.
        skipSpaces();
        enum class Unit { Degrees, Minutes, Seconds } unit{Unit::Degrees};
        if (text.substr(i).starts_with("\xc2\xb0") || text.substr(i).starts_with("\xc2\xba")) // ° or º
            i += 2;
        else if (text.substr(i).starts_with("\xe2\x80\xb2")) // ′
            unit = Unit::Minutes, i += 3;
        else if (text.substr(i).starts_with("\xe2\x80\xb3") || text.substr(i).starts_with("''")) // ″ or ''
            unit = Unit::Seconds, i += text[i] == '\'' ? 2 : 3;
        else if (i < text.size() && text[i] == '\'')
            unit = Unit::Minutes, i++;
        else if (i < text.size() && text[i] == '"')
            unit = Unit::Seconds, i++;

        if (unit == Unit::Degrees || !open || parts.empty()) {
            parts.push_back({value});
            open = true;
        } else {
            Part& part{parts.back()};
            const double add{unit == Unit::Minutes ? value / 60.0 : value / 3600.0};
            part.value += part.value < 0 || (part.value == 0 && std::signbit(part.value)) ? -add : add;
        }

        skipSpaces();
        if (i < text.size()) {
            const char letter{static_cast<char>(std::toupper(static_cast<unsigned char>(text[i])))};
            const bool alone{i + 1 >= text.size() || !std::isalpha(static_cast<unsigned char>(text[i + 1]))};
            if (alone && (letter == 'N' || letter == 'S' || letter == 'E' || letter == 'W')) {
                parts.back().hemisphere = letter;
                open = false;
                i++;
            }
        }
    }
    if (parts.size() < 2)
        return std::nullopt;

    Part first{parts[0]}, second{parts[1]};
    if (first.hemisphere == 'E' || first.hemisphere == 'W' || second.hemisphere == 'N' || second.hemisphere == 'S')
        std::swap(first, second); // Written longitude first.
    if (first.hemisphere == 'E' || first.hemisphere == 'W' || second.hemisphere == 'N' || second.hemisphere == 'S')
        return std::nullopt;
    nav::Position position{first.value, second.value};
    if (first.hemisphere == 'S')
        position.latitude = -std::abs(position.latitude);
    if (second.hemisphere == 'W')
        position.longitude = -std::abs(position.longitude);
    if (!std::isfinite(position.latitude) || !std::isfinite(position.longitude) || std::abs(position.latitude) > 90.0 || std::abs(position.longitude) > 180.0)
        return std::nullopt;
    return position;
}
} // namespace map
