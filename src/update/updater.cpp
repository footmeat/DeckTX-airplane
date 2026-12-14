/* SPDX-License-Identifier: GPL-3.0-or-later
 * Platform parts of the updater: downloading (WinHTTP on Windows, curl on Linux), swapping the program file and
 * restarting.
 */
#include "updater.h"

#include <array>
#include <chrono>
#include <fstream>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "sha256.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace update {
namespace {
/**
 * @return A path next to the running program, so moving it into place never crosses drives.
 */
std::filesystem::path SiblingPath(std::string_view suffix) {
    std::filesystem::path program{ExecutablePath()};
    return program.parent_path() / (program.filename().string() + std::string{suffix});
}
} // namespace

#ifdef _WIN32
namespace {
std::wstring Widen(const std::string& text) {
    if (text.empty())
        return {};
    int length{MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0)};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

std::string DescribeWinHttpError(DWORD code) {
    switch (code) {
        case 12007: // ERROR_WINHTTP_NAME_NOT_RESOLVED
            return "couldn't reach the internet (name not resolved)";
        case 12002: // ERROR_WINHTTP_TIMEOUT
            return "the connection timed out";
        case 12029: // ERROR_WINHTTP_CANNOT_CONNECT
            return "couldn't connect to the server";
        case 12175: // ERROR_WINHTTP_SECURE_FAILURE
            return "the secure connection failed";
        default:
            return fmt::format("network error {}", static_cast<unsigned>(code));
    }
}

struct InternetHandle {
    HINTERNET handle{};
    explicit InternetHandle(HINTERNET handle)
        : handle{handle} {}
    ~InternetHandle() {
        if (handle)
            WinHttpCloseHandle(handle);
    }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};
} // namespace

bool DownloadToFile(const std::string& url, const std::filesystem::path& path, uint64_t maxBytes, bool allowLocalHttp, int timeoutSeconds, std::string& error) {
    if (!IsAllowedUrl(url, allowLocalHttp)) {
        error = "refused a link that isn't https";
        return false;
    }
    std::wstring wideUrl{Widen(url)};
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &parts)) {
        error = "the download link is malformed";
        return false;
    }
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring object(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo)
        object.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    bool secure{parts.nScheme == INTERNET_SCHEME_HTTPS};

    InternetHandle session{WinHttpOpen(L"DeckTX-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle)
        session.handle = WinHttpOpen(L"DeckTX-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.handle) {
        error = DescribeWinHttpError(GetLastError());
        return false;
    }
    int timeoutMs{timeoutSeconds * 1000};
    WinHttpSetTimeouts(session.handle, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    InternetHandle connection{WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0)};
    if (!connection.handle) {
        error = DescribeWinHttpError(GetLastError());
        return false;
    }
    InternetHandle request{WinHttpOpenRequest(connection.handle, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.handle) {
        error = DescribeWinHttpError(GetLastError());
        return false;
    }
    // Redirects are followed, but never from https down to http (WinHTTP's default policy).
    if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.handle, nullptr)) {
        error = DescribeWinHttpError(GetLastError());
        return false;
    }
    DWORD status{}, statusSize{sizeof(status)};
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        error = status == 404 ? "the update file wasn't found on the server" : fmt::format("the server answered with error {}", static_cast<unsigned>(status));
        return false;
    }

    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    if (!file) {
        error = fmt::format("couldn't write {}", path.string());
        return false;
    }
    std::array<char, 65536> buffer{};
    uint64_t total{};
    while (true) {
        DWORD read{};
        if (!WinHttpReadData(request.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            error = DescribeWinHttpError(GetLastError());
            return false;
        }
        if (read == 0)
            break;
        total += read;
        if (total > maxBytes) {
            error = "the download is bigger than expected";
            return false;
        }
        file.write(buffer.data(), read);
    }
    file.close();
    if (!file) {
        error = fmt::format("couldn't write {}", path.string());
        return false;
    }
    return true;
}

std::filesystem::path ExecutablePath() {
    // Remembered from the first call (at startup), before an update moves the running program aside.
    static const std::filesystem::path Path{[] {
        std::wstring buffer(32768, L'\0');
        DWORD length{GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()))};
        buffer.resize(length);
        return std::filesystem::path{buffer};
    }()};
    return Path;
}

