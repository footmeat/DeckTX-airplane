/* SPDX-License-Identifier: GPL-3.0-or-later
 * Map tiles from the USGS National Map (public domain), kept on disk so the map works with no internet at the field.
 * Missing tiles are downloaded in the background when there is internet; an area can be saved ahead of time.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SDL3/SDL.h>

#include "geo.h"

namespace map {
enum class Layer : int {
    Satellite = 0,
    Topo = 1,
};

struct LayerInfo {
    const char* name;
    const char* folder; //!< Under the tile cache folder.
    const char* url; //!< With {z}, {x} and {y} in it.
    int maxZoom; //!< Deepest zoom the server has; closer views enlarge these tiles.
};

inline constexpr LayerInfo Layers[]{
    {"Satellite", "usgs-imagery", "https://basemap.nationalmap.gov/arcgis/rest/services/USGSImageryOnly/MapServer/tile/{z}/{y}/{x}", 16},
    {"Topo", "usgs-topo", "https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/{z}/{y}/{x}", 16},
};
inline constexpr const char* Attribution{"Map: USGS The National Map"};

class TileStore {
  public:
    /**
     * @brief A texture, or part of one when a closer tile isn't available and a wider one is enlarged.
     */
    struct Piece {
        SDL_Texture* texture{};
        float u0{}, v0{}, u1{1}, v1{1};
    };

    struct SaveProgress {
        bool active{};
        int done{}, total{}, failed{};
    };

    struct Usage {
        int tiles{};
        uint64_t bytes{};
    };

  private:
    SDL_Renderer* renderer;
    std::filesystem::path root;
    std::string urlOverride; //!< Replaces the layers' addresses, for testing with a local server.
    bool allowLocalHttp;

    struct Texture {
        SDL_Texture* texture{};
        uint64_t lastUsedFrame{};
    };
    std::unordered_map<uint64_t, Texture> textures;
    std::unordered_set<uint64_t> undecodable; //!< Files that failed to decode, so they aren't tried every frame.
    uint64_t frame{};
    int decodeBudget{}; //!< Tiles that may still be decoded this frame, so panning never stutters.

    std::mutex mutex;
    std::condition_variable wake;
    std::unordered_set<uint64_t> onDisk; //!< Tiles saved on disk, kept in memory so drawing never touches the disk to check.
    std::deque<std::pair<Layer, TileId>> wanted; //!< Tiles on screen that aren't saved yet, newest first.
    std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> failedAt; //!< Don't retry a failed tile straight away.
    std::chrono::steady_clock::time_point offlineUntil{}; //!< Pause downloads after several failures in a row (no internet).
    int failuresInRow{};
    bool lastDownloadWorked{};
    std::vector<std::pair<Layer, TileId>> saveQueue;
    SaveProgress saveProgress;
    bool cancelSave{};
    Usage usage;
    std::jthread worker;

    static uint64_t Key(Layer layer, TileId tile) {
        return (static_cast<uint64_t>(layer) << 62) | (static_cast<uint64_t>(tile.z) << 48) | (static_cast<uint64_t>(tile.x) << 24) | static_cast<uint64_t>(tile.y);
    }

    std::filesystem::path TilePath(Layer layer, TileId tile) const;
    std::string TileUrl(Layer layer, TileId tile) const;
    bool Download(Layer layer, TileId tile);
    void Worker(std::stop_token stop);
    void ScanDisk();
    SDL_Texture* Load(Layer layer, TileId tile);

  public:
    TileStore(SDL_Renderer* renderer, std::filesystem::path root, std::string urlOverride = {}, bool allowLocalHttp = false);
    ~TileStore();
    TileStore(const TileStore&) = delete;
    TileStore& operator=(const TileStore&) = delete;

    /**
     * @brief Call once per frame before drawing tiles.
     */
    void BeginFrame();

    /**
     * @brief Finds the best picture for a tile: the tile itself if saved, otherwise part of a saved wider tile. A
     * missing tile is queued for download when fetch is set.
     */
    std::optional<Piece> Get(Layer layer, TileId tile, bool fetch);

    /**
     * @brief Saves every tile of a layer within a radius of a position, at the given zoom levels, in the background.
     */
    void SaveArea(Layer layer, nav::Position center, double radiusMeters, int minZoom, int maxZoom);
    void CancelSave();
    SaveProgress GetSaveProgress();

    /**
     * @return How many tiles are saved and the space they take.
     */
    Usage GetUsage();

    /**
     * @return If the last download attempt worked, a sign there's internet.
     */
    bool Online();

    /**
     * @brief Deletes every saved tile.
     */
    void DeleteAll();
};
} // namespace map
