/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tiles.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "update/updater.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 1024
#include "stb_image.h"

namespace map {
namespace {
constexpr int MaxTextures{320}; //!< Enough for a full screen at two zoom levels; older ones are freed.
constexpr int DecodesPerFrame{6};
constexpr size_t MaxWanted{48};
constexpr size_t ParallelDownloads{4}; //!< Tiles downloaded at the same time.
constexpr auto RetryAfter{std::chrono::seconds{60}};
constexpr auto OfflinePause{std::chrono::seconds{20}};
constexpr uint64_t MaxTileBytes{2 * 1024 * 1024};

bool IsImage(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    unsigned char magic[4]{};
    if (!file.read(reinterpret_cast<char*>(magic), 4))
        return false;
    bool jpeg{magic[0] == 0xFF && magic[1] == 0xD8};
    bool png{magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G'};
    return jpeg || png;
}
} // namespace

TileStore::TileStore(SDL_Renderer* renderer, std::filesystem::path root, std::string urlOverride, bool allowLocalHttp)
    : renderer{renderer}
    , root{std::move(root)}
    , urlOverride{std::move(urlOverride)}
    , allowLocalHttp{allowLocalHttp} {
    ScanDisk();
    worker = std::jthread{[this](std::stop_token stop) { Worker(stop); }};
}

TileStore::~TileStore() {
    worker.request_stop();
    wake.notify_all();
    if (worker.joinable())
        worker.join();
    for (auto& [key, entry] : textures)
        SDL_DestroyTexture(entry.texture);
}

std::filesystem::path TileStore::TilePath(Layer layer, TileId tile) const {
    return root / Layers[static_cast<int>(layer)].folder / std::to_string(tile.z) / std::to_string(tile.x) / (std::to_string(tile.y) + ".img");
}

std::string TileStore::TileUrl(Layer layer, TileId tile) const {
    std::string url{urlOverride.empty() ? Layers[static_cast<int>(layer)].url : urlOverride};
    auto replace{[&](std::string_view name, const std::string& value) {
        size_t at{url.find(name)};
        if (at != std::string::npos)
            url.replace(at, name.size(), value);
    }};
    replace("{layer}", Layers[static_cast<int>(layer)].folder);
    replace("{z}", std::to_string(tile.z));
    replace("{x}", std::to_string(tile.x));
    replace("{y}", std::to_string(tile.y));
    return url;
}

void TileStore::ScanDisk() {
    std::unordered_set<uint64_t> found;
    Usage counted{};
    std::error_code error;
    for (int layer{}; layer < static_cast<int>(std::size(Layers)); layer++) {
        std::filesystem::path folder{root / Layers[layer].folder};
        if (!std::filesystem::exists(folder, error))
            continue;
        for (auto it{std::filesystem::recursive_directory_iterator(folder, error)}; !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
            if (!it->is_regular_file(error) || it->path().extension() != ".img")
                continue;
            // .../<folder>/<z>/<x>/<y>.img
            const std::filesystem::path& path{it->path()};
            try {
                int y{std::stoi(path.stem().string())};
                int x{std::stoi(path.parent_path().filename().string())};
                int z{std::stoi(path.parent_path().parent_path().filename().string())};
                found.insert(Key(static_cast<Layer>(layer), {z, x, y}));
                counted.tiles++;
                counted.bytes += it->file_size(error);
            } catch (...) {
            }
        }
    }
    std::scoped_lock lock{mutex};
    onDisk = std::move(found);
    usage = counted;
}

bool TileStore::Download(Layer layer, TileId tile) {
    const std::filesystem::path path{TilePath(layer, tile)};
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::filesystem::path partial{path};
    partial += ".part";
    std::string message;
    bool ok{update::DownloadToFile(TileUrl(layer, tile), partial, MaxTileBytes, allowLocalHttp, 20, message) && IsImage(partial)};
    if (ok) {
        std::filesystem::rename(partial, path, error);
        ok = !error;
    }
    if (!ok)
        std::filesystem::remove(partial, error);

    std::scoped_lock lock{mutex};
    lastDownloadWorked = ok;
    if (ok) {
        onDisk.insert(Key(layer, tile));
        usage.tiles++;
        usage.bytes += std::filesystem::file_size(path, error);
        failuresInRow = 0;
        failedAt.erase(Key(layer, tile));
    } else {
        failedAt[Key(layer, tile)] = std::chrono::steady_clock::now();
        if (++failuresInRow >= 3)
            offlineUntil = std::chrono::steady_clock::now() + OfflinePause;
    }
    return ok;
}

void TileStore::Worker(std::stop_token stop) {
    struct Job {
        Layer layer;
        TileId tile;
        bool forSave;
    };
    while (!stop.stop_requested()) {
        // Take a few tiles at a time and download them side by side: each one mostly waits on the server.
        std::vector<Job> jobs;
        {
            std::unique_lock lock{mutex};
            wake.wait_for(lock, std::chrono::milliseconds{500}, [&] { return stop.stop_requested() || !saveQueue.empty() || (!wanted.empty() && std::chrono::steady_clock::now() >= offlineUntil); });
            if (stop.stop_requested())
                return;
            if (cancelSave) {
                saveQueue.clear();
                saveProgress.active = false;
                cancelSave = false;
            }
            while (jobs.size() < ParallelDownloads) {
                Job job;
                if (!saveQueue.empty()) {
                    job = {saveQueue.back().first, saveQueue.back().second, true};
                    saveQueue.pop_back();
                } else if (!wanted.empty() && std::chrono::steady_clock::now() >= offlineUntil) {
                    job = {wanted.front().first, wanted.front().second, false};
                    wanted.pop_front();
                } else {
                    break;
                }
                const uint64_t key{Key(job.layer, job.tile)};
                const auto same{std::find_if(jobs.begin(), jobs.end(), [&](const Job& other) { return Key(other.layer, other.tile) == key; })};
                if (same != jobs.end() && job.forSave && !same->forSave) {
                    same->forSave = true; // Already on its way: count it towards the save when it's done.
                } else if (onDisk.contains(key) || same != jobs.end()) {
                    if (job.forSave)
                        saveProgress.done++; // Already saved.
                } else {
                    jobs.push_back(job);
                }
            }
            if (saveQueue.empty() && std::none_of(jobs.begin(), jobs.end(), [](const Job& job) { return job.forSave; }))
                saveProgress.active = false;
        }
        if (jobs.empty())
            continue;

        std::vector<char> results(jobs.size());
        {
            std::vector<std::jthread> helpers;
            for (size_t i{1}; i < jobs.size(); i++)
                helpers.emplace_back([&, i] { results[i] = Download(jobs[i].layer, jobs[i].tile); });
            results[0] = Download(jobs[0].layer, jobs[0].tile);
        } // The helpers finish here.

        std::scoped_lock lock{mutex};
        for (size_t i{}; i < jobs.size(); i++) {
            if (jobs[i].forSave) {
                saveProgress.done++;
                if (!results[i])
                    saveProgress.failed++;
            }
        }
        if (saveQueue.empty())
            saveProgress.active = false;
    }
}

SDL_Texture* TileStore::Load(Layer layer, TileId tile) {
    std::ifstream file{TilePath(layer, tile), std::ios::binary};
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    int width{}, height{}, channels{};
    unsigned char* pixels{bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4)};
    if (!pixels)
        return nullptr;
    SDL_Texture* texture{SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, width, height)};
    if (texture) {
        SDL_UpdateTexture(texture, nullptr, pixels, width * 4);
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    }
    stbi_image_free(pixels);
    return texture;
}

