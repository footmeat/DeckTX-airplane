/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "player.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <numbers>

#include <fmt/format.h>

namespace audio {

Player::Player() {
    (void)VoiceSamples(Voice::Armed); // Unpacks the clips now, rather than in the sound thread at the first alert.
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        error = fmt::format("No sound: {}", SDL_GetError());
        fmt::print("{}\n", error);
        return;
    }
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 1;
    spec.freq = VoiceSampleRate;
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Player::Callback, this);
    if (!stream) {
        error = fmt::format("No sound: {}", SDL_GetError());
        fmt::print("{}\n", error);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return;
    }
    SDL_ResumeAudioStreamDevice(stream);
    fmt::print("Sound output: {}\n", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "unknown");
}

Player::~Player() {
    Shutdown();
}

void Player::Shutdown() {
    if (stream) {
        SDL_DestroyAudioStream(stream); // Stops the callback before the members it uses go.
        stream = nullptr;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void Player::AddLog(std::string entry) {
    if (log.size() >= 64)
        log.erase(log.begin());
    log.push_back(std::move(entry));
}

void Player::Say(Voice voice, bool urgent) {
    std::scoped_lock lock{mutex};
    AddLog(fmt::format("SAY {}", VoiceText(voice)));
    if (current == static_cast<int>(voice) && position < VoiceSamples(voice).size() / 2)
        return; // It's being said right now.
    if (std::ranges::find(queue, voice) != queue.end())
        return;
    if (urgent)
        queue.push_front(voice);
    else
        queue.push_back(voice);
    while (queue.size() > 4)
        queue.pop_back(); // An old non-urgent message is worth less than staying current.
}

void Player::Play(alerts::Tone tone) {
    using alerts::Tone;
    std::scoped_lock lock{mutex};
    auto ms{[](int milliseconds) { return VoiceSampleRate * milliseconds / 1000; }};
    auto add{[&](float frequency, int lengthMs, int delayMs, float amplitude) {
        tones.push_back({frequency, 0.0f, ms(lengthMs), ms(delayMs), ms(lengthMs), amplitude});
    }};
    if (tones.size() > 8)
        tones.erase(tones.begin()); // Holding a trim button: keep up rather than fall behind.
    switch (tone) {
        case Tone::TrimUp:
            add(1480.0f, 35, 0, 0.32f);
            break;
        case Tone::TrimDown:
            add(1100.0f, 35, 0, 0.32f);
            break;
        case Tone::TrimCenter:
            add(1760.0f, 60, 0, 0.38f);
            add(1760.0f, 60, 110, 0.38f);
            break;
        case Tone::TrimEnd:
            add(520.0f, 140, 0, 0.35f);
            break;
        case Tone::Count:
            add(1000.0f, 120, 0, 0.4f);
            break;
        case Tone::Go:
            add(1500.0f, 320, 0, 0.45f);
            break;
        case Tone::Refused:
            add(330.0f, 120, 0, 0.4f);
            add(260.0f, 160, 150, 0.4f);
            break;
        case Tone::None:
            return;
    }
    AddLog(fmt::format("TONE {}", static_cast<int>(tone)));
}

void Player::SetVolume(int percent) {
    std::scoped_lock lock{mutex};
    volume = std::clamp(percent, 0, 100) / 100.0f;
}

std::vector<std::string> Player::TakeLog() {
    std::scoped_lock lock{mutex};
    std::vector<std::string> taken;
    taken.swap(log);
    return taken;
}

void Player::Mix(int16_t* out, int count) {
    std::scoped_lock lock{mutex};
    for (int i{}; i < count; i++) {
        float sample{};

        // Speech.
        if (current < 0 && gapSamples > 0) {
            gapSamples--;
        } else if (current < 0 && !queue.empty()) {
            current = static_cast<int>(queue.front());
            queue.pop_front();
            position = 0;
        }
        if (current >= 0) {
            const auto clip{VoiceSamples(static_cast<Voice>(current))};
            if (position < clip.size()) {
                sample += static_cast<float>(clip[position++]) / 32768.0f;
            } else {
                current = -1;
                gapSamples = VoiceSampleRate / 12;
            }
        }

        // Beeps, with a short fade at each end so they don't click.
        for (ToneVoice& tone : tones) {
            if (tone.delay > 0) {
                tone.delay--;
                continue;
            }
            if (tone.samplesLeft <= 0)
                continue;
            const int done{tone.length - tone.samplesLeft};
            const int fade{std::max(1, VoiceSampleRate / 400)};
            const float envelope{std::min({1.0f, static_cast<float>(done) / fade, static_cast<float>(tone.samplesLeft) / fade})};
            sample += std::sin(tone.phase) * tone.amplitude * envelope;
            tone.phase += 2.0f * std::numbers::pi_v<float> * tone.frequency / VoiceSampleRate;
            if (tone.phase > 2.0f * std::numbers::pi_v<float>)
                tone.phase -= 2.0f * std::numbers::pi_v<float>;
            tone.samplesLeft--;
        }

        out[i] = static_cast<int16_t>(std::clamp(sample * volume, -1.0f, 1.0f) * 32767.0f);
    }
    std::erase_if(tones, [](const ToneVoice& tone) { return tone.delay <= 0 && tone.samplesLeft <= 0; });
}

void Player::Callback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int /*totalAmount*/) {
    auto* player{static_cast<Player*>(userdata)};
    int16_t buffer[1024];
    int samples{additionalAmount / static_cast<int>(sizeof(int16_t))};
    while (samples > 0) {
        const int count{std::min(samples, static_cast<int>(std::size(buffer)))};
        player->Mix(buffer, count);
        SDL_PutAudioStreamData(stream, buffer, count * static_cast<int>(sizeof(int16_t)));
        samples -= count;
    }
}

} // namespace audio
