/* SPDX-License-Identifier: GPL-3.0-or-later
 * Stick sensitivity: how far each control moves for a given stick or trigger position. Rate scales the full throw,
 * expo softens the middle of the stick (the usual RC curve, a blend of straight and cubed), the dead zone ignores small
 * movements around the middle and reverse flips the direction.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

/**
 * @brief The sensitivity of one stick axis, in percent.
 */
struct AxisSensitivity {
    int rate{100}; //!< How much of the full throw the stick reaches at its end, 20-100.
    int expo{}; //!< How much softer the middle of the stick is, 0-100.
    bool reverse{}; //!< Moves the control the other way.

    bool operator==(const AxisSensitivity&) const = default;
};

struct Sensitivity {
    static constexpr int MinRate{20}, MaxRate{100}, MaxExpo{100}, MaxDeadzone{20}, MinThrottleLimit{30};

    AxisSensitivity roll, pitch, yaw;
    int deadzone{6}; //!< The part of the stick travel ignored around the middle, in percent, 0-20.
    int throttleLimit{100}; //!< The throttle at a fully pulled trigger, in percent, 30-100.
    int throttleExpo{}; //!< How much finer the low end of the trigger is, 0-100.
    int lowRate{50}; //!< Low rates (a switch): the rate for roll, pitch and yaw while it's on, 20-100.
    int lowExpo{30}; //!< Low rates: the expo while it's on, 0-100.

    bool operator==(const Sensitivity&) const = default;

    /**
     * @brief Keeps every value in its range, for settings read from a file.
     */
    void Clamp() {
        for (AxisSensitivity* axis : {&roll, &pitch, &yaw}) {
            axis->rate = std::clamp(axis->rate, MinRate, MaxRate);
            axis->expo = std::clamp(axis->expo, 0, MaxExpo);
        }
        deadzone = std::clamp(deadzone, 0, MaxDeadzone);
        throttleLimit = std::clamp(throttleLimit, MinThrottleLimit, 100);
        throttleExpo = std::clamp(throttleExpo, 0, MaxExpo);
        lowRate = std::clamp(lowRate, MinRate, MaxRate);
        lowExpo = std::clamp(lowExpo, 0, MaxExpo);
    }

    /**
     * @return An axis's sensitivity as it applies now: with low rates on, the low rate and expo, keeping its reverse.
     */
    AxisSensitivity Effective(const AxisSensitivity& axis, bool lowRates) const {
        return lowRates ? AxisSensitivity{lowRate, lowExpo, axis.reverse} : axis;
    }
};

/**
 * @brief Ready-made sensitivities: the same rate and expo on roll, pitch and yaw. The throttle and dead zone are left
 * as they are.
 */
struct SensitivityPreset {
    const char* name;
    const char* description;
    int rate, expo;
};
inline constexpr std::array<SensitivityPreset, 3> SensitivityPresets{{
    {"Gentle", "60% rate, 40% expo: calm and forgiving, for first flights", 60, 40},
    {"Sport", "85% rate, 25% expo: lively, still soft around the middle", 85, 25},
    {"Full", "100% rate, no expo: the whole throw, straight (the default)", 100, 0},
}};

inline void ApplyPreset(Sensitivity& sensitivity, const SensitivityPreset& preset) {
    for (AxisSensitivity* axis : {&sensitivity.roll, &sensitivity.pitch, &sensitivity.yaw}) {
        axis->rate = preset.rate;
        axis->expo = preset.expo;
    }
}

/**
 * @return The preset that roll, pitch and yaw all match, or nullptr.
 */
inline const SensitivityPreset* MatchingPreset(const Sensitivity& sensitivity) {
    for (const SensitivityPreset& preset : SensitivityPresets) {
        bool all{true};
        for (const AxisSensitivity* axis : {&sensitivity.roll, &sensitivity.pitch, &sensitivity.yaw})
            all = all && axis->rate == preset.rate && axis->expo == preset.expo;
        if (all)
            return &preset;
    }
    return nullptr;
}

/**
 * @brief The stick position after the dead zone: 0 inside it, then rising from 0 so there's no jump at its edge.
 * @param input The stick from -1 to 1.
 */
inline float ApplyDeadzone(float input, int deadzonePercent) {
    const float deadzone{static_cast<float>(deadzonePercent) / 100.0f};
    const float magnitude{std::abs(input)};
    if (magnitude <= deadzone)
        return 0.0f;
    return std::copysign(std::min((magnitude - deadzone) / (1.0f - deadzone), 1.0f), input);
}

/**
 * @brief The RC expo curve: a blend of the straight line and its cube, so it still reaches the end at full stick.
 */
inline float ApplyExpo(float input, int expoPercent) {
    const float expo{static_cast<float>(expoPercent) / 100.0f};
    return (1.0f - expo) * input + expo * input * input * input;
}

/**
 * @return The control from -1 to 1 for a stick from -1 to 1.
 */
inline float StickOutput(float input, const AxisSensitivity& axis, int deadzonePercent) {
    float value{ApplyDeadzone(std::clamp(input, -1.0f, 1.0f), deadzonePercent)};
    if (axis.reverse)
        value = -value;
    return ApplyExpo(value, axis.expo) * static_cast<float>(axis.rate) / 100.0f;
}

/**
 * @return The throttle from 0 to 1 for a trigger from 0 to 1.
 */
inline float ThrottleOutput(float input, const Sensitivity& sensitivity) {
    return ApplyExpo(std::clamp(input, 0.0f, 1.0f), sensitivity.throttleExpo) * static_cast<float>(sensitivity.throttleLimit) / 100.0f;
}
