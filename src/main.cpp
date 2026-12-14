/* SPDX-License-Identifier: MPL-2.0
 * Copyright © Mark Collins
 */
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <ctime>
#include <filesystem>
#include <numbers>
#include <functional>
#include <mutex>
#include <condition_variable>
#include <thread>

#include <SDL3/SDL.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_main.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>
#include <imgui.h>

#include "common/scope.h"
#include "common/thread_name.h"

#include "crsf/crsf.h"
#include "crsf/parameter.h"
#include "serial/serial.h"
#include "plane_tracker.h"
#include "ui/theme.h"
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

// Button names in hints, as printed on the controller each platform is usually used with.
#ifdef _WIN32
#define ArmButton "LB"
#define ThrottleTrigger "RT"
#else
#define ArmButton "L1"
#define ThrottleTrigger "R2"
#endif

/**
 * @brief Reads the Steam Deck's controls and turns them into RC channels. Update() runs every frame whatever is on
 * screen, so the plane gets its controls in every view; DrawUi() only draws them.
 */
class Controls {
  private:
    SDL_Gamepad* gamepad{};
    SDL_JoystickID joystickId{};
    struct ButtonState {
        bool pressed{}; //!< Whether the button is currently pressed, this is necessary to track releases for toggling.
        bool toggled{}; //!< Turns true when the button is pressed and false when it is pressed again.
    };
    std::array<ButtonState, SDL_GAMEPAD_BUTTON_MAX> buttonStates{};
    bool showJoystickData{}; //!< Whether to show the joystick input data.
    std::optional<crsf::RcChannelsData> channels{}; //!< The channels from the latest Update(), empty without a gamepad.
    bool fpvTogglePressed{}; //!< Set when the FPV view button (Y) is pressed, cleared by TakeFpvTogglePress().
    bool overlayTogglePressed{}; //!< Set when the controls overlay button (X) is pressed, cleared by TakeOverlayTogglePress().

  public:
    static constexpr u16 CrsfChannelMin{172 + 5}, CrsfChannelMid{992}, CrsfChannelMax{1811 - 5}, CrsfChannelDiff{CrsfChannelMax - CrsfChannelMin};

    /**
     * @brief Clears every toggle, which also disarms the throttle. Done whenever a link starts or stops.
     */
    void ResetToggles() {
        for (ButtonState& state : buttonStates)
            state.toggled = false;
    }

    bool HasGamepad() const {
        return gamepad != nullptr;
    }

