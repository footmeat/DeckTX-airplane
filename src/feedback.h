/* SPDX-License-Identifier: GPL-3.0-or-later
 * Turns rumble patterns into timed pulses for the controller's motors. The Steam Deck's haptics (and Xbox or
 * PlayStation controllers) take one pulse at a time, so a pattern like "three strong buzzes" is played out over a few
 * frames.
 */
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

#include "alerts.h"

class RumbleSequencer {
  public:
    using Clock = std::chrono::steady_clock;

    struct Pulse {
        uint16_t low, high; //!< Strength of the low and high frequency motors, 0-65535.
        uint32_t milliseconds;
        uint32_t gapAfter; //!< Quiet time before the next pulse.
    };

    /**
     * @brief Queues a pattern. A stronger pattern replaces whatever is waiting, a light tick never delays a warning.
     */
    void Play(alerts::Rumble pattern) {
        using alerts::Rumble;
        auto add{[&](uint16_t low, uint16_t high, uint32_t ms, uint32_t gap) { pending.push_back({low, high, ms, gap}); }};
        const bool strong{pattern == Rumble::Warning || pattern == Rumble::Critical};
        if (strong)
            pending.clear();
        else if (pending.size() > 6)
            return; // Trim ticks while holding: don't let them pile up.
        switch (pattern) {
            case Rumble::Tick:
                add(0, 26000, 22, 30);
                break;
            case Rumble::DoubleTick:
                add(0, 30000, 25, 70);
                add(0, 30000, 25, 40);
                break;
            case Rumble::Arm:
                add(32000, 32000, 120, 90);
                add(32000, 32000, 120, 60);
                break;
            case Rumble::Disarm:
                add(26000, 20000, 280, 60);
                break;
            case Rumble::Go:
                add(45000, 45000, 350, 60);
                break;
            case Rumble::Warning:
                add(50000, 50000, 380, 120);
                break;
            case Rumble::Critical:
                for (int i{}; i < 3; i++)
                    add(65535, 65535, 230, 150);
                break;
            case Rumble::None:
                break;
        }
    }

    /**
     * @return The pulse to start now, if one is due.
     */
    std::optional<Pulse> Next(Clock::time_point now) {
        if (pending.empty() || now < readyAt)
            return std::nullopt;
        Pulse pulse{pending.front()};
        pending.pop_front();
        readyAt = now + std::chrono::milliseconds{pulse.milliseconds + pulse.gapAfter};
        return pulse;
    }

    bool Idle() const {
        return pending.empty();
    }

  private:
    std::deque<Pulse> pending;
    Clock::time_point readyAt{};
};
