/* SPDX-License-Identifier: GPL-3.0-or-later
 * Warnings while flying: what to say and how to rumble when the battery runs low, the link weakens or drops, the
 * video cuts out, the controller goes away or the Steam Deck's own battery runs down. Each warning waits a moment before it fires, so a brief dip doesn't
 * nag, and repeats while the problem lasts. Playing the sounds and rumbles is someone else's job (see feedback.h).
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

#include "audio/voice_clips.h"
#include "battery.h"

namespace alerts {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

/**
 * @brief Rumble patterns on the controller, from a light tick to a long shake.
 */
enum class Rumble { None, Tick, DoubleTick, Arm, Disarm, Warning, Critical, Go };

/**
 * @brief Short beeps, mixed over any speech.
 */
enum class Tone { None, TrimUp, TrimDown, TrimCenter, TrimEnd, Count, Go, Refused };

struct Feedback {
    std::optional<audio::Voice> voice;
    Tone tone{Tone::None};
    Rumble rumble{Rumble::None};
    bool urgent{}; //!< Said before anything else waiting.
};

struct Settings {
    bool battery{true};
    float lowPerCell{3.5f}; //!< Under load, so a little lower than a resting pack.
    float criticalPerCell{3.3f};
    int deckLowPercent{20}; //!< The Steam Deck's (or laptop's) own battery.
    int deckCriticalPercent{10};
};

struct Inputs {
    bool connected{};
    bool armed{};
    bool controller{};
    std::optional<int> linkQuality; //!< In percent, while link statistics come in.
    BatteryMonitor::Kind batteryKind{BatteryMonitor::Kind::None};
    std::optional<float> perCell;
    bool videoExpected{}; //!< The FPV view is showing or video is being recorded.
    bool videoRecent{};
    std::optional<int> deckPercent; //!< The Steam Deck's (or laptop's) own battery, while it's running on it.
    bool steamDeck{true}; //!< Say "Deck battery" rather than "Computer battery".
};

class Monitor {
  public:
    static constexpr auto BatteryDelay{4s}, CriticalDelay{3s}, BatteryRepeat{30s}, CriticalRepeat{15s};
    static constexpr auto LostDelay{1200ms}, WeakDelay{1500ms}, LostRepeat{5s}, WeakRepeat{15s};
    static constexpr auto VideoDelay{1000ms}, VideoRepeat{15s}, ControllerRepeat{4s};
    static constexpr int WeakLinkPercent{50};
    static constexpr auto DeckCriticalRepeat{60s};
    static constexpr int DeckRecoverPercent{3}; //!< Back above the warning by this much (charging) before it's forgotten.

    std::vector<Feedback> Update(const Inputs& in, const Settings& settings, Clock::time_point now) {
        std::vector<Feedback> out;
        CheckController(in, now, out);
        CheckSignal(in, now, out);
        CheckBattery(in, settings, now, out);
        CheckVideo(in, now, out);
        CheckDeck(in, settings, now, out);
        return out;
    }

    bool BatteryLow() const {
        return batteryState != BatteryState::Ok;
    }
    bool BatteryCritical() const {
        return batteryState == BatteryState::Critical;
    }
    bool SignalLost() const {
        return signalLost;
    }
    bool SignalWeak() const {
        return signalWeak;
    }
    bool DeckLow() const {
        return deckState != BatteryState::Ok;
    }
    bool DeckCritical() const {
        return deckState == BatteryState::Critical;
    }

  private:
    enum class BatteryState { Ok, Low, Critical };

    void CheckController(const Inputs& in, Clock::time_point now, std::vector<Feedback>& out) {
        if (in.controller) {
            if (controllerGone)
                out.push_back({audio::Voice::ControllerBack, Tone::None, Rumble::DoubleTick});
            controllerGone = false;
            sawController = true;
            return;
        }
        if (!sawController)
            return;
        if (!controllerGone) {
            controllerGone = true;
            lastControllerAlert = now;
            out.push_back({audio::Voice::ControllerLost, Tone::None, Rumble::None, true});
        } else if (in.connected && now - lastControllerAlert >= ControllerRepeat) {
            lastControllerAlert = now; // Nothing reaches the plane without a controller, so keep saying it.
            out.push_back({audio::Voice::ControllerLost, Tone::None, Rumble::None, true});
        }
    }

    void CheckSignal(const Inputs& in, Clock::time_point now, std::vector<Feedback>& out) {
        if (!in.connected) {
            hadLink = signalLost = signalWeak = false;
            lostSince.reset();
            weakSince.reset();
            return;
        }
        const bool linked{in.linkQuality && *in.linkQuality > 0};
        if (linked) {
            hadLink = true;
            lostSince.reset();
            if (signalLost) {
                signalLost = false;
                out.push_back({audio::Voice::SignalBack, Tone::None, Rumble::DoubleTick});
            }
            if (*in.linkQuality < WeakLinkPercent) {
                if (!weakSince)
                    weakSince = now;
                if (!signalWeak && now - *weakSince >= WeakDelay) {
                    signalWeak = true;
                    lastWeakAlert = now;
                    out.push_back({audio::Voice::SignalWeak, Tone::None, Rumble::Warning});
                } else if (signalWeak && now - lastWeakAlert >= WeakRepeat) {
                    lastWeakAlert = now;
                    out.push_back({audio::Voice::SignalWeak, Tone::None, Rumble::Warning});
                }
            } else {
                weakSince.reset();
                signalWeak = false;
            }
            return;
        }
        weakSince.reset();
        signalWeak = false;
        if (!hadLink)
            return; // Not linked yet this connection: nothing has been lost.
        if (!lostSince)
            lostSince = now;
        if (!signalLost && now - *lostSince >= LostDelay) {
            signalLost = true;
            lastLostAlert = now;
            out.push_back({audio::Voice::SignalLost, Tone::None, in.armed ? Rumble::Critical : Rumble::Warning, in.armed});
        } else if (signalLost && in.armed && now - lastLostAlert >= LostRepeat) {
            lastLostAlert = now; // On the ground (disarmed) it's said once: likely the battery was unplugged.
            out.push_back({audio::Voice::SignalLost, Tone::None, Rumble::Critical, true});
        }
    }