void TileStore::BeginFrame() {
    frame++;
    decodeBudget = DecodesPerFrame;
    if (static_cast<int>(textures.size()) > MaxTextures) {
        // Free the textures that have gone longest without being drawn.
        std::vector<std::pair<uint64_t, uint64_t>> byAge;
        for (auto& [key, entry] : textures)
            byAge.emplace_back(entry.lastUsedFrame, key);
        std::sort(byAge.begin(), byAge.end());
        for (size_t i{}; i < byAge.size() - MaxTextures / 2; i++) {
            SDL_DestroyTexture(textures[byAge[i].second].texture);
            textures.erase(byAge[i].second);
        }
    }
}

std::optional<TileStore::Piece> TileStore::Get(Layer layer, TileId tile, bool fetch) {
    const int maxZoom{Layers[static_cast<int>(layer)].maxZoom};
    bool queued{};
    for (int up{}; up <= 8 && tile.z - up >= 0; up++) {
        TileId source{tile.z - up, tile.x >> up, tile.y >> up};
        if (source.z > maxZoom)
            continue; // The server has nothing this close; enlarge a wider tile.
        uint64_t key{Key(layer, source)};
        auto it{textures.find(key)};
        SDL_Texture* texture{};
        if (it != textures.end()) {
            texture = it->second.texture;
            it->second.lastUsedFrame = frame;
        } else {
            bool saved;
            {
                std::scoped_lock lock{mutex};
                saved = onDisk.contains(key);
                if (!saved && fetch && !queued) {
                    // Ask for the closest missing tile once, unless it failed recently.
                    queued = true;
                    auto failed{failedAt.find(key)};
                    bool retry{failed == failedAt.end() || std::chrono::steady_clock::now() - failed->second > RetryAfter};
                    bool alreadyWanted{std::find_if(wanted.begin(), wanted.end(), [&](const auto& item) { return item.first == layer && item.second == source; }) != wanted.end()};
                    if (retry && !alreadyWanted) {
                        wanted.emplace_front(layer, source);
                        if (wanted.size() > MaxWanted)
                            wanted.pop_back();
                        wake.notify_one();
                    }
                }
            }
            if (saved && decodeBudget > 0 && !undecodable.contains(key)) {
                decodeBudget--;
                texture = Load(layer, source);
                if (texture)
                    textures[key] = Texture{texture, frame};
                else
                    undecodable.insert(key);
            }
        }
        if (texture) {
            const float span{1.0f / static_cast<float>(1 << up)};
            const float u0{static_cast<float>(tile.x - (source.x << up)) * span}, v0{static_cast<float>(tile.y - (source.y << up)) * span};
            return Piece{texture, u0, v0, u0 + span, v0 + span};
        }
    }
    return std::nullopt;
}

