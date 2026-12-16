/* SPDX-License-Identifier: MPL-2.0
 * Copyright © Mark Collins
 */
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cfloat>
#include <ctime>
#include <filesystem>
#include <numbers>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>

#include <SDL3/SDL.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_main.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>
#include <imgui.h>

#include "common/scope.h"
#include "common/thread_name.h"

#include "alerts.h"
#include "audio/player.h"
#include "battery.h"
#include "checklist.h"
#include "crsf/crsf.h"
#include "crsf/parameter.h"
#include "feedback.h"
#include "flight_log.h"
#include "launch.h"
#include "power.h"
#include "serial/serial.h"
#include "map/tiles.h"
#include "plane_tracker.h"
#include "settings.h"
#include "setup_guide.h"
#include "trims.h"
#include "video/recorder.h"
#include "ui/instruments.h"
#include "ui/theme.h"
#include "ui/touch_scroll.h"
#include "update/updater.h"
#include "qrcodegen/qrcodegen.hpp"
#include "video_spec.h"

// Wording for where to plug things in, so the messages fit the device DeckTX runs on.
#ifdef _WIN32
constexpr const char* PlugTxModuleHint{"Plug the TX module's USB-C into a USB port on this PC and power it from its XT30 port. It will appear here automatically. If it doesn't, install the CP210x or CH340 USB driver for your module."};
constexpr const char* PlugVideoShort{"No video receiver found - plug it into a USB port"};
constexpr const char* PlugVideoLong{"No video receiver detected. Plug a UVC video receiver or capture card into a USB port."};
#else
constexpr const char* PlugTxModuleHint{"Plug the TX module's USB-C into the Deck (through your hub) and power it from its XT30 port. It will appear here automatically."};
constexpr const char* PlugVideoShort{"No video receiver found - plug it into the Deck's hub"};
constexpr const char* PlugVideoLong{"No video receiver detected. Plug a UVC video receiver or capture card into the Deck's hub."};
#endif

/**
 * @brief The short name of the button or stick each function is on, like "B" or "R2", updated every frame from the
 * control mapping, for labels like "Map (B)". Empty when a function has nothing.
 */
inline std::array<std::string, mapping::FunctionCount> KeyLabels;

static const std::string& Key(mapping::Function function) {
    return KeyLabels[static_cast<size_t>(function)];
}

/**
 * @return The text with its button in brackets, like "Map (B)", or just the text when the function has no button.
 */
static std::string WithKey(std::string_view text, mapping::Function function) {
    const std::string& key{Key(function)};
    return key.empty() ? std::string{text} : fmt::format("{} ({})", text, key);
}

/**
 * @brief Reads the Steam Deck's controls and turns them into RC channels. Update() runs every frame whatever is on
 * screen, so the plane gets its controls in every view; DrawUi() only draws them.
 */
/**
 * @return A short description of the sensitivity settings, like "Sport: 85% rate, 25% expo".
 */
static std::string SensitivitySummary(const Sensitivity& sensitivity) {
    std::string text;
    if (const SensitivityPreset* preset{MatchingPreset(sensitivity)})
        text = fmt::format("{}: {}% rate, {}", preset->name, preset->rate, preset->expo ? fmt::format("{}% expo", preset->expo) : std::string{"no expo"});
    else
        text = fmt::format("Custom: rate {}/{}/{}%, expo {}/{}/{}% (roll/pitch/yaw)", sensitivity.roll.rate, sensitivity.pitch.rate, sensitivity.yaw.rate, sensitivity.roll.expo, sensitivity.pitch.expo, sensitivity.yaw.expo);
    std::string reversed;
    for (const auto& [name, axis] : {std::pair{"roll", &sensitivity.roll}, std::pair{"pitch", &sensitivity.pitch}, std::pair{"yaw", &sensitivity.yaw}})
        if (axis->reverse)
            reversed += reversed.empty() ? name : fmt::format(", {}", name);
    if (!reversed.empty())
        text += fmt::format(" · reversed: {}", reversed);
    if (sensitivity.throttleLimit < 100)
        text += fmt::format(" · throttle up to {}%", sensitivity.throttleLimit);
    return text;
}

/**
 * @return A short description of the control mapping, like "Mode 2, usual buttons".
 */
static std::string MappingSummary(const mapping::ControlMapping& controlMapping) {
    const int layout{controlMapping.Layout()};
    std::string text{layout ? fmt::format("Mode {} sticks", layout) : std::string{"Custom sticks"}};
    const mapping::ControlMapping defaults;
    const bool usualButtons{std::equal(controlMapping.bindings.begin() + 3, controlMapping.bindings.end(), defaults.bindings.begin() + 3) && controlMapping.hold == defaults.hold};
    text += usualButtons ? ", usual buttons" : ", custom buttons";
    if (controlMapping[mapping::Function::Arm].type == mapping::Binding::Type::None)
        text += " · no arm button";
    if (controlMapping[mapping::Function::Throttle].type == mapping::Binding::Type::None)
        text += " · no throttle";
    return text;
}

/**
 * @return A trim as words, like "right 3" or "nose up 2", or "centered".
 */
static std::string TrimText(TrimAxis axis, int value) {
    if (value == 0)
        return "centered";
    const int steps{std::abs(value)};
    if (axis == TrimAxis::Pitch)
        return fmt::format("nose {} {}", value < 0 ? "up" : "down", steps);
    return fmt::format("{} {}", value < 0 ? "left" : "right", steps);
}

/**
 * @return Which buttons trim, in words, such as "D-pad: left and right trim roll, down is nose up, up is nose down."
 */
static std::string TrimButtonsText() {
    using mapping::Function;
    const bool dpad{Key(Function::TrimRollLeft) == "D-pad left" && Key(Function::TrimRollRight) == "D-pad right" && Key(Function::TrimNoseUp) == "D-pad down" && Key(Function::TrimNoseDown) == "D-pad up"};
    std::string text;
    if (dpad) {
        text = "D-pad: left and right trim roll, down is nose up, up is nose down";
    } else {
        auto add{[&](Function function, const char* what) {
            if (!Key(function).empty())
                text += fmt::format("{}{} {}", text.empty() ? "" : ", ", Key(function), what);
        }};
        add(Function::TrimRollLeft, "trims roll left");
        add(Function::TrimRollRight, "roll right");
        add(Function::TrimNoseUp, "nose up");
        add(Function::TrimNoseDown, "nose down");
    }
    if (!Key(Function::TrimRudderLeft).empty() || !Key(Function::TrimRudderRight).empty())
        text += fmt::format("{}{} and {} trim the rudder", text.empty() ? "" : "; ", Key(Function::TrimRudderLeft).empty() ? "-" : Key(Function::TrimRudderLeft), Key(Function::TrimRudderRight).empty() ? "-" : Key(Function::TrimRudderRight));
    return text;
}

/**
 * @brief The trims: each with buttons to nudge it by touch, and one to center them all.
 * @param buttonsWork Whether the trim buttons on the controller work right now.
 */
static void DrawTrims(Trims& trims, bool buttonsWork) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(TextDim, "Trims");
    ImGui::SameLine(86 * scale);
    const float button{ImGui::GetFrameHeight()};
    const float valueWidth{ImGui::CalcTextSize("U25").x + 10 * scale};
    const float right{ImGui::GetCursorScreenPos().x - ImGui::GetCursorPosX() + ImGui::GetContentRegionMax().x};
    bool first{true};
    auto one{[&](const char* name, TrimAxis axis, const char* lessIcon, const char* moreIcon) {
        const float width{ImGui::CalcTextSize(name).x + 6 * scale + button * 2 + valueWidth + 8 * scale};
        if (!first) {
            ImGui::SameLine(0, 16 * scale);
            if (ImGui::GetCursorScreenPos().x + width > right) {
                ImGui::NewLine(); // Wrap on a narrow screen.
                ImGui::SetCursorPosX(86 * scale);
            }
        }
        first = false;
        ImGui::PushID(name);
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(TextDim, "%s", name);
        ImGui::SameLine(0, 6 * scale);
        if (ImGui::Button(lessIcon, ImVec2(button, 0)))
            trims.Nudge(axis, -1);
        ImGui::SameLine(0, 4 * scale);
        const int value{trims[axis]};
        const char* letter{axis == TrimAxis::Pitch ? (value < 0 ? "U" : "D") : (value < 0 ? "L" : "R")};
        const std::string shown{value == 0 ? std::string{"0"} : fmt::format("{}{}", letter, std::abs(value))};
        ImGui::PushFont(ui::fonts.bold);
        const float textWidth{ImGui::CalcTextSize(shown.c_str()).x};
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (valueWidth - textWidth) / 2);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(value == 0 ? TextDim : Amber, "%s", shown.c_str());
        ImGui::PopFont();
        ImGui::SameLine(0, (valueWidth - textWidth) / 2 + 4 * scale);
        if (ImGui::Button(moreIcon, ImVec2(button, 0)))
            trims.Nudge(axis, 1);
        ImGui::EndGroup();
        ImGui::PopID();
    }};
    one("Roll", TrimAxis::Roll, ICON_CARET_LEFT, ICON_CARET_RIGHT);
    one("Pitch", TrimAxis::Pitch, ICON_CARET_DOWN, ICON_CARET_UP); // Down is nose up, like pulling the stick back.
    one("Rudder", TrimAxis::Yaw, ICON_CARET_LEFT, ICON_CARET_RIGHT);

    ImGui::SetCursorPosX(86 * scale);
    ImGui::BeginDisabled(trims.Centered());
    if (ImGui::Button(ICON_CROSSHAIRS "  Center all"))
        trims = {};
    ImGui::EndDisabled();
    ImGui::SameLine(0, 12 * scale);
    const std::string how{TrimButtonsText()};
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(0.0f);
    if (how.empty())
        ui::Hint("No trim buttons set: use the arrows, or set them in Control mapping.");
    else if (buttonsWork)
        ui::Hint("%s.", how.c_str());
    else
        ui::Hint("%s (while connected, or in the FPV view).", how.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}

class Controls {
  private:
    SDL_Gamepad* gamepad{};
    SDL_JoystickID joystickId{};
    SDL_GamepadType gamepadType{SDL_GAMEPAD_TYPE_STANDARD};
    mapping::RawState raw; //!< The controller as read by the latest Update().
    std::array<bool, mapping::FunctionCount> functionHeld{}; //!< Each switch's or action's input is held down.
    std::array<bool, mapping::FunctionCount> functionToggled{}; //!< Each toggling switch is on.
    std::array<bool, mapping::FunctionCount> holdMode{}; //!< Each switch is on only while held, from the mapping.
    bool suppressFunctions{}; //!< Presses don't do anything, while a new button is being assigned.
    bool showJoystickData{}; //!< Whether to show the joystick input data.
    std::optional<crsf::RcChannelsData> channels{}; //!< The channels from the latest Update(), empty without a gamepad.
    bool fpvTogglePressed{}; //!< Set when the FPV view button is pressed, cleared by TakeFpvTogglePress().
    bool overlayTogglePressed{}; //!< Set when the controls overlay button is pressed, cleared by TakeOverlayTogglePress().
    bool mapTogglePressed{}; //!< Set when the map button is pressed, cleared by TakeMapTogglePress().
    std::array<float, 4> inputs{}; //!< See Inputs().
    bool lowRates{}; //!< Low rates are on.
    bool armBlocked{}; //!< Arming is held back until the pre-flight checklist is done.
    bool helpersActive{}; //!< The trim, launch and record buttons work (while connected or in the FPV view).
    std::array<TrimRepeat, 6> trimRepeat{}; //!< Holding a trim button keeps trimming.
    LaunchAssist launch;

  public:
    /**
     * @brief Something the controls did that the rest of the app reacts to, such as with a sound.
     */
    struct Event {
        enum class Type { Trim, Launch, ArmRefused, RecordPressed } type;
        TrimAxis axis{};
        int trim{}; //!< The trim after the change.
        int direction{}; //!< Which way it was pushed: -1 or 1.
        bool trimAtEnd{}; //!< The trim couldn't move further.
        LaunchAssist::Event launchEvent{};
        int count{}; //!< The countdown number, for a launch count.
    };

  private:
    std::vector<Event> events;

  public:
    static constexpr u16 CrsfChannelMin{172 + 5}, CrsfChannelMid{992}, CrsfChannelMax{1811 - 5}, CrsfChannelDiff{CrsfChannelMax - CrsfChannelMin};

    /**
     * @brief Clears every toggle, which also disarms the throttle. Done whenever a link starts or stops.
     */
    void ResetToggles() {
        functionToggled = {};
    }

    bool HasGamepad() const {
        return gamepad != nullptr;
    }

    SDL_GamepadType GamepadType() const {
        return gamepadType;
    }

    bool Armed() const {
        return functionToggled[static_cast<size_t>(mapping::Function::Arm)];
    }

    /**
     * @brief Disarms the throttle, leaving the other switches as they are.
     */
    void Disarm() {
        functionToggled[static_cast<size_t>(mapping::Function::Arm)] = false;
    }

    /**
     * @return Whether a switch (arm, Aux 2-4, low rates) is on: toggled on, or held for one set to work while held.
     */
    bool SwitchOn(mapping::Function function) const {
        const size_t index{static_cast<size_t>(function)};
        return holdMode[index] ? functionHeld[index] && !suppressFunctions : functionToggled[index];
    }

    bool LowRates() const {
        return lowRates;
    }

    /**
     * @brief Holds arming back (the pre-flight checklist isn't done); a press of the arm button is then refused.
     */
    void BlockArming(bool blocked) {
        armBlocked = blocked;
    }

    /**
     * @brief Whether the trim, launch and record buttons work. They share the D-pad and A with moving around the
     * screen, so in preview mode they only work in the FPV view.
     */
    void SetHelpersActive(bool active) {
        helpersActive = active;
    }

    bool HelpersActive() const {
        return helpersActive;
    }

    const LaunchAssist& Launch() const {
        return launch;
    }

    /**
     * @brief The hand-launch button, also pressed from the screen.
     */
    void PressLaunch() {
        for (LaunchAssist::Event event : launch.Press(Armed(), std::chrono::steady_clock::now()))
            events.push_back({.type = Event::Type::Launch, .launchEvent = event, .count = launch.CountValue()});
    }

    std::vector<Event> TakeEvents() {
        std::vector<Event> taken;
        taken.swap(events);
        return taken;
    }

    /**
     * @brief Runs the controller's rumble motors for a while.
     */
    void Rumble(u16 low, u16 high, u32 milliseconds) {
        if (gamepad)
            SDL_RumbleGamepad(gamepad, low, high, milliseconds);
    }

    /**
     * @return Whether a function's button is held down now (also while assigning, when it does nothing).
     */
    bool FunctionHeld(mapping::Function function) const {
        return functionHeld[static_cast<size_t>(function)];
    }

    /**
     * @return The controller's buttons and axes from the latest Update(), for assigning them.
     */
    const mapping::RawState& Raw() const {
        return raw;
    }

    /**
     * @return Whether any button is held or any stick or trigger is away from rest.
     */
    bool AnyInputActive() const {
        return std::ranges::any_of(raw.buttons, [](bool held) { return held; }) || std::ranges::any_of(raw.axes, [](float value) { return std::abs(value) > 0.3f; });
    }

    /**
     * @brief While set, presses don't toggle switches or open views, so a button can be pressed to assign it.
     */
    void SuppressFunctions(bool suppress) {
        suppressFunctions = suppress;
    }

    const std::optional<crsf::RcChannelsData>& Channels() const {
        return channels;
    }

    /**
     * @return The throttle from 0 to 1, as it is being sent.
     */
    float Throttle() const {
        return channels ? static_cast<float>(channels->get(2) - CrsfChannelMin) / CrsfChannelDiff : 0.0f;
    }

    /**
     * @return If the FPV view button (Y) was pressed since the last call.
     */
    bool TakeFpvTogglePress() {
        bool pressed{fpvTogglePressed};
        fpvTogglePressed = false;
        return pressed;
    }

    /**
     * @return If the map button (B) was pressed since the last call.
     */
    bool TakeMapTogglePress() {
        bool pressed{mapTogglePressed};
        mapTogglePressed = false;
        return pressed;
    }

    /**
     * @return If the controls overlay button (X) was pressed since the last call.
     */
    bool TakeOverlayTogglePress() {
        bool pressed{overlayTogglePressed};
        overlayTogglePressed = false;
        return pressed;
    }

    /**
     * @return The stick and trigger positions from the latest Update(), before sensitivity, in channel order (roll,
     * pitch, throttle, yaw): sticks from -1 to 1 with right and up positive, the trigger from 0 to 1.
     */
    const std::array<float, 4>& Inputs() const {
        return inputs;
    }

    /**
     * @brief Reads the gamepad and computes the channels, through the control mapping and the sensitivity settings.
     */
    const std::optional<crsf::RcChannelsData>& Update(const Sensitivity& sensitivity, const mapping::ControlMapping& controlMapping, Trims& trims, int launchThrottle, int launchCountdown, int launchHold = 5, int launchElevator = 0) {
        using mapping::Function;
        SDL_LockJoysticks();
        SCOPE_EXIT(SDL_UnlockJoysticks());

        if (gamepad && !SDL_GamepadConnected(gamepad)) {
            SDL_CloseGamepad(gamepad);
            gamepad = nullptr;
        }

        if (!gamepad) {
            int joystickCount{};
            SDL_JoystickID* joysticks{SDL_GetGamepads(&joystickCount)};
            bool selectedPresent{};
            for (int i{}; joysticks && i < joystickCount; i++)
                if (joysticks[i] == joystickId)
                    selectedPresent = true;
            if (!selectedPresent)
                joystickId = (joysticks && joystickCount > 0) ? joysticks[0] : 0;
            SDL_free(joysticks);

            if (joystickId != 0) {
                gamepad = SDL_OpenGamepad(joystickId);
                if (gamepad != nullptr) {
                    fmt::print("Opened gamepad: {}\n", SDL_GetGamepadName(gamepad));
                    gamepadType = SDL_GetGamepadType(gamepad);
                    functionHeld = {};
                    functionToggled = {};
                } else {
                    fmt::print("Failed to open gamepad: {}\n", SDL_GetError());
                }
            }
        }

        // Labels for the buttons each function is on.
        for (int i{}; i < mapping::FunctionCount; i++) {
            const auto function{static_cast<Function>(i)};
            KeyLabels[static_cast<size_t>(i)] = mapping::InputName(controlMapping[function], mapping::Info(function).kind, gamepadType, true);
            holdMode[static_cast<size_t>(i)] = controlMapping.Hold(function);
        }

        channels.reset();
        if (!gamepad) {
            raw = {};
            return channels;
        }

        // The controller: buttons, sticks from -1 to 1 and triggers from 0 to 1.
        constexpr i32 TriggerDeadzone{100};
        for (size_t i{}; i < raw.buttons.size(); i++)
            raw.buttons[i] = SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(i));
        for (size_t i{}; i < raw.axes.size(); i++) {
            const i32 value{SDL_GetGamepadAxis(gamepad, static_cast<SDL_GamepadAxis>(i))};
            if (i == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || i == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
                raw.axes[i] = value < TriggerDeadzone ? 0.0f : std::min(static_cast<float>(value) / INT16_MAX, 1.0f);
            else
                raw.axes[i] = std::clamp(static_cast<float>(value) / INT16_MAX, -1.0f, 1.0f);
        }

        // Switches toggle (or follow the button, for one held), actions happen once per press.
        for (int i{}; i < mapping::FunctionCount; i++) {
            const auto function{static_cast<Function>(i)};
            const mapping::Kind kind{mapping::Info(function).kind};
            if (kind != mapping::Kind::Switch && kind != mapping::Kind::Action)
                continue;
            const size_t index{static_cast<size_t>(i)};
            const bool held{mapping::Pressed(controlMapping[function], raw, functionHeld[index])};
            const bool pressed{held && !functionHeld[index]};
            functionHeld[index] = held;
            if (!pressed || suppressFunctions)
                continue;
            if (function == Function::Arm && !functionToggled[index] && armBlocked) {
                events.push_back({.type = Event::Type::ArmRefused});
                continue; // The checklist comes first.
            }
            if (kind == mapping::Kind::Switch && !holdMode[index])
                functionToggled[index] = !functionToggled[index];
            else if (function == Function::HandLaunch && helpersActive)
                PressLaunch();
            else if (function == Function::Record && helpersActive)
                events.push_back({.type = Event::Type::RecordPressed});
            else if (function == Function::FpvView)
                fpvTogglePressed = true;
            else if (function == Function::ControlsOverlay)
                overlayTogglePressed = true;
            else if (function == Function::Map)
                mapTogglePressed = true;
        }
        lowRates = SwitchOn(Function::LowRates);

        // Trims: a step when pressed, then a steady stream while held.
        const auto now{std::chrono::steady_clock::now()};
        constexpr std::array<std::tuple<Function, TrimAxis, int>, 6> TrimButtons{{
            {Function::TrimRollLeft, TrimAxis::Roll, -1},
            {Function::TrimRollRight, TrimAxis::Roll, 1},
            {Function::TrimNoseUp, TrimAxis::Pitch, -1},
            {Function::TrimNoseDown, TrimAxis::Pitch, 1},
            {Function::TrimRudderLeft, TrimAxis::Yaw, -1},
            {Function::TrimRudderRight, TrimAxis::Yaw, 1},
        }};
        for (size_t i{}; i < TrimButtons.size(); i++) {
            const auto [function, axis, direction]{TrimButtons[i]};
            const bool held{FunctionHeld(function) && helpersActive && !suppressFunctions};
            for (int steps{trimRepeat[i].Update(held, now)}; steps > 0; steps--) {
                const int before{trims[axis]};
                const int after{trims.Nudge(axis, direction)};
                events.push_back({.type = Event::Type::Trim, .axis = axis, .trim = after, .direction = direction, .trimAtEnd = before == after});
                if (before == after)
                    break;
            }
        }
        // The flight controls, with right and up positive.
        auto stick{[&](Function function) { return std::clamp(mapping::AxisValue(controlMapping[function], raw), -1.0f, 1.0f); }};
        float throttleInput{std::clamp(mapping::AxisValue(controlMapping[Function::Throttle], raw), 0.0f, 1.0f)};
        if (controlMapping[Function::Throttle].IsStickAxis())
            throttleInput = ApplyDeadzone(throttleInput, sensitivity.deadzone); // A stick rests near the middle.
        inputs = {stick(Function::Roll), stick(Function::Pitch), throttleInput, stick(Function::Yaw)};

        // Through the sensitivity settings and onto the CRSF range.
        auto centered{[&](float output) -> u16 {
            const long value{std::lround(CrsfChannelMin + (output + 1.0f) / 2.0f * CrsfChannelDiff)};
            return static_cast<u16>(std::clamp<long>(value, CrsfChannelMin, CrsfChannelMax));
        }};
        /* Airplane throttle (patched): the throttle trigger alone drives the throttle, so releasing it is
         * motor off rather than the stock behaviour of resting at half throttle. The throttle is also
         * held at minimum unless it has been armed with the arm button.
         */
        auto throttle{[&](float output) -> u16 {
            const long value{std::lround(CrsfChannelMin + output * CrsfChannelDiff)};
            return static_cast<u16>(std::clamp<long>(value, CrsfChannelMin, CrsfChannelMax));
        }};
        auto switchValue{[&](Function function) -> u16 { return SwitchOn(function) ? CrsfChannelMid : CrsfChannelMin; }};

        // The hand-launch helper can hold the throttle up while the plane is thrown.
        launch.Configure(launchThrottle, launchCountdown, launchHold, launchElevator);
        const float triggerThrottle{ThrottleOutput(inputs[2], sensitivity)};
        for (LaunchAssist::Event event : launch.Update(Armed(), triggerThrottle, static_cast<float>(sensitivity.throttleLimit) / 100.0f, now))
            events.push_back({.type = Event::Type::Launch, .launchEvent = event, .count = launch.CountValue()});

        auto stickChannel{[&](int input, const AxisSensitivity& axis, TrimAxis trimAxis) {
            return centered(ApplyTrim(StickOutput(inputs[input], sensitivity.Effective(axis, lowRates), sensitivity.deadzone), trims[trimAxis], axis.reverse));
        }};
        crsf::RcChannelsData crsfChannels{};
        crsfChannels.set(0, stickChannel(0, sensitivity.roll, TrimAxis::Roll));
        // During a hand launch, a little up elevator can be added (it fades away after the hand-over).
        const float launchUp{launch.ElevatorShare(now)};
        crsfChannels.set(1, launchUp > 0.0f ? centered(WithUpElevator(ApplyTrim(StickOutput(inputs[1], sensitivity.Effective(sensitivity.pitch, lowRates), sensitivity.deadzone), trims[TrimAxis::Pitch], sensitivity.pitch.reverse), launchUp, sensitivity.pitch.reverse))
                                            : stickChannel(1, sensitivity.pitch, TrimAxis::Pitch));
        crsfChannels.set(2, Armed() ? throttle(launch.Apply(triggerThrottle)) : CrsfChannelMin);
        crsfChannels.set(3, stickChannel(3, sensitivity.yaw, TrimAxis::Yaw));
        crsfChannels.set(4, switchValue(Function::Arm));
        crsfChannels.set(5, switchValue(Function::Aux2));
        crsfChannels.set(6, switchValue(Function::Aux3));
        crsfChannels.set(7, switchValue(Function::Aux4));
        channels = crsfChannels;
        return channels;
    }

    /**
     * @brief Draws the two stick boxes and the switches, laid out like a radio: the left box is rudder (left/right)
     * and throttle (up/down, from the right trigger), the right box is roll and pitch, and Aux 2-4 light up underneath.
     * It shows the channels as sent, so a disarmed throttle reads as zero.
     * @param box Side of each stick box in pixels.
     * @param overVideo See-through boxes with white lines, for drawing over the FPV video.
     */
    void DrawSticks(float box, bool overVideo) const {
        if (!channels)
            return;
        auto position{[&](int channel) {
            return std::clamp(static_cast<float>(channels->get(channel) - CrsfChannelMin) / CrsfChannelDiff, 0.0f, 1.0f);
        }};
        using namespace ui::color;
        ImDrawList* draw{ImGui::GetWindowDrawList()};
        const float gap{box * 0.16f}, inset{box * 0.1f}, rounding{box * 0.1f}, scale{ui::Scale()};
        const ImU32 boxFill{overVideo ? IM_COL32(10, 12, 16, 110) : U32(Background)};
        const ImU32 boxEdge{overVideo ? IM_COL32(255, 255, 255, 70) : U32(CardBorder)};
        const ImU32 grid{overVideo ? IM_COL32(255, 255, 255, 55) : IM_COL32(255, 255, 255, 22)};
        const ImU32 stalk{overVideo ? IM_COL32(255, 255, 255, 210) : IM_COL32(255, 255, 255, 120)};
        ImGui::PushFont(ui::fonts.bold);
        const float lineHeight{ImGui::GetTextLineHeight()};
        const ImVec2 origin{ImGui::GetCursorScreenPos()};

        // x and y run from 0 to 1, with y = 1 at the top like a stick pushed forward.
        auto drawStick{[&](ImVec2 topLeft, float x, float y, ImVec4 dotColor, const char* label) {
            ImVec2 bottomRight{topLeft.x + box, topLeft.y + box};
            ImVec2 center{topLeft.x + box / 2, topLeft.y + box / 2};
            draw->AddRectFilled(topLeft, bottomRight, boxFill, rounding);
            draw->AddRect(topLeft, bottomRight, boxEdge, rounding, 0, 1.5f * scale);
            draw->AddLine(ImVec2(center.x, topLeft.y + inset), ImVec2(center.x, bottomRight.y - inset), grid, 1.0f * scale);
            draw->AddLine(ImVec2(topLeft.x + inset, center.y), ImVec2(bottomRight.x - inset, center.y), grid, 1.0f * scale);
            draw->AddCircle(center, box * 0.36f, grid, 48, 1.0f * scale);
            ImVec2 dot{topLeft.x + inset + x * (box - 2 * inset), bottomRight.y - inset - y * (box - 2 * inset)};
            draw->AddLine(center, dot, stalk, 2.0f * scale);
            draw->AddCircleFilled(dot, box * 0.11f, U32(dotColor, 0.22f), 32);
            draw->AddCircleFilled(dot, box * 0.065f, U32(dotColor), 32);
            ImVec2 labelSize{ImGui::CalcTextSize(label)};
            draw->AddText(ImVec2(center.x - labelSize.x / 2, bottomRight.y + lineHeight * 0.35f), U32(dotColor), label);
        }};

        const bool armed{Armed()};
        std::string throttleLabel{armed ? fmt::format("THR {}%", static_cast<int>(Throttle() * 100.0f + 0.5f)) : std::string{"THR SAFE"}};
        drawStick(origin, position(3), position(2), armed ? Red : Green, throttleLabel.c_str());
        drawStick(ImVec2(origin.x + box + gap, origin.y), position(0), position(1), overVideo ? Text : Accent, "ROLL / PITCH");

        // The switches, lit up when on.
        const float totalWidth{box * 2 + gap}, rowTop{origin.y + box + lineHeight * 1.9f};
        const float pillGap{gap * 0.5f}, pillWidth{(totalWidth - 2 * pillGap) / 3}, pillHeight{lineHeight * 1.45f};
        constexpr std::array<const char*, 3> SwitchLabels{"Aux 2", "Aux 3", "Aux 4"};
        for (int i{}; i < static_cast<int>(SwitchLabels.size()); i++) {
            bool on{channels->get(5 + i) > CrsfChannelMin};
            ImVec2 topLeft{origin.x + i * (pillWidth + pillGap), rowTop};
            ImVec2 bottomRight{topLeft.x + pillWidth, rowTop + pillHeight};
            draw->AddRectFilled(topLeft, bottomRight, on ? U32(Amber) : boxFill, pillHeight / 2);
            if (!on)
                draw->AddRect(topLeft, bottomRight, boxEdge, pillHeight / 2, 0, 1.5f * scale);
            ImVec2 textSize{ImGui::CalcTextSize(SwitchLabels[i])};
            draw->AddText(ImVec2(topLeft.x + (pillWidth - textSize.x) / 2, topLeft.y + (pillHeight - textSize.y) / 2), on ? U32(Background) : U32(TextDim), SwitchLabels[i]);
        }
        ImGui::Dummy(ImVec2(totalWidth, rowTop + pillHeight - origin.y));
        ImGui::PopFont();
    }

