/* SPDX-License-Identifier: GPL-3.0-or-later
 * The user's choices that stay between runs, kept in a small text file of "key value" lines.
 */
#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <utility>
#include <string>

#include "controls_mapping.h"
#include "sensitivity.h"
#include "trims.h"

struct Settings {
    bool showControlsOverlay{true}; //!< Sticks and switches over the FPV video.
    bool showInstruments{true}; //!< Horizon, heading and tapes over the FPV video.
    bool showMiniMap{true}; //!< A small round map in the corner of the FPV video.
    bool flipPitch{}; //!< For flight controllers that send nose-up pitch as positive (ArduPilot); INAV sends nose-down.
    bool flipRoll{};
    int mapLayer{}; //!< 0 satellite, 1 topographic, 2 radar (no map images).
    int mapZoom{15};
    double mapLatitude{}, mapLongitude{}; //!< Where the map was last looking, 0,0 when never opened.
    Sensitivity sensitivity; //!< How the sticks and trigger move the controls.
    mapping::ControlMapping mapping; //!< Which button or stick does what.
    Trims trims; //!< Roll, pitch and yaw trims, in steps.
    int launchThrottle{75}; //!< The hand-launch helper's throttle, in percent.
    int launchCountdown{3}; //!< Seconds counted down before the motor spins up, 0-5.
    int launchHold{5}; //!< Seconds the launch throttle is held from the spin-up before it eases down, 2-15.
    int launchElevator{}; //!< Up elevator during the launch, in percent of full travel, 0-30.
    bool checklistRequired{true}; //!< While connected, the pre-flight checklist comes before the first arm.
    bool voice{true}; //!< Spoken alerts.
    bool beeps{true}; //!< Beeps for trims and the launch countdown.
    bool rumble{true}; //!< Rumble alerts on the controller.
    int volume{80}; //!< Sound volume, in percent.
    int flightMinutes{6}; //!< The flight timer's limit, 0 for none: "one minute left" and "time to land".
    bool minuteCallouts{true}; //!< Say the flight time every minute.
    int batteryLowCell{350}, batteryCriticalCell{330}; //!< Battery warnings, in hundredths of a volt per cell.
    bool autoRecord{true}; //!< Record the FPV video while armed.
    int deckBatteryLow{20}, deckBatteryCritical{10}; //!< Warnings for the Steam Deck's own battery, in percent.
    bool setupDone{}; //!< The first-flight setup guide was finished (or put away).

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
            else if (key == "rollRate")
                file >> sensitivity.roll.rate;
            else if (key == "rollExpo")
                file >> sensitivity.roll.expo;
            else if (key == "rollReverse")
                file >> sensitivity.roll.reverse;
            else if (key == "pitchRate")
                file >> sensitivity.pitch.rate;
            else if (key == "pitchExpo")
                file >> sensitivity.pitch.expo;
            else if (key == "pitchReverse")
                file >> sensitivity.pitch.reverse;
            else if (key == "yawRate")
                file >> sensitivity.yaw.rate;
            else if (key == "yawExpo")
                file >> sensitivity.yaw.expo;
            else if (key == "yawReverse")
                file >> sensitivity.yaw.reverse;
            else if (key == "stickDeadzone")
                file >> sensitivity.deadzone;
            else if (key == "throttleLimit")
                file >> sensitivity.throttleLimit;
            else if (key == "throttleExpo")
                file >> sensitivity.throttleExpo;
            else if (key == "lowRate")
                file >> sensitivity.lowRate;
            else if (key == "lowExpo")
                file >> sensitivity.lowExpo;
            else if (key == "trimRoll")
                file >> trims.roll;
            else if (key == "trimPitch")
                file >> trims.pitch;
            else if (key == "trimYaw")
                file >> trims.yaw;
            else if (key == "launchThrottle")
                file >> launchThrottle;
            else if (key == "launchCountdown")
                file >> launchCountdown;
            else if (key == "checklistRequired")
                file >> checklistRequired;
            else if (key == "voice")
                file >> voice;
            else if (key == "beeps")
                file >> beeps;
            else if (key == "rumble")
                file >> rumble;
            else if (key == "volume")
                file >> volume;
            else if (key == "flightMinutes")
                file >> flightMinutes;
            else if (key == "minuteCallouts")
                file >> minuteCallouts;
            else if (key == "batteryLowCell")
                file >> batteryLowCell;
            else if (key == "batteryCriticalCell")
                file >> batteryCriticalCell;
            else if (key == "autoRecord")
                file >> autoRecord;
            else if (key == "launchHold")
                file >> launchHold;
            else if (key == "launchElevator")
                file >> launchElevator;
            else if (key == "deckBatteryLow")
                file >> deckBatteryLow;
            else if (key == "deckBatteryCritical")
                file >> deckBatteryCritical;
            else if (key == "setupDone")
                file >> setupDone;
            else if (key.starts_with("bind")) {
                // bind<Function> <type> <index> <inverted> <hold>
                int type{}, index{};
                bool inverted{}, hold{};
                file >> type >> index >> inverted >> hold;
                for (size_t i{}; i < mapping::Functions.size(); i++)
                    if (key.substr(4) == mapping::Functions[i].key && type >= 0 && type <= 2) {
                        mapping.bindings[i] = {static_cast<mapping::Binding::Type>(type), index, inverted};
                        mapping.hold[i] = hold;
                    }
            }
            else
                file.ignore(1024, '\n'); // A setting from a newer version.
            if (!file)
                break;
        }
        if (mapLayer < 0 || mapLayer > 2)
            mapLayer = 0;
        if (mapZoom < 3 || mapZoom > 19)
            mapZoom = 15;
        sensitivity.Clamp();
        mapping.Validate();
        ClampHelpers();
    }

    /**
     * @brief Keeps the flying helpers' settings in range.
     */
    void ClampHelpers() {
        trims.Clamp();
        launchThrottle = std::clamp(launchThrottle, 30, 100);
        launchCountdown = std::clamp(launchCountdown, 0, 5);
        launchHold = std::clamp(launchHold, 2, 15);
        launchElevator = std::clamp(launchElevator, 0, 30);
        deckBatteryLow = std::clamp(deckBatteryLow, 10, 50);
        deckBatteryCritical = std::clamp(deckBatteryCritical, 5, deckBatteryLow - 5);
        volume = std::clamp(volume, 0, 100);
        flightMinutes = std::clamp(flightMinutes, 0, 30);
        batteryLowCell = std::clamp(batteryLowCell, 320, 380);
        batteryCriticalCell = std::clamp(batteryCriticalCell, 300, batteryLowCell - 5);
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
            for (const auto& [name, axis] : {std::pair{"roll", &sensitivity.roll}, std::pair{"pitch", &sensitivity.pitch}, std::pair{"yaw", &sensitivity.yaw}})
                file << name << "Rate " << axis->rate << "\n" << name << "Expo " << axis->expo << "\n" << name << "Reverse " << axis->reverse << "\n";
            file << "stickDeadzone " << sensitivity.deadzone << "\nthrottleLimit " << sensitivity.throttleLimit << "\nthrottleExpo " << sensitivity.throttleExpo << "\n";
            file << "lowRate " << sensitivity.lowRate << "\nlowExpo " << sensitivity.lowExpo << "\n";
            file << "trimRoll " << trims.roll << "\ntrimPitch " << trims.pitch << "\ntrimYaw " << trims.yaw << "\n";
            file << "launchThrottle " << launchThrottle << "\nlaunchCountdown " << launchCountdown << "\nchecklistRequired " << checklistRequired << "\n";
            file << "voice " << voice << "\nbeeps " << beeps << "\nrumble " << rumble << "\nvolume " << volume << "\n";
            file << "flightMinutes " << flightMinutes << "\nminuteCallouts " << minuteCallouts << "\n";
            file << "batteryLowCell " << batteryLowCell << "\nbatteryCriticalCell " << batteryCriticalCell << "\nautoRecord " << autoRecord << "\n";
            file << "launchHold " << launchHold << "\nlaunchElevator " << launchElevator << "\ndeckBatteryLow " << deckBatteryLow << "\ndeckBatteryCritical " << deckBatteryCritical << "\nsetupDone " << setupDone << "\n";
            for (size_t i{}; i < mapping::Functions.size(); i++)
                file << "bind" << mapping::Functions[i].key << " " << static_cast<int>(mapping.bindings[i].type) << " " << mapping.bindings[i].index << " " << mapping.bindings[i].inverted << " " << mapping.hold[i] << "\n";
            if (!file)
                return;
        }
        std::filesystem::rename(temporary, path, ignored);
    }
};
