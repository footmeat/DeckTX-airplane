/* SPDX-License-Identifier: GPL-3.0-or-later
 * Trims: small offsets on roll, pitch and yaw that keep the plane flying straight with the sticks let go, nudged a
 * step at a time from the D-pad like the trim switches on a radio. They are added after the sensitivity settings, so
 * switching rates doesn't change them, and they follow each axis's reverse setting so a "right" trim always acts
 * like a little right stick.
 */
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>

enum class TrimAxis : int { Roll, Pitch, Yaw };

struct Trims {
    static constexpr int MaxSteps{25}; //!< Steps each way from the middle.
    static constexpr float StepSize{0.01f}; //!< One step, as a share of the control's travel from the middle (about 5 µs).

    int roll{}, pitch{}, yaw{};

    bool operator==(const Trims&) const = default;

    int& operator[](TrimAxis axis) {
        return axis == TrimAxis::Roll ? roll : axis == TrimAxis::Pitch ? pitch : yaw;
    }
    int operator[](TrimAxis axis) const {
        return axis == TrimAxis::Roll ? roll : axis == TrimAxis::Pitch ? pitch : yaw;
    }

    void Clamp() {
        for (int* value : {&roll, &pitch, &yaw})
            *value = std::clamp(*value, -MaxSteps, MaxSteps);
    }

    bool Centered() const {
        return roll == 0 && pitch == 0 && yaw == 0;
    }

    /**
     * @brief Moves one trim by a number of steps, stopping at the ends.
     * @return The trim after the move.
     */
    int Nudge(TrimAxis axis, int steps) {
        int& value{(*this)[axis]};
        value = std::clamp(value + steps, -MaxSteps, MaxSteps);
        return value;
    }
};

/**
 * @return The control from -1 to 1 with a trim added, flipped when the axis is reversed.
 */
inline float ApplyTrim(float output, int trimSteps, bool reversed) {
    const float offset{static_cast<float>(trimSteps) * Trims::StepSize};
    return std::clamp(output + (reversed ? -offset : offset), -1.0f, 1.0f);
}

/**
 * @brief Turns holding a trim button into steps: one when pressed, then after a short pause a steady stream while it
 * stays held, like a radio's trim switch.
 */
class TrimRepeat {
  public:
    static constexpr std::chrono::milliseconds FirstDelay{450}, Interval{110};

    /**
     * @return How many steps to take now (usually 0 or 1).
     */
    int Update(bool held, std::chrono::steady_clock::time_point now) {
        if (!held) {
            nextStep.reset();
            return 0;
        }
        if (!nextStep) {
            nextStep = now + FirstDelay;
            return 1;
        }
        int steps{};
        while (now >= *nextStep && steps < 4) {
            steps++;
            *nextStep += Interval;
        }
        return steps;
    }

  private:
    std::optional<std::chrono::steady_clock::time_point> nextStep;
};