    /**
     * @brief Draws the sticks and switches over the FPV video, in the bottom-left corner.
     */
    void DrawFpvOverlay(const ImGuiViewport* viewport) const {
        if (!channels)
            return; // The status overlay already says there's no controller.
        const float box{std::clamp(viewport->WorkSize.y * 0.16f, 80.0f, 240.0f)};
        const float margin{16 * ui::Scale()};
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + margin, viewport->WorkPos.y + viewport->WorkSize.y - margin), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.45f);
        constexpr ImGuiWindowFlags Flags{ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs};
        if (ImGui::Begin("FPV Controls", nullptr, Flags))
            DrawSticks(box, true);
        ImGui::End();
    }

    /**
     * @brief Draws the Controls card: gamepad picker, arming state, the sticks and the channel bars.
     */
    /**
     * @param openSensitivity Set when the stick sensitivity settings should open.
     * @param openMapping Set when the control mapping screen should open.
     */
    void DrawUi(const Sensitivity& sensitivity, const mapping::ControlMapping& controlMapping, Trims& trims, bool& openSensitivity, bool& openMapping) {
        using namespace ui::color;
        const float scale{ui::Scale()};
        ui::BeginCard("controls", ICON_GAMEPAD, "Controls");

        SDL_LockJoysticks();
        SCOPE_EXIT(SDL_UnlockJoysticks());

        int joystickCount{};
        SDL_JoystickID* joysticks{SDL_GetGamepads(&joystickCount)};
        if (joysticks && joystickCount > 0) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##gamepad", gamepad ? SDL_GetGamepadName(gamepad) : "Choose a controller")) {
                for (int i{}; i < joystickCount; i++) {
                    SDL_JoystickID id{joysticks[i]};
                    if (ImGui::Selectable(SDL_GetGamepadNameForID(id), id == joystickId) && id != joystickId) {
                        SDL_CloseGamepad(gamepad);
                        gamepad = nullptr;
                        joystickId = id; // Opened by the next Update().
                    }
                }
                ImGui::EndCombo();
            }
        }
        SDL_free(joysticks);

        if (gamepad && channels) {
            // Arming banner, the most important thing on the screen.
            const bool armed{Armed()};
            {
                const ImVec4 tone{armed ? Red : Green};
                ImDrawList* draw{ImGui::GetWindowDrawList()};
                const ImVec2 topLeft{ImGui::GetCursorScreenPos()};
                const float width{ImGui::GetContentRegionAvail().x};
                ImGui::PushFont(ui::fonts.bold);
                const float height{ImGui::GetTextLineHeight() * 2.4f};
                draw->AddRectFilled(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), U32(tone, 0.12f), 10 * scale);
                draw->AddRect(topLeft, ImVec2(topLeft.x + width, topLeft.y + height), U32(tone, 0.45f), 10 * scale, 0, 1.0f * scale);
                const float textY{topLeft.y + (height - ImGui::GetTextLineHeight()) / 2};
                std::string headline{armed ? fmt::format(ICON_LOCK_OPEN "  THROTTLE ARMED  {}%", static_cast<int>(Throttle() * 100.0f + 0.5f)) : std::string{ICON_LOCK "  THROTTLE SAFE"}};
                draw->AddText(ImVec2(topLeft.x + 14 * scale, textY), U32(tone), headline.c_str());
                ImGui::PopFont();
                using mapping::Function;
                const std::string hint{armed ? fmt::format("{} controls the motor  ·  {} to disarm", Key(Function::Throttle).empty() ? std::string{"Nothing"} : Key(Function::Throttle), Key(Function::Arm))
                                             : Key(Function::Arm).empty() ? std::string{"Motor held off  ·  no arm button set"} : fmt::format("Motor held off  ·  press {} to arm", Key(Function::Arm))};
                const ImVec2 hintSize{ImGui::CalcTextSize(hint.c_str())};
                draw->AddText(ImVec2(topLeft.x + width - hintSize.x - 14 * scale, topLeft.y + (height - hintSize.y) / 2), U32(TextDim), hint.c_str());
                ImGui::Dummy(ImVec2(width, height));
            }

            // Sticks beside the channel bars when there's room, stacked otherwise.
            const float box{std::clamp(ImGui::GetContentRegionAvail().x * 0.2f, 96.0f * scale, 150.0f * scale)};
            const float sticksWidth{box * 2.16f};
            const bool sideBySide{ImGui::GetContentRegionAvail().x > sticksWidth + 300 * scale};
            ImGui::Dummy(ImVec2(0, 2 * scale));
            ImGui::BeginGroup();
            DrawSticks(box, false);
            ImGui::EndGroup();
            if (sideBySide)
                ImGui::SameLine(0, 28 * scale);
            ImGui::BeginGroup();
            auto position{[&](int channel) {
                return std::clamp(static_cast<float>(channels->get(channel) - CrsfChannelMin) / CrsfChannelDiff, 0.0f, 1.0f);
            }};
            auto centered{[&](const char* label, int channel) {
                float value{position(channel)};
                int percent{static_cast<int>(std::lround((value - 0.5f) * 200.0f))};
                ui::ChannelBar(label, value, true, Accent, percent == 0 ? "0%" : fmt::format("{:+}%", percent).c_str());
            }};
            centered("Roll", 0);
            centered("Pitch", 1);
            ui::ChannelBar("Throttle", position(2), false, armed ? Red : TextDim, fmt::format("{}%", static_cast<int>(position(2) * 100.0f + 0.5f)).c_str());
            centered("Yaw", 3);
            ImGui::Dummy(ImVec2(0, 2 * scale));
            ImGui::TextColored(TextDim, "Switches");
            ImGui::SameLine(86 * scale);
            constexpr std::array<const char*, 4> SwitchNames{"Arm", "Aux 2", "Aux 3", "Aux 4"};
            for (int i{}; i < static_cast<int>(SwitchNames.size()); i++) {
                bool on{channels->get(4 + i) > CrsfChannelMin};
                if (i)
                    ImGui::SameLine(0, 6 * scale);
                ui::Pill(SwitchNames[i], on ? (i == 0 ? Red : Amber) : TextDim, on);
            }
            ImGui::EndGroup();

            ImGui::Dummy(ImVec2(0, 2 * scale));
            DrawTrims(trims, helpersActive);

            ImGui::Dummy(ImVec2(0, 2 * scale));
            ui::Checkbox("Show raw controller input", &showJoystickData);
            if (showJoystickData) {
                ImGui::TextColored(TextDim, "%s", SDL_GetGamepadName(gamepad));
                for (int i{}; i < SDL_GAMEPAD_AXIS_MAX; i++) {
                    i16 signedValue{SDL_GetGamepadAxis(gamepad, static_cast<SDL_GamepadAxis>(i))};
                    u32 unsignedValue{static_cast<u32>(i32{signedValue} - (std::numeric_limits<i16>::min)())};
                    float value{static_cast<float>(unsignedValue) / (std::numeric_limits<u16>::max)()};
                    ui::ChannelBar(fmt::format("Axis {}", i).c_str(), value, true, Cyan, fmt::format("{}", signedValue).c_str());
                }
                std::string pressed;
                for (int i{}; i < static_cast<int>(raw.buttons.size()); i++)
                    if (raw.buttons[static_cast<size_t>(i)])
                        pressed += fmt::format("{} ({})  ", mapping::ButtonName(i, gamepadType), i);
                ui::Hint("Buttons: %s", pressed.empty() ? "none" : pressed.c_str());
            }
        } else {
            ui::IconText(ICON_WARNING, Amber, "No controller connected");
            ui::Hint("Plug in or pair a controller. Its sticks and buttons show up here, so you can check them before flying.");
        }

        // Stick sensitivity and control mapping: what's set, and the buttons to change them.
        ImGui::Dummy(ImVec2(0, 2 * scale));
        if (ImGui::Button(ICON_SLIDERS "  Stick sensitivity"))
            openSensitivity = true;
        ImGui::SameLine();
        if (ImGui::Button(ICON_GAMEPAD "  Control mapping"))
            openMapping = true;
        if (lowRates) {
            ImGui::SameLine(0, 12 * scale);
            ui::Pill("LOW RATES", Amber, true);
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(TextDim, "%s", SensitivitySummary(sensitivity).c_str());
        ImGui::TextColored(TextDim, "%s", MappingSummary(controlMapping).c_str());
        ImGui::PopTextWrapPos();

        ui::EndCard();
    }
};

/**
 * @brief Shows live FPV video from a USB video receiver or capture card (any UVC device) behind the UI.
 */
class FpvVideo {
  private:
    SDL_Renderer* renderer;
    SDL_Camera* camera{};
    SDL_CameraID cameraId{};
    SDL_Texture* texture{};
    int textureWidth{}, textureHeight{};
    SDL_PixelFormat frameFormat{SDL_PIXELFORMAT_UNKNOWN};
    bool convertToRgb{}; //!< The renderer can't show the camera's pixel format directly, so each frame is converted first.
    float displayAspect{4.0f / 3.0f};
    bool everHadFrame{};
    std::chrono::steady_clock::time_point lastFrameTime{}, nextOpenAttempt{};

  public:
    bool available{}; //!< Whether camera support could be started at all.
    std::string status{}; //!< A message about the video's state, empty while video is flowing.
    video::Recorder* recorder{}; //!< Gets every frame, to record it.

    explicit FpvVideo(SDL_Renderer* renderer)
        : renderer{renderer} {
        available = SDL_InitSubSystem(SDL_INIT_CAMERA) == 0;
        if (!available)
            status = fmt::format("Video is unavailable: {}", SDL_GetError());
    }

    ~FpvVideo() {
        Shutdown();
    }

    /**
     * @brief Releases the device and texture. Must run before the renderer is destroyed; safe to call twice.
     */
    void Shutdown() {
        Close();
        if (texture) {
            SDL_DestroyTexture(texture);
            texture = nullptr;
        }
        if (available) {
            SDL_QuitSubSystem(SDL_INIT_CAMERA);
            available = false;
        }
    }

    std::vector<std::pair<SDL_CameraID, std::string>> ListDevices() const {
        std::vector<std::pair<SDL_CameraID, std::string>> devices;
        if (!available)
            return devices;
        int count{};
        SDL_CameraID* ids{SDL_GetCameras(&count)};
        for (int i{}; ids && i < count; i++) {
            const char* name{SDL_GetCameraName(ids[i])};
            devices.emplace_back(ids[i], name ? std::string{name} : fmt::format("Video device {}", ids[i]));
        }
        SDL_free(ids);
        return devices;
    }

    bool IsOpen() const {
        return camera != nullptr;
    }

    SDL_CameraID OpenId() const {
        return camera ? cameraId : 0;
    }

    void Open(SDL_CameraID id) {
        Close();

        int specCount{};
        SDL_CameraSpec* specs{SDL_GetCameraSupportedFormats(id, &specCount)};
        std::optional<SDL_CameraSpec> spec{ChooseVideoSpec(std::span<const SDL_CameraSpec>(specs, specs ? specCount : 0))};
        SDL_free(specs);
        if (!spec) {
            status = "This video device only sends a format DeckTX can't show (such as MJPEG)";
            fmt::print("Video device {} has no usable formats\n", id);
            return;
        }

        camera = SDL_OpenCamera(id, &*spec);
        if (!camera) {
            status = fmt::format("Couldn't open the video receiver: {}", SDL_GetError());
            return;
        }
        cameraId = id;
        everHadFrame = false;
        status = "Waiting for video...";
        mode = fmt::format("{}x{} at {:.0f} fps", spec->width, spec->height, VideoSpecFps(*spec));
        fmt::print("Opened video device {}: {}\n", id, mode);
    }

    std::string mode{}; //!< The resolution and frame rate in use, for the UI.

    /**
     * @brief Opens the first video device if none is open, at most once a second so a failing device isn't hammered.
     */
    void OpenAnyIfNeeded() {
        if (!available || camera || std::chrono::steady_clock::now() < nextOpenAttempt)
            return;
        nextOpenAttempt = std::chrono::steady_clock::now() + std::chrono::seconds{1};
        auto devices{ListDevices()};
        if (devices.empty()) {
            status = PlugVideoShort;
            return;
        }
        Open(devices.front().first);
    }

    void Close() {
        if (camera) {
            SDL_CloseCamera(camera);
            camera = nullptr;
        }
    }

    void OnDeviceRemoved(SDL_CameraID id) {
        if (camera && id == cameraId) {
            Close();
            status = "Video receiver unplugged";
        }
    }

    void OnDeviceDenied(SDL_CameraID id) {
        if (camera && id == cameraId) {
            Close();
            status = "Access to the video receiver was denied";
        }
    }

    /**
     * @brief Takes every new frame from the device, so the picture shown is always the newest.
     */
    void Update() {
        if (!camera)
            return;
        while (true) {
            Uint64 timestamp{};
            SDL_Surface* frame{SDL_AcquireCameraFrame(camera, &timestamp)};
            if (!frame)
                break;
            SubmitFrame(frame);
            SDL_ReleaseCameraFrame(camera, frame);
        }
    }

    void SubmitFrame(SDL_Surface* frame) {
        if (recorder)
            recorder->Submit(frame);
        if (!texture || frame->w != textureWidth || frame->h != textureHeight || frame->format != frameFormat) {
            if (texture)
                SDL_DestroyTexture(texture);
            frameFormat = frame->format;
            textureWidth = frame->w;
            textureHeight = frame->h;
            texture = SDL_CreateTexture(renderer, frameFormat, SDL_TEXTUREACCESS_STREAMING, frame->w, frame->h);
            convertToRgb = texture == nullptr;
            if (convertToRgb)
                texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, frame->w, frame->h);
            if (!texture) {
                status = fmt::format("Can't display this video format: {}", SDL_GetError());
                return;
            }
            // Analog FPV video is 4:3 even though its pixels aren't square (720x480 NTSC or 720x576 PAL).
            bool analog{frame->w == 720 && (frame->h == 480 || frame->h == 576)};
            displayAspect = analog ? 4.0f / 3.0f : static_cast<float>(frame->w) / static_cast<float>(frame->h);
            fmt::print("Video: {}x{}, format 0x{:X}{}\n", frame->w, frame->h, static_cast<u32>(frame->format), convertToRgb ? " (converted)" : "");
        }

        if (convertToRgb) {
            SDL_Surface* rgb{SDL_ConvertSurface(frame, SDL_PIXELFORMAT_XRGB8888)};
            if (!rgb) {
                status = fmt::format("Can't convert video: {}", SDL_GetError());
                return;
            }
            SDL_UpdateTexture(texture, nullptr, rgb->pixels, rgb->pitch);
            SDL_DestroySurface(rgb);
        } else {
            SDL_UpdateTexture(texture, nullptr, frame->pixels, frame->pitch);
        }

        everHadFrame = true;
        lastFrameTime = std::chrono::steady_clock::now();
        status.clear();
    }

    /**
     * @return If a frame arrived in the last half second.
     */
    bool HasRecentVideo() const {
        return everHadFrame && std::chrono::steady_clock::now() - lastFrameTime < std::chrono::milliseconds{500};
    }

    /**
     * @brief Draws the latest frame as large as fits the window, keeping its shape.
     */
    void Render() {
        if (!texture || !everHadFrame)
            return;
        int outputWidth{}, outputHeight{};
        SDL_GetCurrentRenderOutputSize(renderer, &outputWidth, &outputHeight);
        float width{static_cast<float>(outputWidth)}, height{width / displayAspect};
        if (height > outputHeight) {
            height = static_cast<float>(outputHeight);
            width = height * displayAspect;
        }
        SDL_FRect destination{(outputWidth - width) / 2.0f, (outputHeight - height) / 2.0f, width, height};
        SDL_RenderTexture(renderer, texture, nullptr, &destination);
    }
};

class ElrsManager {
  private:
    crsf::Interface crsfInterface;

    std::mutex stateMutex;
    std::condition_variable stateCV;

    std::vector<crsf::Device> devices;
    std::jthread rxThread, txThread;
    bool earlyPing{}; //!< Send a ping frame early, this is used when a packet with an unrecognized device is found.
    size_t pingsSinceLastRx{}; //!< Number of pings sent since the last received packet.

    std::optional<crsf::LinkStatisticsData> linkStatistics{};
    std::optional<crsf::RcChannelsFrame> channelFrame{};
    std::optional<crsf::BatterySensorData> batteryData{};
    std::optional<crsf::GpsData> gpsData{};
    std::string flightMode{}; //!< The flight controller's name for its current mode, such as "ANGL" or "RTH".
    std::optional<crsf::AttitudeData> attitudeData{};
    std::optional<crsf::VarioData> varioData{};
    std::chrono::steady_clock::time_point linkStatisticsTime{}, batteryTime{}, gpsTime{}, flightModeTime{}, attitudeTime{}, varioTime{}; //!< When each kind of telemetry last arrived.

    crsf::Device* FindDevice(crsf::Address address) {
        auto it{std::find_if(devices.begin(), devices.end(), [&](const crsf::Device& device) { return device.address == address; })};
        if (it == devices.end())
            return nullptr;
        return &*it;
    }

    void RxThread(std::stop_token stopToken) {
        SetThreadName("ELRS RX");
        while (!stopToken.stop_requested()) {
            try {
                std::optional<crsf::FrameV> frameV{crsfInterface.ReceiveFrame(std::chrono::steady_clock::now() + std::chrono::milliseconds{100})};
                // Note: Timeouts are important so that stop tokens are checked frequently.
                if (!frameV)
                    continue;

                std::scoped_lock lock{stateMutex};
                std::visit([&](auto&& frame) {
                    using T = std::decay_t<decltype(frame)>;

                    if constexpr (std::is_same_v<T, crsf::BatterySensorFrame>) {
                        batteryData = frame.battery;
                        batteryTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::LinkStatisticsFrame>) {
                        linkStatistics = frame.statistics;
                        linkStatisticsTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::GpsFrame>) {
                        gpsData = frame.gps;
                        gpsTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::FlightModeFrame>) {
                        flightMode = frame.flightMode;
                        flightModeTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::AttitudeFrame>) {
                        attitudeData = frame.attitude;
                        attitudeTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::VarioFrame>) {
                        varioData = frame.vario;
                        varioTime = std::chrono::steady_clock::now();
                    } else if constexpr (std::is_same_v<T, crsf::PingFrame>) {
                        fmt::print("Ping frame\n");
                    } else if constexpr (std::is_same_v<T, crsf::DeviceInfoFrame>) {
                        crsf::Device* device{FindDevice(frame.originAddress)};
                        if (device) {
                            device->Update(frame.deviceName, frame.deviceMetadata);
                            fmt::print("Updated device: {}\n", device->name);
                        } else {
                            device = &devices.emplace_back(frame.originAddress, frame.deviceName, frame.deviceMetadata);
                            fmt::print("Added device: {}\n", device->name);
                        }
                    } else if constexpr (std::is_same_v<T, crsf::ParameterSettingsEntryFrame>) {
                        auto device{FindDevice(frame.originAddress)};
                        if (!device) {
                            earlyPing = true;
                            fmt::print("Device not found: 0x{:X}\n", static_cast<int>(frame.originAddress));
                            return;
                        }

                        crsf::Parameter* parameter{device->FindParameter(frame.fieldIndex)};
                        if (parameter) {
                            if (parameter->complete)
                                return;
                            parameter->ProcessChunk(frame.data, frame.chunksRemaining);
                        } else {
                            fmt::print("Parameter not found: {}\n", frame.fieldIndex);
                            return;
                        }
                    } else if constexpr (std::is_same_v<T, crsf::RadioIdFrame>) {
                        auto device{FindDevice(frame.originAddress)};
                        if (!device) {
                            earlyPing = true;
                            fmt::print("Device not found: 0x{:X}\n", static_cast<int>(frame.originAddress));
                            return;
                        }

                        device->syncData = frame.sync;
                    } else {
                        throw Exception("Unknown frame type: 0x{:X}", static_cast<u8>(frame.type));
                    }
                },
                    *frameV);

                pingsSinceLastRx = 0;
                stateCV.notify_all();
            } catch (std::exception& e) {
                fmt::print("RX Error: {}\n", e.what());
                if (!crsfInterface.IsActive()) {
                    fmt::print("Serial port is inactive, stopping RX thread\n");
                    requestStop = true;
                    return;
                }
            }
        }
    }

    void TxThread(std::stop_token stopToken) {
        SetThreadName("ELRS TX");

        std::chrono::time_point<std::chrono::steady_clock> wakeTime{std::chrono::steady_clock::now()}, pingTime{wakeTime};
        constexpr std::chrono::milliseconds WakeInterval{100}, PingInterval{250};

        bool recurringException{};
        while (!stopToken.stop_requested()) {
            std::unique_lock lock{stateMutex};
            stateCV.wait_until(lock, wakeTime > pingTime ? wakeTime : pingTime);

            try {
                if (pingsSinceLastRx >= 8) {
                    fmt::print("No packets received after {} pings, resetting device\n", pingsSinceLastRx);
                    crsfInterface.ResetDevice();
                    pingsSinceLastRx = 0;
                    earlyPing = true;
                }

                for (crsf::Device& device : devices) {
                    auto frame{device.TryGetTxFrame()};

                    if (frame) {
                        crsfInterface.SendFrame(*frame);
                    } else if (device.address == crsf::Address::CrsfTransmitter && channelFrame) {
                        crsfInterface.SendFrame(*channelFrame);
                        channelFrame.reset();
                    }
                }

                if (earlyPing || std::chrono::steady_clock::now() >= pingTime) {
                    crsf::PingFrame ping{crsf::Address::Broadcast, crsf::Address::ElrsLua};
                    crsfInterface.SendFrame(ping);
                    fmt::print("Sent ping frame\n");

                    earlyPing = false;
                    pingsSinceLastRx++;
                    pingTime = std::chrono::steady_clock::now() + PingInterval;
                }

                wakeTime = std::chrono::steady_clock::now() + WakeInterval;
            } catch (std::exception& e) {
                fmt::print("TX Error: {}\n", e.what());
                if (!crsfInterface.IsActive()) {
                    fmt::print("Serial port is inactive, stopping TX thread\n");
                    requestStop = true;
                    return;
                }
                if (recurringException) {
                    fmt::print("Recurring exception, trying to reset the device\n");
                    crsfInterface.ResetDevice();
                }
                recurringException = true;
            }
        }
    }

  public:
    std::atomic<bool> requestStop{}; //!< If any of the threads have requested a stop, this happens when they can no longer continue due to an error or the serial port being closed.

    ElrsManager(std::string portName, size_t baudRate)
        : crsfInterface{portName, baudRate}
        , rxThread{std::bind_front(&ElrsManager::RxThread, this)}
        , txThread{std::bind_front(&ElrsManager::TxThread, this)} {}

    /**
     * @brief Queues the latest channels for the TX module; called every frame. Nothing is sent without channels,
     * so if the controller is lost the receiver goes into failsafe.
     */
    void SetChannels(const std::optional<crsf::RcChannelsData>& channels) {
        if (!channels)
            return;
        std::scoped_lock lock{stateMutex};
        if (!channelFrame || channelFrame->channels != *channels) {
            channelFrame = crsf::RcChannelsFrame(*channels, crsf::Address::FlightController);
            stateCV.notify_all();
        }
    }

    struct HudData {
        std::optional<u8> linkQuality; //!< Uplink package success rate in %.
        std::optional<int> rssiDbm; //!< Uplink signal strength at the receiver.
        std::optional<float> batteryVoltage;
        std::optional<crsf::GpsData> gps; //!< The latest GPS report however old it is, so the last position is kept.
        std::chrono::steady_clock::time_point gpsTime{}; //!< When the GPS report arrived.
        std::optional<std::string> flightMode;
        std::optional<std::string> moduleName; //!< The TX module's name, such as "RadioMaster Ranger Nano".
        std::optional<std::string> rfMode; //!< The radio's packet rate, such as "LORA 150Hz".
        std::optional<int> txPowerMw;
        std::optional<crsf::AttitudeData> attitude; //!< Pitch, roll and yaw, when fresh enough to draw a horizon.
        std::optional<float> climbRate; //!< Meters per second, positive going up.
    };

    /**
     * @brief The telemetry shown over the FPV video. Link quality, battery and flight mode older than two seconds are
     * left out, the GPS report is kept however old so the plane's last position isn't lost.
     */
    HudData GetHudData() {
        std::scoped_lock lock{stateMutex};
        HudData hud{};
        auto now{std::chrono::steady_clock::now()};
        constexpr auto MaxAge{std::chrono::seconds{2}};
        if (linkStatistics && now - linkStatisticsTime < MaxAge) {
            hud.linkQuality = linkStatistics->uplinkLinkQuality;
            hud.rssiDbm = static_cast<int>(std::lround(linkStatistics->UplinkRssi1()));
        }
        if (batteryData && now - batteryTime < MaxAge)
            hud.batteryVoltage = batteryData->Voltage();
        hud.gps = gpsData;
        hud.gpsTime = gpsTime;
        if (!flightMode.empty() && now - flightModeTime < MaxAge)
            hud.flightMode = flightMode;
        if (linkStatistics) {
            hud.rfMode = linkStatistics->RfMode();
            hud.txPowerMw = linkStatistics->UplinkTxPower();
        }
        for (const crsf::Device& device : devices)
            if (device.address == crsf::Address::CrsfTransmitter)
                hud.moduleName = device.name;
        if (attitudeData && now - attitudeTime < std::chrono::milliseconds{1000})
            hud.attitude = attitudeData;
        if (varioData && now - varioTime < MaxAge)
            hud.climbRate = varioData->VerticalSpeed();
        return hud;
    }