    bool Armed() const {
        return buttonStates[SDL_GAMEPAD_BUTTON_LEFT_SHOULDER].toggled;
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
     * @return If the controls overlay button (X) was pressed since the last call.
     */
    bool TakeOverlayTogglePress() {
        bool pressed{overlayTogglePressed};
        overlayTogglePressed = false;
        return pressed;
    }

    /**
     * @brief Reads the gamepad and computes the channels.
     */
    const std::optional<crsf::RcChannelsData>& Update() {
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
                    buttonStates = {};
                } else {
                    fmt::print("Failed to open gamepad: {}\n", SDL_GetError());
                }
            }
        }

        channels.reset();
        if (!gamepad)
            return channels;

        bool fpvButtonWasPressed{buttonStates[SDL_GAMEPAD_BUTTON_NORTH].pressed};
        bool overlayButtonWasPressed{buttonStates[SDL_GAMEPAD_BUTTON_WEST].pressed};
        for (size_t i{}; i < buttonStates.size(); i++) {
            bool pressed{static_cast<bool>(SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(i)))};
            ButtonState& buttonState{buttonStates[i]};
            if (pressed && !buttonState.pressed) {
                buttonState.pressed = true;
                buttonState.toggled = !buttonState.toggled;
            } else if (!pressed && buttonState.pressed) {
                buttonState.pressed = false;
            }
        }
        if (buttonStates[SDL_GAMEPAD_BUTTON_NORTH].pressed && !fpvButtonWasPressed)
            fpvTogglePressed = true;
        if (buttonStates[SDL_GAMEPAD_BUTTON_WEST].pressed && !overlayButtonWasPressed)
            overlayTogglePressed = true;

        constexpr u16 StickDeadzone{2000}, TriggerDeadzone{100};

        auto getAxisValue{[&](SDL_GamepadAxis axis, bool invert = false) -> u16 {
            i16 inputValue{SDL_GetGamepadAxis(gamepad, axis)};
            if (invert) {
                if (inputValue == INT16_MIN)
                    inputValue = INT16_MAX;
                else
                    inputValue *= -1;
            }
            if (abs(inputValue) < StickDeadzone)
                return CrsfChannelMid;

            // Shift the input value from -32768 to 32767 (signed 16-bit) to 0 to 65535 (unsigned 16-bit)
            u32 unsignedValue{static_cast<u32>(inputValue) + (INT16_MAX + 1)};

            // Scale the shifted value to the CRSF range
            u32 crsfValue{((unsignedValue * CrsfChannelDiff) / UINT16_MAX) + CrsfChannelMin};

            return static_cast<uint16_t>(crsfValue);
        }};

        /* Airplane throttle (patched): the right trigger alone drives the throttle, so releasing it is
         * motor off rather than the stock behaviour of resting at half throttle. The throttle is also
         * held at minimum unless it has been armed by toggling the left shoulder button (L1).
         */
        auto getSingleTriggerValue{[&](SDL_GamepadAxis axis) -> u16 {
            i32 inputValue{SDL_GetGamepadAxis(gamepad, axis)};
            if (inputValue < TriggerDeadzone)
                inputValue = 0;
            u32 crsfValue{((static_cast<u32>(inputValue) * CrsfChannelDiff) / INT16_MAX) + CrsfChannelMin};
            return static_cast<u16>(std::min<u32>(crsfValue, CrsfChannelMax));
        }};

        auto getButtonToggle{[&](int button) -> u16 {
            return buttonStates[button].toggled ? CrsfChannelMid : CrsfChannelMin;
        }};

        crsf::RcChannelsData crsfChannels{};
        crsfChannels.set(0, getAxisValue(SDL_GAMEPAD_AXIS_RIGHTX));
        crsfChannels.set(1, getAxisValue(SDL_GAMEPAD_AXIS_RIGHTY, true));
        crsfChannels.set(2, Armed() ? getSingleTriggerValue(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) : CrsfChannelMin);
        crsfChannels.set(3, getAxisValue(SDL_GAMEPAD_AXIS_LEFTX));
        crsfChannels.set(4, getButtonToggle(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
        crsfChannels.set(5, getButtonToggle(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
        crsfChannels.set(6, getButtonToggle(SDL_GAMEPAD_BUTTON_START));
        crsfChannels.set(7, getButtonToggle(SDL_GAMEPAD_BUTTON_BACK));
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
    void DrawUi() {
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
                const char* hint{armed ? ThrottleTrigger " controls the motor  ·  " ArmButton " to disarm" : "Motor held off  ·  press " ArmButton " to arm"};
                const ImVec2 hintSize{ImGui::CalcTextSize(hint)};
                draw->AddText(ImVec2(topLeft.x + width - hintSize.x - 14 * scale, topLeft.y + (height - hintSize.y) / 2), U32(TextDim), hint);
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
                for (int i{}; i < static_cast<int>(buttonStates.size()); i++)
                    if (buttonStates[i].pressed || buttonStates[i].toggled)
                        pressed += fmt::format("{}{}{}  ", i, buttonStates[i].pressed ? " down" : "", buttonStates[i].toggled ? " on" : "");
                ui::Hint("Buttons: %s", pressed.empty() ? "none" : pressed.c_str());
            }
        } else {
            ui::IconText(ICON_WARNING, Amber, "No controller connected");
            ui::Hint("Plug in or pair a controller. Its sticks and buttons show up here, so you can check them before flying.");
        }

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
    std::chrono::steady_clock::time_point linkStatisticsTime{}, batteryTime{}, gpsTime{}, flightModeTime{}; //!< When each kind of telemetry last arrived.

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
    bool requestStop{}; //!< If any of the threads have requested a stop, this happens when they can no longer continue due to an error or the serial port being closed.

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
        std::optional<float> batteryVoltage;
        std::optional<crsf::GpsData> gps; //!< The latest GPS report however old it is, so the last position is kept.
        std::chrono::steady_clock::time_point gpsTime{}; //!< When the GPS report arrived.
        std::optional<std::string> flightMode;
        std::optional<std::string> moduleName; //!< The TX module's name, such as "RadioMaster Ranger Nano".
        std::optional<std::string> rfMode; //!< The radio's packet rate, such as "LORA 150Hz".
        std::optional<int> txPowerMw;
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
        if (linkStatistics && now - linkStatisticsTime < MaxAge)
            hud.linkQuality = linkStatistics->uplinkLinkQuality;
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
static std::string FormatWallTime(std::time_t time) {
    std::tm* local{std::localtime(&time)};
    if (!local)
        return "unknown time";
    char buffer[64]{};
    std::strftime(buffer, sizeof(buffer), "%b %d, %I:%M %p", local);
    return buffer;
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
static void DrawFpvNavigation(const nav::PlaneTracker& tracker, const std::optional<std::string>& flightMode, const ImGuiViewport* viewport, ImGuiWindowFlags flags) {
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
            else
                ui::IconText(ICON_RULER_VERTICAL, TextDim, "%.0f ft", heightFeet);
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
                ImGui::TextColored(TextDim, "%s - location in the panel (Y)", nav::FormatAgo(tracker.LastFixAge()).c_str());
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

#ifdef _WIN32
// Let SDL pick Direct3D on Windows: not every Windows PC has Vulkan drivers, and a Vulkan window fails to open without them.
constexpr SDL_WindowFlags GraphicsWindowFlag{0};
#else
constexpr SDL_WindowFlags GraphicsWindowFlag{SDL_WINDOW_VULKAN};
#endif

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
    bool showControlsOverlay{true}; //!< Whether the FPV view shows the sticks and switches over the video (X toggles).
    bool showQrCode{}; //!< Whether the panel shows a QR code of the plane's location for a phone to scan.

    std::filesystem::path trackerSavePath;
    if (char* prefPath{SDL_GetPrefPath("DeckTX", "DeckTX")}) {
        trackerSavePath = std::filesystem::path{prefPath} / "last_plane_location.txt";
        SDL_free(prefPath);
    }
    nav::PlaneTracker tracker{trackerSavePath};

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

        // The controls are read and sent every frame, whatever is on screen.
        controls.Update();
        if (manager)
            manager->SetChannels(controls.Channels());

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

        // Telemetry from the plane, tracked every frame so home and the last known location stay current.
        std::optional<ElrsManager::HudData> hud;
        if (manager)
            hud = manager->GetHudData();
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

        if (controls.TakeFpvTogglePress())
            fpvView = !fpvView;
        if (controls.TakeOverlayTogglePress() && fpvView)
            showControlsOverlay = !showControlsOverlay;
        if (fpvView)
            video.OpenAnyIfNeeded();
        video.Update();

        // While a link is live, the gamepad flies the plane only: it can't move UI focus or press buttons such as
        // Disconnect by accident. The touchscreen still works for the UI.
        if (manager)
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* viewport{ImGui::GetMainViewport()};

        if (fpvView) {
            /* FPV view: the video fills the screen, with see-through status panels in the corners. */
            const float margin{16 * uiScale};
            ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + margin, viewport->WorkPos.y + margin));
            ImGui::SetNextWindowBgAlpha(0.62f);
            if (ImGui::Begin("FPV Status", nullptr, OverlayFlags | ImGuiWindowFlags_NoNav)) {
                ImGui::PushFont(ui::fonts.hud);
                if (!controls.HasGamepad())
                    ui::IconText(ICON_GAMEPAD, ui::color::Red, "NO CONTROLLER");
                else if (controls.Armed())
                    ui::IconText(ICON_LOCK_OPEN, ui::color::Red, "ARMED  %d%%", static_cast<int>(controls.Throttle() * 100.0f + 0.5f));
                else
                    ui::IconText(ICON_LOCK, ui::color::Green, "SAFE");

                if (hud) {
                    ImGui::TextColored(ui::color::TextDim, ICON_SIGNAL);
                    ImGui::SameLine();
                    if (hud->linkQuality)
                        ImGui::TextColored(*hud->linkQuality >= 70 ? ui::color::Green : ui::color::Red, "%d%%", static_cast<int>(*hud->linkQuality));
                    else
                        ImGui::TextColored(ui::color::Amber, "no data");
                    if (hud->batteryVoltage) {
                        ImGui::SameLine(0, 22 * uiScale);
                        ui::IconText(ICON_BATTERY_HALF, ui::color::TextDim, "%.1f V", *hud->batteryVoltage);
                    }
                    ImGui::PopFont();
                } else {
                    ui::IconText(ICON_WARNING, ui::color::Red, "NOT CONNECTED");
                    ImGui::PopFont();
                    ImGui::TextColored(ui::color::TextDim, "The plane gets no controls");
                }
                if (!controls.Armed() && controls.HasGamepad())
                    ImGui::TextColored(ui::color::TextDim, "Press " ArmButton " to arm");
            }
            ImGui::End();

            DrawFpvNavigation(tracker, flightMode, viewport, OverlayFlags);

            if (showControlsOverlay)
                controls.DrawFpvOverlay(viewport);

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
                if (ImGui::Button(showControlsOverlay ? ICON_EYE_SLASH "  Hide controls (X)" : ICON_EYE "  Show controls (X)"))
                    showControlsOverlay = !showControlsOverlay;
                ImGui::SameLine();
                if (ui::PrimaryButton(ICON_XMARK "  Exit FPV (Y)"))
                    fpvView = false;
            }
            ImGui::End();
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
                if (flightMode) {
                    nav::FlightModeName mode{nav::DescribeFlightMode(*flightMode)};
                    ImGui::SameLine(0, 8 * uiScale);
                    ui::Pill(mode.name.c_str(), FlightModeColor(mode.kind), mode.kind == nav::ModeKind::Danger);
                }

                // Right side: version, FPV and Exit.
                const std::string versionText{UpdateSummary(updater)};
                const ImGuiStyle& style{ImGui::GetStyle()};
                ImGui::PushFont(ui::fonts.bold);
                const float fpvWidth{ImGui::CalcTextSize(ICON_VIDEO "  FPV view (Y)").x + style.FramePadding.x * 2};
                const float exitWidth{fullscreen ? ImGui::CalcTextSize(ICON_POWER_OFF "  Exit").x + style.FramePadding.x * 2 + style.ItemSpacing.x : 0.0f};
                ImGui::PopFont();
                const float versionWidth{ImGui::CalcTextSize(versionText.c_str()).x + 16 * uiScale};
                const float rightStart{ImGui::GetWindowContentRegionMax().x - fpvWidth - exitWidth - versionWidth};
                if (rightStart > ImGui::GetCursorPosX() + 40 * uiScale) {
                    ImGui::SameLine(rightStart);
                    ImGui::AlignTextToFramePadding();
                    const auto updateState{updater.GetStatus().state};
                    const bool updateWaiting{updateState == update::Updater::State::Available || updateState == update::Updater::State::Installed};
                    ImGui::TextColored(updateWaiting ? Accent : TextDim, "%s", versionText.c_str());
                    ImGui::SameLine();
                } else {
                    ImGui::SameLine();
                }
                if (ui::PrimaryButton(ICON_VIDEO "  FPV view (Y)"))
                    fpvView = true;
                if (fullscreen) {
                    ImGui::SameLine();
                    if (ImGui::Button(ICON_POWER_OFF "  Exit"))
                        running = false;
                }
                ImGui::Dummy(ImVec2(0, 4 * uiScale));
            }

            /* Cards. */
            auto drawTransmitterCard{[&]() {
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
                    if (ui::PrimaryButton(ICON_PLAY "  Start FPV view (Y)"))
                        fpvView = true;
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ui::Checkbox("Controls on video (X)", &showControlsOverlay);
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
            DrawUpdateCard(updater, manager.has_value(), installRequested, restartForUpdate);
            controls.DrawUi();
            // When the plane may need finding (GPS lost, or a location saved before), its location comes first.
            const bool gpsFirst{tracker.GetLastKnown() && !tracker.HasLiveFix()};
            if (!twoColumns) {
                if (gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawTransmitterCard();
                if (!gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawVideoCard();
            }
            ImGui::EndChild();
            if (twoColumns) {
                ImGui::SameLine(0, gutter);
                ImGui::BeginChild("right column", ImVec2(0, available.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
                if (gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawTransmitterCard();
                if (!gpsFirst)
                    DrawPlaneGps(tracker, flightMode, manager.has_value(), showQrCode);
                drawVideoCard();
                ImGui::EndChild();
            }
        }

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
    tracker.Save();
    video.Shutdown();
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
