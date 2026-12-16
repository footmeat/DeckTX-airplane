/* SPDX-License-Identifier: GPL-3.0-or-later
 * Which controller button or stick does what: the flight controls (roll, pitch, yaw, throttle), the switches sent to
 * the plane (arm, Aux 2-4, low rates), the app's own buttons (FPV view, controls overlay, map) and the flying helpers
 * (trims, hand launch, recording). Every one can be changed; one button or stick does one thing.
 */
#pragma once

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>

namespace mapping {

enum class Function : int {
    Roll,
    Pitch,
    Yaw,
    Throttle,
    Arm,
    Aux2,
    Aux3,
    Aux4,
    LowRates,
    FpvView,
    ControlsOverlay,
    Map,
    TrimRollLeft,
    TrimRollRight,
    TrimNoseUp,
    TrimNoseDown,
    TrimRudderLeft,
    TrimRudderRight,
    HandLaunch,
    Record,
    Count,
};
inline constexpr int FunctionCount{static_cast<int>(Function::Count)};

enum class Kind {
    Stick, //!< A centered stick axis, -1 to 1: roll, pitch and yaw.
    Throttle, //!< 0 to 1: a trigger, or one direction of a stick.
    Switch, //!< On or off, by toggling or holding: sent to the plane, or low rates.
    Action, //!< A press does something in the app.
};

/**
 * @brief A controller input: a button, or an axis. An axis used as a button is pressed when pushed past halfway in
 * its direction.
 */
struct Binding {
    enum class Type : int { None, Button, Axis };
    Type type{Type::None};
    int index{}; //!< The SDL gamepad button or axis.
    bool inverted{}; //!< For an axis: the wanted direction is its negative side (up on a stick, or left).

    bool operator==(const Binding&) const = default;

    static constexpr Binding Button(SDL_GamepadButton button) {
        return {Type::Button, button, false};
    }
    static constexpr Binding Axis(SDL_GamepadAxis axis, bool inverted = false) {
        return {Type::Axis, axis, inverted};
    }
    bool IsStickAxis() const {
        return type == Type::Axis && index >= SDL_GAMEPAD_AXIS_LEFTX && index <= SDL_GAMEPAD_AXIS_RIGHTY;
    }
    bool IsTrigger() const {
        return type == Type::Axis && (index == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || index == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    }
};

struct FunctionInfo {
    const char* key; //!< Its name in the settings file.
    const char* name;
    Kind kind;
    Binding defaults;
    const char* listenPrompt; //!< What to do to assign it.
};

inline constexpr std::array<FunctionInfo, FunctionCount> Functions{{
    {"Roll", "Roll", Kind::Stick, Binding::Axis(SDL_GAMEPAD_AXIS_RIGHTX), "Move a stick RIGHT"},
    {"Pitch", "Pitch", Kind::Stick, Binding::Axis(SDL_GAMEPAD_AXIS_RIGHTY, true), "Push a stick UP"},
    {"Yaw", "Yaw (rudder)", Kind::Stick, Binding::Axis(SDL_GAMEPAD_AXIS_LEFTX), "Move a stick RIGHT"},
    {"Throttle", "Throttle", Kind::Throttle, Binding::Axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), "Pull a trigger, or push a stick UP"},
    {"Arm", "Arm", Kind::Switch, Binding::Button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), "Press a button"},
    {"Aux2", "Aux 2", Kind::Switch, Binding::Button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER), "Press a button"},
    {"Aux3", "Aux 3", Kind::Switch, Binding::Button(SDL_GAMEPAD_BUTTON_START), "Press a button"},
    {"Aux4", "Aux 4", Kind::Switch, Binding::Button(SDL_GAMEPAD_BUTTON_BACK), "Press a button"},
    {"LowRates", "Low rates", Kind::Switch, Binding::Button(SDL_GAMEPAD_BUTTON_LEFT_STICK), "Press a button"},
    {"FpvView", "FPV view", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_NORTH), "Press a button"},
    {"ControlsOverlay", "Controls on video", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_WEST), "Press a button"},
    {"Map", "Map", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_EAST), "Press a button"},
    {"TrimRollLeft", "Trim roll left", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_DPAD_LEFT), "Press a button"},
    {"TrimRollRight", "Trim roll right", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT), "Press a button"},
    {"TrimNoseUp", "Trim nose up", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_DPAD_DOWN), "Press a button"},
    {"TrimNoseDown", "Trim nose down", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_DPAD_UP), "Press a button"},
    {"TrimRudderLeft", "Trim rudder left", Kind::Action, {}, "Press a button"},
    {"TrimRudderRight", "Trim rudder right", Kind::Action, {}, "Press a button"},
    {"HandLaunch", "Hand launch", Kind::Action, Binding::Button(SDL_GAMEPAD_BUTTON_SOUTH), "Press a button"},
    {"Record", "Record video", Kind::Action, {}, "Press a button"},
}};