bool ReplaceExecutable(const std::filesystem::path& newProgram, std::string& error) {
    std::filesystem::path program{ExecutablePath()};
    // Windows won't overwrite a running program, but it will rename it. The old copy is deleted on the next start.
    std::filesystem::path aside;
    for (int attempt{}; attempt < 10; attempt++) {
        aside = program.parent_path() / (program.stem().string() + (attempt ? fmt::format(".old{}.exe", attempt) : std::string{".old.exe"}));
        DeleteFileW(aside.wstring().c_str());
        if (GetFileAttributesW(aside.wstring().c_str()) == INVALID_FILE_ATTRIBUTES)
            break;
    }
    if (!MoveFileExW(program.wstring().c_str(), aside.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        error = fmt::format("couldn't move the old DeckTX aside (error {})", static_cast<unsigned>(GetLastError()));
        return false;
    }
    if (!MoveFileExW(newProgram.wstring().c_str(), program.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DWORD code{GetLastError()};
        MoveFileExW(aside.wstring().c_str(), program.wstring().c_str(), MOVEFILE_REPLACE_EXISTING); // Put the old one back.
        error = fmt::format("couldn't put the new DeckTX in place (error {})", static_cast<unsigned>(code));
        return false;
    }
    return true;
}

void CleanUpAfterUpdate() {
    std::filesystem::path program{ExecutablePath()};
    std::error_code ignored;
    for (int attempt{}; attempt < 10; attempt++)
        std::filesystem::remove(program.parent_path() / (program.stem().string() + (attempt ? fmt::format(".old{}.exe", attempt) : std::string{".old.exe"})), ignored);
    std::filesystem::remove(SiblingPath(".download"), ignored);
}

bool Restart(int, char**, std::string& error) {
    std::filesystem::path program{ExecutablePath()};
    std::wstring commandLine{GetCommandLineW()};
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.wstring().c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        error = fmt::format("couldn't start the new version (error {})", static_cast<unsigned>(GetLastError()));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool LooksLikeProgram(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    char magic[2]{};
    return file.read(magic, 2) && magic[0] == 'M' && magic[1] == 'Z';
}
#else
bool DownloadToFile(const std::string& url, const std::filesystem::path& path, uint64_t maxBytes, bool allowLocalHttp, int timeoutSeconds, std::string& error) {
    if (!IsAllowedUrl(url, allowLocalHttp)) {
        error = "refused a link that isn't https";
        return false;
    }
    // SteamOS and desktop Linux ship curl, which handles TLS with the system's certificates.
    std::filesystem::path errorPath{path};
    errorPath += ".log";
    std::string timeout{std::to_string(timeoutSeconds)}, maxSize{std::to_string(maxBytes)}, output{path.string()};
    std::vector<std::string> arguments{"curl", "--fail", "--silent", "--show-error", "--location", "--connect-timeout", "15", "--max-time", timeout,
                                       "--max-filesize", maxSize, "--proto", allowLocalHttp ? "=https,http" : "=https", "--proto-redir", allowLocalHttp ? "=https,http" : "=https",
                                       "--output", output, url};
    std::vector<char*> argv;
    for (std::string& argument : arguments)
        argv.push_back(argument.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, errorPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    pid_t child{};
    int spawnResult{posix_spawnp(&child, "curl", &actions, nullptr, argv.data(), environ)};
    posix_spawn_file_actions_destroy(&actions);
    if (spawnResult != 0) {
        error = spawnResult == ENOENT ? "curl isn't installed, so updates can't be downloaded" : fmt::format("couldn't run curl ({})", std::strerror(spawnResult));
        return false;
    }
    int status{};
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}

    std::string curlMessage;
    {
        std::ifstream log{errorPath};
        std::getline(log, curlMessage);
    }
    std::error_code ignored;
    std::filesystem::remove(errorPath, ignored);

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        int code{WIFEXITED(status) ? WEXITSTATUS(status) : -1};
        switch (code) {
            case 6:
                error = "couldn't reach the internet (name not resolved)";
                break;
            case 7:
                error = "couldn't connect to the server";
                break;
            case 22:
                error = curlMessage.find("404") != std::string::npos ? "the update file wasn't found on the server" : "the server answered with an error";
                break;
            case 28:
                error = "the connection timed out";
                break;
            case 63:
                error = "the download is bigger than expected";
                break;
            default:
                error = curlMessage.empty() ? fmt::format("download failed (curl error {})", code) : curlMessage;
        }
        std::filesystem::remove(path, ignored);
        return false;
    }
    if (std::filesystem::file_size(path, ignored) > maxBytes) {
        error = "the download is bigger than expected";
        return false;
    }
    return true;
}

std::filesystem::path ExecutablePath() {
    // Remembered from the first call (at startup): once an update replaces the file, the kernel reports the running
    // program's path with " (deleted)" on the end.
    static const std::filesystem::path Path{[] {
        std::error_code ignored;
        std::string path{std::filesystem::read_symlink("/proc/self/exe", ignored).string()};
        constexpr std::string_view Deleted{" (deleted)"};
        if (path.ends_with(Deleted))
            path.resize(path.size() - Deleted.size());
        return std::filesystem::path{path};
    }()};
    return Path;
}

bool ReplaceExecutable(const std::filesystem::path& newProgram, std::string& error) {
    std::filesystem::path program{ExecutablePath()};
    if (chmod(newProgram.c_str(), 0755) != 0) {
        error = fmt::format("couldn't make the new DeckTX runnable ({})", std::strerror(errno));
        return false;
    }
    // Renaming over the running program is atomic, the running copy keeps working until it exits.
    if (std::rename(newProgram.c_str(), program.c_str()) != 0) {
        error = fmt::format("couldn't put the new DeckTX in place ({})", std::strerror(errno));
        return false;
    }
    return true;
}

void CleanUpAfterUpdate() {
    std::error_code ignored;
    std::filesystem::remove(SiblingPath(".download"), ignored);
}

bool Restart(int, char** argv, std::string& error) {
    std::filesystem::path program{ExecutablePath()};
    execv(program.c_str(), argv);
    error = fmt::format("couldn't start the new version ({})", std::strerror(errno));
    return false;
}

bool LooksLikeProgram(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    char magic[4]{};
    return file.read(magic, 4) && magic[0] == 0x7F && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}
#endif

Updater::Updater(std::string manifestUrl, bool allowLocalHttp, int currentVersion)
    : manifestUrl{std::move(manifestUrl)}
    , allowLocalHttp{allowLocalHttp}
    , currentVersion{currentVersion} {
    if (this->manifestUrl.empty())
        shared->status.state = State::Disabled;
}

Updater::Status Updater::GetStatus() {
    std::scoped_lock lock{shared->mutex};
    return shared->status;
}

void Updater::Check() {
    {
        std::scoped_lock lock{shared->mutex};
        if (shared->busy || shared->status.state == State::Disabled || shared->status.state == State::Installed)
            return;
        shared->busy = true;
        shared->status.state = State::Checking;
        shared->status.message.clear();
    }
    // A unique query string gets past caches, so a new version shows up straight away.
    std::string url{manifestUrl + (manifestUrl.find('?') == std::string::npos ? "?" : "&") + fmt::format("t={}", std::chrono::system_clock::now().time_since_epoch().count())};
    std::thread{[shared{shared}, url, allowLocalHttp{allowLocalHttp}, currentVersion{currentVersion}]() {
        std::filesystem::path manifestPath{SiblingPath(".manifest")};
        std::string error;
        std::optional<Manifest> manifest;
        if (DownloadToFile(url, manifestPath, MaxManifestBytes, allowLocalHttp, 20, error)) {
            std::ifstream file{manifestPath, std::ios::binary};
            std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            manifest = ParseManifest(text, PlatformName, allowLocalHttp, error);
        }
        std::error_code ignored;
        std::filesystem::remove(manifestPath, ignored);

        std::scoped_lock lock{shared->mutex};
        shared->busy = false;
        if (!manifest) {
            shared->status.state = State::Failed;
            shared->status.message = "Couldn't check for updates: " + error;
        } else if (manifest->version > currentVersion) {
            shared->status.state = State::Available;
            shared->status.available = manifest;
        } else {
            shared->status.state = State::UpToDate;
        }
    }}.detach();
}

void Updater::Install() {
    Manifest manifest;
    {
        std::scoped_lock lock{shared->mutex};
        if (shared->busy || shared->status.state != State::Available || !shared->status.available)
            return;
        shared->busy = true;
        shared->status.state = State::Downloading;
        shared->status.message.clear();
        manifest = *shared->status.available;
    }
    std::thread{[shared{shared}, manifest, allowLocalHttp{allowLocalHttp}]() {
        std::filesystem::path download{SiblingPath(".download")};
        std::string error;
        bool installed{};
        std::error_code ignored;
        if (DownloadToFile(manifest.url, download, manifest.size, allowLocalHttp, 300, error)) {
            uint64_t size{std::filesystem::file_size(download, ignored)};
            std::optional<std::string> hash{Sha256::HashFile(download)};
            if (size != manifest.size)
                error = fmt::format("the download was incomplete ({} of {} bytes)", size, manifest.size);
            else if (!hash || *hash != manifest.sha256)
                error = "the download didn't match the published checksum";
            else if (!LooksLikeProgram(download))
                error = "the download isn't a program for this computer";
            else
                installed = ReplaceExecutable(download, error);
        }
        if (!installed)
            std::filesystem::remove(download, ignored);

        std::scoped_lock lock{shared->mutex};
        shared->busy = false;
        if (installed) {
            shared->status.state = State::Installed;
        } else {
            shared->status.state = State::Failed;
            shared->status.message = "The update wasn't installed: " + error + ". DeckTX is unchanged.";
        }
    }}.detach();
}
} // namespace update