void TileStore::SaveArea(Layer layer, nav::Position center, double radiusMeters, int minZoom, int maxZoom) {
    maxZoom = std::min(maxZoom, Layers[static_cast<int>(layer)].maxZoom);
    std::vector<std::pair<Layer, TileId>> jobs;
    for (int z{maxZoom}; z >= minZoom; z--) // Popped from the back: wide tiles first, so the map fills in quickly.
        for (TileId tile : TilesAround(center, radiusMeters, z))
            jobs.emplace_back(layer, tile);
    std::scoped_lock lock{mutex};
    saveQueue = std::move(jobs);
    saveProgress = SaveProgress{.active = !saveQueue.empty(), .done = 0, .total = static_cast<int>(saveQueue.size()), .failed = 0};
    cancelSave = false;
    offlineUntil = {};
    failuresInRow = 0;
    wake.notify_one();
}

void TileStore::CancelSave() {
    std::scoped_lock lock{mutex};
    cancelSave = true;
    wake.notify_one();
}

TileStore::SaveProgress TileStore::GetSaveProgress() {
    std::scoped_lock lock{mutex};
    return saveProgress;
}

TileStore::Usage TileStore::GetUsage() {
    std::scoped_lock lock{mutex};
    return usage;
}

bool TileStore::Online() {
    std::scoped_lock lock{mutex};
    return lastDownloadWorked;
}

void TileStore::DeleteAll() {
    {
        std::scoped_lock lock{mutex};
        saveQueue.clear();
        wanted.clear();
        saveProgress = {};
    }
    for (auto& [key, entry] : textures)
        SDL_DestroyTexture(entry.texture);
    textures.clear();
    undecodable.clear();
    std::error_code error;
    for (const LayerInfo& layer : Layers)
        std::filesystem::remove_all(root / layer.folder, error);
    ScanDisk();
}
} // namespace map