inline const FunctionInfo& Info(Function function) {
    return Functions[static_cast<size_t>(function)];
}

/**
 * @brief The latest controller state: buttons, sticks from -1 to 1 (down and right positive, as SDL reports them) and
 * triggers from 0 to 1.
 */
struct RawState {
    std::array<bool, SDL_GAMEPAD_BUTTON_MAX> buttons{};
    std::array<float, SDL_GAMEPAD_AXIS_MAX> axes{};
};

/**
 * @return Whether a binding can be used for a kind of function.
 */
inline bool Suits(Kind kind, const Binding& binding) {
    if (binding.type == Binding::Type::None)
        return true;
    if (binding.type == Binding::Type::Button)
        return (kind == Kind::Switch || kind == Kind::Action) && binding.index >= 0 && binding.index < SDL_GAMEPAD_BUTTON_MAX;
    if (binding.index < 0 || binding.index >= SDL_GAMEPAD_AXIS_MAX)
        return false;
    if (kind == Kind::Stick)
        return binding.IsStickAxis();
    if (binding.IsTrigger())
        return !binding.inverted; // A trigger only goes one way.
    return true;
}

/**
 * @return The axis value with the binding's direction positive, or 0 when not an axis.
 */
inline float AxisValue(const Binding& binding, const RawState& state) {
    if (binding.type != Binding::Type::Axis)
        return 0.0f;
    const float value{state.axes[static_cast<size_t>(binding.index)]};
    return binding.inverted ? -value : value;
}

/**
 * @return Whether a switch or action binding is pressed: a button, or an axis pushed past 60% its way (and let go
 * below 40%, so it doesn't flicker around the edge).
 */
inline bool Pressed(const Binding& binding, const RawState& state, bool wasPressed) {
    if (binding.type == Binding::Type::Button)
        return state.buttons[static_cast<size_t>(binding.index)];
    if (binding.type == Binding::Type::Axis)
        return AxisValue(binding, state) > (wasPressed ? 0.4f : 0.6f);
    return false;
}

/**
 * @return Whether two functions' bindings would use the same input: the same button, or the same axis unless they're
 * its two opposite directions used as buttons.
 */
inline bool Conflicts(Function a, const Binding& first, Function b, const Binding& second) {
    if (first.type == Binding::Type::None || second.type != first.type || first.index != second.index)
        return false;
    if (first.type == Binding::Type::Button)
        return true;
    const bool firstWhole{Info(a).kind == Kind::Stick || Info(a).kind == Kind::Throttle};
    const bool secondWhole{Info(b).kind == Kind::Stick || Info(b).kind == Kind::Throttle};
    return firstWhole || secondWhole || first.inverted == second.inverted;
}

/**
 * @brief Every function's binding, and whether each switch works by holding rather than toggling.
 */
struct ControlMapping {
    std::array<Binding, FunctionCount> bindings{};
    std::array<bool, FunctionCount> hold{};

    ControlMapping() {
        ResetToDefaults();
    }

    bool operator==(const ControlMapping&) const = default;

    Binding& operator[](Function function) {
        return bindings[static_cast<size_t>(function)];
    }
    const Binding& operator[](Function function) const {
        return bindings[static_cast<size_t>(function)];
    }
    bool Hold(Function function) const {
        return hold[static_cast<size_t>(function)];
    }

    void ResetToDefaults() {
        for (int i{}; i < FunctionCount; i++) {
            bindings[static_cast<size_t>(i)] = Functions[static_cast<size_t>(i)].defaults;
            hold[static_cast<size_t>(i)] = false;
        }
    }

