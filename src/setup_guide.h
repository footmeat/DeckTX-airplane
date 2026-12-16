/* SPDX-License-Identifier: GPL-3.0-or-later
 * The first-flight setup guide: the steps from a box of parts to a plane that's safe to fly, each with a live check
 * where DeckTX can see the answer (controller found, module connected, receiver linked) and a tick where only the
 * pilot can (which way a control surface moves). Its failsafe test stops sending the controls for a few seconds,
 * like flying out of range, so the pilot can see the receiver stop the motor before it matters.
 */
#pragma once

#include <array>
#include <chrono>
#include <optional>

class SetupGuide {
  public:
    using Clock = std::chrono::steady_clock;

    enum class Step { Controller, Module, Bind, Directions, Failsafe, Motor, Ready, Count };
    static constexpr int StepCount{static_cast<int>(Step::Count)};

    /**
     * @brief The things the pilot ticks off, because only they can see them.
     */
    enum class Tick { AileronDirection, ElevatorDirection, RudderDirection, MotorStoppedOnFailsafe, MotorSmooth, MotorDirection, Count };
    static constexpr int TickCount{static_cast<int>(Tick::Count)};

    static constexpr std::chrono::seconds CutTime{5}; //!< How long the failsafe test stops sending.
    static constexpr std::chrono::seconds DropGrace{2}; //!< A lost link can take this long after the cut to show.
    static constexpr std::chrono::seconds BackTime{10}; //!< How long to wait after the cut for the link to come back.

    struct Live {
        bool controller{};
        bool connected{};
        bool linked{}; //!< The receiver answers (link quality above 0).
    };

    Step current{Step::Controller};
    std::array<bool, TickCount> ticks{};

    bool& operator[](Tick tick) {
        return ticks[static_cast<size_t>(tick)];
    }
    bool operator[](Tick tick) const {
        return ticks[static_cast<size_t>(tick)];
    }

    void Next() {
        if (current != Step::Ready)
            current = static_cast<Step>(static_cast<int>(current) + 1);
    }
    void Back() {
        if (current != Step::Controller)
            current = static_cast<Step>(static_cast<int>(current) - 1);
    }

    /**
     * @brief Starts the failsafe test: the controls stop going out for a few seconds. Needs a live link.
     * @return False if there's no link to test.
     */
    bool StartFailsafeTest(const Live& live, Clock::time_point now) {
        if (!live.connected || !live.linked || Cutting(now))
            return false;
        cutStart = now;
        sawDrop = sawBack = false;
        (*this)[Tick::MotorStoppedOnFailsafe] = false;
        return true;
    }

    /**
     * @return Whether the controls are being held back for the failsafe test right now.
     */
    bool Cutting(Clock::time_point now) const {
        return cutStart && now - *cutStart < CutTime;
    }

    /**
     * @return Whole seconds left of the cut, while cutting.
     */
    int CutSecondsLeft(Clock::time_point now) const {
        if (!Cutting(now))
            return 0;
        const auto left{std::chrono::duration_cast<std::chrono::milliseconds>(CutTime - (now - *cutStart)).count()};
        return static_cast<int>((left + 999) / 1000);
    }

    /**
     * @brief Watches the link during and after the failsafe test; call every frame.
     */
    void Update(const Live& live, Clock::time_point now) {
        if (!cutStart)
            return;
        if (!live.connected) {
            cutStart.reset(); // The module went: the test is off.
            return;
        }
        const auto since{now - *cutStart};
        if (!live.linked && !sawBack && since < CutTime + DropGrace)
            sawDrop = true; // The telemetry takes a moment to say the link is gone.
        else if (!Cutting(now) && sawDrop && !sawBack && live.linked && since < CutTime + BackTime)
            sawBack = true;
    }

    bool TestStarted() const {
        return cutStart.has_value();
    }
    bool SawDrop() const {
        return sawDrop;
    }
    bool SawBack() const {
        return sawBack;
    }

    /**
     * @return Whether the test ran but the link never dropped (the receiver wasn't really listening to DeckTX), or
     * didn't come back afterwards.
     */
    bool TestFailed(Clock::time_point now) const {
        if (!cutStart || Cutting(now))
            return false;
        const auto since{now - *cutStart};
        return (!sawDrop && since >= CutTime + DropGrace) || (!sawBack && since >= CutTime + BackTime);
    }

    /**
     * @return Whether a step is done: its live check passes and its ticks are ticked.
     */
    bool Done(Step step, const Live& live) const {
        switch (step) {
            case Step::Controller:
                return live.controller;
            case Step::Module:
                return live.connected;
            case Step::Bind:
                return live.connected && live.linked;
            case Step::Directions:
                return (*this)[Tick::AileronDirection] && (*this)[Tick::ElevatorDirection] && (*this)[Tick::RudderDirection];
            case Step::Failsafe:
                return sawDrop && sawBack && (*this)[Tick::MotorStoppedOnFailsafe];
            case Step::Motor:
                return (*this)[Tick::MotorSmooth] && (*this)[Tick::MotorDirection];
            default:
                return false;
        }
    }

    /**
     * @return How many of the steps before Ready are done.
     */
    int DoneCount(const Live& live) const {
        int done{};
        for (int i{}; i < static_cast<int>(Step::Ready); i++)
            done += Done(static_cast<Step>(i), live);
        return done;
    }

  private:
    std::optional<Clock::time_point> cutStart;
    bool sawDrop{}, sawBack{};
};
