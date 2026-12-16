/* SPDX-License-Identifier: GPL-3.0-or-later
 * Drag-to-scroll for the touchscreen. ImGui scrolls with a mouse wheel or the scroll bar only, but on the Steam
 * Deck's screen a finger dragged up or down should move the page, like on a phone. A drag that starts on a button or
 * a slider becomes a scroll once it has gone far enough up or down: the button isn't pressed, and a slider goes back
 * to where it was. A quick flick keeps the page moving for a moment. A mouse can drag the page too, but only from a
 * blank spot, so it never gets in the way of the controls.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

namespace ui {

class TouchScroll {
  public:
    static constexpr float StartDistance{14.0f}; //!< How far a finger moves, up or down, before it scrolls (unscaled pixels).
    static constexpr float StopSpeed{25.0f}; //!< A flick slower than this (pixels a second) just stops.
    static constexpr float Friction{4.0f}; //!< How quickly a flick slows down.

    /**
     * @brief Call once a frame, after every window is drawn and before ImGui::Render().
     */
    void Update(float scale) {
        ImGuiContext& g{*GImGui};
        ImGuiIO& io{g.IO};
        const float dt{std::max(io.DeltaTime, 1e-4f)};
        cancelled = 0;

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            velocity = 0.0f;
            dragging = false;
            touch = io.MouseSource == ImGuiMouseSource_TouchScreen;
            target = ScrollableAt(g.HoveredWindow);
            if (target && !touch && g.HoveredId != 0)
                target = nullptr; // The mouse only drags the page from a blank spot.
            pressAt = io.MousePos;
        }

        if (io.MouseDown[ImGuiMouseButton_Left]) {
            if (!target || !Alive(target))
                return;
            const ImVec2 moved{io.MousePos.x - pressAt.x, io.MousePos.y - pressAt.y};
            if (!dragging && std::abs(moved.y) >= StartDistance * scale && std::abs(moved.y) > std::abs(moved.x)) {
                dragging = true;
                if (g.ActiveId != 0 && g.ActiveId != target->MoveId) {
                    cancelled = g.ActiveId; // A button under the finger isn't pressed after all; a slider goes back.
                    ImGui::ClearActiveID();
                }
            }
            if (dragging) {
                ScrollBy(-io.MouseDelta.y);
                const float speed{-io.MouseDelta.y / dt};
                velocity = io.MouseDelta.y == 0.0f ? velocity * 0.5f : velocity * 0.6f + speed * 0.4f;
                lastName = target->Name;
            }
            return;
        }

        // Let go: a flick carries on, slowing down.
        if (dragging) {
            dragging = false;
            if (std::abs(velocity) < StopSpeed * 4.0f)
                velocity = 0.0f;
        }
        if (target && velocity != 0.0f && Alive(target)) {
            const float before{target->Scroll.y};
            ScrollBy(velocity * dt);
            velocity *= std::exp(-Friction * dt);
            const bool atEnd{(velocity < 0.0f && before <= 0.0f) || (velocity > 0.0f && before >= target->ScrollMax.y)};
            if (std::abs(velocity) < StopSpeed || atEnd)
                velocity = 0.0f;
        } else {
            velocity = 0.0f;
        }
    }

    /**
     * @return Whether a press on this item (a button or slider) was turned into a scroll on the last frame.
     */
    bool Cancelled(ImGuiID id) const {
        return id != 0 && cancelled == id;
    }

    bool Dragging() const {
        return dragging;
    }

    bool Moving() const {
        return dragging || velocity != 0.0f;
    }

    /**
     * @return The name of the last window scrolled by a drag, and its scroll now (for tests).
     */
    const std::string& LastWindow() const {
        return lastName;
    }
    float LastScroll() const {
        ImGuiWindow* window{lastName.empty() ? nullptr : ImGui::FindWindowByName(lastName.c_str())};
        return window ? window->Scroll.y : -1.0f;
    }

  private:
    static ImGuiWindow* ScrollableAt(ImGuiWindow* window) {
        for (; window; window = window->ParentWindow)
            if (window->ScrollMax.y > 0.0f)
                return window;
        return nullptr;
    }

    static bool Alive(ImGuiWindow* window) {
        ImGuiContext& g{*GImGui};
        return std::find(g.Windows.begin(), g.Windows.end(), window) != g.Windows.end() && window->Active;
    }

    void ScrollBy(float pixels) {
        if (pixels == 0.0f)
            return;
        const float to{std::clamp(target->Scroll.y + pixels, 0.0f, target->ScrollMax.y)};
        ImGui::SetScrollY(target, to);
    }

    ImGuiWindow* target{};
    ImVec2 pressAt{};
    bool touch{};
    bool dragging{};
    float velocity{}; //!< Pixels a second, positive is down the page.
    ImGuiID cancelled{};
    std::string lastName;
};

inline TouchScroll touchScroll; //!< The one for the app.

} // namespace ui
