/* SPDX-License-Identifier: GPL-3.0-or-later
 * The user's choices that stay between runs, kept in a small text file of "key value" lines.
 */
#pragma once

#include <filesystem>
#include <fstream>
#include <string>

struct Settings {
    bool showControlsOverlay{true}; //!< Sticks and switches over the FPV video.
    bool showInstruments{true}; //!< Horizon, heading and tapes over the FPV video.
    bool showMiniMap{true}; //!< A small round map in the corner of the FPV video.
    bool flipPitch{}; //!< For flight controllers that send nose-up pitch as positive (ArduPilot); INAV sends nose-down.
    bool flipRoll{};
    int mapLayer{}; //!< 0 satellite, 1 topographic, 2 radar (no map images).
    int mapZoom{15};
    double mapLatitude{}, mapLongitude{}; //!< Where the map was last looking, 0,0 when never opened.

    bool operator==(const Settings&) const = default;

    void Load(const std::filesystem::path& path) {
        std::ifstream file{path};
        std::string key;
        while (file >> key) {
            if (key == "showControlsOverlay")
                file >> showControlsOverlay;
            else if (key == "showInstruments")
                file >> showInstruments;
            else if (key == "showMiniMap")
                file >> showMiniMap;
            else if (key == "flipPitch")
                file >> flipPitch;
            else if (key == "flipRoll")
                file >> flipRoll;
            else if (key == "mapLayer")
                file >> mapLayer;
            else if (key == "mapZoom")
                file >> mapZoom;
            else if (key == "mapLatitude")
                file >> mapLatitude;
            else if (key == "mapLongitude")
                file >> mapLongitude;
            else
                file.ignore(1024, '\n'); // A setting from a newer version.
            if (!file)
                break;
        }
        if (mapLayer < 0 || mapLayer > 2)
            mapLayer = 0;
        if (mapZoom < 3 || mapZoom > 19)
            mapZoom = 15;
    }

    void Save(const std::filesystem::path& path) const {
        if (path.empty())
            return;
        std::error_code ignored;
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::filesystem::path temporary{path};
        temporary += ".tmp";
        {
            std::ofstream file{temporary, std::ios::trunc};
            file.precision(10);
            file << "showControlsOverlay " << showControlsOverlay << "\nshowInstruments " << showInstruments << "\nshowMiniMap " << showMiniMap << "\nflipPitch " << flipPitch
                 << "\nflipRoll " << flipRoll << "\nmapLayer " << mapLayer << "\nmapZoom " << mapZoom << "\nmapLatitude " << mapLatitude
                 << "\nmapLongitude " << mapLongitude << "\n";
            if (!file)
                return;
        }
        std::filesystem::rename(temporary, path, ignored);
    }
};