    /**
     * @brief Mode 2 (the default): roll and pitch on the right stick, yaw on the left. Mode 1: pitch and yaw on the
     * left stick, roll on the right. The throttle stays where it is.
     */
    void SetLayout(bool mode1) {
        Assign(Function::Roll, Binding::Axis(SDL_GAMEPAD_AXIS_RIGHTX));
        Assign(Function::Yaw, Binding::Axis(SDL_GAMEPAD_AXIS_LEFTX));
        Assign(Function::Pitch, Binding::Axis(mode1 ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY, true));
    }

    /**
     * @return Which layout the sticks match: 2 or 1, or 0 for neither.
     */
    int Layout() const {
        if ((*this)[Function::Roll] != Binding::Axis(SDL_GAMEPAD_AXIS_RIGHTX) || (*this)[Function::Yaw] != Binding::Axis(SDL_GAMEPAD_AXIS_LEFTX))
            return 0;
        if ((*this)[Function::Pitch] == Binding::Axis(SDL_GAMEPAD_AXIS_RIGHTY, true))
            return 2;
        if ((*this)[Function::Pitch] == Binding::Axis(SDL_GAMEPAD_AXIS_LEFTY, true))
            return 1;
        return 0;
    }

    /**
     * @brief Gives a function a binding, taking it away from any other function that used the same input.
     * @return The function that lost it, if one did.
     */
    std::optional<Function> Assign(Function function, Binding binding) {
        std::optional<Function> taken;
        if (!Suits(Info(function).kind, binding))
            return taken;
        for (int i{}; i < FunctionCount; i++) {
            const auto other{static_cast<Function>(i)};
            if (other != function && Conflicts(function, binding, other, (*this)[other])) {
                (*this)[other] = {};
                taken = other;
            }
        }
        (*this)[function] = binding;
        return taken;
    }

    /**
     * @brief Replaces bindings read from a file that don't suit their function, or clash, with nothing.
     */
    void Validate() {
        for (int i{}; i < FunctionCount; i++) {
            const auto function{static_cast<Function>(i)};
            if (!Suits(Info(function).kind, (*this)[function]))
                (*this)[function] = {};
            if (Info(function).kind != Kind::Switch || function == Function::Arm)
                hold[static_cast<size_t>(i)] = false; // Arm always toggles.
            for (int j{}; j < i; j++)
                if (Conflicts(static_cast<Function>(j), (*this)[static_cast<Function>(j)], function, (*this)[function]))
                    (*this)[function] = {};
        }
    }
};

/**
 * @brief Waits for the user to press a button or move a stick, to assign it to a function. Inputs already held or
 * moved when it starts are ignored until they're let go.
 */
class Listener {
  public:
    void Start(Function function, const RawState& now) {
        listening = function;
        baseline = now;
    }
    void Stop() {
        listening.reset();
    }
    std::optional<Function> Listening() const {
        return listening;
    }

    std::optional<Binding> Poll(const RawState& now) {
        if (!listening)
            return std::nullopt;
        const Kind kind{Info(*listening).kind};
        std::optional<Binding> found;
        if (kind == Kind::Switch || kind == Kind::Action) {
            for (int i{}; i < SDL_GAMEPAD_BUTTON_MAX && !found; i++)
                if (now.buttons[static_cast<size_t>(i)] && !baseline.buttons[static_cast<size_t>(i)])
                    found = Binding::Button(static_cast<SDL_GamepadButton>(i));
        }
        // Otherwise the axis moved furthest from rest, past 60%.
        float furthest{0.6f};
        for (int i{}; i < SDL_GAMEPAD_AXIS_MAX && !(found && found->type == Binding::Type::Button); i++) {
            const Binding axis{Binding::Axis(static_cast<SDL_GamepadAxis>(i))};
            if (kind == Kind::Stick && !axis.IsStickAxis())
                continue;
            const float value{now.axes[static_cast<size_t>(i)]};
            if (std::abs(value) > furthest && std::abs(baseline.axes[static_cast<size_t>(i)]) < 0.3f && !(axis.IsTrigger() && value < 0)) {
                furthest = std::abs(value);
                found = Binding::Axis(static_cast<SDL_GamepadAxis>(i), value < 0);
            }
        }
        // Inputs let go since the start count from now on.
        for (size_t i{}; i < baseline.buttons.size(); i++)
            if (!now.buttons[i])
                baseline.buttons[i] = false;
        for (size_t i{}; i < baseline.axes.size(); i++)
            if (std::abs(now.axes[i]) < 0.3f)
                baseline.axes[i] = now.axes[i];
        if (found)
            listening.reset();
        return found;
    }