    void Draw() {
        std::scoped_lock lock{stateMutex};

        try {
            bool wrotePackets{};

            if (linkStatistics) {
                ImGui::Text("Link Statistics:");
                ImGui::Indent();

                ImGui::Text("RF Mode: %s", linkStatistics->RfMode());
                ImGui::Text("Diversity active antenna: %d", linkStatistics->activeAntenna);

                // Uplink
                ImGui::Text("Uplink TX Power: %d mW", linkStatistics->UplinkTxPower());
                ImGui::ProgressBar(linkStatistics->UplinkRssi1Norm(), ImVec2(0.0f, 0.0f), fmt::format("Uplink RSSI Ant. 1: {} dBm", linkStatistics->UplinkRssi1()).c_str());
                ImGui::ProgressBar(linkStatistics->UplinkRssi2Norm(), ImVec2(0.0f, 0.0f), fmt::format("Uplink RSSI Ant. 1: {} dBm", linkStatistics->UplinkRssi2()).c_str());
                ImGui::ProgressBar(linkStatistics->UplinkLinkQualityNorm(), ImVec2(0.0f, 0.0f), fmt::format("Uplink Package success rate: {}%", linkStatistics->uplinkLinkQuality).c_str());
                ImGui::ProgressBar(linkStatistics->UplinkSnrNorm(), ImVec2(0.0f, 0.0f), fmt::format("Uplink SNR: {} dB", linkStatistics->uplinkSnr).c_str());

                // Downlink
                ImGui::ProgressBar(linkStatistics->DownlinkRssiNorm(), ImVec2(0.0f, 0.0f), fmt::format("Downlink RSSI: {} dBm", linkStatistics->DownlinkRssi()).c_str());
                ImGui::ProgressBar(linkStatistics->DownlinkLinkQualityNorm(), ImVec2(0.0f, 0.0f), fmt::format("Downlink package success rate: {}%", linkStatistics->downlinkLinkQuality).c_str());
                ImGui::ProgressBar(linkStatistics->DownlinkSnrNorm(), ImVec2(0.0f, 0.0f), fmt::format("Downlink SNR: {} dB", linkStatistics->downlinkSnr).c_str());

                ImGui::Unindent();

                for (crsf::Device& device : devices) {
                    if (device.syncData) {
                        ImGui::Text("Device: %s (Address: 0x%02hhX)", device.name.c_str(), static_cast<u8>(device.address));
                        ImGui::Indent();
                        ImGui::Text("Packet Rate: %d", device.syncData->packetRate);
                        ImGui::Text("Packet Offset: %d", device.syncData->packetOffset);
                        ImGui::Unindent();
                    }
                }

                ImGui::Separator();
            }


            if (batteryData) {
                ImGui::Text("Battery:");
                ImGui::Indent();
                ImGui::Text("Voltage: %.2f V", batteryData->Voltage());
                ImGui::Text("Current: %.2f A", batteryData->Current());
                ImGui::Text("Capacity: %.2f Ah", batteryData->Capacity());
                ImGui::Text("Remaining Capacity: %d%%", batteryData->RemainingCapacity());
                ImGui::Unindent();
                ImGui::Separator();
            }

            for (crsf::Device& device : devices) {
                ImGui::Text("Device: %s (Address: 0x%02hhX, Serial No: 0x%08X)", device.name.c_str(), static_cast<u8>(device.address), device.metadata.serialNo);
                ImGui::Indent();
                ImGui::Text("HW Version: 0x%02X, SW Version: 0x%02X", device.metadata.hardwareVersion, device.metadata.softwareVersion);
                ImGui::Text("Parameters: (v0x%02X - %d)", device.metadata.parameterVersion, device.metadata.fieldCount);

                ImGui::Indent();
                for (crsf::Parameter& parameter : device.parameters) {
                    if (parameter.complete || parameter.activeCommand) {
                        std::visit([&](auto value) {
                            if constexpr (std::is_same_v<decltype(value), crsf::IntegerParameter<u8>> || std::is_same_v<decltype(value), crsf::IntegerParameter<i8>> || std::is_same_v<decltype(value), crsf::IntegerParameter<u16>> || std::is_same_v<decltype(value), crsf::IntegerParameter<u32>>) {
                                i64 integerValue{static_cast<i64>(value.value)};
                                i64 step{1};
                                if (ImGui::InputScalar(parameter.name.data(), ImGuiDataType_U64, &integerValue, &step)) {
                                    if (integerValue < value.min)
                                        integerValue = value.min;
                                    else if (integerValue > value.max)
                                        integerValue = value.max;
                                    value.value = static_cast<decltype(value.value)>(integerValue);
                                    fmt::print("Set '{}' to {}\n", parameter.name, value.value);
                                    device.WriteParameter(parameter.fieldIndex, value.value);
                                    wrotePackets = true;
                                }
                            } else if constexpr (std::is_same_v<decltype(value), crsf::FloatParameter>) {
                                std::string format{"%." + std::to_string(value.precision) + "f"};
                                if (ImGui::InputFloat(parameter.name.data(), &value.value, value.step, value.step * 10, format.c_str())) {
                                    if (value.value < value.min)
                                        value.value = value.min;
                                    else if (value.value > value.max)
                                        value.value = value.max;
                                    fmt::print("Set '{}' to {}\n", parameter.name, value.value);
                                    device.WriteParameter(parameter.fieldIndex, value.value);
                                    wrotePackets = true;
                                }
                            } else if constexpr (std::is_same_v<decltype(value), crsf::TextSelectionParameter>) {
                                ImGui::Text("%s", parameter.name.data());
                                if (ImGui::BeginCombo(fmt::format("##PARAM{}-{}", parameter.fieldIndex, device.name).c_str(), std::string{value.options[value.selectedIndex]}.c_str())) {
                                    for (u8 i{0}; i < value.options.size(); ++i) {
                                        bool selected{i == value.selectedIndex};
                                        if (ImGui::Selectable(fmt::format("{}{}", value.options[i], i == value.defaultIndex ? " (Default)" : "").c_str(), selected)) {
                                            value.selectedIndex = i;
                                            fmt::print("Selected '{}' ({}) in field #{} ({})\n", value.options[i], i, parameter.fieldIndex, parameter.name);
                                            device.WriteParameter(parameter.fieldIndex, static_cast<u8>(i));
                                            wrotePackets = true;
                                        }
                                        if (selected)
                                            ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                            } else if constexpr (std::is_same_v<decltype(value), crsf::FolderParameter>) {
                                ImGui::Unindent();
                                ImGui::Text("%s", value.displayName.empty() ? parameter.name.data() : value.displayName.data());
                                ImGui::Indent();
                            } else if constexpr (std::is_same_v<decltype(value), crsf::InfoParameter>) {
                                ImGui::Text("%s: %s", parameter.name.data(), value.display.data());
                            } else if constexpr (std::is_same_v<decltype(value), crsf::CommandParameter>) {
                                if (ImGui::Button(parameter.name.data())) {
                                    device.WriteParameter(parameter.fieldIndex, static_cast<u8>(crsf::CommandStep::Click));
                                    wrotePackets = true;
                                } else if (parameter.complete && parameter.activeCommand && parameter.updateTime + std::chrono::seconds{1} < std::chrono::steady_clock::now()) {
                                    device.WriteParameter(parameter.fieldIndex, static_cast<u8>(crsf::CommandStep::Query));
                                    wrotePackets = true;
                                }
                                if (value.step != crsf::CommandStep::Idle) {
                                    ImGui::SameLine();
                                    ImGui::Text("%s", crsf::CommandStepToString(value.step));
                                }
                            } else {
                                ImGui::Text("Unhandled '%s' type: %d", parameter.name.data(), static_cast<int>(parameter.type));
                            }
                        },
                            parameter.value);
                    } else {
                        ImGui::Text("Parameter #%d", parameter.fieldIndex);
                    }
                }
                ImGui::Unindent();

                ImGui::Unindent();
                ImGui::Separator();

                if (ImGui::Button("Reset Device")) {
                    crsfInterface.ResetDevice();
                    wrotePackets = true;
                }
            }

            if (wrotePackets)
                stateCV.notify_all();
        } catch (std::exception& e) {
            fmt::print("Error: {}\n", e.what());
            ImGui::Text("Error: %s", e.what());
        }
    }
};

/**
 * @return The colour a flight mode is shown in: autopilot modes in cyan, warnings in amber, failsafe in red.
 */
static ImVec4 FlightModeColor(nav::ModeKind kind) {
    switch (kind) {
        case nav::ModeKind::Autopilot:
            return ui::color::Cyan;
        case nav::ModeKind::Warning:
            return ui::color::Amber;
        case nav::ModeKind::Danger:
            return ui::color::Red;
        default:
            return ui::color::Text;
    }
}

/**
 * @return A wall-clock time for display, such as "Dec 13, 09:41 PM".
 */
/**
 * @return A battery icon about as full as the charge.
 */
static const char* BatteryIcon(int percent) {
    return percent >= 85 ? ICON_BATTERY_FULL : percent >= 60 ? ICON_BATTERY_THREE_QUARTERS : percent >= 35 ? ICON_BATTERY_HALF : percent >= 12 ? ICON_BATTERY_QUARTER : ICON_BATTERY_EMPTY;
}

static std::string FormatWallTime(std::time_t time) {
    std::tm* local{std::localtime(&time)};
    if (!local)
        return "unknown time";
    char buffer[64]{};
    std::strftime(buffer, sizeof(buffer), "%b %d, %I:%M %p", local);
    return buffer;
}

/**
 * @return A duration like "3:07", or "1:02:07" past an hour.
 */
static std::string FormatDuration(double seconds) {
    const long total{std::max(0L, static_cast<long>(seconds))};
    if (total >= 3600)
        return fmt::format("{}:{:02}:{:02}", total / 3600, total / 60 % 60, total % 60);
    return fmt::format("{}:{:02}", total / 60, total % 60);
}

/**
 * @return A long duration in words, like "1 h 24 min" or "12 min".
 */
static std::string FormatLongDuration(double seconds) {
    const long minutes{std::lround(seconds / 60.0)};
    if (minutes >= 60)
        return fmt::format("{} h {} min", minutes / 60, minutes % 60);
    return fmt::format("{} min", minutes);
}

/**
 * @return A file:// link to a folder, for opening it in the file manager.
 */
static std::string FileUrl(const std::filesystem::path& path) {
    std::string url{"file://"};
#ifdef _WIN32
    url += "/";
#endif
    for (unsigned char character : path.generic_u8string()) {
        if (std::isalnum(character) || std::strchr("/-_.~:", character))
            url += static_cast<char>(character);
        else
            url += fmt::format("%{:02X}", character);
    }
    return url;
}

/**
 * @brief Draws a QR code that a phone camera can scan, such as a map link to where the plane is.
 */
static void DrawQrCode(const std::string& text, float moduleSize) {
    static std::string cachedText;
    static std::optional<qrcodegen::QrCode> cachedCode;
    if (text != cachedText || !cachedCode) {
        cachedText = text;
        cachedCode = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    }
    constexpr int QuietZone{4}; // Scanners need a white border four modules wide.
    const int size{cachedCode->getSize()};
    const float total{(size + 2 * QuietZone) * moduleSize};
    const ImVec2 origin{ImGui::GetCursorScreenPos()};
    ImDrawList* draw{ImGui::GetWindowDrawList()};
    draw->AddRectFilled(origin, ImVec2(origin.x + total, origin.y + total), IM_COL32(255, 255, 255, 255), 8 * ui::Scale());
    for (int y{}; y < size; y++)
        for (int x{}; x < size; x++)
            if (cachedCode->getModule(x, y)) {
                ImVec2 topLeft{origin.x + (QuietZone + x) * moduleSize, origin.y + (QuietZone + y) * moduleSize};
                draw->AddRectFilled(topLeft, ImVec2(topLeft.x + moduleSize, topLeft.y + moduleSize), IM_COL32(0, 0, 0, 255));
            }
    ImGui::Dummy(ImVec2(total, total));
}

/**
 * @brief Draws an arrow pointing at an angle, where 0 is straight up and angles go clockwise.
 */
static void DrawDirectionArrow(float size, double angleDegrees, ImU32 color) {
    const ImVec2 origin{ImGui::GetCursorScreenPos()};
    const ImVec2 center{origin.x + size / 2, origin.y + size / 2};
    const float radius{size * 0.48f};
    const double angle{nav::ToRadians(angleDegrees)};
    auto point{[&](double offset, float length) {
        return ImVec2(center.x + static_cast<float>(std::sin(angle + offset)) * length, center.y - static_cast<float>(std::cos(angle + offset)) * length);
    }};
    const ImVec2 tip{point(0.0, radius)}, left{point(nav::ToRadians(140.0), radius)}, right{point(nav::ToRadians(-140.0), radius)}, notch{point(std::numbers::pi, radius * 0.25f)};
    ImDrawList* draw{ImGui::GetWindowDrawList()};
    draw->AddTriangleFilled(tip, left, notch, color);
    draw->AddTriangleFilled(tip, notch, right, color);
    ImGui::Dummy(ImVec2(size, size));
}

/**
 * @brief A label and value pair, for the small stat grids in cards.
 */
static void Stat(const char* icon, const char* label, const std::string& value, ImVec4 valueColor = ui::color::Text) {
    ImGui::TextColored(ui::color::TextDim, "%s", icon);
    ImGui::SameLine();
    ImGui::TextColored(ui::color::TextDim, "%s", label);
    ImGui::SameLine(150 * ui::Scale());
    ImGui::PushFont(ui::fonts.bold);
    ImGui::TextColored(valueColor, "%s", value.c_str());
    ImGui::PopFont();
}

/**
 * @brief Draws the Plane GPS card: live position, flight mode, distance from home, and the last known location with a
 * map link and QR code for finding it after a crash. Hidden until there's something to show.
 */
static void DrawPlaneGps(nav::PlaneTracker& tracker, const std::optional<std::string>& flightMode, bool connected, bool& showQrCode) {
    using namespace ui::color;
    const auto& lastKnown{tracker.GetLastKnown()};
    if (!connected && !lastKnown && !tracker.GpsSeen())
        return;
    const bool live{tracker.HasLiveFix()};
    ui::BeginCard("gps", ICON_SATELLITE_DISH, "Plane GPS");

    if (flightMode) {
        nav::FlightModeName mode{nav::DescribeFlightMode(*flightMode)};
        ImGui::TextColored(TextDim, "Flight mode");
        ImGui::SameLine(150 * ui::Scale());
        ui::Pill(mode.name.c_str(), FlightModeColor(mode.kind), mode.kind == nav::ModeKind::Danger);
    }

    if (live) {
        const nav::GpsFix& fix{*tracker.LastFix()};
        double heightFeet{*tracker.HeightAboveHome() * nav::MetersToFeet};
        if (auto distance{tracker.DistanceFromHome()})
            Stat(ICON_HOUSE, "From home", fmt::format("{}  {}", nav::FormatDistance(*distance), nav::CompassPoint(*tracker.BearingFromHome())));
        else
            Stat(ICON_HOUSE, "From home", "home not set yet", Amber);
        Stat(ICON_RULER_VERTICAL, tracker.Home() ? "Height" : "Altitude", fmt::format("{:.0f} ft{}", heightFeet, heightFeet > nav::FaaHeightLimitFeet ? "  - over the 400 ft limit!" : ""), heightFeet > nav::FaaHeightLimitFeet ? Red : Text);
        Stat(ICON_GAUGE, "Speed", fmt::format("{:.0f} mph", fix.groundSpeedKmh * nav::KmhToMph));
        Stat(ICON_SATELLITE, "Satellites", fmt::format("{}", fix.satellites), fix.satellites >= 6 ? Green : Amber);
        Stat(ICON_LOCATION_DOT, "Position", fmt::format("{:.6f}, {:.6f}", fix.position.latitude, fix.position.longitude));
        if (!tracker.Home())
            ui::Hint("Home is set when you arm on the ground with a GPS fix.");
        if (ImGui::Button(ICON_HOUSE "  Set home here"))
            tracker.SetHomeHere();
    } else if (tracker.SignalLost()) {
        ui::IconText(ICON_WARNING, Red, "GPS signal lost %s", nav::FormatAgo(tracker.LastFixAge()).c_str());
    } else if (tracker.GpsSeen()) {
        ui::IconText(ICON_SATELLITE, Amber, "Waiting for a GPS fix (%d satellites)", tracker.LatestReport()->satellites);
        ui::Hint("Keep the plane outside with a clear view of the sky.");
    } else if (connected) {
        ui::Hint("No GPS data from the plane. Showing its location needs a flight controller with a GPS on the plane (see the README).");
    }

    if (lastKnown) {
        std::string mapLink{nav::MapLink(lastKnown->position)};
        const float qrSize{(33 + 8) * 5.0f * ui::Scale()}; // A map link makes a 33-module code.
        const bool qrBeside{showQrCode && ImGui::GetContentRegionAvail().x > qrSize + 240 * ui::Scale()};
        ImGui::BeginGroup();
        if (qrBeside) // Text wraps before the QR code instead of at the card's edge.
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - qrSize - 20 * ui::Scale());
        if (!live) {
            std::string when{lastKnown->fromEarlierSession || !tracker.LastFix() ? "saved " + FormatWallTime(lastKnown->time) : nav::FormatAgo(tracker.LastFixAge())};
            ImGui::Dummy(ImVec2(0, 2 * ui::Scale()));
            ImGui::PushFont(ui::fonts.bold);
            ui::IconText(ICON_LOCATION_DOT, Amber, "Last known location");
            ImGui::PopFont();
            ImGui::Text("%.7f, %.7f", lastKnown->position.latitude, lastKnown->position.longitude);
            if (tracker.Home() && !lastKnown->fromEarlierSession)
                ui::Hint("%s %s of home, %s", nav::FormatDistance(nav::DistanceMeters(*tracker.Home(), lastKnown->position)).c_str(), nav::CompassPoint(nav::BearingDegrees(*tracker.Home(), lastKnown->position)), when.c_str());
            else
                ui::Hint("%s", when.c_str());
        }
        if (qrBeside) {
            ui::Hint("Scan the code with your phone's camera to open the map there.");
            ImGui::PopTextWrapPos();
        }
        ImGui::EndGroup();
        if (qrBeside) {
            ImGui::SameLine(0, 20 * ui::Scale());
            DrawQrCode(mapLink, 5.0f * ui::Scale());
        }
        if (ui::PrimaryButton(ICON_MAP "  Open map"))
            SDL_OpenURL(mapLink.c_str());
        ImGui::SameLine();
        if (ImGui::Button(ICON_COPY "  Copy"))
            SDL_SetClipboardText(fmt::format("{:.7f}, {:.7f}", lastKnown->position.latitude, lastKnown->position.longitude).c_str());
        ImGui::SameLine();
        if (ImGui::Button(showQrCode ? ICON_QRCODE "  Hide QR code" : ICON_QRCODE "  QR code for your phone"))
            showQrCode = !showQrCode;
        if (showQrCode && !qrBeside) {
            ui::Hint("Scan with your phone's camera to open the map at the plane's %s location.", live ? "current" : "last known");
            DrawQrCode(mapLink, 5.0f * ui::Scale());
        }
    }
    ui::EndCard();
}

/**
 * @brief Draws the GPS readout in the FPV view's top-right corner: flight mode, distance and direction home, height,
 * speed and satellites, or where the plane was last seen if the GPS signal is lost.
 */
static void DrawFpvNavigation(const nav::PlaneTracker& tracker, const std::optional<std::string>& flightMode, const ImGuiViewport* viewport, ImGuiWindowFlags flags, bool tapesShown = false) {
    using namespace ui::color;
    if (!tracker.GpsSeen() && !flightMode)
        return;
    const float margin{16 * ui::Scale()};
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + margin), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.62f);
    if (ImGui::Begin("FPV Navigation", nullptr, flags | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
        ImGui::PushFont(ui::fonts.hud);
        if (flightMode) {
            nav::FlightModeName mode{nav::DescribeFlightMode(*flightMode)};
            ImGui::TextColored(FlightModeColor(mode.kind), "%s", mode.name.c_str());
        }

        if (tracker.HasLiveFix()) {
            const nav::GpsFix& fix{*tracker.LastFix()};
            if (auto distance{tracker.DistanceFromHome()}) {
                ui::IconText(ICON_HOUSE, TextDim, "%s", nav::FormatDistance(*distance).c_str());
                ImGui::SameLine();
                if (auto direction{tracker.HomeDirectionFromNose()})
                    DrawDirectionArrow(ImGui::GetTextLineHeight(), *direction, U32(Green));
                else
                    ImGui::TextColored(TextDim, "%s", nav::CompassPoint(nav::BearingDegrees(fix.position, *tracker.Home())));
            } else {
                ui::IconText(ICON_HOUSE, Amber, "Home not set");
            }
            double heightFeet{*tracker.HeightAboveHome() * nav::MetersToFeet};
            if (heightFeet > nav::FaaHeightLimitFeet)
                ui::IconText(ICON_RULER_VERTICAL, Red, "%.0f ft  OVER 400", heightFeet);
            else if (!tapesShown)
                ui::IconText(ICON_RULER_VERTICAL, TextDim, "%.0f ft", heightFeet);
            if (!tapesShown)
                ui::IconText(ICON_GAUGE, TextDim, "%.0f mph", fix.groundSpeedKmh * nav::KmhToMph);
            ImGui::TextColored(TextDim, ICON_SATELLITE);
            ImGui::SameLine();
            ImGui::TextColored(fix.satellites >= 6 ? Green : Amber, "%d sats", fix.satellites);
        } else if (tracker.SignalLost()) {
            ui::IconText(ICON_WARNING, Red, "GPS SIGNAL LOST");
            ImGui::PopFont();
            if (tracker.LastFix()) {
                if (tracker.Home())
                    ImGui::Text("Last seen %s %s of home", nav::FormatDistance(*tracker.DistanceFromHome()).c_str(), nav::CompassPoint(*tracker.BearingFromHome()));
                ImGui::TextColored(TextDim, "%s - %s", nav::FormatAgo(tracker.LastFixAge()).c_str(), WithKey("location in the panel", mapping::Function::FpvView).c_str());
            }
            ImGui::PushFont(ui::fonts.hud);
        } else if (tracker.GpsSeen()) {
            ui::IconText(ICON_SATELLITE, Amber, "No fix yet (%d sats)", tracker.LatestReport()->satellites);
        }
        ImGui::PopFont();
    }
    ImGui::End();
}

/**
 * @return A short version line for the top bar, such as "v9 · up to date".
 */
static std::string UpdateSummary(update::Updater& updater) {
    using State = update::Updater::State;
    const update::Updater::Status status{updater.GetStatus()};
    const int version{updater.CurrentVersionNumber()};
    switch (status.state) {
        case State::Checking:
            return fmt::format("v{}  ·  checking for updates", version);
        case State::UpToDate:
            return fmt::format(ICON_CIRCLE_CHECK "  v{}  ·  up to date", version);
        case State::Available:
            return fmt::format(ICON_DOWNLOAD "  v{} available", status.available->version);
        case State::Downloading:
            return fmt::format(ICON_DOWNLOAD "  downloading v{}", status.available ? status.available->version : 0);
        case State::Installed:
            return fmt::format(ICON_CIRCLE_CHECK "  v{} installed", status.available ? status.available->version : 0);
        case State::Failed:
            return fmt::format("v{}  ·  " ICON_WARNING "  update check failed", version);
        default:
            return fmt::format("v{}", version);
    }
}

/**
 * @brief Draws the update card when there's something to do: a new version to install, a download in progress, a
 * restart to finish, or an error. Installing is never offered while connected to the TX module, so an update can't
 * interrupt a flight.
 * @param installRequested Set when the Install button is pressed.
 * @param restartRequested Set when the Restart button is pressed after an update was installed.
 */
static void DrawUpdateCard(update::Updater& updater, bool connected, bool& installRequested, bool& restartRequested) {
    using State = update::Updater::State;
    using namespace ui::color;
    const update::Updater::Status status{updater.GetStatus()};
    if (status.state != State::Available && status.state != State::Downloading && status.state != State::Installed && status.state != State::Failed)
        return;

    ui::BeginCard("update", ICON_DOWNLOAD, "Update");
    const int version{updater.CurrentVersionNumber()};
    switch (status.state) {
        case State::Available:
            ImGui::PushFont(ui::fonts.bold);
            ImGui::TextColored(Accent, "Version %d is available", status.available->version);
            ImGui::PopFont();
            ImGui::SameLine();
            ui::Hint("you have %d", version);
            if (!status.available->notes.empty())
                ui::Hint("%s", status.available->notes.c_str());
            if (connected)
                ui::IconText(ICON_LOCK, TextDim, "Disconnect from the TX module to install it.");
            else if (ui::PrimaryButton(ICON_DOWNLOAD "  Install update"))
                installRequested = true;
            break;
        case State::Downloading:
            ImGui::TextColored(Accent, "Downloading version %d...", status.available ? status.available->version : 0);
            break;
        case State::Installed:
            ui::IconText(ICON_CIRCLE_CHECK, Green, "Version %d is installed.", status.available ? status.available->version : 0);
            if (connected)
                ui::Hint("Disconnect, then restart DeckTX to use it.");
            else if (ui::PrimaryButton(ICON_ARROWS_ROTATE "  Restart DeckTX now"))
                restartRequested = true;
            break;
        case State::Failed:
            ui::IconText(ICON_WARNING, Amber, "%s", "Update problem");
            ui::Hint("%s", status.message.c_str());
            if (ImGui::Button(ICON_ARROWS_ROTATE "  Try again"))
                updater.Check();
            break;
        default:
            break;
    }
    ui::EndCard();
}

/**
 * @brief The status panel in the top-left corner of the FPV and map views: armed or safe, link and battery.
 */
static void DrawStatusPanel(const Controls& controls, const std::optional<ElrsManager::HudData>& hud, const FlightLog& flightLog, int flightMinutes, bool recording, const alerts::Monitor& alertMonitor, const PowerMonitor& power, const ImGuiViewport* viewport, ImGuiWindowFlags flags) {
    const float uiScale{ui::Scale()};
    const float margin{16 * uiScale};
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + margin, viewport->WorkPos.y + margin));
    ImGui::SetNextWindowBgAlpha(0.62f);
    if (ImGui::Begin("Status", nullptr, flags | ImGuiWindowFlags_NoNav)) {
        ImGui::PushFont(ui::fonts.hud);
        if (!controls.HasGamepad())
            ui::IconText(ICON_GAMEPAD, ui::color::Red, "NO CONTROLLER");
        else if (controls.Armed())
            ui::IconText(ICON_LOCK_OPEN, ui::color::Red, "ARMED  %d%%", static_cast<int>(controls.Throttle() * 100.0f + 0.5f));
        else
            ui::IconText(ICON_LOCK, ui::color::Green, "SAFE");
        if (controls.LowRates()) {
            ImGui::SameLine(0, 18 * uiScale);
            ImGui::TextColored(ui::color::Amber, "LOW RATES");
        }

        if (hud) {
            ImGui::TextColored(ui::color::TextDim, ICON_SIGNAL);
            ImGui::SameLine();
            if (hud->linkQuality)
                ImGui::TextColored(*hud->linkQuality >= 70 ? ui::color::Green : ui::color::Red, "%d%%", static_cast<int>(*hud->linkQuality));
            else
                ImGui::TextColored(ui::color::Amber, "no data");
            if (hud->batteryVoltage) {
                ImGui::SameLine(0, 22 * uiScale);
                if (alertMonitor.BatteryLow()) {
                    const ImVec4 tone{alertMonitor.BatteryCritical() ? ui::color::Red : ui::color::Amber};
                    ImGui::TextColored(tone, ICON_BATTERY_QUARTER);
                    ImGui::SameLine();
                    ImGui::TextColored(tone, "%.1f V", *hud->batteryVoltage);
                } else {
                    ui::IconText(ICON_BATTERY_HALF, ui::color::TextDim, "%.1f V", *hud->batteryVoltage);
                }
            }
            ImGui::PopFont();
        } else {
            ui::IconText(ICON_WARNING, ui::color::Red, "NOT CONNECTED");
            ImGui::PopFont();
            ImGui::TextColored(ui::color::TextDim, "The plane gets no controls");
        }
        // The flight timer and the recording light.
        const double seconds{flightLog.ArmedSeconds()};
        if (flightLog.InFlight() || recording) {
            ImGui::PushFont(ui::fonts.hud);
            if (flightLog.InFlight()) {
                const int limit{flightMinutes * 60};
                const ImVec4 tone{limit > 0 && seconds >= limit ? ui::color::Red : limit > 0 && seconds >= limit - 60 ? ui::color::Amber : ui::color::Text};
                ui::IconText(ICON_STOPWATCH, ui::color::TextDim, "%s", "");
                ImGui::SameLine(0, 0);
                ImGui::TextColored(tone, "%s", FormatDuration(seconds).c_str());
                if (recording)
                    ImGui::SameLine(0, 22 * uiScale);
            }
            if (recording)
                ui::IconText(ICON_CIRCLE_DOT, ui::color::Red, "REC");
            ImGui::PopFont();
        }
        // The Deck's own battery, once it's running low.
        if (alertMonitor.DeckLow() && power.Get().percent) {
            ImGui::PushFont(ui::fonts.hud);
            const ImVec4 tone{alertMonitor.DeckCritical() ? ui::color::Red : ui::color::Amber};
            ui::IconText(BatteryIcon(*power.Get().percent), tone, "%s %d%%", power.SteamDeck() ? "DECK" : "PC", *power.Get().percent);
            ImGui::PopFont();
        }
        if (!controls.Armed() && controls.HasGamepad() && !Key(mapping::Function::Arm).empty())
            ImGui::TextColored(ui::color::TextDim, "Press %s to arm", Key(mapping::Function::Arm).c_str());
    }
    ImGui::End();
}

/**
 * @brief Where the map is looking, and how.
 */
struct MapState {
    nav::Position center{39.8, -98.6}; //!< The middle of the USA until something better is known.
    int zoom{4};
    bool follow{true}; //!< Keep the plane in the middle.
    bool placed{}; //!< Whether the view has been centered on something real yet.
    int drawnTiles{}; //!< Map tiles drawn in the last frame, for tests.
    char goToText[128]{}; //!< What was typed into "Go to".
    bool goToFailed{}, goToRefocus{};
};

static constexpr double MapSaveRadiusMeters{1500.0}; //!< "Save area" covers this far around the middle of the map.
static constexpr int MapSaveMinZoom{12};

/**
 * @brief Draws a control's response curve: stick position across, control position up, with the straight line for
 * comparison, the dead zone shaded and a dot where the stick is now.
 * @param centered Sticks run from -1 to 1 with the middle at the center; the throttle runs from 0 to 1.
 * @param live The stick (or trigger) position now and the control it gives, if there's a controller.
 */
static void DrawResponseCurve(float side, bool centered, const std::function<float(float)>& curve, float deadzone, std::optional<std::pair<float, float>> live) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    ImDrawList* draw{ImGui::GetWindowDrawList()};
    const ImVec2 topLeft{ImGui::GetCursorScreenPos()}, bottomRight{topLeft.x + side, topLeft.y + side};
    const float inset{8 * scale}, span{side - 2 * inset};
    const float low{centered ? -1.0f : 0.0f};
    auto toScreen{[&](float x, float y) { return ImVec2(topLeft.x + inset + (x - low) / (1.0f - low) * span, bottomRight.y - inset - (y - low) / (1.0f - low) * span); }};

    draw->AddRectFilled(topLeft, bottomRight, U32(Background), 10 * scale);
    draw->AddRect(topLeft, bottomRight, U32(CardBorder), 10 * scale, 0, 1.0f * scale);
    const ImU32 grid{IM_COL32(255, 255, 255, 20)};
    for (int i{1}; i < 4; i++) {
        const float t{low + (1.0f - low) * static_cast<float>(i) / 4};
        draw->AddLine(toScreen(t, low), toScreen(t, 1.0f), grid, 1.0f * scale);
        draw->AddLine(toScreen(low, t), toScreen(1.0f, t), grid, 1.0f * scale);
    }
    if (centered && deadzone > 0)
        draw->AddRectFilled(toScreen(-deadzone, 1.0f), toScreen(deadzone, -1.0f), IM_COL32(255, 255, 255, 14));
    draw->AddLine(toScreen(low, low), toScreen(1.0f, 1.0f), IM_COL32(255, 255, 255, 45), 1.5f * scale); // Straight, full throw.

    std::array<ImVec2, 97> points;
    for (size_t i{}; i < points.size(); i++) {
        const float x{low + (1.0f - low) * static_cast<float>(i) / static_cast<float>(points.size() - 1)};
        points[i] = toScreen(x, curve(x));
    }
    draw->AddPolyline(points.data(), static_cast<int>(points.size()), U32(Accent), ImDrawFlags_None, 2.5f * scale);

    if (live) {
        const ImVec2 dot{toScreen(std::clamp(live->first, low, 1.0f), std::clamp(live->second, low, 1.0f))};
        draw->AddLine(ImVec2(dot.x, toScreen(0, centered ? 0.0f : low).y), dot, U32(Amber, 0.5f), 1.0f * scale);
        draw->AddCircleFilled(dot, 7 * scale, U32(Amber, 0.25f), 24);
        draw->AddCircleFilled(dot, 4.5f * scale, U32(Amber), 24);
    }
    ImGui::Dummy(ImVec2(side, side));
}

