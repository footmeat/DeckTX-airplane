/* SPDX-License-Identifier: GPL-3.0-or-later
 * Records the FPV video to an MP4 file (H.264), like the DVR in FPV goggles. Frames are converted on the caller's
 * thread, which is quick, and encoded on a thread of their own so the controls never wait for it. If the encoder
 * falls behind, frames are dropped rather than queued. The file is written in fragments, so a recording cut short by
 * a crash or a flat battery still plays up to that point. Stopping doesn't wait for the file to be finished either:
 * that happens on the encoder's thread too, so the controls keep going out while a slow card catches up.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct SDL_Surface;

namespace video {

class Recorder {
  public:
    static constexpr int BitsPerSecond{3'000'000};
    static constexpr uint64_t MinFreeBytes{300ull * 1024 * 1024}; //!< Don't start, and stop, below this much free space.

    struct Status {
        bool recording{};
        bool saving{}; //!< A stopped recording's file is still being finished.
        std::filesystem::path file; //!< The file being written, or the last one.
        double seconds{}; //!< Length of video in it so far.
        uint64_t bytes{};
        int frames{}, dropped{};
        int width{}, height{};
        std::string error; //!< Why the last recording stopped early or didn't start.
    };

    Recorder();
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    /**
     * @brief Starts a new recording in a folder; the file is created with the first frame.
     * @return False with a reason in the status if it can't (no space, can't make the folder).
     */
    bool Start(const std::filesystem::path& folder);

    /**
     * @brief Stops recording; the file is finished in the background (see Status::saving). Safe to call when not
     * recording. Never waits.
     */
    void Stop();

    /**
     * @brief Waits until a stopped recording's file is finished, for up to a while. For quitting.
     */
    void WaitUntilSaved(std::chrono::milliseconds longest);

    bool Recording() const {
        return recording;
    }

    /**
     * @brief Takes a camera frame (YUY2, NV12, or anything SDL can convert), if recording.
     */
    void Submit(const SDL_Surface* frame);

    Status GetStatus();

    /**
     * @return Where recordings go: the user's Videos folder, in DeckTX.
     */
    static std::filesystem::path DefaultFolder(const std::filesystem::path& fallback);

    struct Encoder; //!< The encoder and file of the recording in progress (in recorder.cpp).

  private:
    struct Frame {
        int width{}, height{};
        std::vector<uint8_t> yuv; //!< I420: the Y plane, then U, then V.
        std::chrono::steady_clock::time_point time;
    };

    void Worker(std::stop_token stop);
    bool OpenFile(const Frame& frame);
    void CloseFile();
    bool EncodeFrame(const Frame& frame, std::optional<std::chrono::steady_clock::time_point> nextTime);

    std::atomic<bool> recording{};
    std::filesystem::path folder;

    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Frame> waiting; //!< The newest frame for the encoder; an older one not yet taken is dropped.
    bool stopRequested{};
    Status status;
    Frame spare; //!< Reused buffer, so converting doesn't allocate every frame.
    std::chrono::steady_clock::time_point lastAccepted{}; //!< When the last frame was taken (on the caller's thread).

    // Encoder state, used only on the worker thread.
    Encoder* encoder{};
    std::optional<Frame> held; //!< Each frame is written once the next one's time is known (for its duration).

    std::jthread worker;
};

} // namespace video