  private:
    std::optional<Function> listening;
    RawState baseline;
};

/**
 * @brief Button names in the style of the controller: PlayStation, Xbox (on Windows) or Steam Deck (elsewhere).
 */
inline std::string ButtonName(int button, SDL_GamepadType type) {
    const bool playStation{type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5};
#ifdef _WIN32
    const bool xbox{!playStation};
#else
    const bool xbox{false};
#endif
    switch (button) {
        case SDL_GAMEPAD_BUTTON_SOUTH:
        case SDL_GAMEPAD_BUTTON_EAST:
        case SDL_GAMEPAD_BUTTON_WEST:
        case SDL_GAMEPAD_BUTTON_NORTH:
            switch (SDL_GetGamepadButtonLabelForType(type, static_cast<SDL_GamepadButton>(button))) {
                case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
                case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
                case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
                case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
                case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
                case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
                case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
                case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
                default: break;
            }
            return button == SDL_GAMEPAD_BUTTON_SOUTH ? "A" : button == SDL_GAMEPAD_BUTTON_EAST ? "B" : button == SDL_GAMEPAD_BUTTON_WEST ? "X" : "Y";
        case SDL_GAMEPAD_BUTTON_BACK: return playStation ? "Share" : "View";
        case SDL_GAMEPAD_BUTTON_GUIDE: return playStation ? "PS" : xbox ? "Guide" : "Steam";
        case SDL_GAMEPAD_BUTTON_START: return playStation ? "Options" : "Menu";
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return xbox ? "LS" : "L3";
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return xbox ? "RS" : "R3";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return xbox ? "LB" : "L1";
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return xbox ? "RB" : "R1";
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad up";
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad down";
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad left";
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad right";
        case SDL_GAMEPAD_BUTTON_MISC1: return playStation ? "Mic" : xbox ? "Share" : "...";
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return xbox ? "P1" : "R4";
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return xbox ? "P3" : "L4";
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return xbox ? "P2" : "R5";
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return xbox ? "P4" : "L5";
        case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad";
        default: return "Button " + std::to_string(button);
    }
}

inline std::string TriggerName(int axis, SDL_GamepadType type) {
    const bool playStation{type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5};
#ifdef _WIN32
    const bool xbox{!playStation};
#else
    const bool xbox{false};
#endif
    if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
        return xbox ? "LT" : "L2";
    return xbox ? "RT" : "R2";
}

/**
 * @return What a binding is called, for a kind of function. Short names fit in a button label, like "Map (B)".
 */
inline std::string InputName(const Binding& binding, Kind kind, SDL_GamepadType type, bool shortName = false) {
    if (binding.type == Binding::Type::None)
        return shortName ? "" : "Not set";
    if (binding.type == Binding::Type::Button)
        return ButtonName(binding.index, type);
    if (binding.IsTrigger())
        return shortName ? TriggerName(binding.index, type) : TriggerName(binding.index, type) + " trigger";
    const bool left{binding.index == SDL_GAMEPAD_AXIS_LEFTX || binding.index == SDL_GAMEPAD_AXIS_LEFTY};
    const bool vertical{binding.index == SDL_GAMEPAD_AXIS_LEFTY || binding.index == SDL_GAMEPAD_AXIS_RIGHTY};
    const std::string stick{shortName ? (left ? "LS" : "RS") : (left ? "Left stick" : "Right stick")};
    if (kind == Kind::Stick) {
        // Right and up are the natural directions; the other way round is reversed.
        const bool reversed{vertical ? !binding.inverted : binding.inverted};
        return stick + (vertical ? " up/down" : " left/right") + (reversed && !shortName ? " (reversed)" : "");
    }
    const char* direction{vertical ? (binding.inverted ? " up" : " down") : (binding.inverted ? " left" : " right")};
    return stick + direction;
}

} // namespace mapping
