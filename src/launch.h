/* SPDX-License-Identifier: GPL-3.0-or-later
 * The hand-launch helper. Throwing a plane takes a hand, and the Steam Deck needs two, so one press of the launch
 * button counts down, spins the motor up to a set launch throttle and holds it there while the plane is thrown. As
 * soon as the trigger asks for at least as much throttle, the pilot has it back. The hold doesn't last forever: after
 * a few seconds it says "take the throttle" and eases the throttle down to wherever the trigger is, over a few more
 * seconds, so a pilot who forgets the trigger is never stuck at launch throttle. It can also add a little up elevator
 * from the spin-up until the pilot takes over, which helps a thrown plane climb away. Pressing the button again or
 * disarming stops it at any time. Nothing happens unless the throttle is armed.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <vector>

class LaunchAssist {
  public:
    using Clock = std::chrono::steady_clock;

    enum class Phase { Idle, Countdown, SpinUp, Hold, Release };

    enum class Event {
        NeedsArm, //!< The button was pressed while disarmed: nothing happens.
        Count, //!< One second of the countdown went by; CountValue() says which number.
        Go, //!< The motor spins up: throw now.
        Cancelled, //!< The button was pressed again.
        HandedOver, //!< The trigger caught up with the launch throttle and has the throttle back.
        Stopped, //!< Disarmed while launching.
        TimeUp, //!< The hold time ran out: the throttle now eases down to the trigger.
    };

    static constexpr std::chrono::milliseconds SpinUpTime{600};
    static constexpr std::chrono::milliseconds ReleaseTime{3000}; //!< From launch throttle down to nothing.
    static constexpr std::chrono::milliseconds ElevatorFadeTime{1000}; //!< The up elevator goes away this gently.

    /**
     * @param countdownSeconds 0 starts the motor at once.
     * @param holdSeconds How long the launch throttle is held from the spin-up, before it eases down.
     * @param elevatorPercent Up elevator added during the launch, as a share of full travel (0 for none).
     */
    void Configure(int throttlePercent, int countdownSeconds, int holdSeconds = 5, int elevatorPercent = 0) {
        throttle = std::clamp(throttlePercent, 20, 100) / 100.0f;
        countdown = std::clamp(countdownSeconds, 0, 5);
        hold = std::chrono::seconds{std::clamp(holdSeconds, 2, 15)};
        elevator = std::clamp(elevatorPercent, 0, 30) / 100.0f;
    }

    Phase GetPhase() const {
        return phase;
    }

    bool Active() const {
        return phase != Phase::Idle;
    }

    /**
     * @return Whether the motor is being held up for the throw (spinning up or holding, not counting down or easing off).
     */
    bool Holding() const {
        return phase == Phase::SpinUp || phase == Phase::Hold;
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
     * @return Whole seconds left of the hold (while spinning up or holding), for showing a countdown.
     */
    int HoldSecondsLeft(Clock::time_point now) const {
        if (!Holding())
            return 0;
        const auto left{std::chrono::duration_cast<std::chrono::milliseconds>(hold - (now - holdStart)).count()};
        return std::max(0, static_cast<int>((left + 999) / 1000));
    }

    /**
     * @brief The launch button: starts a launch, or cancels one that's under way.
     */
    std::vector<Event> Press(bool armed, Clock::time_point now) {
        std::vector<Event> events;
        if (phase != Phase::Idle) {
            phase = Phase::Idle;
            fadeFrom = 0.0f; // Cancelled with the plane in hand: no need to ease the elevator off.
            events.push_back(Event::Cancelled);
            return events;
        }
        if (!armed) {
            events.push_back(Event::NeedsArm);
            return events;
        }
        start = now;
        spinUpShare = 0.0f;
        releaseShare = 1.0f;
        fadeFrom = 0.0f;
        if (countdown > 0) {
            phase = Phase::Countdown;
            countValue = countdown;
            events.push_back(Event::Count);
        } else {
            phase = Phase::SpinUp;
            holdStart = now;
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
            fadeFrom = 0.0f;
            events.push_back(Event::Stopped);
            return events;
        }
        if (phase == Phase::Countdown) {
            const auto elapsed{now - start};
            const int secondsPassed{static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() / 1000)};
            if (secondsPassed >= countdown) {
                phase = Phase::SpinUp;
                start += std::chrono::seconds{countdown};
                holdStart = start;
                events.push_back(Event::Go);
            } else if (countdown - secondsPassed != countValue) {
                countValue = countdown - secondsPassed;
                events.push_back(Event::Count);
            }
        }
        if (phase == Phase::SpinUp && now - start >= SpinUpTime)
            phase = Phase::Hold;
        if (Holding() && now - holdStart >= hold) {
            phase = Phase::Release;
            releaseStart = now;
            events.push_back(Event::TimeUp);
        }
        spinUpShare = phase == Phase::SpinUp ? std::clamp(std::chrono::duration<float>(now - start) / std::chrono::duration<float>(SpinUpTime), 0.0f, 1.0f) : 1.0f;
        releaseShare = phase == Phase::Release ? std::clamp(1.0f - std::chrono::duration<float>(now - releaseStart) / std::chrono::duration<float>(ReleaseTime), 0.0f, 1.0f) : 1.0f;
        if (phase != Phase::Countdown) {
            // While holding, the trigger has to reach the launch throttle; while easing off, wherever the throttle is now.
            const float handOverAt{phase == Phase::Release ? Target() * releaseShare : Target()};
            if (triggerThrottle >= handOverAt - 0.02f || releaseShare <= 0.0f) {
                fadeFrom = ElevatorShare(now);
                fadeStart = now;
                phase = Phase::Idle;
                events.push_back(Event::HandedOver);
            }
        }
        return events;
    }

    /**
     * @return The least throttle to send now, from 0 to 1: 0 unless the launch is spinning up, holding or easing off.
     */
    float ThrottleFloor() const {
        if (phase == Phase::SpinUp)
            return Target() * spinUpShare;
        if (phase == Phase::Hold)
            return Target();
        if (phase == Phase::Release)
            return Target() * releaseShare;
        return 0.0f;
    }

    /**
     * @return The throttle to send: the trigger's, or the launch throttle while it's higher.
     */
    float Apply(float triggerThrottle) const {
        return std::max(triggerThrottle, ThrottleFloor());
    }

    /**
     * @return The up elevator to add now, as a share of full travel from the middle (0 to 0.3): full from the spin-up
     * on, easing away with the throttle when the hold runs out, and fading over a second after the hand-over.
     */
    float ElevatorShare(Clock::time_point now) const {
        if (elevator <= 0.0f)
            return 0.0f;
        if (Holding())
            return elevator;
        if (phase == Phase::Release)
            return elevator * releaseShare;
        if (phase == Phase::Idle && fadeFrom > 0.0f) {
            const float left{1.0f - std::chrono::duration<float>(now - fadeStart) / std::chrono::duration<float>(ElevatorFadeTime)};
            return fadeFrom * std::clamp(left, 0.0f, 1.0f);
        }
        return 0.0f;
    }

  private:
    float Target() const {
        return std::min(throttle, limit);
    }

    Phase phase{Phase::Idle};
    Clock::time_point start{}, holdStart{}, releaseStart{}, fadeStart{};
    float throttle{0.75f};
    float limit{1.0f};
    float spinUpShare{};
    float releaseShare{1.0f};
    float elevator{};
    float fadeFrom{}; //!< The up elevator when the launch ended, fading from there.
    std::chrono::seconds hold{5};
    int countdown{3};
    int countValue{};
};

/**
 * @return The pitch control from -1 to 1 with some up elevator added (a share of full travel), flipped when the axis is
 * reversed like a trim, so it always acts like pulling the stick back a little.
 */
inline float WithUpElevator(float output, float upShare, bool reversed) {
    const float offset{-upShare}; // Stick back (down) is nose up.
    return std::clamp(output + (reversed ? -offset : offset), -1.0f, 1.0f);
}