/**
 * @brief ImGui's slider, except that a touch that turns into scrolling the page puts the value back where it was.
 */
static bool TouchSliderInt(const char* id, int* value, int min, int max) {
    static int valueBefore{}; // Only one slider is held at a time.
    const int previous{*value};
    bool changed{ImGui::SliderInt(id, value, min, max, "", ImGuiSliderFlags_AlwaysClamp)};
    if (ImGui::IsItemActivated())
        valueBefore = previous;
    if (ui::touchScroll.Cancelled(ImGui::GetItemID()) && *value != valueBefore) {
        *value = valueBefore;
        changed = true;
    }
    return changed;
}

/**
 * @brief A slider with its name on the left and its value on the right, sized for a finger.
 * @param text The value as shown, such as "75%" or "3 s".
 * @param widest The widest value it can show, to line the sliders up.
 * @return If it changed.
 */
static bool ValueSlider(const char* label, int* value, int min, int max, float labelWidth, const std::function<std::string(int)>& text, const char* widest) {
    const float scale{ui::Scale()};
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelWidth);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * scale, 9 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 22 * scale);
    const float valueWidth{ImGui::CalcTextSize(widest).x + 10 * scale};
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - valueWidth);
    const bool changed{TouchSliderInt(fmt::format("##{}", label).c_str(), value, min, max)};
    ImGui::PopStyleVar(2);
    ImGui::SameLine(0, 0);
    const std::string shown{text(*value)};
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + valueWidth - ImGui::CalcTextSize(shown.c_str()).x);
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(ui::fonts.bold);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopFont();
    return changed;
}

/**
 * @brief A percentage slider with its name on the left, sized for a finger.
 * @return If it changed.
 */
static bool PercentSlider(const char* label, int* value, int min, int max, float labelWidth) {
    const float scale{ui::Scale()};
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelWidth);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * scale, 9 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 22 * scale);
    // The value beside the slider rather than on it, where the handle would cover it.
    const float valueWidth{ImGui::CalcTextSize("100%").x + 10 * scale};
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - valueWidth);
    const bool changed{TouchSliderInt(fmt::format("##{}", label).c_str(), value, min, max)};
    ImGui::PopStyleVar(2);
    ImGui::SameLine(0, 0);
    const std::string text{fmt::format("{}%", *value)};
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + valueWidth - ImGui::CalcTextSize(text.c_str()).x);
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(ui::fonts.bold);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopFont();
    return changed;
}

/**
 * @brief The stick sensitivity settings: presets, then rate, expo and reverse for roll, pitch and yaw, the throttle's
 * limit and expo, and the stick dead zone, each with its response curve and the stick's position on it. Changes apply
 * at once; they're locked while the throttle is armed.
 */
static void DrawSensitivityView(Sensitivity& sensitivity, const mapping::ControlMapping& controlMapping, const Controls& controls, const ImGuiViewport* viewport, bool& close) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    const bool armed{controls.Armed()};
    const bool live{controls.HasGamepad() && controls.Channels().has_value()};
    const auto& inputs{controls.Inputs()};

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * scale, 14 * scale));
    ImGui::Begin("Stick sensitivity", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    // Title, presets, done.
    ImGui::PushFont(ui::fonts.title);
    ImGui::TextColored(Accent, ICON_SLIDERS);
    ImGui::SameLine();
    ImGui::TextUnformatted("Stick sensitivity");
    ImGui::PopFont();
    {
        const std::string done{WithKey(ICON_CHECK "  Done", mapping::Function::Map) + "###done"};
        const char* reset{ICON_ROTATE "  Reset to defaults"};
        const float padding{ImGui::GetStyle().FramePadding.x * 2};
        const float doneWidth{ImGui::CalcTextSize(done.c_str(), nullptr, true).x + padding}, resetWidth{ImGui::CalcTextSize(reset).x + padding};
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - doneWidth - resetWidth - 10 * scale);
        ImGui::BeginDisabled(armed);
        // Back to the defaults, after asking.
        if (ImGui::Button(reset))
            ImGui::OpenPopup("Reset sensitivity");
        if (ImGui::BeginPopup("Reset sensitivity")) {
            ImGui::TextUnformatted("Put every sensitivity setting back to the default?");
            ui::Hint("Full rate, no expo, nothing reversed, 6%% dead zone, throttle up to 100%%.");
            if (ui::DangerButton("Reset")) {
                sensitivity = Sensitivity{};
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 10 * scale);
        if (ui::PrimaryButton(done.c_str()))
            close = true;
    }

    if (armed) {
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ICON_LOCK_OPEN, Red, "%s", WithKey("Throttle armed: disarm", mapping::Function::Arm).append(" to change sensitivity").c_str());
        ImGui::PopFont();
    } else {
        ui::Hint("Rate is how far the controls move at full stick. Expo makes small stick movements gentler and keeps the full throw. Changes are sent to the plane right away.");
    }
    ImGui::BeginDisabled(armed);

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(TextDim, "Presets");
    ImGui::SameLine(0, 12 * scale);
    const SensitivityPreset* matching{MatchingPreset(sensitivity)};
    for (const SensitivityPreset& preset : SensitivityPresets) {
        const bool current{matching == &preset};
        if (current ? ui::PrimaryButton(fmt::format(ICON_CHECK "  {}", preset.name).c_str()) : ImGui::Button(preset.name))
            ApplyPreset(sensitivity, preset);
        ImGui::SameLine(0, 8 * scale);
    }
    ImGui::TextColored(TextDim, "%s", matching ? matching->description : "Custom: roll, pitch and yaw set separately");

    // The four controls, in two columns when there's room.
    ImGui::BeginChild("sensitivity body", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    const ImVec2 available{ImGui::GetContentRegionAvail()};
    const float gutter{16 * scale};
    const bool twoColumns{available.x >= 900 * scale};
    const float columnWidth{twoColumns ? std::floor((available.x - gutter) / 2) : available.x};
    const float curveSide{std::clamp(columnWidth * 0.26f, 120 * scale, 150 * scale)};
    const float labelWidth{64 * scale};

    auto percent{[](float value) { return static_cast<int>(std::lround(value * 100.0f)); }};
    const bool lowRates{controls.LowRates()};
    auto axisCard{[&](const char* id, const char* icon, const char* title, mapping::Function function, AxisSensitivity& axis, int input) {
        const std::string where{mapping::InputName(controlMapping[function], mapping::Kind::Stick, controls.GamepadType())};
        ui::BeginCard(id, icon, title, where.c_str());
        auto curve{[&](float x) { return StickOutput(x, sensitivity.Effective(axis, lowRates), sensitivity.deadzone); }};
        const float stick{inputs[input]};
        DrawResponseCurve(curveSide, true, curve, static_cast<float>(sensitivity.deadzone) / 100.0f, live ? std::optional{std::pair{stick, curve(stick)}} : std::nullopt);
        ImGui::SameLine(0, 16 * scale);
        ImGui::BeginGroup();
        PercentSlider("Rate", &axis.rate, Sensitivity::MinRate, Sensitivity::MaxRate, labelWidth);
        PercentSlider("Expo", &axis.expo, 0, Sensitivity::MaxExpo, labelWidth);
        ui::Checkbox(fmt::format("Reverse##{}", id).c_str(), &axis.reverse);
        if (lowRates)
            ImGui::TextColored(Amber, "Low rates on: %d%% rate, %d%% expo", sensitivity.lowRate, sensitivity.lowExpo);
        else if (axis.reverse)
            ImGui::TextColored(Amber, ICON_WARNING "  Reversed: check it moves the right way");
        else if (live)
            ImGui::TextColored(TextDim, "Stick %+d%%  " ICON_ARROW_RIGHT "  sends %+d%%", percent(stick), percent(curve(stick)));
        else
            ImGui::TextColored(TextDim, "At full stick: %d%% of the throw", axis.rate);
        ImGui::EndGroup();
        ui::EndCard();
    }};
    auto throttleCard{[&] {
        ui::BeginCard("sens throttle", ICON_GAUGE, "Throttle", Key(mapping::Function::Throttle).empty() ? "not set" : Key(mapping::Function::Throttle).c_str());
        auto curve{[&](float x) { return ThrottleOutput(x, sensitivity); }};
        const float trigger{inputs[2]};
        DrawResponseCurve(curveSide, false, curve, 0.0f, live ? std::optional{std::pair{trigger, curve(trigger)}} : std::nullopt);
        ImGui::SameLine(0, 16 * scale);
        ImGui::BeginGroup();
        PercentSlider("Limit", &sensitivity.throttleLimit, Sensitivity::MinThrottleLimit, 100, labelWidth);
        PercentSlider("Expo", &sensitivity.throttleExpo, 0, Sensitivity::MaxExpo, labelWidth);
        ui::Hint("Limit caps the motor at a fully pulled trigger. Expo gives finer control at low throttle.");
        if (live)
            ImGui::TextColored(TextDim, "Trigger %d%%  " ICON_ARROW_RIGHT "  %d%% %s", percent(trigger), percent(curve(trigger)), armed ? "" : "(when armed)");
        ImGui::EndGroup();
        ui::EndCard();
    }};
    auto lowRatesCard{[&] {
        const std::string& key{Key(mapping::Function::LowRates)};
        const std::string how{key.empty() ? std::string{"no button set"} : fmt::format("{} {}  ·  {}", controlMapping.Hold(mapping::Function::LowRates) ? "hold" : "press", key, lowRates ? "on now" : "off")};
        ui::BeginCard("sens low rates", ICON_GAUGE, "Low rates", how.c_str());
        const float half{(ImGui::GetContentRegionAvail().x - 20 * scale) / 2};
        ImGui::BeginChild("low rate", ImVec2(half, ImGui::GetFrameHeight() + 20 * scale), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
        PercentSlider("Rate", &sensitivity.lowRate, Sensitivity::MinRate, Sensitivity::MaxRate, labelWidth);
        ImGui::EndChild();
        ImGui::SameLine(0, 20 * scale);
        ImGui::BeginChild("low expo", ImVec2(half, ImGui::GetFrameHeight() + 20 * scale), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
        PercentSlider("Expo", &sensitivity.lowExpo, 0, Sensitivity::MaxExpo, labelWidth);
        ImGui::EndChild();
        ui::EndCard();
    }};
    auto deadzoneCard{[&] {
        ui::BeginCard("sens deadzone", ICON_CROSSHAIRS, "Stick dead zone");
        PercentSlider("Size", &sensitivity.deadzone, 0, Sensitivity::MaxDeadzone, labelWidth);
        ui::Hint("Ignored around the middle (shaded). Raise it if controls twitch at rest.");
        ui::EndCard();
    }};

    ImGui::BeginChild("sensitivity left", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
    axisCard("sens roll", ICON_PLANE, "Roll", mapping::Function::Roll, sensitivity.roll, 0);
    axisCard("sens pitch", ICON_PLANE, "Pitch", mapping::Function::Pitch, sensitivity.pitch, 1);
    lowRatesCard();
    if (!twoColumns) {
        axisCard("sens yaw", ICON_PLANE, "Yaw (rudder)", mapping::Function::Yaw, sensitivity.yaw, 3);
        throttleCard();
        deadzoneCard();
    }
    ImGui::EndChild();
    if (twoColumns) {
        ImGui::SameLine(0, gutter);
        ImGui::BeginChild("sensitivity right", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
        axisCard("sens yaw", ICON_PLANE, "Yaw (rudder)", mapping::Function::Yaw, sensitivity.yaw, 3);
        throttleCard();
        deadzoneCard();
        ImGui::EndChild();
    }

    ImGui::EndChild();

    ImGui::EndDisabled();
    ImGui::End();
}

/**
 * @brief The control mapping screen's state: which control is waiting for a button, and what happened last.
 */
struct MappingScreen {
    mapping::Listener listener;
    std::chrono::steady_clock::time_point listenStart;
    std::string note; //!< What the last change did, like taking a button from another control.
    bool waitForRelease{}; //!< After assigning, presses do nothing until the controller is let go.

    bool Busy() const {
        return listener.Listening().has_value() || waitForRelease;
    }
};

/**
 * @brief The control mapping screen: which button or stick does each thing, changed by tapping a control and then
 * pressing the button or moving the stick for it. Locked while the throttle is armed.
 */
static void DrawMappingView(mapping::ControlMapping& controlMapping, MappingScreen& screen, const Controls& controls, const ImGuiViewport* viewport, bool& close) {
    using namespace ui::color;
    using mapping::Function, mapping::Kind;
    const float scale{ui::Scale()};
    const bool armed{controls.Armed()};
    const bool live{controls.HasGamepad() && controls.Channels().has_value()};
    const SDL_GamepadType type{controls.GamepadType()};

    // A pending assignment: the first new press or stick movement.
    if (screen.listener.Listening()) {
        const Function function{*screen.listener.Listening()};
        if (!live || armed) {
            screen.listener.Stop();
        } else if (auto binding{screen.listener.Poll(controls.Raw())}) {
            const auto taken{controlMapping.Assign(function, *binding)};
            const std::string name{mapping::InputName(*binding, mapping::Info(function).kind, type)};
            screen.note = taken ? fmt::format("{} is now {}. It was used for {}, which now has nothing.", mapping::Info(function).name, name, mapping::Info(*taken).name)
                                : fmt::format("{} is now {}.", mapping::Info(function).name, name);
            screen.waitForRelease = true;
        } else if (std::chrono::steady_clock::now() - screen.listenStart > std::chrono::seconds{8}) {
            screen.listener.Stop();
            screen.note = "Nothing was pressed, so nothing changed.";
        }
    }
    if (screen.waitForRelease && !controls.AnyInputActive())
        screen.waitForRelease = false;

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * scale, 14 * scale));
    ImGui::Begin("Control mapping", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    // Title, reset, done.
    ImGui::PushFont(ui::fonts.title);
    ImGui::TextColored(Accent, ICON_GAMEPAD);
    ImGui::SameLine();
    ImGui::TextUnformatted("Control mapping");
    ImGui::PopFont();
    {
        const std::string done{WithKey(ICON_CHECK "  Done", Function::Map) + "###done"};
        const char* reset{ICON_ROTATE "  Reset to defaults"};
        const float padding{ImGui::GetStyle().FramePadding.x * 2};
        const float doneWidth{ImGui::CalcTextSize(done.c_str(), nullptr, true).x + padding}, resetWidth{ImGui::CalcTextSize(reset).x + padding};
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - doneWidth - resetWidth - 10 * scale);
        ImGui::BeginDisabled(armed || screen.Busy());
        if (ImGui::Button(reset))
            ImGui::OpenPopup("Reset mapping");
        if (ImGui::BeginPopup("Reset mapping")) {
            ImGui::TextUnformatted("Put every control back on its usual button?");
            ui::Hint("Mode 2 sticks, %s for the throttle, %s to arm, and so on.", mapping::TriggerName(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, type).c_str(), mapping::ButtonName(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, type).c_str());
            if (ui::DangerButton("Reset")) {
                controlMapping.ResetToDefaults();
                screen.note = "Every control is back on its usual button.";
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 10 * scale);
        if (ui::PrimaryButton(done.c_str())) {
            screen.listener.Stop();
            close = true;
        }
    }

    if (armed) {
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ICON_LOCK_OPEN, Red, "%s", WithKey("Throttle armed: disarm", Function::Arm).append(" to change the mapping").c_str());
        ImGui::PopFont();
    } else if (!live) {
        ui::IconText(ICON_WARNING, Amber, "Connect a controller to change its buttons.");
    } else {
        ui::Hint("Tap a control, then press the button or move the stick you want for it. Each button or stick does one thing, so taking one here frees it from the other control.");
    }
    ImGui::BeginDisabled(armed || !live);

    const ImVec2 available{ImGui::GetContentRegionAvail()};
    const float gutter{16 * scale};
    const bool twoColumns{available.x >= 900 * scale};
    const float columnWidth{twoColumns ? std::floor((available.x - gutter) / 2) : available.x};

    // One row: the control, its button (tap to change), clear, toggle or hold for switches, and what it's doing now.
    auto row{[&](Function function, float nameWidth) {
        const mapping::FunctionInfo& info{mapping::Info(function)};
        ImGui::PushID(static_cast<int>(function));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(info.name);
        ImGui::SameLine(nameWidth);

        const bool listening{screen.listener.Listening() == function};
        const bool hasModes{info.kind == Kind::Switch && function != Function::Arm};
        const float liveWidth{64 * scale}, clearWidth{ImGui::GetFrameHeight()}, modesWidth{hasModes ? ImGui::CalcTextSize("ToggleHold").x + ImGui::GetStyle().FramePadding.x * 4 + 4 * scale : 0.0f};
        const float spacing{ImGui::GetStyle().ItemSpacing.x};
        const float bindWidth{ImGui::GetContentRegionAvail().x - clearWidth - liveWidth - spacing * 3 - (hasModes ? modesWidth + spacing : 0.0f)};
        const mapping::Binding binding{controlMapping[function]};
        std::string label{listening ? fmt::format("{}...", info.listenPrompt) : mapping::InputName(binding, info.kind, type)};
        if (listening) {
            ImGui::PushStyleColor(ImGuiCol_Button, Amber);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Amber);
            ImGui::PushStyleColor(ImGuiCol_Text, Background);
        } else if (binding.type == mapping::Binding::Type::None) {
            ImGui::PushStyleColor(ImGuiCol_Text, TextDim);
        }
        ImGui::BeginDisabled(screen.Busy() && !listening);
        if (ImGui::Button((label + "###bind").c_str(), ImVec2(bindWidth, 0))) {
            if (listening) {
                screen.listener.Stop();
            } else {
                screen.listener.Start(function, controls.Raw());
                screen.listenStart = std::chrono::steady_clock::now();
                screen.note.clear();
            }
        }
        ImGui::EndDisabled();
        ImGui::PopStyleColor(listening ? 3 : binding.type == mapping::Binding::Type::None ? 1 : 0);

        ImGui::SameLine();
        ImGui::BeginDisabled(binding.type == mapping::Binding::Type::None || screen.Busy());
        if (ImGui::Button(ICON_XMARK "###clear", ImVec2(clearWidth, 0))) {
            controlMapping[function] = {};
            screen.note = fmt::format("{} now has nothing.", info.name);
        }
        ImGui::EndDisabled();

        if (hasModes) {
            ImGui::SameLine();
            const size_t index{static_cast<size_t>(function)};
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * scale, 0));
            const bool hold{controlMapping.hold[index]};
            if (!hold ? ui::PrimaryButton("Toggle") : ImGui::Button("Toggle"))
                controlMapping.hold[index] = false;
            ImGui::SameLine();
            if (hold ? ui::PrimaryButton("Hold") : ImGui::Button("Hold"))
                controlMapping.hold[index] = true;
            ImGui::PopStyleVar();
        }

        // What it's doing now.
        ImGui::SameLine();
        if (info.kind == Kind::Stick || info.kind == Kind::Throttle) {
            static constexpr std::array<int, 4> InputIndex{0, 1, 3, 2}; // Roll, pitch, yaw, throttle in Inputs().
            const float value{controls.Inputs()[static_cast<size_t>(InputIndex[static_cast<size_t>(function)])]};
            ImDrawList* draw{ImGui::GetWindowDrawList()};
            const ImVec2 at{ImGui::GetCursorScreenPos()};
            const float height{8 * scale}, top{at.y + (ImGui::GetFrameHeight() - height) / 2};
            draw->AddRectFilled(ImVec2(at.x, top), ImVec2(at.x + liveWidth, top + height), U32(Background), height / 2);
            if (info.kind == Kind::Stick) {
                const float middle{at.x + liveWidth / 2}, end{middle + value * liveWidth / 2};
                if (std::abs(value) > 0.01f)
                    draw->AddRectFilled(ImVec2(std::min(middle, end), top), ImVec2(std::max(middle, end), top + height), U32(Accent), height / 2);
                draw->AddLine(ImVec2(middle, top - 2 * scale), ImVec2(middle, top + height + 2 * scale), U32(TextDim), 1.0f * scale);
            } else {
                if (value > 0.01f)
                    draw->AddRectFilled(ImVec2(at.x, top), ImVec2(at.x + std::max(value * liveWidth, height), top + height), U32(controls.Armed() ? Red : Accent), height / 2);
            }
            ImGui::Dummy(ImVec2(liveWidth, ImGui::GetFrameHeight()));
        } else if (info.kind == Kind::Switch) {
            const bool on{controls.SwitchOn(function)};
            ui::Pill(on ? "ON" : "OFF", on ? (function == Function::Arm ? Red : Amber) : TextDim, on);
        } else {
            const bool held{controls.FunctionHeld(function)};
            ui::Pill(held ? "PRESS" : "-", held ? Accent : TextDim, held);
        }
        ImGui::PopID();
    }};
    auto nameWidth{[&](std::initializer_list<Function> functions) {
        float widest{};
        for (Function function : functions)
            widest = std::max(widest, ImGui::CalcTextSize(mapping::Info(function).name).x);
        return widest + 20 * scale;
    }};
    auto flyingCard{[&] {
        ui::BeginCard("map flying", ICON_PLANE, "Flying", "sticks and throttle");
        const float width{nameWidth({Function::Roll, Function::Pitch, Function::Yaw, Function::Throttle})};
        for (Function function : {Function::Roll, Function::Pitch, Function::Yaw, Function::Throttle})
            row(function, width);
        ui::EndCard();
    }};
    auto switchesCard{[&] {
        ui::BeginCard("map switches", ICON_TOGGLE_ON, "Switches", "sent to the plane, and low rates");
        const float width{nameWidth({Function::Arm, Function::Aux2, Function::Aux3, Function::Aux4, Function::LowRates})};
        for (Function function : {Function::Arm, Function::Aux2, Function::Aux3, Function::Aux4, Function::LowRates})
            row(function, width);
        ui::Hint("Toggle: press for on, press again for off. Hold: on only while held. Arm always toggles.");
        ui::EndCard();
    }};
    auto layoutCard{[&] {
        ui::BeginCard("map layout", ICON_GAMEPAD, "Stick layout");
        const int layout{controlMapping.Layout()};
        ImGui::BeginDisabled(screen.Busy());
        if (layout == 2 ? ui::PrimaryButton(ICON_CHECK "  Mode 2###mode2") : ImGui::Button("Mode 2###mode2")) {
            controlMapping.SetLayout(false);
            screen.note = "Mode 2: roll and pitch on the right stick, yaw on the left.";
        }
        ImGui::SameLine();
        if (layout == 1 ? ui::PrimaryButton(ICON_CHECK "  Mode 1###mode1") : ImGui::Button("Mode 1###mode1")) {
            controlMapping.SetLayout(true);
            screen.note = "Mode 1: pitch and yaw on the left stick, roll on the right.";
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 12 * scale);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(TextDim, "%s", layout == 2 ? "Roll and pitch on the right stick (the default)" : layout == 1 ? "Pitch and yaw on the left stick" : "Custom");
        ui::EndCard();
    }};
    auto appCard{[&] {
        ui::BeginCard("map app", ICON_DISPLAY, "App buttons", "not sent to the plane");
        const float width{nameWidth({Function::FpvView, Function::ControlsOverlay, Function::Map})};
        for (Function function : {Function::FpvView, Function::ControlsOverlay, Function::Map})
            row(function, width);
        ui::EndCard();
    }};
    auto helpersCard{[&] {
        ui::BeginCard("map helpers", ICON_ROCKET, "Trims and helpers", "work while connected, or in the FPV view");
        constexpr std::array HelperFunctions{Function::TrimRollLeft, Function::TrimRollRight, Function::TrimNoseUp, Function::TrimNoseDown, Function::TrimRudderLeft, Function::TrimRudderRight, Function::HandLaunch, Function::Record};
        float width{};
        for (Function function : HelperFunctions)
            width = std::max(width, ImGui::CalcTextSize(mapping::Info(function).name).x + 20 * scale);
        for (Function function : HelperFunctions)
            row(function, width);
        ui::EndCard();
    }};
    auto checksCard{[&] {
        std::vector<std::pair<ImVec4, std::string>> lines;
        if (controlMapping[Function::Arm].type == mapping::Binding::Type::None)
            lines.emplace_back(Red, "Arm has no button, so the motor can't be armed.");
        if (controlMapping[Function::Throttle].type == mapping::Binding::Type::None)
            lines.emplace_back(Red, "Throttle has nothing, so the motor stays off.");
        for (Function function : {Function::Roll, Function::Pitch, Function::Yaw})
            if (controlMapping[function].type == mapping::Binding::Type::None)
                lines.emplace_back(Amber, fmt::format("{} has no stick: it stays centered.", mapping::Info(function).name));
        for (Function function : {Function::FpvView, Function::ControlsOverlay, Function::Map})
            if (controlMapping[function].type == mapping::Binding::Type::None)
                lines.emplace_back(TextDim, fmt::format("{} has no button: use the one on the screen.", mapping::Info(function).name));
        if (!screen.note.empty())
            lines.emplace_back(Text, screen.note);
        if (lines.empty())
            lines.emplace_back(TextDim, "Every control has a button or stick. Check them on the bench, propeller off, before flying.");
        ui::BeginCard("map checks", ICON_CIRCLE_INFO, "Checks");
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& [tone, text] : lines)
            ImGui::TextColored(tone, "%s", text.c_str());
        ImGui::PopTextWrapPos();
        ui::EndCard();
    }};

    ImGui::BeginChild("mapping body", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImGui::BeginChild("mapping left", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
    flyingCard();
    switchesCard();
    if (!twoColumns) {
        layoutCard();
        appCard();
        helpersCard();
        checksCard();
    }
    ImGui::EndChild();
    if (twoColumns) {
        ImGui::SameLine(0, gutter);
        ImGui::BeginChild("mapping right", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
        layoutCard();
        appCard();
        helpersCard();
        checksCard();
        ImGui::EndChild();
    }
    ImGui::EndChild();

    ImGui::EndDisabled();
    ImGui::End();
}

/**
 * @brief Draws a plane symbol pointing along a heading, where 0 is north.
 */
static void DrawPlaneMarker(ImDrawList* draw, ImVec2 center, float size, double headingDegrees, ImU32 color) {
    const float angle{static_cast<float>(nav::ToRadians(headingDegrees))};
    auto point{[&](float x, float y) {
        // Plane outline in units of size, nose up, then turned to the heading.
        const float c{std::cos(angle)}, s{std::sin(angle)};
        return ImVec2(center.x + (x * c - y * s) * size, center.y + (x * s + y * c) * size);
    }};
    const ImVec2 outline[]{point(0, -1.0f), point(0.14f, -0.55f), point(0.95f, 0.05f), point(0.95f, 0.22f), point(0.14f, 0.02f), point(0.12f, 0.6f), point(0.42f, 0.85f), point(0.42f, 0.98f),
                           point(0, 0.88f), point(-0.42f, 0.98f), point(-0.42f, 0.85f), point(-0.12f, 0.6f), point(-0.14f, 0.02f), point(-0.95f, 0.22f), point(-0.95f, 0.05f), point(-0.14f, -0.55f)};
    draw->AddConcavePolyFilled(outline, static_cast<int>(std::size(outline)), color);
    draw->AddPolyline(outline, static_cast<int>(std::size(outline)), IM_COL32(0, 0, 0, 200), ImDrawFlags_Closed, 1.5f * ui::Scale());
}

/**
 * @brief Draws a round marker with an icon in it, for home and the last known location.
 */
static void DrawIconMarker(ImDrawList* draw, ImVec2 center, const char* icon, ImVec4 tone, float size = 1.0f) {
    const float scale{ui::Scale() * size};
    draw->AddCircleFilled(center, 17 * scale, IM_COL32(0, 0, 0, 120), 32);
    draw->AddCircleFilled(center, 15 * scale, ui::color::U32(ui::color::Background), 32);
    draw->AddCircle(center, 15 * scale, ui::color::U32(tone), 32, 2.5f * scale);
    ImFont* font{ui::fonts.bold};
    const float fontSize{font->FontSize * 0.9f * size};
    const ImVec2 textSize{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, icon)};
    draw->AddText(font, fontSize, ImVec2(center.x - textSize.x / 2, center.y - textSize.y / 2), ui::color::U32(tone), icon);
}

/**
 * @brief The map view: saved map tiles (or a radar-style background), range rings around home, the flight path,
 * home, the plane and its last known location, with a toolbar to zoom, follow the plane, change layer and save the
 * area for offline use.
 */
static void DrawMapView(MapState& state, map::TileStore& tiles, Settings& settings, const nav::PlaneTracker& tracker, std::optional<double> planeHeading, const ImGuiViewport* viewport, ImGuiWindowFlags overlayFlags, bool& closeRequested) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    const auto& fix{tracker.LastFix()};
    const auto& home{tracker.Home()};
    const auto& lastKnown{tracker.GetLastKnown()};

    if (!state.placed || (state.follow && tracker.HasLiveFix())) {
        if (tracker.HasLiveFix()) {
            state.center = fix->position;
            state.placed = true;
        } else if (home) {
            state.center = *home;
            state.placed = true;
        } else if (lastKnown) {
            state.center = lastKnown->position;
            state.placed = true;
        } else if (settings.mapLatitude != 0.0 || settings.mapLongitude != 0.0) {
            state.center = {settings.mapLatitude, settings.mapLongitude};
            state.placed = true;
        }
        if (state.placed && state.zoom < 10)
            state.zoom = std::max(settings.mapZoom, 14);
    }

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Map", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    const ImVec2 origin{viewport->WorkPos}, size{viewport->WorkSize};
    const ImVec2 middle{origin.x + size.x / 2, origin.y + size.y / 2};
    ImDrawList* draw{ImGui::GetWindowDrawList()};

    // Drag to pan (finger or mouse), wheel to zoom around the pointer.
    ImGui::InvisibleButton("map canvas", size);
    ImGuiIO& io{ImGui::GetIO()};
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        map::WorldPoint point{map::Project(state.center, state.zoom)};
        point.x -= io.MouseDelta.x;
        point.y -= io.MouseDelta.y;
        state.center = map::Unproject(point, state.zoom);
        state.follow = false;
        state.placed = true;
    }
    auto zoomAround{[&](int newZoom, ImVec2 anchor) {
        newZoom = std::clamp(newZoom, 3, 19);
        if (newZoom == state.zoom)
            return;
        const ImVec2 offset{anchor.x - middle.x, anchor.y - middle.y};
        map::WorldPoint point{map::Project(state.center, state.zoom)};
        const nav::Position under{map::Unproject({point.x + offset.x, point.y + offset.y}, state.zoom)};
        const map::WorldPoint after{map::Project(under, newZoom)};
        state.center = map::Unproject({after.x - offset.x, after.y - offset.y}, newZoom);
        state.zoom = newZoom;
    }};
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f)
        zoomAround(state.zoom + (io.MouseWheel > 0 ? 1 : -1), state.follow ? middle : io.MousePos);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        zoomAround(state.zoom + 1, state.follow ? middle : io.MousePos); // Double-tap to zoom in on a touchscreen.

    const map::WorldPoint centerWorld{map::Project(state.center, state.zoom)};
    auto toScreen{[&](nav::Position position) {
        const map::WorldPoint point{map::Project(position, state.zoom)};
        return ImVec2(static_cast<float>(middle.x + (point.x - centerWorld.x)), static_cast<float>(middle.y + (point.y - centerWorld.y)));
    }};

    // Map tiles, or a radar-style background with nothing saved.
    const bool radar{settings.mapLayer == 2};
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), radar ? U32(FromHex(0x0B1712)) : U32(Background));
    state.drawnTiles = 0;
    tiles.BeginFrame();
    if (!radar) {
        const map::Layer layer{static_cast<map::Layer>(settings.mapLayer)};
        const double left{centerWorld.x - size.x / 2}, top{centerWorld.y - size.y / 2};
        const int count{1 << state.zoom};
        const int x0{static_cast<int>(std::floor(left / map::TileSize))}, x1{static_cast<int>(std::floor((left + size.x) / map::TileSize))};
        const int y0{std::max(0, static_cast<int>(std::floor(top / map::TileSize)))}, y1{std::min(count - 1, static_cast<int>(std::floor((top + size.y) / map::TileSize)))};
        for (int y{y0}; y <= y1; y++)
            for (int x{x0}; x <= x1; x++) {
                const int wrapped{((x % count) + count) % count};
                if (auto piece{tiles.Get(layer, {state.zoom, wrapped, y}, true)}) {
                    const ImVec2 p0{static_cast<float>(origin.x + x * map::TileSize - left), static_cast<float>(origin.y + y * map::TileSize - top)};
                    draw->AddImage(reinterpret_cast<ImTextureID>(piece->texture), p0, ImVec2(p0.x + static_cast<float>(map::TileSize) + 0.5f, p0.y + static_cast<float>(map::TileSize) + 0.5f), ImVec2(piece->u0, piece->v0), ImVec2(piece->u1, piece->v1));
                    state.drawnTiles++;
                }
            }
    }
    if (radar || state.drawnTiles == 0) {
        // A faint grid so panning still shows movement.
        const double left{centerWorld.x - size.x / 2}, top{centerWorld.y - size.y / 2};
        const ImU32 grid{IM_COL32(120, 200, 150, radar ? 28 : 18)};
        for (double x{std::floor(left / 128) * 128}; x < left + size.x; x += 128)
            draw->AddLine(ImVec2(static_cast<float>(origin.x + x - left), origin.y), ImVec2(static_cast<float>(origin.x + x - left), origin.y + size.y), grid);
        for (double y{std::floor(top / 128) * 128}; y < top + size.y; y += 128)
            draw->AddLine(ImVec2(origin.x, static_cast<float>(origin.y + y - top)), ImVec2(origin.x + size.x, static_cast<float>(origin.y + y - top)), grid);
    }

    // Range rings around home, labelled in feet or miles.
    const double metersPerPixel{map::MetersPerPixel(state.center.latitude, state.zoom)};
    if (home) {
        const ImVec2 homePoint{toScreen(*home)};
        const double spacing{map::NiceScaleMeters(130 * scale * metersPerPixel)};
        const float diagonal{std::hypot(size.x, size.y)};
        ImFont* font{ui::fonts.bold};
        for (int ring{1}; ring <= 12; ring++) {
            const float radius{static_cast<float>(ring * spacing / metersPerPixel)};
            if (radius > diagonal + std::hypot(homePoint.x - middle.x, homePoint.y - middle.y))
                break;
            draw->AddCircle(homePoint, radius, IM_COL32(255, 255, 255, radar ? 70 : 90), 128, 1.5f * scale);
            const std::string label{map::FormatScale(ring * spacing, map::ScaleInFeet(spacing))};
            const ImVec2 labelSize{font->CalcTextSizeA(font->FontSize * 0.8f, FLT_MAX, 0.0f, label.c_str())};
            const ImVec2 at{homePoint.x - labelSize.x / 2, homePoint.y - radius - labelSize.y - 2 * scale};
            draw->AddRectFilled(ImVec2(at.x - 4 * scale, at.y), ImVec2(at.x + labelSize.x + 4 * scale, at.y + labelSize.y), IM_COL32(0, 0, 0, 120), 4 * scale);
            draw->AddText(font, font->FontSize * 0.8f, at, IM_COL32(255, 255, 255, 220), label.c_str());
        }
    }

    // The flight path, outlined so it shows on any background.
    const auto& track{tracker.Track()};
    if (track.size() >= 2) {
        std::vector<ImVec2> points;
        points.reserve(track.size() + 1);
        for (const nav::Position& position : track)
            points.push_back(toScreen(position));
        if (fix)
            points.push_back(toScreen(fix->position));
        draw->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(0, 0, 0, 140), ImDrawFlags_None, 5.0f * scale);
        draw->AddPolyline(points.data(), static_cast<int>(points.size()), U32(Cyan), ImDrawFlags_None, 2.5f * scale);
    }

    if (home)
        DrawIconMarker(draw, toScreen(*home), ICON_HOUSE, Green);
    if (lastKnown && !tracker.HasLiveFix() && tracker.SignalLost())
        DrawIconMarker(draw, toScreen(lastKnown->position), ICON_LOCATION_DOT, Amber);
    if (fix) {
        const bool live{tracker.HasLiveFix()};
        DrawPlaneMarker(draw, toScreen(fix->position), 22 * scale, planeHeading.value_or(fix->headingDegrees), live ? U32(FromHex(0xFFFFFF)) : U32(Amber));
    } else if (lastKnown && !home) {
        DrawIconMarker(draw, toScreen(lastKnown->position), ICON_LOCATION_DOT, Amber);
    }

    // Scale bar, bottom left.
    {
        const double meters{map::NiceScaleMeters(160 * scale * metersPerPixel)};
        const float length{static_cast<float>(meters / metersPerPixel)};
        const ImVec2 start{origin.x + 20 * scale, origin.y + size.y - 116 * scale};
        draw->AddRectFilled(ImVec2(start.x - 8 * scale, start.y - 26 * scale), ImVec2(start.x + length + 8 * scale, start.y + 10 * scale), IM_COL32(0, 0, 0, 130), 6 * scale);
        draw->AddLine(start, ImVec2(start.x + length, start.y), IM_COL32(255, 255, 255, 230), 3 * scale);
        draw->AddLine(ImVec2(start.x, start.y - 6 * scale), ImVec2(start.x, start.y + 4 * scale), IM_COL32(255, 255, 255, 230), 2 * scale);
        draw->AddLine(ImVec2(start.x + length, start.y - 6 * scale), ImVec2(start.x + length, start.y + 4 * scale), IM_COL32(255, 255, 255, 230), 2 * scale);
        ImFont* font{ui::fonts.bold};
        draw->AddText(font, font->FontSize * 0.85f, ImVec2(start.x, start.y - 24 * scale), IM_COL32(255, 255, 255, 230), map::FormatScale(meters, map::ScaleInFeet(meters)).c_str());
    }
    if (!radar) {
        const ImVec2 textSize{ImGui::CalcTextSize(map::Attribution)};
        const ImVec2 at{origin.x + size.x - textSize.x - 10 * scale, origin.y + size.y - textSize.y - 6 * scale};
        draw->AddRectFilled(ImVec2(at.x - 6 * scale, at.y - 2 * scale), ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(0, 0, 0, 120), 4 * scale);
        draw->AddText(at, IM_COL32(255, 255, 255, 200), map::Attribution);
    }
    ImGui::End();

    if (!radar && state.drawnTiles == 0) {
        ImGui::SetNextWindowPos(ImVec2(middle.x, middle.y - 60 * scale), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowBgAlpha(0.75f);
        if (ImGui::Begin("No Map", nullptr, overlayFlags | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
            ImGui::PushFont(ui::fonts.bold);
            ui::IconText(ICON_MAP, Amber, "No saved map here");
            ImGui::PopFont();
            ImGui::TextColored(TextDim, tiles.Online() ? "Downloading..." : "With internet, the map downloads as you look around.");
            ImGui::TextColored(TextDim, "Press Save area at home to keep it for the field.");
        }
        ImGui::End();
    }

    // Toolbar, bottom center, above the map credit line.
    ImGui::SetNextWindowPos(ImVec2(middle.x, origin.y + size.y - 32 * scale), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    if (ImGui::Begin("Map Toolbar", nullptr, overlayFlags)) {
        const float square{ImGui::GetFrameHeight()};
        ImGui::PushFont(ui::fonts.bold);
        if (ImGui::Button("\xe2\x88\x92", ImVec2(square, square)))
            zoomAround(state.zoom - 1, middle);
        ImGui::SameLine(0, 4 * scale);
        if (ImGui::Button("+", ImVec2(square, square)))
            zoomAround(state.zoom + 1, middle);
        ImGui::PopFont();
        ImGui::SameLine();
        if (state.follow ? ui::PrimaryButton(ICON_LOCATION_ARROW "  Following plane") : ImGui::Button(ICON_LOCATION_ARROW "  Follow plane")) {
            state.follow = !state.follow;
            if (state.follow && tracker.LastFix())
                state.center = tracker.LastFix()->position;
        }
        ImGui::SameLine();
        if (ImGui::Button(ICON_HOUSE "  Home") && (home || lastKnown)) {
            state.center = home ? *home : lastKnown->position;
            state.follow = false;
        }
        ImGui::SameLine();
        if (ImGui::Button(ICON_MAGNIFYING_GLASS "  Go to")) {
            ImGui::OpenPopup("Go to place");
            state.goToFailed = false;
        }
        ImGui::SetNextWindowPos(ImVec2(middle.x, ImGui::GetWindowPos().y - 8 * scale), ImGuiCond_Appearing, ImVec2(0.5f, 1.0f));
        if (ImGui::BeginPopup("Go to place")) {
            ImGui::PushFont(ui::fonts.bold);
            ImGui::TextUnformatted("Go to coordinates");
            ImGui::PopFont();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 440 * scale);
            ui::Hint("Type or paste them, like 38.2098, -84.5588. In Google Maps, right-click a spot (or long-press it on a phone) to see and copy its coordinates.");
            ImGui::PopTextWrapPos();
            if (ImGui::IsWindowAppearing() || state.goToRefocus)
                ImGui::SetKeyboardFocusHere(); // Ready to type, and again after a mistake.
            state.goToRefocus = false;
            ImGui::SetNextItemWidth(440 * scale);
            const bool entered{ImGui::InputTextWithHint("##coordinates", "latitude, longitude", state.goToText, sizeof(state.goToText), ImGuiInputTextFlags_EnterReturnsTrue)};
            if (ImGui::IsItemEdited())
                state.goToFailed = false;
            if (state.goToFailed)
                ImGui::TextColored(Amber, "Couldn't read that as coordinates.");
            if (ui::PrimaryButton(ICON_MAGNIFYING_GLASS "  Go") || entered) {
                if (const auto position{map::ParseCoordinates(state.goToText)}) {
                    state.center = *position;
                    state.zoom = std::max(state.zoom, 15);
                    state.follow = false;
                    state.placed = true;
                    ImGui::CloseCurrentPopup();
                } else {
                    state.goToFailed = true;
                    state.goToRefocus = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        static constexpr const char* LayerNames[]{ICON_MAP "  Satellite", ICON_MAP "  Topo", ICON_CROSSHAIRS "  Radar"};
        if (ImGui::Button(LayerNames[settings.mapLayer]))
            settings.mapLayer = (settings.mapLayer + 1) % 3;
        ImGui::SameLine();
        const map::TileStore::SaveProgress progress{tiles.GetSaveProgress()};
        if (progress.active) {
            if (ImGui::Button(fmt::format(ICON_DOWNLOAD "  Saving {} of {}  " ICON_XMARK, progress.done, progress.total).c_str()))
                tiles.CancelSave();
        } else if (ImGui::Button(ICON_DOWNLOAD "  Save area")) {
            tiles.SaveArea(settings.mapLayer == 1 ? map::Layer::Topo : map::Layer::Satellite, state.center, MapSaveRadiusMeters, MapSaveMinZoom, 16);
        }
        ImGui::SameLine();
        if (ui::PrimaryButton((WithKey(ICON_XMARK "  Exit map", mapping::Function::Map) + "###exitmap").c_str()))
            closeRequested = true;
    }
    ImGui::End();

    if (state.placed) {
        settings.mapLatitude = state.center.latitude;
        settings.mapLongitude = state.center.longitude;
        settings.mapZoom = state.zoom;
    }
}

/**
 * @brief What the mini map showed, kept between frames for its zoom and for tests.
 */
struct MiniMapState {
    int zoom{16};
    bool shown{}; //!< Drawn in the last frame.
    int drawnTiles{}; //!< Map tiles drawn in the last frame.
    bool homeOnEdge{}; //!< Home was too far to fit, so it was shown on the rim.
    ImVec2 center{}; //!< Where it was drawn on screen, and its radius.
    float radius{};
};

static constexpr int MiniMapMinZoom{12}, MiniMapMaxZoom{17};

/**
 * @brief Cuts a convex polygon down to the part inside a rectangle (Sutherland-Hodgman).
 */
static std::vector<ImVec2> ClipPolygonToRect(std::vector<ImVec2> polygon, ImVec2 min, ImVec2 max) {
    auto clip{[&](auto inside, auto cross) {
        std::vector<ImVec2> out;
        for (size_t i{}; i < polygon.size(); i++) {
            const ImVec2 a{polygon[i]}, b{polygon[(i + 1) % polygon.size()]};
            const bool insideA{inside(a)}, insideB{inside(b)};
            if (insideA)
                out.push_back(a);
            if (insideA != insideB)
                out.push_back(cross(a, b));
        }
        polygon = std::move(out);
    }};
    auto atX{[](ImVec2 a, ImVec2 b, float x) { return ImVec2(x, a.y + (x - a.x) / (b.x - a.x) * (b.y - a.y)); }};
    auto atY{[](ImVec2 a, ImVec2 b, float y) { return ImVec2(a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x), y); }};
    clip([&](ImVec2 p) { return p.x >= min.x; }, [&](ImVec2 a, ImVec2 b) { return atX(a, b, min.x); });
    clip([&](ImVec2 p) { return p.x <= max.x; }, [&](ImVec2 a, ImVec2 b) { return atX(a, b, max.x); });
    clip([&](ImVec2 p) { return p.y >= min.y; }, [&](ImVec2 a, ImVec2 b) { return atY(a, b, min.y); });
    clip([&](ImVec2 p) { return p.y <= max.y; }, [&](ImVec2 a, ImVec2 b) { return atY(a, b, max.y); });
    return polygon;
}

/**
 * @brief Draws part of a texture as a convex polygon, with the texture spread over the rectangle p0-p1.
 */
static void AddTexturedPolygon(ImDrawList* draw, ImTextureID texture, const std::vector<ImVec2>& points, ImVec2 p0, ImVec2 p1, ImVec2 uv0, ImVec2 uv1) {
    const int count{static_cast<int>(points.size())};
    if (count < 3)
        return;
    draw->PushTextureID(texture);
    draw->PrimReserve((count - 2) * 3, count);
    const ImDrawIdx base{static_cast<ImDrawIdx>(draw->_VtxCurrentIdx)};
    for (const ImVec2& point : points)
        draw->PrimWriteVtx(point, ImVec2(uv0.x + (point.x - p0.x) / (p1.x - p0.x) * (uv1.x - uv0.x), uv0.y + (point.y - p0.y) / (p1.y - p0.y) * (uv1.y - uv0.y)), IM_COL32_WHITE);
    for (int i{2}; i < count; i++) {
        draw->PrimWriteIdx(base);
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + i - 1));
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + i));
    }
    draw->PopTextureID();
}

