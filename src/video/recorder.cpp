/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "recorder.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>

#include <fmt/format.h>

#define H264E_SVC_API 0
#define H264E_MAX_THREADS 0
#include "../third_party/minih264e.h"
#include "../third_party/minimp4.h"

namespace video {

struct Recorder::Encoder {
    std::FILE* file{};
    std::vector<uint8_t> persist, scratch;
    H264E_persist_t* h264{};
    H264E_scratch_t* h264Scratch{};
    MP4E_mux_t* mux{};
    mp4_h26x_writer_t writer{};
    int width{}, height{};
    uint64_t bytes{};
    double seconds{};
    int frames{};
    std::chrono::steady_clock::time_point lastSpaceCheck{};
    std::filesystem::path folder; //!< Where the file is, for checking the free space.
    bool failed{};
};

namespace {

int WriteToFile(int64_t offset, const void* buffer, size_t size, void* token) {
    auto* encoder{static_cast<Recorder::Encoder*>(token)};
#ifdef _WIN32
    if (_fseeki64(encoder->file, offset, SEEK_SET) != 0)
        return 1;
#else
    if (fseeko(encoder->file, static_cast<off_t>(offset), SEEK_SET) != 0)
        return 1;
#endif
    if (std::fwrite(buffer, 1, size, encoder->file) != size) {
        encoder->failed = true;
        return 1;
    }
    encoder->bytes = std::max<uint64_t>(encoder->bytes, static_cast<uint64_t>(offset) + size);
    return 0;
}

std::string TimeStamp() {
    std::time_t now{std::time(nullptr)};
    std::tm* local{std::localtime(&now)};
    char text[64]{};
    if (local)
        std::strftime(text, sizeof(text), "%Y-%m-%d %H-%M-%S", local);
    return text;
}

uint64_t FreeSpace(const std::filesystem::path& folder) {
    std::error_code error;
    const std::filesystem::space_info space{std::filesystem::space(folder, error)};
    return error ? UINT64_MAX : space.available; // When it can't be told, don't stop for it.
}

} // namespace

Recorder::Recorder()
    : worker{std::bind_front(&Recorder::Worker, this)} {}

Recorder::~Recorder() {
    Stop();
    WaitUntilSaved(std::chrono::seconds{10});
    worker.request_stop();
    wake.notify_all();
    if (worker.joinable())
        worker.join();
}

std::filesystem::path Recorder::DefaultFolder(const std::filesystem::path& fallback) {
    if (char* videos{SDL_GetUserFolder(SDL_FOLDER_VIDEOS)}) {
        std::filesystem::path path{reinterpret_cast<const char8_t*>(videos)};
        SDL_free(videos);
        if (!path.empty())
            return path / "DeckTX";
    }
#ifndef _WIN32
    // Without the desktop's list of user folders (user-dirs.dirs), the usual place.
    if (const char* home{SDL_getenv("HOME")}; home && *home)
        return std::filesystem::path{home} / "Videos" / "DeckTX";
#endif
    return fallback;
}

bool Recorder::Start(const std::filesystem::path& where) {
    Stop();
    std::error_code error;
    std::filesystem::create_directories(where, error);
    std::scoped_lock lock{mutex};
    if (error) {
        status.error = fmt::format("Can't make the recordings folder: {}", error.message());
        return false;
    }
    if (FreeSpace(where) < MinFreeBytes) {
        status.error = "Not enough free space to record";
        return false;
    }
    // If the last recording is still being finished, the worker finishes it first, then starts this one's file.
    folder = where;
    const bool saving{status.saving};
    status = {};
    status.saving = saving;
    status.recording = true;
    recording = true;
    return true;
}

void Recorder::Stop() {
    if (!recording)
        return;
    recording = false;
    std::scoped_lock lock{mutex};
    stopRequested = true;
    status.recording = false;
    status.saving = true;
    wake.notify_all();
}

void Recorder::WaitUntilSaved(std::chrono::milliseconds longest) {
    std::unique_lock lock{mutex};
    wake.wait_for(lock, longest, [&] { return !stopRequested; });
}

Recorder::Status Recorder::GetStatus() {
    std::scoped_lock lock{mutex};
    return status;
}

void Recorder::Submit(const SDL_Surface* surface) {
    if (!recording || !surface || !surface->pixels)
        return;
    // Capture cards send 25 or 30 frames a second; anything much faster is more than a recording needs.
    const auto arrived{std::chrono::steady_clock::now()};
    if (arrived - lastAccepted < std::chrono::milliseconds{15})
        return;
    lastAccepted = arrived;
    // H.264 works in 16-pixel blocks: anything over a multiple of 16 is cut off the right and bottom.
    const int width{surface->w & ~15}, height{surface->h & ~15};
    if (width < 16 || height < 16)
        return;
    Frame& frame{spare};
    frame.width = width;
    frame.height = height;
    frame.time = arrived;
    const size_t lumaSize{static_cast<size_t>(width) * height}, chromaSize{lumaSize / 4};
    frame.yuv.resize(lumaSize + 2 * chromaSize);
    uint8_t* y{frame.yuv.data()};
    uint8_t* u{y + lumaSize};
    uint8_t* v{u + chromaSize};

    if (surface->format == SDL_PIXELFORMAT_YUY2 || surface->format == SDL_PIXELFORMAT_YVYU || surface->format == SDL_PIXELFORMAT_UYVY) {
        // Packed 4:2:2, what analog capture cards send: take the luma, and average each two rows of colour.
        const bool uyvy{surface->format == SDL_PIXELFORMAT_UYVY};
        const bool swapped{surface->format == SDL_PIXELFORMAT_YVYU};
        const int lumaOffset{uyvy ? 1 : 0}, firstChroma{uyvy ? 0 : 1}, secondChroma{uyvy ? 2 : 3};
        for (int row{}; row < height; row++) {
            const uint8_t* source{static_cast<const uint8_t*>(surface->pixels) + static_cast<size_t>(row) * surface->pitch};
            uint8_t* luma{y + static_cast<size_t>(row) * width};
            for (int x{}; x < width; x++)
                luma[x] = source[x * 2 + lumaOffset];
            if (row % 2 == 0) {
                const uint8_t* next{row + 1 < surface->h ? source + surface->pitch : source};
                uint8_t* uRow{u + static_cast<size_t>(row / 2) * (width / 2)};
                uint8_t* vRow{v + static_cast<size_t>(row / 2) * (width / 2)};
                for (int x{}; x < width / 2; x++) {
                    const uint8_t first{static_cast<uint8_t>((source[x * 4 + firstChroma] + next[x * 4 + firstChroma] + 1) / 2)};
                    const uint8_t second{static_cast<uint8_t>((source[x * 4 + secondChroma] + next[x * 4 + secondChroma] + 1) / 2)};
                    uRow[x] = swapped ? second : first;
                    vRow[x] = swapped ? first : second;
                }
            }
        }
    } else {
        // Anything else: let SDL convert the whole frame to I420, then crop it.
        const int fullWidth{surface->w & ~1}, fullHeight{surface->h & ~1};
        std::vector<uint8_t> full(static_cast<size_t>(fullWidth) * fullHeight * 3 / 2);
        if (SDL_ConvertPixels(fullWidth, fullHeight, surface->format, surface->pixels, surface->pitch, SDL_PIXELFORMAT_IYUV, full.data(), fullWidth) != 0)
            return;
        const uint8_t* fullU{full.data() + static_cast<size_t>(fullWidth) * fullHeight};
        const uint8_t* fullV{fullU + static_cast<size_t>(fullWidth / 2) * (fullHeight / 2)};
        for (int row{}; row < height; row++)
            std::memcpy(y + static_cast<size_t>(row) * width, full.data() + static_cast<size_t>(row) * fullWidth, width);
        for (int row{}; row < height / 2; row++) {
            std::memcpy(u + static_cast<size_t>(row) * (width / 2), fullU + static_cast<size_t>(row) * (fullWidth / 2), width / 2);
            std::memcpy(v + static_cast<size_t>(row) * (width / 2), fullV + static_cast<size_t>(row) * (fullWidth / 2), width / 2);
        }
    }

    std::scoped_lock lock{mutex};
    if (waiting)
        status.dropped++; // The encoder hasn't taken the last one: show the newest instead.
    std::optional<Frame> previous{std::move(waiting)};
    waiting = std::move(spare);
    spare = previous ? std::move(*previous) : Frame{};
    wake.notify_all();
}

bool Recorder::OpenFile(const Frame& frame) {
    auto* fresh{new Encoder{}};
    std::filesystem::path folder;
    {
        std::scoped_lock lock{mutex};
        folder = this->folder;
    }
    std::filesystem::path path{folder / fmt::format("DeckTX {}.mp4", TimeStamp())};
    for (int i{2}; std::filesystem::exists(path) && i < 100; i++)
        path = folder / fmt::format("DeckTX {} ({}).mp4", TimeStamp(), i);
#ifdef _WIN32
    fresh->file = _wfopen(path.wstring().c_str(), L"wb");
#else
    fresh->file = std::fopen(path.c_str(), "wb");
#endif
    if (!fresh->file) {
        delete fresh;
        std::scoped_lock lock{mutex};
        status.error = fmt::format("Can't write {}", path.filename().string());
        return false;
    }

    H264E_create_param_t create{};
    create.width = frame.width;
    create.height = frame.height;
    create.gop = 30; // A key frame every second or so, so a cut-short file loses little.
    create.vbv_size_bytes = BitsPerSecond / 8;
    create.const_input_flag = 0;
    create.max_long_term_reference_frames = 0;
    create.temporal_denoise_flag = 0;
    int persistSize{}, scratchSize{};
    if (H264E_sizeof(&create, &persistSize, &scratchSize) != H264E_STATUS_SUCCESS) {
        std::fclose(fresh->file);
        delete fresh;
        std::scoped_lock lock{mutex};
        status.error = fmt::format("Can't record video of {}x{}", frame.width, frame.height);
        return false;
    }
    fresh->persist.resize(static_cast<size_t>(persistSize));
    fresh->scratch.resize(static_cast<size_t>(scratchSize));
    fresh->h264 = reinterpret_cast<H264E_persist_t*>(fresh->persist.data());
    fresh->h264Scratch = reinterpret_cast<H264E_scratch_t*>(fresh->scratch.data());
    H264E_init(fresh->h264, &create);

    fresh->mux = MP4E_open(0, 1, fresh, WriteToFile);
    if (!fresh->mux || mp4_h26x_write_init(&fresh->writer, fresh->mux, frame.width, frame.height, 0) != MP4E_STATUS_OK) {
        if (fresh->mux)
            MP4E_close(fresh->mux);
        std::fclose(fresh->file);
        delete fresh;
        std::scoped_lock lock{mutex};
        status.error = "Couldn't start the video file";
        return false;
    }
    MP4E_set_text_comment(fresh->mux, "DeckTX FPV recording");
    fresh->width = frame.width;
    fresh->height = frame.height;
    fresh->lastSpaceCheck = std::chrono::steady_clock::now();
    fresh->folder = folder;
    encoder = fresh;

    std::scoped_lock lock{mutex};
    status.file = path;
    status.width = frame.width;
    status.height = frame.height;
    fmt::print("Recording to {} ({}x{})\n", path.string(), frame.width, frame.height);
    return true;
}

bool Recorder::EncodeFrame(const Frame& frame, std::optional<std::chrono::steady_clock::time_point> nextTime) {
    constexpr double DefaultFrameSeconds{1.0 / 30.0};
    double seconds{nextTime ? std::chrono::duration<double>(*nextTime - frame.time).count() : DefaultFrameSeconds};
    seconds = std::clamp(seconds, 0.002, 10.0); // A long gap in the video shows as a still picture, keeping time.
    const int fps{std::clamp(static_cast<int>(std::lround(1.0 / std::max(seconds, 1.0 / 60.0))), 10, 60)};

    H264E_run_param_t run{};
    run.encode_speed = 8; // Fast: leaves the Deck's CPU for everything else.
    run.frame_type = 0;
    run.desired_frame_bytes = BitsPerSecond / 8 / fps;
    run.qp_min = 12;
    run.qp_max = 46;

    H264E_io_yuv_t yuv{};
    const size_t lumaSize{static_cast<size_t>(frame.width) * frame.height};
    yuv.yuv[0] = const_cast<uint8_t*>(frame.yuv.data());
    yuv.yuv[1] = yuv.yuv[0] + lumaSize;
    yuv.yuv[2] = yuv.yuv[1] + lumaSize / 4;
    yuv.stride[0] = frame.width;
    yuv.stride[1] = yuv.stride[2] = frame.width / 2;

    uint8_t* coded{};
    int codedSize{};
    if (H264E_encode(encoder->h264, encoder->h264Scratch, &run, &yuv, &coded, &codedSize) != H264E_STATUS_SUCCESS)
        return false;
    const unsigned duration{static_cast<unsigned>(std::lround(seconds * 90000.0))};
    if (mp4_h26x_write_nal(&encoder->writer, coded, codedSize, duration) != MP4E_STATUS_OK || encoder->failed)
        return false;
    std::fflush(encoder->file); // Keep the file playable even if the Deck loses power.
    encoder->seconds += seconds;
    encoder->frames++;
    return true;
}

void Recorder::CloseFile() {
    if (!encoder)
        return;
    if (held) {
        EncodeFrame(*held, std::nullopt);
        held.reset();
    }
    mp4_h26x_write_close(&encoder->writer);
    MP4E_close(encoder->mux);
    std::fclose(encoder->file);
    if (!recording) { // Otherwise a new recording has started, and the status is already its.
        std::scoped_lock lock{mutex};
        status.seconds = encoder->seconds;
        status.bytes = encoder->bytes;
        status.frames = encoder->frames;
    }
    fmt::print("Recording finished: {:.1f} s, {} frames, {} bytes\n", encoder->seconds, encoder->frames, encoder->bytes);
    delete encoder;
    encoder = nullptr;
}

void Recorder::Worker(std::stop_token stop) {
    while (!stop.stop_requested()) {
        std::optional<Frame> frame;
        bool finish{};
        {
            std::unique_lock lock{mutex};
            wake.wait_for(lock, std::chrono::milliseconds{200}, [&] { return waiting.has_value() || stopRequested || stop.stop_requested(); });
            if (waiting) {
                frame = std::move(waiting);
                waiting.reset();
            }
            finish = stopRequested;
        }

        if (frame && !finish) {
            if (encoder && (frame->width != encoder->width || frame->height != encoder->height))
                CloseFile(); // The picture changed size: carry on in a new file.
            if (!encoder && !OpenFile(*frame)) {
                recording = false;
                std::scoped_lock lock{mutex};
                status.recording = false;
                continue;
            }
            bool ok{true};
            if (held)
                ok = EncodeFrame(*held, frame->time);
            held = std::move(frame);
            {
                std::scoped_lock lock{mutex};
                status.seconds = encoder->seconds;
                status.bytes = encoder->bytes;
                status.frames = encoder->frames;
            }
            const auto now{std::chrono::steady_clock::now()};
            if (ok && now - encoder->lastSpaceCheck > std::chrono::seconds{5}) {
                encoder->lastSpaceCheck = now;
                if (FreeSpace(encoder->folder) < MinFreeBytes / 2) {
                    ok = false;
                    std::scoped_lock lock{mutex};
                    status.error = "The disk is nearly full";
                }
            }
            if (!ok) {
                {
                    std::scoped_lock lock{mutex};
                    if (status.error.empty())
                        status.error = "Writing the video failed";
                }
                CloseFile();
                recording = false;
                std::scoped_lock lock{mutex};
                status.recording = false;
            }
        }

        if (finish) {
            CloseFile();
            std::scoped_lock lock{mutex};
            waiting.reset();
            stopRequested = false;
            status.saving = false;
            status.recording = recording; // A new recording may have started while this one was being finished.
            wake.notify_all();
        }
    }
    CloseFile();
}

} // namespace video