    void CheckBattery(const Inputs& in, const Settings& settings, Clock::time_point now, std::vector<Feedback>& out) {
        if (!settings.battery || !in.connected || in.batteryKind != BatteryMonitor::Kind::Pack || !in.perCell) {
            if (in.batteryKind != BatteryMonitor::Kind::Pack)
                batteryState = BatteryState::Ok; // A new pack starts fresh.
            lowSince.reset();
            criticalSince.reset();
            return;
        }
        const float perCell{*in.perCell};
        auto below{[&](std::optional<Clock::time_point>& since, float threshold) {
            if (perCell < threshold) {
                if (!since)
                    since = now;
            } else {
                since.reset();
            }
            return since.has_value();
        }};
        const bool low{below(lowSince, settings.lowPerCell)}, critical{below(criticalSince, settings.criticalPerCell)};

        if (critical && now - *criticalSince >= CriticalDelay) {
            if (batteryState != BatteryState::Critical || now - lastBatteryAlert >= CriticalRepeat) {
                batteryState = BatteryState::Critical;
                lastBatteryAlert = now;
                out.push_back({audio::Voice::BatteryCritical, Tone::None, Rumble::Critical, true});
            }
        } else if (low && now - *lowSince >= BatteryDelay) {
            if (batteryState == BatteryState::Ok || (batteryState == BatteryState::Low && now - lastBatteryAlert >= BatteryRepeat)) {
                batteryState = BatteryState::Low;
                lastBatteryAlert = now;
                out.push_back({audio::Voice::BatteryLow, Tone::None, Rumble::Warning});
            }
        }
    }

    void CheckVideo(const Inputs& in, Clock::time_point now, std::vector<Feedback>& out) {
        if (!in.videoExpected || !in.armed) {
            hadVideo = videoLost = false;
            videoGoneSince.reset();
            return;
        }
        if (in.videoRecent) {
            hadVideo = true;
            videoGoneSince.reset();
            if (videoLost) {
                videoLost = false;
                out.push_back({audio::Voice::VideoBack, Tone::None, Rumble::None});
            }
            return;
        }
        if (!hadVideo)
            return;
        if (!videoGoneSince)
            videoGoneSince = now;
        if (!videoLost && now - *videoGoneSince >= VideoDelay) {
            videoLost = true;
            lastVideoAlert = now;
            out.push_back({audio::Voice::VideoLost, Tone::None, Rumble::Warning});
        } else if (videoLost && now - lastVideoAlert >= VideoRepeat) {
            lastVideoAlert = now;
            out.push_back({audio::Voice::VideoLost, Tone::None, Rumble::Warning});
        }
    }

    /**
     * The Deck's battery: "low" once, "critical" when it gets there and every minute after while connected. A
     * battery reading only comes while running on the battery, so plugging in clears it.
     */
    void CheckDeck(const Inputs& in, const Settings& settings, Clock::time_point now, std::vector<Feedback>& out) {
        if (!in.deckPercent) {
            deckState = BatteryState::Ok;
            return;
        }
        const int percent{*in.deckPercent};
        const int critical{std::min(settings.deckCriticalPercent, settings.deckLowPercent)};
        if (percent <= critical) {
            if (deckState != BatteryState::Critical || (in.connected && now - lastDeckAlert >= DeckCriticalRepeat)) {
                deckState = BatteryState::Critical;
                lastDeckAlert = now;
                out.push_back({in.steamDeck ? audio::Voice::DeckBatteryCritical : audio::Voice::ComputerBatteryCritical, Tone::None, Rumble::Critical, true});
            }
        } else if (percent <= settings.deckLowPercent) {
            if (deckState == BatteryState::Ok) {
                deckState = BatteryState::Low;
                lastDeckAlert = now;
                out.push_back({in.steamDeck ? audio::Voice::DeckBatteryLow : audio::Voice::ComputerBatteryLow, Tone::None, Rumble::Warning});
            }
        } else if (percent > settings.deckLowPercent + DeckRecoverPercent) {
            deckState = BatteryState::Ok;
        }
    }

    bool sawController{}, controllerGone{};
    Clock::time_point lastControllerAlert{};

    bool hadLink{}, signalLost{}, signalWeak{};
    std::optional<Clock::time_point> lostSince, weakSince;
    Clock::time_point lastLostAlert{}, lastWeakAlert{};

    BatteryState batteryState{BatteryState::Ok};
    std::optional<Clock::time_point> lowSince, criticalSince;
    Clock::time_point lastBatteryAlert{};

    BatteryState deckState{BatteryState::Ok};
    Clock::time_point lastDeckAlert{};

    bool hadVideo{}, videoLost{};
    std::optional<Clock::time_point> videoGoneSince;
    Clock::time_point lastVideoAlert{};
};

} // namespace alerts