/**
 * @return The part of the line a-b inside a circle, if any.
 */
static std::optional<std::pair<ImVec2, ImVec2>> ClipSegmentToCircle(ImVec2 a, ImVec2 b, ImVec2 center, float radius) {
    const ImVec2 d{b.x - a.x, b.y - a.y}, f{a.x - center.x, a.y - center.y};
    const float qa{d.x * d.x + d.y * d.y}, qb{2 * (f.x * d.x + f.y * d.y)}, qc{f.x * f.x + f.y * f.y - radius * radius};
    if (qa < 1e-6f)
        return qc <= 0 ? std::optional{std::pair{a, b}} : std::nullopt;
    const float discriminant{qb * qb - 4 * qa * qc};
    if (discriminant <= 0)
        return std::nullopt;
    const float root{std::sqrt(discriminant)};
    const float t0{std::max((-qb - root) / (2 * qa), 0.0f)}, t1{std::min((-qb + root) / (2 * qa), 1.0f)};
    if (t0 >= t1)
        return std::nullopt;
    return std::pair{ImVec2(a.x + d.x * t0, a.y + d.y * t0), ImVec2(a.x + d.x * t1, a.y + d.y * t1)};
}

/**
 * @brief Draws the parts of a line through points that fall inside a circle.
 */
static void AddPolylineInCircle(ImDrawList* draw, const std::vector<ImVec2>& points, bool closed, ImVec2 center, float radius, ImU32 color, float thickness) {
    std::vector<ImVec2> run;
    auto flush{[&] {
        if (run.size() >= 2)
            draw->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None, thickness);
        run.clear();
    }};
    const size_t segments{closed ? points.size() : points.size() - std::min<size_t>(points.size(), 1)};
    for (size_t i{}; i < segments; i++) {
        const auto part{ClipSegmentToCircle(points[i], points[(i + 1) % points.size()], center, radius)};
        if (!part) {
            flush();
            continue;
        }
        if (run.empty() || std::abs(run.back().x - part->first.x) > 0.01f || std::abs(run.back().y - part->first.y) > 0.01f) {
            flush();
            run.push_back(part->first);
        }
        run.push_back(part->second);
    }
    flush();
}

/**
 * @brief The closest zoom where home still fits in the mini map, changing only with some margin so it doesn't flicker
 * between two zooms.
 */
static int MiniMapZoom(int current, double homeMeters, double latitude, float radius) {
    if (homeMeters < 0)
        return 16; // No home: a close view around the plane.
    auto fits{[&](int zoom, float share) { return homeMeters / map::MetersPerPixel(latitude, zoom) <= radius * share; }};
    current = std::clamp(current, MiniMapMinZoom, MiniMapMaxZoom);
    while (current > MiniMapMinZoom && !fits(current, 0.82f))
        current--;
    while (current < MiniMapMaxZoom && fits(current + 1, 0.62f))
        current++;
    return current;
}

/**
 * @brief A small round map in the bottom right of the FPV view, north up, centered on the plane: the saved map (or the
 * radar background), rings around home, the flight path, home (on the rim when it's too far to fit) and the plane.
 * Tapping it opens the full map.
 */
static void DrawMiniMap(MiniMapState& state, map::TileStore& tiles, const Settings& settings, const nav::PlaneTracker& tracker, std::optional<double> planeHeading, const ImGuiViewport* viewport, bool instrumentTapes, bool& openMap) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    const auto& fix{tracker.LastFix()};
    const auto& home{tracker.Home()};
    const auto& lastKnown{tracker.GetLastKnown()};

    // Size and place: bottom right, above the FPV buttons, clear of the altitude tape.
    const ImVec2 origin{viewport->WorkPos}, size{viewport->WorkSize};
    float diameter{std::clamp(size.y * 0.30f, 150 * scale, 300 * scale)};
    const float right{origin.x + size.x - 16 * scale}, bottom{origin.y + size.y - 96 * scale};
    if (instrumentTapes) {
        const float tapeRight{viewport->GetCenter().x + size.y * 0.24f * 1.25f + 70 * scale + 40 * scale};
        diameter = std::max(std::min(diameter, right - tapeRight - 12 * scale), 120 * scale);
    }
    const float radius{diameter / 2};
    const ImVec2 middle{right - radius, bottom - radius};
    state.center = middle;
    state.radius = radius;
    state.shown = true;

    ImGui::SetNextWindowPos(ImVec2(middle.x - radius, middle.y - radius));
    ImGui::SetNextWindowSize(ImVec2(diameter, diameter));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Mini Map", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::InvisibleButton("mini map", ImVec2(diameter, diameter));
    if (ImGui::IsItemClicked() && std::hypot(ImGui::GetIO().MousePos.x - middle.x, ImGui::GetIO().MousePos.y - middle.y) <= radius)
        openMap = true;
    ImDrawList* draw{ImGui::GetWindowDrawList()};

    // What's in the middle: the plane, else where it was last seen, else home.
    std::optional<nav::Position> centerPosition;
    if (fix)
        centerPosition = fix->position;
    else if (lastKnown)
        centerPosition = lastKnown->position;
    else if (home)
        centerPosition = *home;

    const bool radar{settings.mapLayer == 2};
    constexpr int Segments{72};
    draw->AddCircleFilled(middle, radius + 2 * scale, IM_COL32(0, 0, 0, 110), Segments);
    draw->AddCircleFilled(middle, radius, radar ? IM_COL32(11, 23, 18, 215) : IM_COL32(16, 20, 26, 215), Segments);
    state.drawnTiles = 0;
    state.homeOnEdge = false;

    if (centerPosition) {
        const double homeMeters{home ? nav::DistanceMeters(*home, *centerPosition) : -1.0};
        state.zoom = MiniMapZoom(state.zoom, homeMeters, centerPosition->latitude, radius);
        const map::WorldPoint centerWorld{map::Project(*centerPosition, state.zoom)};
        auto toScreen{[&](nav::Position position) {
            const map::WorldPoint point{map::Project(position, state.zoom)};
            return ImVec2(static_cast<float>(middle.x + (point.x - centerWorld.x)), static_cast<float>(middle.y + (point.y - centerWorld.y)));
        }};

        // The circle as a polygon, cut to each map tile it overlaps.
        std::vector<ImVec2> circle;
        circle.reserve(Segments);
        for (int i{}; i < Segments; i++) {
            const float angle{2 * std::numbers::pi_v<float> * static_cast<float>(i) / Segments};
            circle.emplace_back(middle.x + std::cos(angle) * radius, middle.y + std::sin(angle) * radius);
        }
        if (!radar) {
            const map::Layer layer{static_cast<map::Layer>(settings.mapLayer)};
            const double left{centerWorld.x - radius}, top{centerWorld.y - radius};
            const int count{1 << state.zoom};
            const int x0{static_cast<int>(std::floor(left / map::TileSize))}, x1{static_cast<int>(std::floor((left + diameter) / map::TileSize))};
            const int y0{std::max(0, static_cast<int>(std::floor(top / map::TileSize)))}, y1{std::min(count - 1, static_cast<int>(std::floor((top + diameter) / map::TileSize)))};
            for (int y{y0}; y <= y1; y++)
                for (int x{x0}; x <= x1; x++) {
                    const ImVec2 p0{static_cast<float>(middle.x - radius + x * map::TileSize - left), static_cast<float>(middle.y - radius + y * map::TileSize - top)};
                    const ImVec2 p1{p0.x + static_cast<float>(map::TileSize), p0.y + static_cast<float>(map::TileSize)};
                    const std::vector<ImVec2> piece{ClipPolygonToRect(circle, p0, p1)};
                    if (piece.size() < 3)
                        continue;
                    if (auto tile{tiles.Get(layer, {state.zoom, ((x % count) + count) % count, y}, true)}) {
                        AddTexturedPolygon(draw, reinterpret_cast<ImTextureID>(tile->texture), piece, p0, p1, ImVec2(tile->u0, tile->v0), ImVec2(tile->u1, tile->v1));
                        state.drawnTiles++;
                    }
                }
        }
        if (radar || state.drawnTiles == 0) {
            // A faint grid, so movement still shows.
            const ImU32 grid{IM_COL32(120, 200, 150, radar ? 34 : 22)};
            const double left{centerWorld.x - radius}, top{centerWorld.y - radius};
            std::vector<ImVec2> line(2);
            for (double x{std::floor(left / 64) * 64}; x < left + diameter; x += 64) {
                line[0] = ImVec2(static_cast<float>(middle.x - radius + x - left), middle.y - radius);
                line[1] = ImVec2(line[0].x, middle.y + radius);
                AddPolylineInCircle(draw, line, false, middle, radius, grid, 1.0f);
            }
            for (double y{std::floor(top / 64) * 64}; y < top + diameter; y += 64) {
                line[0] = ImVec2(middle.x - radius, static_cast<float>(middle.y - radius + y - top));
                line[1] = ImVec2(middle.x + radius, line[0].y);
                AddPolylineInCircle(draw, line, false, middle, radius, grid, 1.0f);
            }
        }

        // Rings around home, about two across the mini map.
        const double metersPerPixel{map::MetersPerPixel(centerPosition->latitude, state.zoom)};
        double ringSpacing{};
        if (home) {
            const ImVec2 homePoint{toScreen(*home)};
            ringSpacing = map::NiceScaleMeters(radius * 0.5 * metersPerPixel);
            const float reach{std::hypot(homePoint.x - middle.x, homePoint.y - middle.y) + radius};
            std::vector<ImVec2> ring(64);
            for (int index{1}; index <= 24; index++) {
                const float ringRadius{static_cast<float>(index * ringSpacing / metersPerPixel)};
                if (ringRadius > reach)
                    break;
                for (size_t i{}; i < ring.size(); i++) {
                    const float angle{2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(ring.size())};
                    ring[i] = ImVec2(homePoint.x + std::cos(angle) * ringRadius, homePoint.y + std::sin(angle) * ringRadius);
                }
                AddPolylineInCircle(draw, ring, true, middle, radius, IM_COL32(255, 255, 255, radar ? 70 : 85), 1.2f * scale);
            }
        }

        // The flight path.
        const auto& track{tracker.Track()};
        if (track.size() >= 2) {
            std::vector<ImVec2> points;
            points.reserve(track.size() + 1);
            for (const nav::Position& position : track)
                points.push_back(toScreen(position));
            if (fix)
                points.push_back(toScreen(fix->position));
            AddPolylineInCircle(draw, points, false, middle, radius - 1, IM_COL32(0, 0, 0, 140), 4.0f * scale);
            AddPolylineInCircle(draw, points, false, middle, radius - 1, U32(Cyan), 2.0f * scale);
        }

        // The ring spacing, at the bottom.
        if (ringSpacing > 0) {
            ImFont* font{ui::fonts.bold};
            const float fontSize{font->FontSize * 0.72f};
            const std::string label{map::FormatScale(ringSpacing, map::ScaleInFeet(ringSpacing)) + " rings"};
            const ImVec2 labelSize{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label.c_str())};
            const ImVec2 at{middle.x - labelSize.x / 2, middle.y + radius - labelSize.y - 9 * scale};
            draw->AddRectFilled(ImVec2(at.x - 6 * scale, at.y - 1 * scale), ImVec2(at.x + labelSize.x + 6 * scale, at.y + labelSize.y + 1 * scale), IM_COL32(0, 0, 0, 150), labelSize.y);
            draw->AddText(font, fontSize, at, IM_COL32(255, 255, 255, 230), label.c_str());
        }
        // Home, or a home marker on the rim pointing the way to it.
        if (home) {
            ImVec2 homePoint{toScreen(*home)};
            const float away{std::hypot(homePoint.x - middle.x, homePoint.y - middle.y)};
            const float rim{radius - 13 * scale};
            if (away > rim) {
                homePoint = ImVec2(middle.x + (homePoint.x - middle.x) / away * rim, middle.y + (homePoint.y - middle.y) / away * rim);
                state.homeOnEdge = true;
            }
            DrawIconMarker(draw, homePoint, ICON_HOUSE, Green, 0.68f);
        }
        if (fix) {
            DrawPlaneMarker(draw, middle, 15 * scale, planeHeading.value_or(fix->headingDegrees), tracker.HasLiveFix() ? IM_COL32_WHITE : U32(Amber));
        } else if (lastKnown) {
            DrawIconMarker(draw, middle, ICON_LOCATION_DOT, Amber, 0.68f);
        }

    } else {
        ImFont* font{ui::fonts.bold};
        const float fontSize{font->FontSize * 0.85f};
        const char* text{"Waiting for GPS"};
        const ImVec2 textSize{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text)};
        draw->AddText(font, fontSize, ImVec2(middle.x - textSize.x / 2, middle.y - textSize.y / 2), U32(TextDim), text);
    }

    // Rim, with north marked at the top.
    draw->AddCircle(middle, radius, IM_COL32(255, 255, 255, 150), Segments, 2.0f * scale);
    {
        ImFont* font{ui::fonts.bold};
        const float fontSize{font->FontSize * 0.82f};
        const ImVec2 textSize{font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "N")};
        const ImVec2 at{middle.x, middle.y - radius};
        draw->AddCircleFilled(at, textSize.y * 0.68f, IM_COL32(16, 20, 26, 235), 20);
        draw->AddCircle(at, textSize.y * 0.68f, IM_COL32(255, 255, 255, 170), 20, 1.5f * scale);
        draw->AddText(font, fontSize, ImVec2(at.x - textSize.x / 2, at.y - textSize.y / 2), IM_COL32(255, 255, 255, 235), "N");
    }
    ImGui::End();
}

