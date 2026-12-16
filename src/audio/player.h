/* SPDX-License-Identifier: GPL-3.0-or-later
 * Plays DeckTX's spoken alerts and beeps through the default sound output (the Steam Deck's speakers or headphones).
 * Speech plays one clip at a time from a short queue, urgent clips first; beeps are mixed over it so a trim click
 * never waits behind a sentence.
 */
#pragma once

#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "../alerts.h"
#include "voice_clips.h"

struct SDL_AudioStream;

namespace audio {

class Player {
  public:
    Player();
    ~Player();

    /**
     * @brief Closes the sound output. Must happen before SDL_Quit(), which frees the stream itself.
     */
    void Shutdown();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /**
     * @return Whether sound could be started; without it, alerts are silent.
     */
    bool Available() const {
        return stream != nullptr;
    }

    const std::string& Error() const {
        return error;
    }

    /**
     * @brief Queues a spoken alert. The same clip isn't queued twice; an urgent one goes to the front.
     */
    void Say(Voice voice, bool urgent = false);

    /**
     * @brief Plays a beep over any speech.
     */
    void Play(alerts::Tone tone);

    /**
     * @param percent 0 to 100.
     */
    void SetVolume(int percent);

    /**
     * @return What was said or beeped since the last call, oldest first, for logs and tests.
     */
    std::vector<std::string> TakeLog();

  private:
    struct ToneVoice {
        float frequency, phase;
        int samplesLeft, delay; //!< Samples still to play, and to wait before starting.
        int length;
        float amplitude;
    };

    static void Callback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount);
    void Mix(int16_t* out, int count);
    void AddLog(std::string entry);

    SDL_AudioStream* stream{};
    std::string error;
    std::mutex mutex;
    std::deque<Voice> queue;
    int current{-1}; //!< The clip playing, or -1.
    size_t position{};
    int gapSamples{}; //!< A short pause between clips.
    std::vector<ToneVoice> tones;
    float volume{0.8f};
    std::vector<std::string> log;
};

} // namespace audio
