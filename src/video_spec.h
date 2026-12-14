/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <cstdlib>
#include <optional>
#include <span>
#include <tuple>

#include <SDL3/SDL_camera.h>

/**
 * @brief Frames per second of a camera mode, or 0 if the device didn't say.
 */
inline double VideoSpecFps(const SDL_CameraSpec& spec) {
    return spec.framerate_denominator > 0 ? static_cast<double>(spec.framerate_numerator) / spec.framerate_denominator : 0.0;
}

/**
 * @brief Picks the camera mode to use for FPV video.
 * @details Smooth video matters most when flying, so modes of at least 25 fps win, then the resolution closest to analog
 * FPV video (720x480), then the higher frame rate. Without this, SDL picks the largest mode, which on USB 2.0 capture
 * cards is often 1080p at only 5 fps.
 */
inline std::optional<SDL_CameraSpec> ChooseVideoSpec(std::span<const SDL_CameraSpec> specs) {
    auto rank{[](const SDL_CameraSpec& spec) {
        bool smooth{VideoSpecFps(spec) >= 24.5};
        long long areaDifference{std::llabs(static_cast<long long>(spec.width) * spec.height - 720LL * 480LL)};
        return std::tuple{smooth ? 0 : 1, areaDifference, -VideoSpecFps(spec)};
    }};

    std::optional<SDL_CameraSpec> best{};
    for (const SDL_CameraSpec& spec : specs) {
        if (spec.format == SDL_PIXELFORMAT_UNKNOWN || spec.width <= 0 || spec.height <= 0)
            continue;
        if (!best || rank(spec) < rank(*best))
            best = spec;
    }
    return best;
}