/**
 * @brief The Map card in the control panel: open the map, and what's saved for offline use.
 */
static void DrawMapCard(map::TileStore& tiles, bool& openMap) {
    using namespace ui::color;
    ui::BeginCard("map", ICON_MAP, "Map");
    if (ui::PrimaryButton((WithKey(ICON_MAP "  Open map", mapping::Function::Map) + "###openmap").c_str()))
        openMap = true;
    const map::TileStore::Usage usage{tiles.GetUsage()};
    const map::TileStore::SaveProgress progress{tiles.GetSaveProgress()};
    if (progress.active)
        ui::IconText(ICON_DOWNLOAD, Accent, "Saving map: %d of %d", progress.done, progress.total);
    else if (progress.total > 0 && progress.failed > 0)
        ui::IconText(ICON_WARNING, Amber, "%d of %d map pieces couldn't be downloaded", progress.failed, progress.total);
    if (usage.tiles > 0) {
        ui::Hint("%d map pieces saved for offline use (%.1f MB).", usage.tiles, static_cast<double>(usage.bytes) / (1024.0 * 1024.0));
        static bool confirmDelete{};
        if (!confirmDelete) {
            if (ImGui::SmallButton("Delete saved maps"))
                confirmDelete = true;
        } else {
            ImGui::TextColored(Amber, "Delete all saved maps?");
            ImGui::SameLine();
            if (ImGui::SmallButton("Delete"))
                tiles.DeleteAll(), confirmDelete = false;
            ImGui::SameLine();
            if (ImGui::SmallButton("Keep"))
                confirmDelete = false;
        }
    } else {
        ui::Hint("No maps saved yet. At home with internet, open the map, move it to your flying field and press Save area. It then works at the field without internet.");
    }
    ui::EndCard();
}

#ifdef _WIN32
// Let SDL pick Direct3D on Windows: not every Windows PC has Vulkan drivers, and a Vulkan window fails to open without them.
constexpr SDL_WindowFlags GraphicsWindowFlag{0};
#else
constexpr SDL_WindowFlags GraphicsWindowFlag{SDL_WINDOW_VULKAN};
#endif

/**
 * @brief What the flying helpers keep between frames: banners, recording, timer callouts and the checklist rows.
 */
struct HelperState {
    std::string toast; //!< A short note over the FPV video, such as a trim change.
    std::chrono::steady_clock::time_point toastUntil{};
    std::chrono::steady_clock::time_point refusedUntil{}; //!< Arming was refused for the checklist: say so until then.
    bool manualRecording{}, autoRecording{};
    std::optional<std::chrono::steady_clock::time_point> disarmedAt;
    std::string lastRecordingError;
    int lastMinuteSaid{};
    bool saidOneLeft{};
    std::optional<std::chrono::steady_clock::time_point> lastLandCall;
    bool wasInFlight{}, wasArmed{}, wasLowRates{};
    bool checklistShown{}; //!< The finished checklist is opened up again.
    bool hadLink{};
    std::optional<std::chrono::steady_clock::time_point> linkDownSince;
    std::vector<checklist::Row> rows; //!< The checklist as of this frame.
    bool openFlightSettings{};
};

/**
 * @brief The Flight card: the flight timer, the hand-launch helper, the battery and the alert settings at a glance.
 */
static void DrawFlightCard(Settings& settings, Controls& controls, const FlightLog& flightLog, const BatteryMonitor& battery, const PowerMonitor& power, const alerts::Monitor& alertMonitor, bool connected, bool& openSettings) {
    using namespace ui::color;
    using mapping::Function;
    const float scale{ui::Scale()};
    ui::BeginCard("flight", ICON_STOPWATCH, "Flight", "timer, hand launch and alerts");

    // The timer, big.
    const double seconds{flightLog.ArmedSeconds()};
    const int limit{settings.flightMinutes * 60};
    const bool counting{flightLog.Counting()};
    ImVec4 tone{counting ? Text : TextDim};
    if (limit > 0 && seconds >= limit)
        tone = Red;
    else if (limit > 0 && seconds >= limit - 60 && counting)
        tone = Amber;
    ImGui::PushFont(ui::fonts.title);
    ImGui::TextColored(tone, "%s", FormatDuration(seconds).c_str());
    ImGui::PopFont();
    ImGui::SameLine(0, 14 * scale);
    ImGui::BeginGroup();
    ImGui::PushFont(ui::fonts.bold);
    if (limit > 0)
        ImGui::TextColored(TextDim, "of %s", FormatDuration(limit).c_str());
    else
        ImGui::TextColored(TextDim, "no time limit");
    ImGui::PopFont();
    const char* state{counting ? "counting while armed" : flightLog.InFlight() ? "paused while disarmed" : seconds > 0 ? "last flight" : "starts when you arm"};
    ui::Hint("%s", state);
    ImGui::EndGroup();
    {
        const char* label{ICON_GEAR "  Flight settings"};
        const float width{ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2};
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - width);
        if (ImGui::Button(label))
            openSettings = true;
    }

    // The hand-launch helper.
    ImGui::Dummy(ImVec2(0, 2 * scale));
    const LaunchAssist& launch{controls.Launch()};
    const std::string& launchKey{Key(Function::HandLaunch)};
    const std::string& throttleKey{Key(Function::Throttle)};
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(TextDim, ICON_ROCKET);
    ImGui::SameLine();
    switch (launch.GetPhase()) {
        case LaunchAssist::Phase::Countdown:
            ImGui::TextColored(Amber, "Launch in %d...", launch.CountValue());
            break;
        case LaunchAssist::Phase::SpinUp:
        case LaunchAssist::Phase::Hold:
            ImGui::TextColored(Red, "Holding %d%% throttle for %d s: throw! Pull %s past it to take over.", static_cast<int>(std::lround(launch.LaunchThrottle() * 100.0f)), launch.HoldSecondsLeft(std::chrono::steady_clock::now()), throttleKey.empty() ? "the throttle" : throttleKey.c_str());
            break;
        case LaunchAssist::Phase::Release:
            ImGui::TextColored(Amber, "Easing off the launch throttle: take over with %s", throttleKey.empty() ? "the throttle" : throttleKey.c_str());
            break;
        default: {
            const std::string elevator{settings.launchElevator > 0 ? fmt::format(" with {}% up elevator", settings.launchElevator) : std::string{}};
            if (settings.launchCountdown > 0)
                ImGui::TextUnformatted(fmt::format("Hand launch{}: counts {} down, then holds {}% for {} s{}", launchKey.empty() ? "" : fmt::format(" ({})", launchKey), settings.launchCountdown, settings.launchThrottle, settings.launchHold, elevator).c_str());
            else
                ImGui::TextUnformatted(fmt::format("Hand launch{}: holds {}% for {} s{}", launchKey.empty() ? "" : fmt::format(" ({})", launchKey), settings.launchThrottle, settings.launchHold, elevator).c_str());
            break;
        }
    }
    ImGui::SameLine();
    if (launch.Active()) {
        if (ui::DangerButton(ICON_XMARK "  Cancel###launch"))
            controls.PressLaunch();
    } else {
        ImGui::BeginDisabled(!controls.Armed());
        if (ImGui::Button(ICON_ROCKET "  Launch###launch"))
            controls.PressLaunch();
        ImGui::EndDisabled();
    }
    if (!controls.Armed() && !launch.Active())
        ui::Hint("Arm first. Then the motor spins up to the launch throttle and holds it until you take over with the trigger, or the hold time runs out and it eases off. Press again to stop.");

    // The plane's battery.
    ImGui::TextColored(TextDim, ICON_BATTERY_HALF);
    ImGui::SameLine();
    switch (battery.GetKind()) {
        case BatteryMonitor::Kind::Pack: {
            const float perCell{battery.PerCell().value_or(0.0f)};
            const float low{settings.batteryLowCell / 100.0f}, critical{settings.batteryCriticalCell / 100.0f};
            ImGui::TextColored(perCell < critical ? Red : perCell < low ? Amber : Text, "%dS pack, %.1f V (%.2f V per cell)", battery.Cells(), battery.Voltage().value_or(0.0f), perCell);
            ImGui::SameLine();
            ui::Hint("warns at %.2f V and %.2f V per cell", low, critical);
            break;
        }
        case BatteryMonitor::Kind::ReceiverSupply:
            ImGui::TextColored(Amber, "Only the receiver's own %.1f V shows", battery.Voltage().value_or(0.0f));
            ui::Hint("For battery warnings, connect the receiver's voltage wire (EXT-V on an ER6) to the flight battery.");
            break;
        default:
            ImGui::TextColored(TextDim, "%s", connected ? "No battery voltage from the plane" : "Battery voltage shows once connected");
            break;
    }

    // The Deck's own battery: if it goes flat, so does the transmitter.
    if (const PowerMonitor::Reading& deck{power.Get()}; deck.percent) {
        const char* name{power.SteamDeck() ? "Steam Deck" : "This computer"};
        ImGui::TextColored(TextDim, "%s", deck.charging ? ICON_BOLT : BatteryIcon(*deck.percent));
        ImGui::SameLine();
        if (deck.charging) {
            ImGui::TextColored(TextDim, "%s: %d%%, plugged in", name, *deck.percent);
        } else {
            const ImVec4 tone{alertMonitor.DeckCritical() ? Red : alertMonitor.DeckLow() ? Amber : Text};
            const std::string left{deck.secondsLeft && *deck.secondsLeft < 24 * 3600 ? fmt::format(", about {} left", FormatLongDuration(*deck.secondsLeft)) : std::string{}};
            ImGui::TextColored(tone, "%s: %d%%%s", name, *deck.percent, left.c_str());
            ImGui::SameLine();
            ui::Hint("warns at %d%% and %d%%", settings.deckBatteryLow, settings.deckBatteryCritical);
        }
    }

    // Alerts at a glance.
    ImGui::TextColored(TextDim, "%s", settings.voice || settings.beeps ? ICON_VOLUME_HIGH : ICON_VOLUME_XMARK);
    ImGui::SameLine();
    auto onOff{[](bool on) { return on ? "on" : "off"; }};
    ImGui::TextColored(TextDim, "Voice %s  ·  beeps %s  ·  rumble %s  ·  volume %d%%", onOff(settings.voice), onOff(settings.beeps), onOff(settings.rumble), settings.volume);
    ui::EndCard();
}

/**
 * @brief The pre-flight checklist card. Once it's done for this battery it folds down to one line.
 */
static void DrawChecklistCard(checklist::Checklist& list, HelperState& state, const Settings& settings, bool connected) {
    using namespace ui::color;
    using checklist::State;
    const float scale{ui::Scale()};
    const int remaining{checklist::Checklist::Remaining(state.rows)};
    const bool done{list.Satisfied() || remaining == 0};
    const std::string subtitle{list.Skipped() ? std::string{"skipped this time"} : done ? std::string{"done"} : fmt::format("{} to go", remaining)};
    ui::BeginCard("checklist", ICON_LIST_CHECK, "Pre-flight checklist", subtitle.c_str());

    if (std::chrono::steady_clock::now() < state.refusedUntil) {
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ICON_LOCK, Red, "Arming waits for the checklist: finish it, or skip it this time.");
        ImGui::PopFont();
    }

    if (done && !state.checklistShown) {
        ImGui::AlignTextToFramePadding();
        ui::IconText(ICON_CIRCLE_CHECK, Green, "%s", list.Skipped() ? "Skipped for this battery" : "Done for this battery");
        ImGui::SameLine(0, 16 * scale);
        if (ImGui::Button("Show list"))
            state.checklistShown = true;
        ImGui::SameLine();
        if (ImGui::Button(ICON_ROTATE "  Start over"))
            list.Reset();
        ui::EndCard();
        return;
    }

    ImGui::PushTextWrapPos(0.0f);
    for (const checklist::Row& row : state.rows) {
        if (row.manualIndex >= 0) {
            const size_t index{static_cast<size_t>(row.manualIndex)};
            bool ticked{list.ticked[index]};
            if (ui::Checkbox(fmt::format("{}##check{}", row.text, row.manualIndex).c_str(), &ticked))
                list.ticked[index] = ticked;
            if (!ticked) {
                ImGui::Indent(30 * scale);
                ui::Hint("%s", row.detail.c_str());
                ImGui::Unindent(30 * scale);
            }
            continue;
        }
        const char* icon{row.state == State::Pass ? ICON_CIRCLE_CHECK : row.state == State::Warn ? ICON_WARNING : ICON_XMARK};
        const ImVec4 tone{row.state == State::Pass ? Green : row.state == State::Warn ? Amber : Red};
        if (row.detail.empty())
            ui::IconText(icon, tone, "%s", row.text.c_str());
        else
            ui::IconText(icon, tone, "%s  ·  %s", row.text.c_str(), row.detail.c_str());
    }
    ImGui::PopTextWrapPos();

    ImGui::Dummy(ImVec2(0, 2 * scale));
    if (!list.Satisfied()) {
        if (ImGui::Button("Skip this time"))
            list.Skip();
        ImGui::SameLine();
    }
    if (ImGui::Button(ICON_ROTATE "  Start over")) {
        list.Reset();
        state.checklistShown = false;
    }
    if (state.checklistShown) {
        ImGui::SameLine();
        if (ImGui::Button("Hide list"))
            state.checklistShown = false;
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (!settings.checklistRequired)
        ui::Hint("Not needed to arm (Flight settings).");
    else
        ui::Hint("%s", connected ? "Needed before the first arm on each battery." : "Needed before the first arm, once connected.");
    ui::EndCard();
}

/**
 * @brief The Flight log card: the logbook's totals and latest flights, and the video recording.
 * @param toggleRecording Set when the record button is pressed.
 */
static void DrawFlightLogCard(const FlightLog& log, const video::Recorder::Status& recording, const std::filesystem::path& videoFolder, bool canRecord, bool& toggleRecording) {
    using namespace ui::color;
    const float scale{ui::Scale()};
    const std::string subtitle{log.TotalFlights() == 0 ? std::string{"no flights yet"} : fmt::format("{} flight{}, {} in the air", log.TotalFlights(), log.TotalFlights() == 1 ? "" : "s", FormatLongDuration(log.TotalSeconds()))};
    ui::BeginCard("flight log", ICON_BOOK, "Flight log", subtitle.c_str());

    // Video recording.
    if (recording.recording) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ICON_CIRCLE_DOT, Red, "Recording  %s", FormatDuration(recording.seconds).c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ui::Hint("%.0f MB", static_cast<double>(recording.bytes) / 1e6);
        ImGui::SameLine();
        if (ui::DangerButton((WithKey(ICON_SQUARE "  Stop", mapping::Function::Record) + "###record").c_str()))
            toggleRecording = true;
    } else {
        ImGui::BeginDisabled(!canRecord);
        if (ImGui::Button((WithKey(ICON_CIRCLE_DOT "  Record video", mapping::Function::Record) + "###record").c_str()))
            toggleRecording = true;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (!recording.error.empty())
            ImGui::TextColored(Amber, ICON_WARNING "  %s", recording.error.c_str());
        else if (recording.saving)
            ui::Hint("Saving the video...");
        else if (!recording.file.empty())
            ui::Hint("Last: %s (%s)", recording.file.filename().string().c_str(), FormatDuration(recording.seconds).c_str());
        else
            ui::Hint("%s", canRecord ? "Saves the FPV video as an MP4" : "Plug in a video receiver to record");
    }

    // The latest flights.
    if (!log.Recent().empty()) {
        ImGui::Dummy(ImVec2(0, 2 * scale));
        int shown{};
        for (const FlightLog::Entry& entry : log.Recent()) {
            if (shown++ >= 4)
                break;
            ImGui::TextColored(TextDim, "%s", FormatWallTime(entry.start).c_str());
            ImGui::SameLine(150 * scale);
            ImGui::PushFont(ui::fonts.bold);
            ImGui::TextUnformatted(FormatDuration(entry.armedSeconds).c_str());
            ImGui::PopFont();
            std::string details;
            if (entry.startVolts && entry.minVolts)
                details += fmt::format("{:.1f} " ICON_ARROW_RIGHT " {:.1f} V", *entry.startVolts, *entry.minVolts);
            if (entry.minLinkQuality)
                details += fmt::format("{}link {}% at worst", details.empty() ? "" : "  ·  ", *entry.minLinkQuality);
            if (entry.signalLosses)
                details += fmt::format("  ·  {} signal loss{}", entry.signalLosses, entry.signalLosses == 1 ? "" : "es");
            if (!entry.videoFile.empty())
                details += "  ·  " ICON_FILM;
            ImGui::SameLine(220 * scale);
            ImGui::TextColored(TextDim, "%s", details.c_str());
        }
    }

    ImGui::Dummy(ImVec2(0, 2 * scale));
    if (ImGui::Button(ICON_FOLDER_OPEN "  Videos"))
        SDL_OpenURL(FileUrl(videoFolder).c_str());
    ImGui::SameLine();
    if (ImGui::Button(ICON_FOLDER_OPEN "  Flight logs"))
        SDL_OpenURL(FileUrl(log.Folder()).c_str());
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ui::Hint("Each flight's controls and telemetry are saved as a spreadsheet (CSV).");
    ui::EndCard();
}

/**
 * @brief The flight settings: hand launch, timer, alerts, battery warnings, checklist and recording.
 */
static void DrawFlightSettingsView(Settings& settings, const Controls& controls, audio::Player& player, RumbleSequencer& rumble, const BatteryMonitor& battery, const PowerMonitor& power, const std::filesystem::path& videoFolder, const ImGuiViewport* viewport, bool& close, bool& openGuide) {
    using namespace ui::color;
    using mapping::Function;
    const float scale{ui::Scale()};
    const bool armed{controls.Armed()};

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * scale, 14 * scale));
    ImGui::Begin("Flight settings", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    ImGui::PushFont(ui::fonts.title);
    ImGui::TextColored(Accent, ICON_GEAR);
    ImGui::SameLine();
    ImGui::TextUnformatted("Flight settings");
    ImGui::PopFont();
    {
        const std::string done{WithKey(ICON_CHECK "  Done", Function::Map) + "###done"};
        const char* guideLabel{ICON_FLAG_CHECKERED "  Setup guide"};
        const ImGuiStyle& style{ImGui::GetStyle()};
        const float width{ImGui::CalcTextSize(done.c_str(), nullptr, true).x + style.FramePadding.x * 2};
        const float guideWidth{ImGui::CalcTextSize(guideLabel).x + style.FramePadding.x * 2 + style.ItemSpacing.x};
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - width - guideWidth);
        if (ImGui::Button(guideLabel))
            openGuide = true;
        ImGui::SameLine();
        if (ui::PrimaryButton(done.c_str()))
            close = true;
    }
    ui::Hint("Helpers for flying: the hand launch, the flight timer, spoken and rumble alerts, the pre-flight checklist and video recording.");

    ImGui::BeginChild("flight settings body", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    const ImVec2 available{ImGui::GetContentRegionAvail()};
    const float gutter{16 * scale};
    const bool twoColumns{available.x >= 900 * scale};
    const float columnWidth{twoColumns ? std::floor((available.x - gutter) / 2) : available.x};
    const float labelWidth{110 * scale};
    auto percent{[](int value) { return fmt::format("{}%", value); }};
    auto volts{[](int value) { return fmt::format("{:.2f} V", value / 100.0); }};

    auto launchCard{[&] {
        const std::string& key{Key(Function::HandLaunch)};
        ui::BeginCard("settings launch", ICON_ROCKET, "Hand launch", key.empty() ? "no button set" : fmt::format("press {} when armed", key).c_str());
        ImGui::BeginDisabled(armed);
        ValueSlider("Throttle", &settings.launchThrottle, 30, 100, labelWidth, percent, "100%");
        ValueSlider("Countdown", &settings.launchCountdown, 0, 5, labelWidth, [](int value) { return value ? fmt::format("{} s", value) : std::string{"none"}; }, "none");
        ValueSlider("Hold for", &settings.launchHold, 2, 15, labelWidth, [](int value) { return fmt::format("{} s", value); }, "100%");
        ValueSlider("Up elevator", &settings.launchElevator, 0, 30, labelWidth, [](int value) { return value ? fmt::format("{}%", value) : std::string{"off"}; }, "100%");
        ImGui::EndDisabled();
        ImGui::PushTextWrapPos(0.0f);
        ui::Hint("Arm, press the launch button and hold the plane. After the countdown the motor spins up to this throttle and holds it while you throw. Pull the trigger past it to take over. If you haven't by the end of the hold, it says \"take the throttle\" and eases off to the trigger over 3 seconds. A little up elevator (5-10%%) helps the plane climb away; it fades out once you take over. %s",
            armed ? "Disarm to change these." : "Most planes like 60-80% throttle for a throw.");
        ImGui::PopTextWrapPos();
        ui::EndCard();
    }};
    auto timerCard{[&] {
        ui::BeginCard("settings timer", ICON_STOPWATCH, "Flight timer", "counts while armed");
        ValueSlider("Time limit", &settings.flightMinutes, 0, 30, labelWidth, [](int value) { return value ? fmt::format("{} min", value) : std::string{"off"}; }, "30 min");
        ui::Checkbox("Say the flight time every minute", &settings.minuteCallouts);
        ui::Hint("At the limit it says \"time to land\", with \"one minute left\" before. Time a full battery on the ground first, and set it a little shorter.");
        ui::EndCard();
    }};
    auto alertsCard{[&] {
        ui::BeginCard("settings alerts", ICON_BELL, "Alerts", "sound and rumble");
        ui::Checkbox("Spoken alerts", &settings.voice);
        ImGui::SameLine(0, 18 * scale);
        ui::Checkbox("Beeps", &settings.beeps);
        ImGui::SameLine(0, 18 * scale);
        ui::Checkbox("Rumble", &settings.rumble);
        ValueSlider("Volume", &settings.volume, 0, 100, labelWidth, percent, "100%");
        if (ImGui::Button(ICON_VOLUME_HIGH "  Test")) {
            player.SetVolume(settings.volume);
            if (settings.voice)
                player.Say(audio::Voice::BatteryLow);
            if (settings.beeps)
                player.Play(alerts::Tone::TrimCenter);
            if (settings.rumble)
                rumble.Play(alerts::Rumble::Warning);
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (!player.Available())
            ImGui::TextColored(Amber, ICON_WARNING "  %s", player.Error().c_str());
        else
            ui::Hint("Says battery, signal, video and controller problems, arming, and the flight time.");
        ui::EndCard();
    }};
    auto batteryCard{[&] {
        ui::BeginCard("settings battery", ICON_BATTERY_QUARTER, "Battery warnings", "volts per cell, under load");
        if (ValueSlider("Low", &settings.batteryLowCell, 320, 380, labelWidth, volts, "3.80 V"))
            settings.batteryCriticalCell = std::min(settings.batteryCriticalCell, settings.batteryLowCell - 5);
        if (ValueSlider("Critical", &settings.batteryCriticalCell, 300, 375, labelWidth, volts, "3.80 V"))
            settings.batteryLowCell = std::max(settings.batteryLowCell, settings.batteryCriticalCell + 5);
        const int cells{battery.GetKind() == BatteryMonitor::Kind::Pack ? battery.Cells() : 3};
        ui::Hint("For a %dS pack: \"battery low\" at %.1f V, \"land now\" at %.1f V. Needs the plane to send its battery voltage.", cells, cells * settings.batteryLowCell / 100.0, cells * settings.batteryCriticalCell / 100.0);
        ImGui::Dummy(ImVec2(0, 4 * scale));
        const char* device{power.SteamDeck() ? "Deck" : "PC"};
        if (ValueSlider(fmt::format("{} low", device).c_str(), &settings.deckBatteryLow, 10, 50, labelWidth, percent, "100%"))
            settings.deckBatteryCritical = std::min(settings.deckBatteryCritical, settings.deckBatteryLow - 5);
        if (ValueSlider(fmt::format("{} critical", device).c_str(), &settings.deckBatteryCritical, 5, 45, labelWidth, percent, "100%"))
            settings.deckBatteryLow = std::max(settings.deckBatteryLow, settings.deckBatteryCritical + 5);
        ImGui::PushTextWrapPos(0.0f);
        ui::Hint("The %s's own battery runs the transmitter: \"%s battery low\" at %d%%, \"critical, land the plane\" at %d%% and every minute after while connected.%s", power.SteamDeck() ? "Steam Deck" : "computer",
            power.SteamDeck() ? "Deck" : "Computer", settings.deckBatteryLow, settings.deckBatteryCritical, power.Get().percent ? fmt::format(" Now {}%.", *power.Get().percent).c_str() : " No battery found.");
        ImGui::PopTextWrapPos();
        ui::EndCard();
    }};
    auto checklistCard{[&] {
        ui::BeginCard("settings checklist", ICON_LIST_CHECK, "Pre-flight checklist");
        ui::Checkbox("Needed before the first arm on each battery", &settings.checklistRequired);
        ui::Hint("While connected, arming waits until the checklist is done or skipped. After the first arm, arming works freely until the battery is changed, so a disarm in the air can always be undone.");
        ui::EndCard();
    }};
    auto recordingCard{[&] {
        ui::BeginCard("settings recording", ICON_FILM, "Video recording");
        ui::Checkbox("Record the FPV video while armed", &settings.autoRecord);
        ui::Hint("Saved in %s", videoFolder.string().c_str());
        if (ImGui::Button(ICON_FOLDER_OPEN "  Open folder"))
            SDL_OpenURL(FileUrl(videoFolder).c_str());
        ui::EndCard();
    }};

    ImGui::BeginChild("flight settings left", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
    launchCard();
    timerCard();
    alertsCard();
    if (!twoColumns) {
        batteryCard();
        checklistCard();
        recordingCard();
    }
    ImGui::EndChild();
    if (twoColumns) {
        ImGui::SameLine(0, gutter);
        ImGui::BeginChild("flight settings right", ImVec2(columnWidth, 0), ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoBackground);
        batteryCard();
        checklistCard();
        recordingCard();
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::End();
}

/**
 * @brief The banner across the top of the FPV view: the launch countdown, a refused arm, a critical warning, or a short
 * note such as a trim change.
 */
static void DrawFpvBanner(const Controls& controls, const HelperState& state, const alerts::Monitor& alertMonitor, const PowerMonitor& power, bool failsafeTest, int checklistRemaining, const ImGuiViewport* viewport, ImGuiWindowFlags flags) {
    using namespace ui::color;
    const auto now{std::chrono::steady_clock::now()};
    const LaunchAssist& launch{controls.Launch()};
    std::string headline, detail;
    ImVec4 tone{Text};
    if (launch.GetPhase() == LaunchAssist::Phase::Countdown) {
        headline = fmt::format(ICON_ROCKET "  LAUNCH IN {}", launch.CountValue());
        detail = "Hold the plane ready to throw";
        tone = Amber;
    } else if (failsafeTest) {
        headline = ICON_TOWER_BROADCAST "  FAILSAFE TEST: SIGNAL OFF";
        detail = "The motor should stop";
        tone = Red;
    } else if (launch.Holding()) {
        headline = fmt::format(ICON_ROCKET "  THROW!  {}%  ·  {} s", static_cast<int>(std::lround(launch.LaunchThrottle() * 100.0f)), launch.HoldSecondsLeft(now));
        const std::string& throttleKey{Key(mapping::Function::Throttle)};
        detail = fmt::format("Pull {} past it to take over  ·  {} to stop", throttleKey.empty() ? "the throttle" : throttleKey, Key(mapping::Function::HandLaunch).empty() ? "disarm" : Key(mapping::Function::HandLaunch));
        tone = Red;
    } else if (launch.GetPhase() == LaunchAssist::Phase::Release) {
        headline = ICON_ROCKET "  TAKE THE THROTTLE";
        detail = "The launch throttle is easing off";
        tone = Amber;
    } else if (now < state.refusedUntil) {
        headline = ICON_LOCK "  CHECKLIST FIRST";
        detail = fmt::format("{} left on the pre-flight checklist: finish or skip it on the main screen", checklistRemaining);
        tone = Red;
    } else if (alertMonitor.BatteryCritical()) {
        headline = ICON_BATTERY_QUARTER "  BATTERY CRITICAL: LAND NOW";
        tone = Red;
    } else if (alertMonitor.DeckCritical()) {
        headline = fmt::format("{}  {} BATTERY CRITICAL: LAND", ICON_BATTERY_EMPTY, power.SteamDeck() ? "DECK" : "PC");
        tone = Red;
    } else if (alertMonitor.SignalLost()) {
        headline = ICON_WARNING "  SIGNAL LOST";
        detail = "Turn back toward yourself";
        tone = Red;
    } else if (now < state.toastUntil) {
        headline = state.toast;
        tone = Amber;
    } else {
        return;
    }
    const float margin{16 * ui::Scale()};
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x / 2, viewport->WorkPos.y + margin), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.7f);
    if (ImGui::Begin("FPV Banner", nullptr, flags | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
        ImGui::PushFont(ui::fonts.hud);
        const float width{ImGui::CalcTextSize(headline.c_str()).x};
        ImGui::PopFont();
        const float detailWidth{detail.empty() ? 0.0f : ImGui::CalcTextSize(detail.c_str()).x};
        const float total{std::max(width, detailWidth)};
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (total - width) / 2);
        ImGui::PushFont(ui::fonts.hud);
        ImGui::TextColored(tone, "%s", headline.c_str());
        ImGui::PopFont();
        if (!detail.empty()) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (total - detailWidth) / 2);
            ImGui::TextColored(Text, "%s", detail.c_str());
        }
    }
    ImGui::End();
}

