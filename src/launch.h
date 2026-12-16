/* SPDX-License-Identifier: GPL-3.0-or-later
 * The hand-launch helper. Throwing a plane takes a hand, and the Steam Deck needs two, so one press of the launch
 * button counts down, spins the motor up to a set launch throttle and holds it there while the plane is thrown. As
 * soon as the trigger asks for at least as much throttle, the pilot has it back; pressing the button again or
 * disarming stops it at any time. Nothing happens unless the throttle is armed.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <vector>

class LaunchAssist {
  public:
    using Clock = std::chrono::steady_clock;

    enum class Phase { Idle, Countdown, SpinUp, Hold };

    enum class Event {
        NeedsArm, //!< The button was pressed while disarmed: nothing happens.
        Count, //!< One second of the countdown went by; CountValue() says which number.
        Go, //!< The motor spins up: throw now.
        Cancelled, //!< The button was pressed again.
        HandedOver, //!< The trigger caught up with the launch throttle and has the throttle back.
        Stopped, //!< Disarmed while launching.
    };

    static constexpr std::chrono::milliseconds SpinUpTime{600};

    /**
     * @param countdownSeconds 0 starts the motor at once.
     */
    void Configure(int throttlePercent, int countdownSeconds) {
        throttle = std::clamp(throttlePercent, 20, 100) / 100.0f;
        countdown = std::clamp(countdownSeconds, 0, 5);
    }

    Phase GetPhase() const {
        return phase;
    }

    bool Active() const {
        return phase != Phase::Idle;
    }

    /**
     * @return The number being counted (3, 2, 1) during the countdown.
     */
    int CountValue() const {
        return countValue;
    }

    /**
     * @return The throttle the launch holds, from 0 to 1.
     */
    float LaunchThrottle() const {
        return throttle;
    }

    /**
     * @brief The launch button: starts a launch, or cancels one that's under way.
     */
    std::vector<Event> Press(bool armed, Clock::time_point now) {
        std::vector<Event> events;
        if (phase != Phase::Idle) {
            phase = Phase::Idle;
            events.push_back(Event::Cancelled);
            return events;
        }
        if (!armed) {
            events.push_back(Event::NeedsArm);
            return events;
        }
        start = now;
        spinUpShare = 0.0f;
        if (countdown > 0) {
            phase = Phase::Countdown;
            countValue = countdown;
            events.push_back(Event::Count);
        } else {
            phase = Phase::SpinUp;
            events.push_back(Event::Go);
        }
        return events;
    }

    /**
     * @brief Moves the launch along; call every frame.
     * @param triggerThrottle The throttle the trigger asks for, from 0 to 1, after the sensitivity settings.
     * @param throttleLimit The highest throttle allowed, from 0 to 1.
     */
    std::vector<Event> Update(bool armed, float triggerThrottle, float throttleLimit, Clock::time_point now) {
        std::vector<Event> events;
        limit = throttleLimit;
        if (phase == Phase::Idle)
            return events;
        if (!armed) {
            phase = Phase::Idle;
            events.push_back(Event::Stopped);
            return events;
        }
        if (phase == Phase::Countdown) {
            const auto elapsed{now - start};
            const int secondsPassed{static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() / 1000)};
            if (secondsPassed >= countdown) {
                phase = Phase::SpinUp;
                start += std::chrono::seconds{countdown};
                events.push_back(Event::Go);
            } else if (countdown - secondsPassed != countValue) {
                countValue = countdown - secondsPassed;
                events.push_back(Event::Count);
            }
        }
        if (phase == Phase::SpinUp && now - start >= SpinUpTime)
            phase = Phase::Hold;
        if ((phase == Phase::SpinUp || phase == Phase::Hold) && triggerThrottle >= Target() - 0.02f) {
            phase = Phase::Idle;
            events.push_back(Event::HandedOver);
        }
        spinUpShare = phase == Phase::SpinUp ? std::clamp(std::chrono::duration<float>(now - start) / std::chrono::duration<float>(SpinUpTime), 0.0f, 1.0f) : 1.0f;
        return events;
    }

    /**
     * @return The least throttle to send now, from 0 to 1: 0 unless the launch is spinning up or holding.
     */
    float ThrottleFloor() const {
        if (phase == Phase::SpinUp)
            return Target() * spinUpShare;
        if (phase == Phase::Hold)
            return Target();
        return 0.0f;
    }

    /**
     * @return The throttle to send: the trigger's, or the launch throttle while it's higher.
     */
    float Apply(float triggerThrottle) const {
        return std::max(triggerThrottle, ThrottleFloor());
    }

  private:
    float Target() const {
        return std::min(throttle, limit);
    }

    Phase phase{Phase::Idle};
    Clock::time_point start{};
    float throttle{0.75f};
    float limit{1.0f};
    float spinUpShare{};
    int countdown{3};
    int countValue{};
};
