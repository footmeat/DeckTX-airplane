/* SPDX-License-Identifier: GPL-3.0-or-later
 * Updates DeckTX in place from a manifest published on GitHub: checks for a newer version, downloads it, checks its
 * size and SHA-256, swaps it in for the running program and restarts.
 *
 * The manifest is a small text file:
 *     DeckTX-airplane update
 *     version 9
 *     windows https://example.com/DeckTX-v9.exe 4347392 <sha256 hex>
 *     linux https://example.com/DeckTX-v9 5252736 <sha256 hex>
 *     notes
 *     Anything after "notes" is shown as what's new.
 */
#pragma once

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace update {
#ifndef DECKTX_AIRPLANE_VERSION
#define DECKTX_AIRPLANE_VERSION 0
#endif
#ifndef DECKTX_UPDATE_URL
#define DECKTX_UPDATE_URL ""
#endif

constexpr int CurrentVersion{DECKTX_AIRPLANE_VERSION};
constexpr std::string_view ManifestUrl{DECKTX_UPDATE_URL}; //!< Empty when this build doesn't update itself.
constexpr std::string_view ManifestHeader{"DeckTX-airplane update"};
constexpr uint64_t MaxDownloadBytes{64ull * 1024 * 1024};
constexpr uint64_t MaxManifestBytes{64 * 1024};

#ifdef _WIN32
constexpr std::string_view PlatformName{"windows"};
#else
constexpr std::string_view PlatformName{"linux"};
#endif

struct Manifest {
    int version{};
    std::string url; //!< Where this platform's program is.
    uint64_t size{};
    std::string sha256; //!< 64 lowercase hex characters.
    std::string notes; //!< What's new, for display.
};

/**
 * @param allowLocalHttp Accept plain http:// URLs on this computer, for testing only.
 * @return If a URL is allowed to download from: https, or local http when testing.
 */
inline bool IsAllowedUrl(std::string_view url, bool allowLocalHttp) {
    if (url.find_first_of(" \t\r\n\"'") != std::string_view::npos)
        return false;
    if (url.starts_with("https://") && url.size() > 8)
        return true;
    return allowLocalHttp && url.starts_with("http://127.0.0.1");
}

/**
 * @brief Reads a manifest, picking out this platform's download.
 * @return The manifest, or nothing with the reason in error.
 */
inline std::optional<Manifest> ParseManifest(std::string_view text, std::string_view platform, bool allowLocalHttp, std::string& error) {
    Manifest manifest{};
    bool sawHeader{}, sawVersion{}, sawPlatform{}, inNotes{};
    size_t position{};
    while (position <= text.size()) {
        size_t end{text.find('\n', position)};
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line{text.substr(position, end - position)};
        position = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);

        if (inNotes) {
            manifest.notes.append(line);
            manifest.notes.push_back('\n');
            continue;
        }
        if (line.empty())
            continue;
        if (!sawHeader) {
            if (line != ManifestHeader) {
                error = "the update file isn't a DeckTX update manifest";
                return std::nullopt;
            }
            sawHeader = true;
            continue;
        }
        if (line == "notes") {
            inNotes = true;
            continue;
        }

        size_t space{line.find(' ')};
        std::string_view key{line.substr(0, space)}, rest{space == std::string_view::npos ? std::string_view{} : line.substr(space + 1)};
        if (key == "version") {
            int version{};
            auto [pointer, result]{std::from_chars(rest.data(), rest.data() + rest.size(), version)};
            if (result != std::errc{} || pointer != rest.data() + rest.size() || version <= 0) {
                error = "the update manifest has a bad version number";
                return std::nullopt;
            }
            manifest.version = version;
            sawVersion = true;
        } else if (key == platform) {
            size_t first{rest.find(' ')}, second{first == std::string_view::npos ? first : rest.find(' ', first + 1)};
            if (second == std::string_view::npos) {
                error = "the update manifest's download line is incomplete";
                return std::nullopt;
            }
            std::string_view url{rest.substr(0, first)}, size{rest.substr(first + 1, second - first - 1)}, hash{rest.substr(second + 1)};
            uint64_t bytes{};
            auto [pointer, result]{std::from_chars(size.data(), size.data() + size.size(), bytes)};
            if (!IsAllowedUrl(url, allowLocalHttp)) {
                error = "the update manifest's download link isn't a secure (https) link";
                return std::nullopt;
            }
            if (result != std::errc{} || pointer != size.data() + size.size() || bytes == 0 || bytes > MaxDownloadBytes) {
                error = "the update manifest has a bad file size";
                return std::nullopt;
            }
            if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) {
                error = "the update manifest has a bad checksum";
                return std::nullopt;
            }
            manifest.url = std::string{url};
            manifest.size = bytes;
            manifest.sha256.clear();
            for (char character : hash)
                manifest.sha256.push_back(static_cast<char>(character >= 'A' && character <= 'F' ? character - 'A' + 'a' : character));
            sawPlatform = true;
        }
        // Lines for other platforms and unknown keys are skipped, so the format can grow.
    }
    if (!sawHeader) {
        error = "the update file is empty";
        return std::nullopt;
    }
    if (!sawVersion) {
        error = "the update manifest has no version";
        return std::nullopt;
    }
    if (!sawPlatform) {
        error = "the update has no download for this kind of computer";
        return std::nullopt;
    }
    while (!manifest.notes.empty() && (manifest.notes.back() == '\n' || manifest.notes.back() == ' '))
        manifest.notes.pop_back();
    return manifest;
}

