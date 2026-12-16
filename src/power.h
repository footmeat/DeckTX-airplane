/* SPDX-License-Identifier: GPL-3.0-or-later
 * The battery of the computer DeckTX runs on: the Steam Deck's own, or a laptop's. If it goes flat mid-flight the
 * transmitter goes with it, so it's watched like the plane's. Read from SDL every couple of seconds on a thread of its
 * own: on Linux SDL asks UPower over D-Bus first, and a slow answer mustn't hold up the controls.
 */
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

class PowerMonitor {
  public:
    struct Reading {
        bool battery{}; //!< Running on a battery (not charging and not on a desktop).
        bool charging{}; //!< Plugged in (charging or full).
        std::optional<int> percent; //!< Charge left, when known.
        std::optional<int> secondsLeft; //!< Time left on battery, when the system can tell.
    };

    static constexpr std::chrono::seconds Interval{2};

    PowerMonitor() : steamDeck{DetectSteamDeck()}, reader{[this](std::stop_token stop) { Read(stop); }} {}

    ~PowerMonitor() {
        Stop();
    }

    /**
     * @brief Stops reading; done before SDL shuts down, as the reader calls into it.
     */
    void Stop() {
        reader.request_stop();
        if (reader.joinable())
            reader.join();
    }

    PowerMonitor(const PowerMonitor&) = delete;
    PowerMonitor& operator=(const PowerMonitor&) = delete;

    /**
     * @brief Takes the latest reading from the reader thread; call every frame.
     */
    void Update(std::chrono::steady_clock::time_point) {
        if (testReading) {
            reading = *testReading;
            return;
        }
        std::scoped_lock lock{mutex};
        reading = latest;
    }

    const Reading& Get() const {
        return reading;
    }

    /**
     * @return Whether this is a Steam Deck (said as "Deck"), rather than some other computer.
     */
    bool SteamDeck() const {
        return steamDeck;
    }

    /**
     * @return A short name for the device: "Deck" or "PC".
     */
    const char* DeviceName() const {
        return steamDeck ? "Deck" : "PC";
    }

    std::optional<Reading> testReading; //!< Used instead of the real battery, for tests.

  private:
    void Read(std::stop_token stop) {
        while (!stop.stop_requested()) {
            int seconds{-1}, percent{-1};
            const SDL_PowerState state{SDL_GetPowerInfo(&seconds, &percent)};
            Reading fresh;
            fresh.battery = state == SDL_POWERSTATE_ON_BATTERY;
            fresh.charging = state == SDL_POWERSTATE_CHARGING || state == SDL_POWERSTATE_CHARGED;
            if ((fresh.battery || fresh.charging) && percent >= 0)
                fresh.percent = percent;
            if (fresh.battery && seconds > 0)
                fresh.secondsLeft = seconds;
            std::unique_lock lock{mutex};
            latest = fresh;
            wake.wait_for(lock, stop, Interval, [] { return false; }); // Until the next reading, or stopped.
        }
    }

    static bool DetectSteamDeck() {
        if (const char* deck{SDL_getenv("SteamDeck")}; deck && std::string{deck} == "1")
            return true;
#ifdef __linux__
        for (const char* path : {"/sys/class/dmi/id/board_vendor", "/sys/class/dmi/id/sys_vendor"}) {
            std::ifstream file{path};
            std::string vendor;
            if (std::getline(file, vendor) && vendor.find("Valve") != std::string::npos)
                return true;
        }
#endif
        return false;
    }

    bool steamDeck{};
    Reading reading; //!< As of this frame, on the main thread.
    std::mutex mutex;
    std::condition_variable_any wake;
    Reading latest; //!< The reader thread's newest.
    std::jthread reader; //!< Last, so it starts after everything it uses.
};

/**
 * @return Milliseconds of a clock that keeps running while the computer sleeps (unlike steady_clock on Linux), so a
 * Deck put to sleep and woken again shows as a long pause.
 */
inline int64_t AwakeAndAsleepMilliseconds() {
#ifdef _WIN32
    return static_cast<int64_t>(GetTickCount64()); // Counts sleep and hibernation too.
#elif defined(CLOCK_BOOTTIME)
    timespec time{};
    if (clock_gettime(CLOCK_BOOTTIME, &time) == 0)
        return static_cast<int64_t>(time.tv_sec) * 1000 + time.tv_nsec / 1'000'000;
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