/**
 * @brief The card on the main screen that offers the setup guide until it's done or put away.
 */
static void DrawSetupCard(bool& openGuide, bool& dismiss) {
    ui::BeginCard("setup", ICON_FLAG_CHECKERED, "First flight?", "setup guide");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted("Step by step: connect the TX module, bind the receiver, check each control moves the right way, and test that the motor stops if the signal is lost.");
    ImGui::PopTextWrapPos();
    if (ui::PrimaryButton(ICON_FLAG_CHECKERED "  Open the setup guide"))
        openGuide = true;
    ImGui::SameLine();
    if (ImGui::Button("Not now"))
        dismiss = true;
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ui::Hint("It's in Flight settings too.");
    ui::EndCard();
}

/**
 * @brief The first-flight setup guide: one step at a time, with live checks and the failsafe test.
 * @param drawTransmitterCard Draws the Transmitter card, for connecting from the guide.
 * @param openSensitivity Set to open the stick sensitivity screen (for reversing a control).
 * @param startedFailsafeTest Set when the failsafe test starts.
 */
static void DrawSetupGuideView(SetupGuide& guide, const SetupGuide::Live& live, Settings& settings, const Controls& controls, std::optional<int> linkQuality, const BatteryMonitor& battery,
    const std::function<void()>& drawTransmitterCard, const ImGuiViewport* viewport, bool& close, bool& openSensitivity, bool& startedFailsafeTest) {
    using namespace ui::color;
    using Step = SetupGuide::Step;
    using Tick = SetupGuide::Tick;
    using mapping::Function;
    const float scale{ui::Scale()};
    const auto now{std::chrono::steady_clock::now()};

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * scale, 14 * scale));
    ImGui::Begin("Setup guide", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    ImGui::PushFont(ui::fonts.title);
    ImGui::TextColored(Accent, ICON_FLAG_CHECKERED);
    ImGui::SameLine();
    ImGui::TextUnformatted("First-flight setup");
    ImGui::PopFont();
    {
        const std::string closeLabel{WithKey(ICON_XMARK "  Close", Function::Map) + "###close"};
        const float width{ImGui::CalcTextSize(closeLabel.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2};
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - width);
        if (ImGui::Button(closeLabel.c_str()))
            close = true;
    }
    constexpr int CheckedSteps{static_cast<int>(Step::Ready)};
    ui::Hint("%d of %d steps done. Do this once at home with the propeller off. Any step can be skipped and come back to.", guide.DoneCount(live), CheckedSteps);

    struct StepInfo {
        const char* icon;
        const char* name;
    };
    static constexpr std::array<StepInfo, SetupGuide::StepCount> Info{{
        {ICON_GAMEPAD, "Controller"},
        {ICON_PLUG, "TX module"},
        {ICON_LINK, "Bind the receiver"},
        {ICON_SLIDERS, "Control directions"},
        {ICON_TOWER_BROADCAST, "Failsafe test"},
        {ICON_FAN, "Motor and battery"},
        {ICON_FLAG_CHECKERED, "Ready to fly"},
    }};

    // The steps down the side on a wide screen; on a narrow one, the card says which step it is.
    const ImVec2 available{ImGui::GetContentRegionAvail()};
    if (available.x >= 900 * scale) {
        ImGui::BeginChild("guide steps", ImVec2(250 * scale, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
        for (int i{}; i < SetupGuide::StepCount; i++) {
            const Step step{static_cast<Step>(i)};
            const bool done{step != Step::Ready && guide.Done(step, live)};
            const bool selected{guide.current == step};
            ImGui::PushStyleColor(ImGuiCol_Text, done ? Green : selected ? Text : TextDim);
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
            if (ImGui::Selectable(fmt::format("{}  {}. {}###step{}", done ? ICON_CIRCLE_CHECK : Info[static_cast<size_t>(i)].icon, i + 1, Info[static_cast<size_t>(i)].name, i).c_str(), selected, ImGuiSelectableFlags_None, ImVec2(0, 40 * scale)))
                guide.current = step;
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::SameLine(0, 16 * scale);
    }

    ImGui::BeginChild("guide step", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    const size_t index{static_cast<size_t>(guide.current)};
    const bool stepDone{guide.current != Step::Ready && guide.Done(guide.current, live)};
    ui::BeginCard("guide card", Info[index].icon, fmt::format("Step {} of {}: {}", index + 1, SetupGuide::StepCount, Info[index].name).c_str(), stepDone ? "done" : nullptr);
    ImGui::PushTextWrapPos(0.0f);

    auto check{[&](bool ok, const std::string& good, const std::string& waiting) {
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ok ? ICON_CIRCLE_CHECK : ICON_CIRCLE, ok ? Green : Amber, "%s", (ok ? good : waiting).c_str());
        ImGui::PopFont();
    }};
    auto tick{[&](Tick which, const std::string& text) {
        ui::Checkbox(fmt::format("{}##tick{}", text, static_cast<int>(which)).c_str(), &guide[which]);
    }};
    auto key{[](Function function) {
        const std::string& name{Key(function)};
        return name.empty() ? std::string{} : fmt::format(" ({})", name);
    }};
    auto propellerOff{[&] {
        ImGui::PushFont(ui::fonts.bold);
        ui::IconText(ICON_WARNING, Red, "Propeller off! Take it off the motor before going on.");
        ImGui::PopFont();
    }};
    auto gap{[&] { ImGui::Dummy(ImVec2(0, 4 * scale)); }};

    switch (guide.current) {
        case Step::Controller:
            check(live.controller, "Controller found", "No controller found");
            gap();
            ImGui::TextUnformatted("On a Steam Deck the built-in controls are the controller. A USB or Bluetooth controller works too.");
            ui::Hint("The right trigger is the throttle, the left stick the rudder and the right stick roll and pitch. Every button can be changed under Controls on the main screen.");
            break;
        case Step::Module:
            check(live.connected, "TX module connected", "Not connected yet");
            gap();
            ImGui::TextUnformatted("Plug the ExpressLRS TX module (such as a RadioMaster Ranger Nano) into the USB-C port, through a hub if the video receiver needs a port too. Choose it below and press Connect.");
            gap();
            drawTransmitterCard();
            break;
        case Step::Bind:
            propellerOff();
            gap();
            check(live.linked, linkQuality ? fmt::format("Receiver linked: link quality {}%", *linkQuality) : std::string{"Receiver linked"}, live.connected ? "No receiver linked yet" : "Connect the TX module first (step 2)");
            gap();
            ImGui::TextUnformatted("Plug in the plane's battery. If the TX module and the receiver have the same binding phrase, they link up by themselves within a few seconds.");
            gap();
            ImGui::TextUnformatted("No binding phrase? Unplug and plug in the plane's battery 3 times, about a second each time: the receiver's light double-blinks while it waits. Then open \"Module settings\" in the Transmitter card and press Bind.");
            ui::Hint("The binding phrase can be set with ExpressLRS Configurator, or on the module's and the receiver's Wi-Fi pages.");
            break;
        case Step::Directions: {
            ImGui::TextUnformatted("Stand behind the plane, looking forward the way it flies, and move each control:");
            gap();
            const float box{std::min(150 * scale, ImGui::GetContentRegionAvail().x * 0.3f)};
            ImGui::BeginGroup();
            controls.DrawSticks(box, false);
            ImGui::EndGroup();
            ImGui::SameLine(0, 18 * scale);
            ImGui::BeginGroup();
            tick(Tick::AileronDirection, fmt::format("Roll right{}: the right aileron goes up, the left one down", key(Function::Roll)));
            tick(Tick::ElevatorDirection, fmt::format("Pitch back, stick pulled down{}: the elevator goes up", key(Function::Pitch)));
            tick(Tick::RudderDirection, fmt::format("Yaw right{}: the rudder swings to the right", key(Function::Yaw)));
            ui::Hint("Tick any your plane doesn't have. One the wrong way round? Flip it with Reverse:");
            if (ImGui::Button(ICON_SLIDERS "  Stick sensitivity"))
                openSensitivity = true;
            ImGui::EndGroup();
            break;
        }
        case Step::Failsafe: {
            ImGui::TextUnformatted("If the plane flies out of range, the receiver has to stop the motor by itself. Test it here, propeller off:");
            gap();
            ImGui::TextUnformatted(fmt::format("1. Plug in the plane's battery and arm{}.", key(Function::Arm)).c_str());
            ImGui::TextUnformatted("2. Pull the trigger a little so the motor turns slowly, and keep holding it.");
            ImGui::TextUnformatted("3. Press Start the test. DeckTX stops sending for 5 seconds, just like losing the signal.");
            ImGui::TextUnformatted("4. Within a second or two the motor must stop, and stay stopped until the signal comes back.");
            gap();
            if (guide.Cutting(now)) {
                ImGui::PushFont(ui::fonts.bold);
                ui::IconText(ICON_TOWER_BROADCAST, Red, "Signal off: %d s", guide.CutSecondsLeft(now));
                ImGui::PopFont();
            } else {
                ImGui::BeginDisabled(!live.linked);
                if (ui::PrimaryButton(ICON_PLAY "  Start the test") && guide.StartFailsafeTest(live, now))
                    startedFailsafeTest = true;
                ImGui::EndDisabled();
                if (!live.linked) {
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ui::Hint("%s", live.connected ? "Needs the receiver linked (step 3)." : "Needs the TX module connected (step 2).");
                }
            }
            if (guide.TestStarted()) {
                check(guide.SawDrop(), "The receiver lost the signal", "Waiting for the receiver to lose the signal...");
                if (guide.SawDrop())
                    check(guide.SawBack(), "The signal came back", "Waiting for the signal to come back...");
                if (guide.TestFailed(now))
                    ImGui::TextColored(Amber, ICON_WARNING "  %s", !guide.SawDrop() ? "The link never dropped. Is the TX module bound to this plane's receiver? Try again." : "The signal didn't come back. Is the plane's battery still plugged in?");
                tick(Tick::MotorStoppedOnFailsafe, "The motor stopped by itself, and stayed stopped");
            }
            gap();
            ui::Hint("Motor kept running? Set the receiver's failsafe: on its Wi-Fi page, give the output the ESC is plugged into (usually 3) the failsafe mode \"No pulses\". To get there, power the plane with the TX module unplugged, wait a minute, join the \"ExpressLRS RX\" network (password expresslrs) and open 10.0.0.1.");
            break;
        }
        case Step::Motor: {
            propellerOff();
            gap();
            ImGui::TextUnformatted("Arm and pull the trigger slowly: the motor should speed up smoothly and stop when you let go.");
            if (controls.Armed())
                ImGui::TextColored(Red, ICON_LOCK_OPEN "  Armed, throttle %d%%", static_cast<int>(controls.Throttle() * 100.0f + 0.5f));
            else
                ImGui::TextColored(TextDim, ICON_LOCK "  Disarmed%s", Key(Function::Arm).empty() ? "" : fmt::format(": press {} to arm", Key(Function::Arm)).c_str());
            gap();
            ImGui::TextUnformatted("Stick a small piece of tape on the motor to see which way it turns. Looking at the plane from the front it should turn counter-clockwise, for a normal propeller. If not, swap any two of the three motor wires.");
            gap();
            tick(Tick::MotorSmooth, "It speeds up smoothly and stops when I let go");
            tick(Tick::MotorDirection, "It turns the right way");
            gap();
            switch (battery.GetKind()) {
                case BatteryMonitor::Kind::Pack:
                    check(true, fmt::format("{}S pack, {:.1f} V: the battery warnings will work", battery.Cells(), battery.Voltage().value_or(0.0f)), "");
                    break;
                case BatteryMonitor::Kind::ReceiverSupply:
                    ImGui::TextColored(Amber, ICON_BATTERY_HALF "  Only the receiver's own 5 V shows, so there are no battery warnings.");
                    ui::Hint("Optional: solder the ER6's EXT-V lead to the battery wires, and DeckTX can warn when the pack runs low.");
                    break;
                default:
                    ImGui::TextColored(TextDim, ICON_BATTERY_HALF "  %s", live.linked ? "No battery voltage from the plane." : "The battery voltage shows once the receiver is linked.");
                    break;
            }
            break;
        }
        case Step::Ready: {
            for (int i{}; i < CheckedSteps; i++) {
                const bool done{guide.Done(static_cast<Step>(i), live)};
                ui::IconText(done ? ICON_CIRCLE_CHECK : ICON_CIRCLE, done ? Green : Amber, "%d. %s%s", i + 1, Info[static_cast<size_t>(i)].name, done ? "" : ": not done yet");
            }
            gap();
            ImGui::TextUnformatted("Before the first flight: put the propeller back on, writing facing forward, and tighten it. Check the plane balances where its build guide says.");
            gap();
            ImGui::TextUnformatted(fmt::format("At the field, the pre-flight checklist on the main screen runs before each battery, and the hand launch{} spins the motor up for the throw.", key(Function::HandLaunch)).c_str());
            break;
        }
        default:
            break;
    }
    ImGui::PopTextWrapPos();

    // Back and next.
    ImGui::Dummy(ImVec2(0, 6 * scale));
    if (guide.current != Step::Controller) {
        if (ImGui::Button(ICON_CHEVRON_LEFT "  Back"))
            guide.Back();
        ImGui::SameLine();
    }
    if (guide.current != Step::Ready) {
        if (stepDone ? ui::PrimaryButton("Next  " ICON_CHEVRON_RIGHT "###next") : ImGui::Button("Skip for now  " ICON_CHEVRON_RIGHT "###next"))
            guide.Next();
    } else if (ui::PrimaryButton(ICON_CHECK "  Finish")) {
        settings.setupDone = true;
        close = true;
    }
    ui::EndCard();
    ImGui::EndChild();
    ImGui::End();
}

static int RunDeckTX(int argv, char** args) {
    /* SDL */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) != 0)
        throw Exception("SDL initialization failed: {}", SDL_GetError());

    bool fullscreen{};
    for (int i{}; i < argv; i++) {
        std::string arg{args[i]};
        if (arg == "--help" || arg == "-h") {
            fmt::print("Usage: {} [--fullscreen (-f)]\n", args[0]);
            return 0;
        } else if (arg == "--fullscreen" || arg == "-f")
            fullscreen = true;
    }

    SDL_Window* window{SDL_CreateWindow("DeckTX", 1280, 720, GraphicsWindowFlag | SDL_WINDOW_HIGH_PIXEL_DENSITY | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0))};
    if (window == nullptr)
        throw Exception("SDL window creation failed: {}", SDL_GetError());

    /* SDL Renderer */
    SDL_Renderer* renderer{SDL_CreateRenderer(window, nullptr)};
    if (renderer == nullptr)
        throw Exception("SDL renderer creation failed: {}", SDL_GetError());
    SDL_SetRenderVSync(renderer, 1);

    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_SetWindowResizable(window, SDL_TRUE);
    SDL_ShowWindow(window);

    /* IMGUI */
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io{ImGui::GetIO()};
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.IniFilename = nullptr;

    // Fonts and spacing follow the display's scale setting, so the app stays readable on high-DPI PC screens.
    float displayScale{SDL_GetWindowDisplayScale(window)};
    ui::Setup(displayScale > 0.0f ? displayScale : 1.0f);
    const float uiScale{ui::Scale()};

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    /* Main Loop */
    std::optional<SerialPortInfo> selectedPort{};
    u32 baudRate{921600};
    std::string error{};
    std::optional<ElrsManager> manager;
    Controls controls;
    FpvVideo video{renderer};
    bool fpvView{}; //!< Whether the full-screen FPV video view is showing instead of the control panel.
    bool mapView{}; //!< Whether the map view is showing (B toggles).
    bool showQrCode{}; //!< Whether the panel shows a QR code of the plane's location for a phone to scan.

    std::filesystem::path trackerSavePath;
    if (char* prefPath{SDL_GetPrefPath("DeckTX", "DeckTX")}) {
        trackerSavePath = std::filesystem::path{prefPath} / "last_plane_location.txt";
        SDL_free(prefPath);
    }
    nav::PlaneTracker tracker{trackerSavePath};

    // Settings that stay between runs, saved shortly after they change.
    const std::filesystem::path settingsPath{trackerSavePath.empty() ? std::filesystem::path{} : trackerSavePath.parent_path() / "settings.txt"};
    Settings settings;
    settings.Load(settingsPath);
    Settings savedSettings{settings};
    auto settingsChangedAt{std::chrono::steady_clock::now()};
    bool& showControlsOverlay{settings.showControlsOverlay}; //!< Whether the FPV view shows the sticks and switches over the video (X toggles).

    const std::filesystem::path mapCachePath{trackerSavePath.empty() ? std::filesystem::path{"maps"} : trackerSavePath.parent_path() / "maps"};
    std::optional<map::TileStore> tiles;
    tiles.emplace(renderer, mapCachePath);
    bool mappingView{}; //!< The control mapping screen is open.
    MappingScreen mappingScreen;
    bool sensitivityView{}; //!< The stick sensitivity settings are open.
    MiniMapState miniMap;
    MapState mapState;

    // The flying helpers: sound and rumble, alerts, the checklist, the flight log and video recording.
    audio::Player player;
    PowerMonitor power; //!< The Deck's own battery.
    SetupGuide guide; //!< The first-flight setup guide's progress.
    bool setupView{}; //!< The setup guide is open.
    int64_t lastLoopAwake{}; //!< When the last frame ran, on a clock that counts sleep too.
    bool pauseDisarmed{}; //!< Disarmed because of a long pause (said differently).
    RumbleSequencer rumble;
    alerts::Monitor alertMonitor;
    BatteryMonitor battery;
    checklist::Checklist preflight;
    HelperState helpers;
    const std::filesystem::path dataFolder{trackerSavePath.empty() ? std::filesystem::path{"."} : trackerSavePath.parent_path()};
    FlightLog flightLog{dataFolder};
    const std::filesystem::path videoFolder{video::Recorder::DefaultFolder(dataFolder / "videos")};
    video::Recorder recorder;
    video.recorder = &recorder;
    bool flightSettingsView{}; //!< The flight settings are open.
    bool videoDevicePresent{}; //!< A video receiver is plugged in, checked once a second.
    auto lastVideoDeviceCheck{std::chrono::steady_clock::now() - std::chrono::seconds{10}};
    bool autoRecordTried{}; //!< Automatic recording was tried for this arm (so a failure isn't repeated every frame).
    auto give{[&](const alerts::Feedback& feedback) {
        if (feedback.voice && settings.voice)
            player.Say(*feedback.voice, feedback.urgent);
        if (feedback.tone != alerts::Tone::None && settings.beeps)
            player.Play(feedback.tone);
        if (feedback.rumble != alerts::Rumble::None && settings.rumble)
            rumble.Play(feedback.rumble);
    }};
    if (settings.mapLatitude != 0.0 || settings.mapLongitude != 0.0)
        mapState.zoom = settings.mapZoom; // Otherwise it opens on the whole country, ready to find the field.

    update::CleanUpAfterUpdate();
    update::Updater updater;
    updater.Check();
    bool installRequested{}, restartForUpdate{}, sawInstalled{};
    std::optional<std::string> flightMode; //!< The flight controller's current mode, if it's sending it.

    constexpr ImGuiWindowFlags OverlayFlags{ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing};

    bool running{true};
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);

            if (event.type == SDL_EVENT_QUIT)
                running = false;
            else if (event.type == SDL_EVENT_CAMERA_DEVICE_REMOVED)
                video.OnDeviceRemoved(event.cdevice.which);
            else if (event.type == SDL_EVENT_CAMERA_DEVICE_DENIED)
                video.OnDeviceDenied(event.cdevice.which);
        }

        const auto now{std::chrono::steady_clock::now()};
        player.SetVolume(settings.volume);
        power.Update(now);

        // A long pause while armed (the Deck put to sleep, or DeckTX stuck): the TX module stopped sending after a
        // second and the plane has been in failsafe since. Don't wake up armed with the motor answering the trigger.
        constexpr int64_t LongPauseMilliseconds{10'000};
        const int64_t awakeNow{AwakeAndAsleepMilliseconds()};
        if (lastLoopAwake != 0 && awakeNow - lastLoopAwake > LongPauseMilliseconds && controls.Armed()) {
            fmt::print("No frame for {} ms while armed: disarming\n", awakeNow - lastLoopAwake);
            controls.Disarm();
            pauseDisarmed = true;
        }
        lastLoopAwake = awakeNow;

        // A TX module that stops answering (unplugged, or its power cut) ends the link.
        if (manager && manager->requestStop) {
            manager.reset();
            controls.ResetToggles();
            tracker.ForgetSignal();
            give({audio::Voice::TransmitterLost, alerts::Tone::None, alerts::Rumble::Critical, true});
        }

        // Telemetry from the plane.
        std::optional<ElrsManager::HudData> hud;
        if (manager)
            hud = manager->GetHudData();
        const std::optional<int> linkQuality{hud && hud->linkQuality ? std::optional<int>{*hud->linkQuality} : std::nullopt};
        if (battery.Update(hud ? hud->batteryVoltage : std::nullopt, now) && battery.Cells() >= 1 && battery.Cells() <= 6)
            give({static_cast<audio::Voice>(static_cast<int>(audio::Voice::Cells1) + battery.Cells() - 1)});
        if (now - lastVideoDeviceCheck > std::chrono::seconds{1}) {
            lastVideoDeviceCheck = now;
            videoDevicePresent = video.IsOpen() || !video.ListDevices().empty();
        }

        // A new battery (the link gone for a while, then back while disarmed) starts the checklist over.
        if (linkQuality && *linkQuality > 0) {
            if (helpers.hadLink && helpers.linkDownSince && now - *helpers.linkDownSince > std::chrono::seconds{5} && !controls.Armed()) {
                preflight.Reset();
                helpers.checklistShown = false;
            }
            helpers.hadLink = true;
            helpers.linkDownSince.reset();
        } else if (manager && !helpers.linkDownSince) {
            helpers.linkDownSince = now;
        }
        helpers.rows = preflight.Rows({
            .controller = controls.HasGamepad(),
            .connected = manager.has_value(),
            .linkQuality = linkQuality,
            .batteryKind = battery.GetKind(),
            .batteryVolts = battery.Voltage(),
            .cells = battery.Cells(),
            .videoDevice = videoDevicePresent,
            .videoRecent = video.HasRecentVideo(),
        });

        // The controls are read and sent every frame, whatever is on screen.
        // While a button is being assigned, presses don't do anything else.
        if (!mappingView)
            mappingScreen.listener.Stop(), mappingScreen.waitForRelease = false;
        controls.SuppressFunctions(mappingScreen.Busy());
        controls.BlockArming(!preflight.ArmAllowed(settings.checklistRequired, manager.has_value(), helpers.rows));
        controls.SetHelpersActive(manager.has_value() || fpvView);
        controls.Update(settings.sensitivity, settings.mapping, settings.trims, settings.launchThrottle, settings.launchCountdown, settings.launchHold, settings.launchElevator);
        // The setup guide's failsafe test holds the controls back for a few seconds, like flying out of range.
        const SetupGuide::Live guideLive{.controller = controls.HasGamepad(), .connected = manager.has_value(), .linked = linkQuality && *linkQuality > 0};
        guide.Update(guideLive, now);
        const bool failsafeCut{guide.Cutting(now)};
        if (manager)
            manager->SetChannels(failsafeCut ? std::nullopt : controls.Channels());

        // What the controls did: trims, the launch, a refused arm, the record button.
        bool toggleRecording{};
        for (const Controls::Event& event : controls.TakeEvents()) {
            using Type = Controls::Event::Type;
            using alerts::Tone, alerts::Rumble;
            if (event.type == Type::Trim) {
                const Tone tone{event.trimAtEnd ? Tone::TrimEnd : event.trim == 0 ? Tone::TrimCenter : event.direction > 0 ? Tone::TrimUp : Tone::TrimDown};
                give({std::nullopt, tone, event.trim == 0 ? Rumble::DoubleTick : Rumble::Tick});
                constexpr std::array<const char*, 3> Names{"Roll", "Pitch", "Rudder"};
                helpers.toast = fmt::format("{} trim: {}{}", Names[static_cast<size_t>(event.axis)], TrimText(event.axis, event.trim), event.trimAtEnd ? " (the end)" : "");
                helpers.toastUntil = now + std::chrono::milliseconds{1500};
            } else if (event.type == Type::Launch) {
                switch (event.launchEvent) {
                    case LaunchAssist::Event::NeedsArm:
                        give({audio::Voice::ArmFirst, Tone::Refused, Rumble::DoubleTick});
                        break;
                    case LaunchAssist::Event::Count: {
                        std::optional<audio::Voice> number;
                        if (event.count >= 1 && event.count <= 3)
                            number = event.count == 3 ? audio::Voice::CountThree : event.count == 2 ? audio::Voice::CountTwo : audio::Voice::CountOne;
                        give({number, Tone::Count, Rumble::Tick, true});
                        break;
                    }
                    case LaunchAssist::Event::Go:
                        give({audio::Voice::Launch, Tone::Go, Rumble::Go, true});
                        break;
                    case LaunchAssist::Event::Cancelled:
                        give({audio::Voice::LaunchCancelled, Tone::None, Rumble::DoubleTick, true});
                        break;
                    case LaunchAssist::Event::HandedOver:
                        give({audio::Voice::YourThrottle, Tone::None, Rumble::DoubleTick});
                        break;
                    case LaunchAssist::Event::TimeUp:
                        give({audio::Voice::TakeThrottle, Tone::None, Rumble::Warning, true});
                        break;
                    case LaunchAssist::Event::Stopped:
                        break; // "Disarmed" says it.
                }
            } else if (event.type == Type::ArmRefused) {
                give({audio::Voice::ChecklistFirst, Tone::Refused, Rumble::Warning});
                helpers.refusedUntil = now + std::chrono::seconds{4};
            } else if (event.type == Type::RecordPressed) {
                toggleRecording = true;
            }
        }
        if (controls.Armed() != helpers.wasArmed) {
            helpers.wasArmed = controls.Armed();
            give({helpers.wasArmed ? audio::Voice::Armed : pauseDisarmed ? audio::Voice::PauseDisarmed : audio::Voice::Disarmed, alerts::Tone::None, helpers.wasArmed ? alerts::Rumble::Arm : alerts::Rumble::Disarm, pauseDisarmed});
            pauseDisarmed = false;
            if (helpers.wasArmed) {
                preflight.MarkArmed();
                helpers.disarmedAt.reset();
            } else {
                helpers.disarmedAt = now;
                autoRecordTried = false;
            }
        }
        if (controls.LowRates() != helpers.wasLowRates) {
            helpers.wasLowRates = controls.LowRates();
            give({helpers.wasLowRates ? audio::Voice::LowRates : audio::Voice::HighRates, alerts::Tone::None, alerts::Rumble::Tick});
        }

        // Warnings: battery, signal, video, controller.
        const alerts::Inputs alertInputs{
            .connected = manager.has_value(),
            .armed = controls.Armed(),
            .controller = controls.HasGamepad(),
            .linkQuality = linkQuality,
            .batteryKind = battery.GetKind(),
            .perCell = battery.PerCell(),
            .videoExpected = fpvView || recorder.Recording(),
            .videoRecent = video.HasRecentVideo(),
            .deckPercent = power.Get().battery ? power.Get().percent : std::nullopt,
            .steamDeck = power.SteamDeck(),
        };
        const alerts::Settings alertSettings{
            .battery = true,
            .lowPerCell = settings.batteryLowCell / 100.0f,
            .criticalPerCell = settings.batteryCriticalCell / 100.0f,
            .deckLowPercent = settings.deckBatteryLow,
            .deckCriticalPercent = settings.deckBatteryCritical,
        };
        for (const alerts::Feedback& feedback : alertMonitor.Update(alertInputs, alertSettings, now))
            give(feedback);

        // The flight timer and log.
        {
            FlightLog::Sample sample;
            sample.armed = controls.Armed() && manager.has_value(); // Practice in preview mode isn't a flight.
            sample.throttle = manager ? controls.Throttle() : 0.0f;
            if (const auto& channels{controls.Channels()}) {
                auto centered{[&](int channel) { return (static_cast<float>(channels->get(channel)) - Controls::CrsfChannelMid) / (Controls::CrsfChannelDiff / 2.0f); }};
                sample.roll = centered(0);
                sample.pitch = centered(1);
                sample.yaw = centered(3);
            }
            sample.linkQuality = linkQuality;
            if (hud) {
                sample.rssiDbm = hud->rssiDbm;
                sample.batteryVolts = hud->batteryVoltage;
            }
            if (tracker.HasLiveFix()) {
                const nav::GpsFix& fix{*tracker.LastFix()};
                sample.latitude = fix.position.latitude;
                sample.longitude = fix.position.longitude;
                sample.altitude = fix.altitude;
                sample.speedKmh = fix.groundSpeedKmh;
                sample.satellites = fix.satellites;
            }
            sample.lowRates = controls.LowRates();
            sample.launching = controls.Launch().Active();
            sample.videoOk = video.HasRecentVideo();
            sample.recording = recorder.Recording();
            flightLog.Update(sample, now);
        }
        if (flightLog.InFlight() && !helpers.wasInFlight) {
            helpers.lastMinuteSaid = 0;
            helpers.saidOneLeft = false;
            helpers.lastLandCall.reset();
        }
        helpers.wasInFlight = flightLog.InFlight();
        if (flightLog.Counting()) {
            const double seconds{flightLog.ArmedSeconds()};
            const int limit{settings.flightMinutes * 60};
            const int minute{static_cast<int>(seconds / 60.0)};
            if (minute > helpers.lastMinuteSaid) {
                helpers.lastMinuteSaid = minute;
                const bool aboutTheLimit{limit > 0 && (minute * 60 == limit - 60 || minute * 60 >= limit)}; // Said differently below.
                if (settings.minuteCallouts && !aboutTheLimit && minute >= 1 && minute <= 20)
                    give({static_cast<audio::Voice>(static_cast<int>(audio::Voice::Minutes1) + minute - 1)});
            }
            if (limit >= 120 && seconds >= limit - 60 && !helpers.saidOneLeft) {
                helpers.saidOneLeft = true;
                give({audio::Voice::OneMinuteLeft, alerts::Tone::None, alerts::Rumble::Warning});
            }
            if (limit > 0 && seconds >= limit && (!helpers.lastLandCall || now - *helpers.lastLandCall >= std::chrono::seconds{30})) {
                helpers.lastLandCall = now;
                give({audio::Voice::TimeToLand, alerts::Tone::None, alerts::Rumble::Warning, true});
            }
        }

        // Video recording: by hand, or automatically while armed (until a few seconds after disarming).
        auto startRecording{[&](bool manual) {
            if (recorder.Start(videoFolder)) {
                helpers.manualRecording = manual;
                helpers.autoRecording = !manual;
                if (manual)
                    give({audio::Voice::Recording, alerts::Tone::None, alerts::Rumble::Tick});
            } else {
                give({audio::Voice::RecordingFailed, alerts::Tone::Refused, alerts::Rumble::DoubleTick});
            }
        }};
        if (toggleRecording) {
            if (recorder.Recording()) {
                recorder.Stop();
                helpers.manualRecording = helpers.autoRecording = false;
                give({audio::Voice::RecordingStopped, alerts::Tone::None, alerts::Rumble::DoubleTick});
            } else if (!videoDevicePresent) {
                give({std::nullopt, alerts::Tone::Refused, alerts::Rumble::DoubleTick});
                helpers.toast = "No video receiver to record";
                helpers.toastUntil = now + std::chrono::seconds{2};
            } else {
                startRecording(true);
            }
        }
        if (settings.autoRecord && controls.Armed() && manager && videoDevicePresent && !recorder.Recording() && !autoRecordTried) {
            autoRecordTried = true;
            startRecording(false);
        }
        if (helpers.autoRecording && !controls.Armed() && helpers.disarmedAt && now - *helpers.disarmedAt > std::chrono::seconds{5}) {
            recorder.Stop();
            helpers.autoRecording = false;
        }
        if ((helpers.manualRecording || helpers.autoRecording) && !recorder.Recording()) {
            if (!recorder.GetStatus().error.empty())
                give({audio::Voice::RecordingFailed, alerts::Tone::Refused, alerts::Rumble::Warning});
            helpers.manualRecording = helpers.autoRecording = false;
        }
        const video::Recorder::Status recordingStatus{recorder.GetStatus()};
        if (recordingStatus.recording && !recordingStatus.file.empty())
            flightLog.SetVideoFile(recordingStatus.file.filename().string());

        if (auto pulse{rumble.Next(now)})
            controls.Rumble(pulse->low, pulse->high, pulse->milliseconds);

        // Updates install only while disconnected, and restart straight away if still disconnected when done.
        if (installRequested) {
            installRequested = false;
            if (!manager)
                updater.Install();
        }
        if (!sawInstalled && updater.GetStatus().state == update::Updater::State::Installed) {
            sawInstalled = true;
            if (!manager)
                restartForUpdate = true;
        }
        if (restartForUpdate && !manager)
            running = false;
        else
            restartForUpdate = false;

        // GPS from the plane, tracked every frame so home and the last known location stay current.
        std::optional<nav::GpsFix> gpsReport;
        if (hud && hud->gps)
            gpsReport = nav::GpsFix{
                .position = {hud->gps->Latitude(), hud->gps->Longitude()},
                .altitude = hud->gps->Altitude(),
                .groundSpeedKmh = hud->gps->GroundSpeed(),
                .headingDegrees = hud->gps->GpsHeading(),
                .satellites = hud->gps->satellitesInUse,
            };
        tracker.Update(gpsReport, hud ? hud->gpsTime : std::chrono::steady_clock::time_point{}, controls.Armed());
        flightMode = hud ? hud->flightMode : std::nullopt;

        // Flight instruments: INAV sends pitch as positive nose-down, so it's flipped unless set otherwise.
        ui::InstrumentData instruments;
        std::optional<double> planeHeading;
        if (hud && hud->attitude) {
            constexpr float Degrees{180.0f / std::numbers::pi_v<float>};
            const float pitch{hud->attitude->Pitch() * Degrees}, roll{hud->attitude->Roll() * Degrees};
            instruments.pitchDegrees = settings.flipPitch ? pitch : -pitch;
            instruments.rollDegrees = settings.flipRoll ? -roll : roll;
            planeHeading = std::fmod(hud->attitude->Yaw() * Degrees + 360.0, 360.0);
        } else if (tracker.HasLiveFix() && tracker.LastFix()->groundSpeedKmh >= nav::PlaneTracker::HeadingSpeedKmh) {
            planeHeading = tracker.LastFix()->headingDegrees;
        }
        if (planeHeading)
            instruments.headingDegrees = static_cast<float>(*planeHeading);
        if (tracker.HasLiveFix()) {
            instruments.speedMph = tracker.LastFix()->groundSpeedKmh * static_cast<float>(nav::KmhToMph);
            instruments.altitudeFeet = static_cast<float>(*tracker.HeightAboveHome() * nav::MetersToFeet);
        }
        if (hud && hud->climbRate)
            instruments.climbFeetPerMinute = *hud->climbRate * 196.85f;

        // Save settings a moment after they stop changing (dragging the map changes them every frame).
        if (settings != savedSettings) {
            if (std::chrono::steady_clock::now() - settingsChangedAt > std::chrono::seconds{2}) {
                settings.Save(settingsPath);
                savedSettings = settings;
            }
        } else {
            settingsChangedAt = std::chrono::steady_clock::now();
        }

        if (controls.TakeFpvTogglePress()) {
            fpvView = !fpvView;
            if (fpvView)
                mapView = false, sensitivityView = false, mappingView = false, flightSettingsView = false, setupView = false;
        }
        if (controls.TakeMapTogglePress()) {
            if (sensitivityView && setupView && !fpvView && !mapView) {
                sensitivityView = false; // Back to the setup guide it was opened from.
            } else if ((sensitivityView || mappingView || flightSettingsView || setupView) && !fpvView && !mapView) {
                sensitivityView = mappingView = flightSettingsView = setupView = false; // The map button is "back" on the settings screens.
            } else {
                mapView = !mapView;
                if (mapView)
                    fpvView = false;
            }
        }
        if (controls.TakeOverlayTogglePress() && fpvView)
            showControlsOverlay = !showControlsOverlay;
        if (fpvView || recorder.Recording() || (settings.autoRecord && controls.Armed()))
            video.OpenAnyIfNeeded();
        video.Update();

        // While a link is live, the gamepad flies the plane only: it can't move UI focus or press buttons such as
        // Disconnect by accident. The touchscreen still works for the UI. In the FPV view the D-pad trims instead.
        if (manager || mappingScreen.Busy() || fpvView)
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* viewport{ImGui::GetMainViewport()};
        miniMap.shown = false;

        // The Transmitter card, on the main screen and in the setup guide.
        bool startedFailsafeTest{};
        auto drawTransmitterCard{[&]() {
            using namespace ui::color;
            ui::BeginCard("transmitter", ICON_TOWER_BROADCAST, "Transmitter");
            if (manager) {
                ElrsManager::HudData details{manager->GetHudData()};
                if (details.moduleName) {
                    ImGui::PushFont(ui::fonts.bold);
                    ImGui::TextUnformatted(details.moduleName->c_str());
                    ImGui::PopFont();
                }
                Stat(ICON_SIGNAL, "Link quality", details.linkQuality ? fmt::format("{}%", static_cast<int>(*details.linkQuality)) : std::string{"no data"}, details.linkQuality ? (*details.linkQuality >= 70 ? Green : Red) : Amber);
                if (details.rfMode)
                    Stat(ICON_WIFI, "Packet rate", *details.rfMode);
                if (details.txPowerMw)
                    Stat(ICON_BOLT, "TX power", fmt::format("{} mW", *details.txPowerMw));
                if (details.batteryVoltage)
                    Stat(ICON_BATTERY_HALF, "Plane battery", fmt::format("{:.1f} V", *details.batteryVoltage));
                bool disconnectPressed{ui::DangerButton(ICON_POWER_OFF "  Disconnect", ImVec2(-FLT_MIN, 0))};
                if (disconnectPressed || manager->requestStop) {
                    manager.reset();
                    controls.ResetToggles();
                    tracker.ForgetSignal();
                    flightLog.Finish(); // Landed and packing up: the flight goes in the logbook now.
                }
                if (manager && ImGui::TreeNodeEx(ICON_SLIDERS "  Module settings and link details", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen))
                    manager->Draw();
            } else {
                std::vector<SerialPortInfo> ports{ListSerialPorts()};
                if (selectedPort && std::none_of(ports.begin(), ports.end(), [&](const SerialPortInfo& it) { return it.devicePath == selectedPort->devicePath; }))
                    selectedPort.reset(); // The previously selected device was unplugged.
                if (!selectedPort && !ports.empty())
                    selectedPort = ports.front();

                if (ports.empty()) {
                    ui::IconText(ICON_PLUG, Amber, "No TX module detected");
                    ui::Hint("%s", PlugTxModuleHint);
                }

                ImGui::TextColored(TextDim, "Port");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##port", selectedPort ? selectedPort->friendlyName.c_str() : "No ports found")) {
                    for (const SerialPortInfo& it : ports) {
                        bool selected{selectedPort && selectedPort->devicePath == it.devicePath};
                        if (ImGui::Selectable(it.friendlyName.c_str(), selected))
                            selectedPort = it;
                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                ImGui::TextColored(TextDim, "Baud rate");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputScalar("##baud", ImGuiDataType_U32, &baudRate);

                bool connectPressed{ui::PrimaryButton(ICON_PLUG "  Connect", ImVec2(-FLT_MIN, 0))};
                if (connectPressed) {
                    if (selectedPort) {
                        fmt::print("Connecting to port: {}\n", selectedPort->friendlyName);

                        try {
                            controls.ResetToggles(); // Always start a live link with the throttle disarmed.
                            manager.emplace(selectedPort->devicePath, baudRate);
                            preflight.Reset();
                            helpers.checklistShown = false;
                            helpers.hadLink = false;
                            helpers.linkDownSince.reset();
                            error.clear();
                        } catch (std::exception& e) {
                            error = e.what();
                            manager.reset();
                        }
                    }
                }

                if (!error.empty())
                    ui::IconText(ICON_WARNING, Red, "%s", error.c_str());
                ui::Hint(ICON_EYE "  Preview mode: nothing is sent to the plane. Use it to check your controls.");
            }
            ui::EndCard();
        }};

        if (fpvView) {
            /* FPV view: the video fills the screen, with see-through status panels in the corners. */
            const float margin{16 * uiScale};
            DrawStatusPanel(controls, hud, flightLog, settings.flightMinutes, recorder.Recording(), alertMonitor, power, viewport, OverlayFlags);
            DrawFpvBanner(controls, helpers, alertMonitor, power, failsafeCut, checklist::Checklist::Remaining(helpers.rows), viewport, OverlayFlags);
            if (settings.showInstruments)
                ui::DrawFlightInstruments(viewport, instruments);

            DrawFpvNavigation(tracker, flightMode, viewport, OverlayFlags, settings.showInstruments && instruments.altitudeFeet.has_value());

            if (showControlsOverlay)
                controls.DrawFpvOverlay(viewport);

            if (settings.showMiniMap) {
                bool openMap{};
                tiles->BeginFrame();
                DrawMiniMap(miniMap, *tiles, settings, tracker, planeHeading, viewport, settings.showInstruments && instruments.altitudeFeet.has_value(), openMap);
                if (openMap)
                    fpvView = false, mapView = true;
            }

            if (!video.HasRecentVideo()) {
                std::string message{!video.status.empty() ? video.status : (video.IsOpen() ? "No video signal" : "No video receiver found")};
                ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
                ImGui::SetNextWindowBgAlpha(0.7f);
                if (ImGui::Begin("FPV Video Status", nullptr, OverlayFlags | ImGuiWindowFlags_NoNav)) {
                    ImGui::PushFont(ui::fonts.hud);
                    ui::IconText(ICON_VIDEO, ui::color::Amber, "%s", message.c_str());
                    ImGui::PopFont();
                    if (video.IsOpen() && video.status.empty())
                        ImGui::TextColored(ui::color::TextDim, "Check the camera is powered and on the same channel.");
                }
                ImGui::End();
            }

            ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + viewport->WorkSize.y - margin), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
            ImGui::SetNextWindowBgAlpha(0.62f);
            if (ImGui::Begin("FPV Exit", nullptr, OverlayFlags)) {
                // Shorter names on narrow windows, so the buttons stay clear of the sticks.
                const bool compact{viewport->WorkSize.x < 1100 * uiScale};
                auto label{[&](bool shown, const char* hiddenIcon, std::string name, std::string shortName, const char* id) {
                    return fmt::format("{}  {}###{}", shown ? ICON_EYE_SLASH : hiddenIcon, compact ? shortName : name, id);
                }};
                if (ImGui::Button(label(showControlsOverlay, ICON_EYE, WithKey("Controls", mapping::Function::ControlsOverlay), WithKey("Sticks", mapping::Function::ControlsOverlay), "controls").c_str()))
                    showControlsOverlay = !showControlsOverlay;
                ImGui::SameLine();
                if (ImGui::Button(label(settings.showInstruments, ICON_COMPASS, "Instruments", "Gauges", "instruments").c_str()))
                    settings.showInstruments = !settings.showInstruments;
                ImGui::SameLine();
                if (ImGui::Button(label(settings.showMiniMap, ICON_LOCATION_DOT, "Mini map", "Mini map", "mini map").c_str()))
                    settings.showMiniMap = !settings.showMiniMap;
                ImGui::SameLine();
                ImGui::BeginDisabled(!recorder.Recording() && !videoDevicePresent); // Nothing to record without a video receiver.
                if (recorder.Recording() ? ui::DangerButton((WithKey(ICON_SQUARE "  Stop", mapping::Function::Record) + "###rec").c_str())
                                         : ImGui::Button((WithKey(ICON_CIRCLE_DOT "  Rec", mapping::Function::Record) + "###rec").c_str()))
                    toggleRecording = true;
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button((WithKey(ICON_MAP "  Map", mapping::Function::Map) + "###map").c_str()))
                    fpvView = false, mapView = true;
                ImGui::SameLine();
                if (ui::PrimaryButton((WithKey(compact ? ICON_XMARK "  Exit" : ICON_XMARK "  Exit FPV", mapping::Function::FpvView) + "###exit").c_str()))
                    fpvView = false;
            }
            ImGui::End();
        } else if (mapView) {
            bool closeMap{};
            DrawMapView(mapState, *tiles, settings, tracker, planeHeading, viewport, OverlayFlags, closeMap);
            DrawStatusPanel(controls, hud, flightLog, settings.flightMinutes, recorder.Recording(), alertMonitor, power, viewport, OverlayFlags);
            DrawFpvNavigation(tracker, flightMode, viewport, OverlayFlags);
            if (closeMap)
                mapView = false;
        } else if (sensitivityView) {
            bool closeSensitivity{};
            DrawSensitivityView(settings.sensitivity, settings.mapping, controls, viewport, closeSensitivity);
            if (closeSensitivity)
                sensitivityView = false;
        } else if (setupView) {
            bool closeGuide{}, openSensitivity{};
            DrawSetupGuideView(guide, guideLive, settings, controls, linkQuality, battery, drawTransmitterCard, viewport, closeGuide, openSensitivity, startedFailsafeTest);
            if (closeGuide)
                setupView = false;
            if (openSensitivity)
                sensitivityView = true;
        } else if (flightSettingsView) {
            bool closeSettings{}, openGuide{};
            DrawFlightSettingsView(settings, controls, player, rumble, battery, power, videoFolder, viewport, closeSettings, openGuide);
            if (closeSettings)
                flightSettingsView = false;
            if (openGuide)
                flightSettingsView = false, setupView = true;
        } else if (mappingView) {
            bool closeMapping{};
            DrawMappingView(settings.mapping, mappingScreen, controls, viewport, closeMapping);
            if (closeMapping)
                mappingView = false;
        } else {
            using namespace ui::color;
            ImGui::SetNextWindowPos(viewport->WorkPos);
            ImGui::SetNextWindowSize(viewport->WorkSize);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * uiScale, 14 * uiScale));
            ImGui::Begin("DeckTX", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar();
            SCOPE_EXIT(ImGui::End());

            /* Top bar: the app, and its state at a glance. */
            {
                ImGui::PushFont(ui::fonts.title);
                ImGui::TextColored(Accent, ICON_PLANE);
                ImGui::SameLine();
                ImGui::TextUnformatted("DeckTX");
                ImGui::PopFont();
                ImGui::SameLine(0, 22 * uiScale);
                if (!controls.HasGamepad())
                    ui::Pill(ICON_GAMEPAD "  NO CONTROLLER", Amber);
                else if (controls.Armed())
                    ui::Pill(fmt::format(ICON_LOCK_OPEN "  ARMED  {}%", static_cast<int>(controls.Throttle() * 100.0f + 0.5f)).c_str(), Red, true);
                else
                    ui::Pill(ICON_LOCK "  SAFE", Green);
                if (controls.LowRates()) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill("LOW RATES", Amber);
                }
                ImGui::SameLine(0, 8 * uiScale);
                if (manager)
                    ui::Pill(ICON_LINK "  CONNECTED", Green);
                else
                    ui::Pill(ICON_EYE "  PREVIEW", Accent);
                if (hud && hud->linkQuality) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(fmt::format(ICON_SIGNAL "  {}%", static_cast<int>(*hud->linkQuality)).c_str(), *hud->linkQuality >= 70 ? Green : Red);
                }
                if (hud && hud->batteryVoltage) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(fmt::format(ICON_BATTERY_HALF "  {:.1f} V", *hud->batteryVoltage).c_str(), Text);
                }
                if (const PowerMonitor::Reading& deck{power.Get()}; deck.percent) {
                    ImGui::SameLine(0, 8 * uiScale);
                    const ImVec4 tone{deck.charging ? TextDim : alertMonitor.DeckCritical() ? Red : alertMonitor.DeckLow() ? Amber : TextDim};
                    ui::Pill(fmt::format("{}  {} {}%", deck.charging ? ICON_BOLT : BatteryIcon(*deck.percent), power.SteamDeck() ? "DECK" : "PC", *deck.percent).c_str(), tone, !deck.charging && alertMonitor.DeckCritical());
                }
                if (flightMode) {
                    nav::FlightModeName mode{nav::DescribeFlightMode(*flightMode)};
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(mode.name.c_str(), FlightModeColor(mode.kind), mode.kind == nav::ModeKind::Danger);
                }
                if (flightLog.InFlight()) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(fmt::format(ICON_STOPWATCH "  {}", FormatDuration(flightLog.ArmedSeconds())).c_str(), Text);
                }
                if (recorder.Recording()) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(ICON_CIRCLE_DOT "  REC", Red, true);
                }
                if (failsafeCut) {
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(ICON_TOWER_BROADCAST "  FAILSAFE TEST", Red, true);
                }

                // Right side: version, FPV and Exit.
                const std::string versionText{UpdateSummary(updater)};
                const ImGuiStyle& style{ImGui::GetStyle()};
                ImGui::PushFont(ui::fonts.bold);
                const std::string mapLabel{WithKey(ICON_MAP "  Map", mapping::Function::Map) + "###topmap"}, fpvLabel{WithKey(ICON_VIDEO "  FPV view", mapping::Function::FpvView) + "###topfpv"};
                const float fpvWidth{ImGui::CalcTextSize(fpvLabel.c_str(), nullptr, true).x + style.FramePadding.x * 2 + ImGui::CalcTextSize(mapLabel.c_str(), nullptr, true).x + style.FramePadding.x * 2 + style.ItemSpacing.x};
                const float exitWidth{fullscreen ? ImGui::CalcTextSize(ICON_POWER_OFF "  Exit").x + style.FramePadding.x * 2 + style.ItemSpacing.x : 0.0f};
                ImGui::PopFont();
                const float versionWidth{ImGui::CalcTextSize(versionText.c_str()).x + 16 * uiScale};
                const float rightStart{ImGui::GetWindowContentRegionMax().x - fpvWidth - exitWidth - versionWidth};
                ImGui::SameLine(0, 8 * uiScale);
                const float pillsEnd{ImGui::GetCursorPosX()}; // Where the status pills stop.
                if (rightStart > pillsEnd + 16 * uiScale) {
                    ImGui::SameLine(rightStart);
                    ImGui::AlignTextToFramePadding();
                    const auto updateState{updater.GetStatus().state};
                    const bool updateWaiting{updateState == update::Updater::State::Available || updateState == update::Updater::State::Installed};
                    ImGui::TextColored(updateWaiting ? Accent : TextDim, "%s", versionText.c_str());
                    ImGui::SameLine();
                } else if (rightStart + versionWidth > pillsEnd) {
                    ImGui::SameLine(rightStart + versionWidth); // No room for the version: just the buttons.
                } else {
                    ImGui::NewLine(); // Too many pills: the buttons go underneath.
                }
                if (ui::PrimaryButton(mapLabel.c_str()))
                    mapView = true;
                ImGui::SameLine();
                if (ui::PrimaryButton(fpvLabel.c_str()))
                    fpvView = true;
                if (fullscreen) {
                    ImGui::SameLine();
                    if (ImGui::Button(ICON_POWER_OFF "  Exit"))
                        running = false;
                }
                ImGui::Dummy(ImVec2(0, 4 * uiScale));
            }

            /* Cards. */
            auto drawVideoCard{[&]() {
                ui::BeginCard("video", ICON_VIDEO, "FPV video");
                if (!video.available) {
                    ui::Hint("%s", video.status.c_str());
                } else {
                    auto devices{video.ListDevices()};
                    if (devices.empty()) {
                        ui::Hint("%s", PlugVideoLong);
                    } else {
                        std::string current{"Opens automatically"};
                        for (const auto& [id, name] : devices)
                            if (id == video.OpenId())
                                current = name;
                        ImGui::TextColored(TextDim, "Receiver");
                        ImGui::SetNextItemWidth(-FLT_MIN);
                        if (ImGui::BeginCombo("##receiver", current.c_str())) {
                            for (const auto& [id, name] : devices)
                                if (ImGui::Selectable(name.c_str(), id == video.OpenId()) && id != video.OpenId())
                                    video.Open(id);
                            ImGui::EndCombo();
                        }
                    }
                    if (ui::PrimaryButton((WithKey(ICON_PLAY "  Start FPV view", mapping::Function::FpvView) + "###startfpv").c_str()))
                        fpvView = true;
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ui::Checkbox((WithKey("Controls on video", mapping::Function::ControlsOverlay) + "###controlsonvideo").c_str(), &showControlsOverlay);
                    ui::Checkbox("Flight instruments on video", &settings.showInstruments);
                    ImGui::SameLine(0, 18 * uiScale);
                    ui::Checkbox("Mini map on video", &settings.showMiniMap);
                    if (ImGui::TreeNodeEx(ICON_SLIDERS "  Horizon direction", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen)) {
                        ui::Hint("With the propeller off, tilt the plane nose up: the horizon line should move down. Bank right: the horizon should tilt left side down. If either goes the wrong way, flip it here.");
                        ui::Checkbox("Flip pitch (ArduPilot)", &settings.flipPitch);
                        ImGui::SameLine();
                        ui::Checkbox("Flip roll", &settings.flipRoll);
                    }
                    if (!video.status.empty() && !devices.empty())
                        ui::Hint("%s", video.status.c_str());
                    else if (video.IsOpen() && !video.mode.empty())
                        ui::Hint("Video mode: %s", video.mode.c_str());
                }
                ui::EndCard();
            }};

            /* Two columns on wide screens, one scrolling column on narrow ones. */
            const ImVec2 available{ImGui::GetContentRegionAvail()};
            const float gutter{16 * uiScale};
            const bool twoColumns{available.x >= 900 * uiScale};
            const float leftWidth{twoColumns ? std::floor((available.x - gutter) * 0.56f) : available.x};
            ImGui::BeginChild("left column", ImVec2(leftWidth, available.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
            if (!settings.setupDone) {
                bool openGuide{}, dismiss{};
                DrawSetupCard(openGuide, dismiss);
                if (openGuide)
                    setupView = true;
                if (dismiss)
                    settings.setupDone = true;
            }
            DrawUpdateCard(updater, manager.has_value(), installRequested, restartForUpdate);
            controls.DrawUi(settings.sensitivity, settings.mapping, settings.trims, sensitivityView, mappingView);
            DrawFlightCard(settings, controls, flightLog, battery, power, alertMonitor, manager.has_value(), flightSettingsView);
            // When the plane may need finding (GPS lost, or a location saved before), its location comes first.
            const bool gpsFirst{tracker.GetLastKnown() && !tracker.HasLiveFix()};
            auto drawFlightLogCard{[&] { DrawFlightLogCard(flightLog, recordingStatus, videoFolder, videoDevicePresent || recorder.Recording(), toggleRecording); }};
            if (!twoColumns) {
                if (gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawTransmitterCard();
                DrawChecklistCard(preflight, helpers, settings, manager.has_value());
                if (!gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawVideoCard();
                drawFlightLogCard();
                DrawMapCard(*tiles, mapView);
            }
            ImGui::EndChild();
            if (twoColumns) {
                ImGui::SameLine(0, gutter);
                ImGui::BeginChild("right column", ImVec2(0, available.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
                if (gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawTransmitterCard();
                DrawChecklistCard(preflight, helpers, settings, manager.has_value());
                if (!gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawVideoCard();
                drawFlightLogCard();
                DrawMapCard(*tiles, mapView);
                ImGui::EndChild();
            }
        }

        if (startedFailsafeTest)
            give({audio::Voice::FailsafeTest, alerts::Tone::None, alerts::Rumble::Warning, true});
        ui::touchScroll.Update(uiScale);

        ImGui::Render();
        const ImVec4 clear{fpvView ? ImVec4(0, 0, 0, 1) : ui::color::Background};
        SDL_SetRenderDrawColor(renderer, static_cast<Uint8>(clear.x * 255), static_cast<Uint8>(clear.y * 255), static_cast<Uint8>(clear.z * 255), 255);
        SDL_RenderClear(renderer);
        if (fpvView)
            video.Render();
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);

        SDL_RenderPresent(renderer);
    }

    manager.reset();
    flightLog.Finish();
    recorder.Stop();
    recorder.WaitUntilSaved(std::chrono::seconds{10});
    video.recorder = nullptr;
    tracker.Save();
    settings.Save(settingsPath);
    tiles.reset(); // Its textures belong to the renderer, which goes with the window.
    video.Shutdown();
    power.Stop();
    player.Shutdown(); // Before SDL_Quit(), which frees the audio stream (a double free at exit otherwise).
    SDL_DestroyWindow(window);

    SDL_Quit();

    if (restartForUpdate) {
        std::string restartError;
        if (!update::Restart(argv, args, restartError))
            fmt::print("Restart after update failed: {}\n", restartError);
    }

    return 0;
}

int main(int argv, char** args) {
    try {
        return RunDeckTX(argv, args);
    } catch (std::exception& e) {
        // The Windows build has no console, so a startup error would otherwise vanish without a trace.
        fmt::print("Fatal error: {}\n", e.what());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "DeckTX could not start", e.what(), nullptr);
        SDL_Quit();
        return 1;
    }
}