/* Platform code, in updater.cpp. */

/**
 * @brief Downloads a URL to a file, following redirects, refusing anything bigger than maxBytes.
 */
bool DownloadToFile(const std::string& url, const std::filesystem::path& path, uint64_t maxBytes, bool allowLocalHttp, int timeoutSeconds, std::string& error);

/**
 * @return The full path of the running program.
 */
std::filesystem::path ExecutablePath();

/**
 * @brief Puts a verified new program in place of the running one. The running program keeps working until it exits.
 */
bool ReplaceExecutable(const std::filesystem::path& newProgram, std::string& error);

/**
 * @brief Removes what an earlier update left behind, call once at startup.
 */
void CleanUpAfterUpdate();

/**
 * @brief Starts the (now updated) program again with the same arguments. On Linux this replaces the current process
 * and only returns on failure; on Windows it starts a new process and the caller should exit.
 */
bool Restart(int argc, char** argv, std::string& error);

/**
 * @return If a file starts like a program for this platform, so a web page saved by mistake is never installed.
 */
bool LooksLikeProgram(const std::filesystem::path& path);

/**
 * @brief Checks for and installs updates on a background thread, so the app (and the controls) never wait on the network.
 */
class Updater {
  public:
    enum class State {
        Disabled, //!< This build has no update address.
        Idle,
        Checking,
        UpToDate,
        Available,
        Downloading,
        Installed, //!< The new version is in place and starts on the next launch.
        Failed,
    };

    struct Status {
        State state{State::Idle};
        std::string message; //!< Why it failed, when it did.
        std::optional<Manifest> available;
    };

  private:
    struct Shared {
        std::mutex mutex;
        Status status;
        bool busy{};
    };

    std::string manifestUrl;
    bool allowLocalHttp;
    int currentVersion;
    std::shared_ptr<Shared> shared{std::make_shared<Shared>()}; //!< Shared with the worker thread, which may outlive this object at exit.

  public:
    explicit Updater(std::string manifestUrl = std::string{ManifestUrl}, bool allowLocalHttp = false, int currentVersion = CurrentVersion);

    /**
     * @brief Starts checking for a newer version, unless already busy.
     */
    void Check();

    /**
     * @brief Starts downloading and installing the available version, unless already busy.
     */
    void Install();

    Status GetStatus();

    int CurrentVersionNumber() const {
        return currentVersion;
    }
};
} // namespace update
