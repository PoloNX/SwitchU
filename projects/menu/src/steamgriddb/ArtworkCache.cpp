#include "ArtworkCache.hpp"

#include "core/ChunkedIo.hpp"
#include "core/DebugLog.hpp"
#include "core/ReturnSnapshot.hpp"
#include "steamgriddb/BlockCompress.hpp"

#include <nxui/core/ImageDecode.hpp>
#include <nxui/third_party/stb/stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr std::uint32_t kArtworkCacheMagic = 0x43415553; // "SUAC"
constexpr std::uint32_t kArtworkCacheVersion = 1;
constexpr std::uint32_t kBc7CacheMagic = 0x43425553; // "SUBC"
constexpr std::uint32_t kBc7CacheVersion = 1;

// Decoded fit RGBA in RAM so neighbour poster warm after layout morph / folder
// close skips repeated SD .fit320x480.rgba-cache reads (~10–30ms; can spike
// multi-second under bus contention). Disk cache remains.
// ~8 MiB / 14 entries — enough for a single-row shelf neighbourhood without
// the thrash that landed when this was cut to 6 / 4 MiB.
constexpr std::size_t kFitRamMaxEntries = 14;
constexpr std::size_t kFitRamMaxBytes = 8ull * 1024ull * 1024ull;

struct ArtworkCacheHeader {
    std::uint32_t magic = kArtworkCacheMagic;
    std::uint32_t version = kArtworkCacheVersion;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t sourceSize = 0;
    std::int64_t sourceWriteTime = 0;
    std::uint64_t payloadSize = 0;
};
static_assert(sizeof(ArtworkCacheHeader) == 40);

struct Bc7CacheHeader {
    std::uint32_t magic = kBc7CacheMagic;
    std::uint32_t version = kBc7CacheVersion;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t gpuWidth = 0;
    std::uint32_t gpuHeight = 0;
    std::uint32_t format = 0;
    std::uint32_t sourceHash = 0;
    std::uint64_t sourceSize = 0;
    std::uint64_t payloadSize = 0;
    float luminance = -1.f;
    std::uint32_t reserved = 0;
    std::uint32_t reserved1 = 0;
    std::uint32_t reserved2 = 0;
};
static_assert(sizeof(Bc7CacheHeader) == 64);

// stbi_load reads through stdio about a kilobyte at a time, so a multi-MB
// SteamGridDB PNG cost thousands of SD round trips (load=561ms for a 4.4 MB
// logo). Read the file in large chunks and decode from memory instead.
// Size first: over 3840x2160 refused; 2 MiP+ decode one at a time.
stbi_uc* loadSourceRgba(const std::string& source, int& width, int& height,
                        int& channels) {
    std::ifstream input(source, std::ios::binary | std::ios::ate);
    if (!input) return nullptr;
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > (64ll << 20)) return nullptr;
    input.seekg(0);
    std::vector<stbi_uc> bytes(static_cast<std::size_t>(size));
    if (!switchu::io::readChunked(input, bytes.data(), bytes.size())) return nullptr;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                               &width, &height, &channels)
        || !nxui::image::sizeAllowed(width, height, source.c_str())) {
        return nullptr;
    }
    nxui::image::BigDecode one(width, height);
    return stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                 &width, &height, &channels, 4);
}

struct SourceStamp {
    std::uint64_t size = 0;
    std::int64_t writeTime = 0;
    bool valid = false;
};

// Last time a caller touched the artwork cache. Background BC7 writes wait
// for a quiet gap so they do not compete with the reads filling the screen.
std::atomic<std::int64_t> g_lastCacheActivityMs{0};

std::int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::atomic<bool> g_compressedWritesPaused{false};

void markCacheActivity() {
    g_lastCacheActivityMs.store(nowMs(), std::memory_order_relaxed);
}

SourceStamp sourceStamp(const std::string& path) {
    markCacheActivity();
    std::error_code ec;
    SourceStamp stamp;
    if (switchu::return_snapshot::active()) {
        const std::uint64_t size = switchu::return_snapshot::fileStamp(path);
        if (size != 0) {
            stamp.size = size;
            stamp.valid = true;
            return stamp;
        }
    }
    stamp.size = std::filesystem::file_size(path, ec);
    if (ec) return stamp;
    // Size only. last_write_time read differently on a HOME return before
    // time services were up, so every poster/hero cache was rebuilt (decode +
    // scale + 0.6-0.9 MB SD write each, 100-230 ms frames) although nothing
    // changed. SteamGridDbManager deletes the caches when it applies new art.
    stamp.valid = true;
    return stamp;
}

std::string cachePathFor(const std::string& source, int width, int height,
                         float focusX = 0.5f, float focusY = 0.5f,
                         bool fill = true, float zoom = 1.f) {
    const int fx = std::clamp(static_cast<int>(std::lround(focusX * 100.f)), 0, 100);
    const int fy = std::clamp(static_cast<int>(std::lround(focusY * 100.f)), 0, 100);
    const int z = std::clamp(static_cast<int>(std::lround(zoom * 100.f)), 100, 250);
    std::string path = source + "." + std::to_string(width) + "x" + std::to_string(height);
    // Keep the legacy key for fill + dead-center + 1x zoom so existing caches stay warm.
    if (!fill)
        path += ".contain";
    if (fx != 50 || fy != 50)
        path += ".fx" + std::to_string(fx) + "fy" + std::to_string(fy);
    if (z != 100)
        path += ".z" + std::to_string(z);
    path += ".rgba-cache";
    return path;
}

std::string fitCachePathFor(const std::string& source, int maxWidth, int maxHeight) {
    return source + ".fit" + std::to_string(maxWidth) + "x" + std::to_string(maxHeight)
        + ".rgba-cache";
}

std::string bc7PathFromRgba(const std::string& rgbaPath) {
    constexpr const char* kSuffix = ".rgba-cache";
    constexpr std::size_t kSuffixLen = 11;
    if (rgbaPath.size() >= kSuffixLen
        && rgbaPath.compare(rgbaPath.size() - kSuffixLen, kSuffixLen, kSuffix) == 0) {
        return rgbaPath.substr(0, rgbaPath.size() - kSuffixLen) + ".bc7-cache";
    }
    return rgbaPath + ".bc7-cache";
}

int align4(int value) {
    return (value + 3) & ~3;
}

std::uint64_t bc7PayloadBytes(int gpuWidth, int gpuHeight, steamgriddb::artwork::BlockFormat format) {
    if (gpuWidth <= 0 || gpuHeight <= 0 || (gpuWidth % 4) != 0 || (gpuHeight % 4) != 0)
        return 0;
    const std::uint64_t blocks =
        static_cast<std::uint64_t>(gpuWidth / 4) * static_cast<std::uint64_t>(gpuHeight / 4);
    return blocks * (format == steamgriddb::artwork::BlockFormat::Bc1 ? 8u : 16u);
}

std::string fitRamKey(const std::string& source, int maxWidth, int maxHeight) {
    return source + "\n" + std::to_string(maxWidth) + "x" + std::to_string(maxHeight);
}

struct FitRamEntry {
    std::string key;
    SourceStamp stamp;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

struct FitRamCache {
    std::mutex mutex;
    std::list<FitRamEntry> order; // front = most recently used
    std::unordered_map<std::string, std::list<FitRamEntry>::iterator> index;
    std::size_t bytes = 0;

    void evictIfNeeded() {
        while ((!order.empty())
               && (order.size() > kFitRamMaxEntries || bytes > kFitRamMaxBytes)) {
            const FitRamEntry& old = order.back();
            bytes -= old.rgba.size();
            index.erase(old.key);
            order.pop_back();
        }
    }

    bool tryGet(const std::string& key, const SourceStamp& stamp,
                std::vector<std::uint8_t>& rgba, int& outWidth, int& outHeight) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = index.find(key);
        if (found == index.end())
            return false;
        auto it = found->second;
        if (!stamp.valid
            || it->stamp.size != stamp.size
            || it->rgba.empty()) {
            bytes -= it->rgba.size();
            order.erase(it);
            index.erase(found);
            return false;
        }
        order.splice(order.begin(), order, it);
        rgba = it->rgba;
        outWidth = it->width;
        outHeight = it->height;
        return true;
    }

    void put(const std::string& key, const SourceStamp& stamp,
             int width, int height, const std::vector<std::uint8_t>& rgba) {
        if (!stamp.valid || width <= 0 || height <= 0 || rgba.empty())
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = index.find(key);
        if (found != index.end()) {
            bytes -= found->second->rgba.size();
            order.erase(found->second);
            index.erase(found);
        }
        order.push_front(FitRamEntry{key, stamp, width, height, rgba});
        index[key] = order.begin();
        bytes += rgba.size();
        evictIfNeeded();
    }

    void erase(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = index.find(key);
        if (found == index.end())
            return;
        bytes -= found->second->rgba.size();
        order.erase(found->second);
        index.erase(found);
    }
};

FitRamCache& fitRamCache() {
    static FitRamCache cache;
    return cache;
}

bool loadFit(const std::string& source, int maxWidth, int maxHeight,
             std::vector<std::uint8_t>& rgba, int& outWidth, int& outHeight) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid) return false;
    const std::string ramKey = fitRamKey(source, maxWidth, maxHeight);
    if (fitRamCache().tryGet(ramKey, stamp, rgba, outWidth, outHeight)) {
        DebugLog::log("[steamgriddb-ui] fit ram hit path=%s %dx%d",
                      source.c_str(), outWidth, outHeight);
        return true;
    }

    const std::string cachePath = fitCachePathFor(source, maxWidth, maxHeight);
    const auto started = std::chrono::steady_clock::now();
    std::ifstream input(cachePath, std::ios::binary);
    if (!input) return false;

    ArtworkCacheHeader header{};
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!input || header.magic != kArtworkCacheMagic
        || header.version != kArtworkCacheVersion
        || header.width == 0 || header.height == 0
        || header.width > static_cast<std::uint32_t>(maxWidth)
        || header.height > static_cast<std::uint32_t>(maxHeight)
        || header.sourceSize != stamp.size
        || header.payloadSize
            != static_cast<std::uint64_t>(header.width) * header.height * 4ULL) {
        return false;
    }

    rgba.resize(static_cast<std::size_t>(header.payloadSize));
    if (!switchu::io::readChunked(input, rgba.data(), rgba.size())) {
        rgba.clear();
        return false;
    }
    outWidth = static_cast<int>(header.width);
    outHeight = static_cast<int>(header.height);
    fitRamCache().put(ramKey, stamp, outWidth, outHeight, rgba);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] fit cache hit path=%s %dx%d read=%ldms",
                  cachePath.c_str(), outWidth, outHeight, elapsed);
    return true;
}

void saveFit(const std::string& source, int maxWidth, int maxHeight,
             int width, int height, const std::vector<std::uint8_t>& rgba) {
    const SourceStamp stamp = sourceStamp(source);
    const std::uint64_t expected = static_cast<std::uint64_t>(width)
                                 * static_cast<std::uint64_t>(height) * 4ULL;
    if (!stamp.valid || width <= 0 || height <= 0 || width > maxWidth
        || height > maxHeight || rgba.size() != expected) {
        return;
    }

    ArtworkCacheHeader header;
    header.width = static_cast<std::uint32_t>(width);
    header.height = static_cast<std::uint32_t>(height);
    header.sourceSize = stamp.size;
    header.sourceWriteTime = stamp.writeTime;
    header.payloadSize = expected;

    const std::string cachePath = fitCachePathFor(source, maxWidth, maxHeight);
    const std::string temporaryPath = cachePath + ".tmp";
    const auto started = std::chrono::steady_clock::now();
    std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!output) return;
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    switchu::io::writeChunked(output, rgba.data(), rgba.size());
    output.close();
    if (!output) {
        std::error_code cleanupEc;
        std::filesystem::remove(temporaryPath, cleanupEc);
        return;
    }
    std::error_code ec;
    std::filesystem::remove(cachePath, ec);
    ec.clear();
    std::filesystem::rename(temporaryPath, cachePath, ec);
    if (ec) {
        std::filesystem::remove(temporaryPath, ec);
        return;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] fit cache saved path=%s %dx%d write=%ldms",
                  cachePath.c_str(), width, height, elapsed);
}

bool load(const std::string& source, int width, int height,
          std::vector<std::uint8_t>& rgba, float focusX, float focusY, bool fill,
          float zoom) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid) return false;
    const std::string cachePath = cachePathFor(source, width, height, focusX, focusY, fill, zoom);
    const auto started = std::chrono::steady_clock::now();
    std::ifstream input(cachePath, std::ios::binary);
    if (!input) return false;

    ArtworkCacheHeader header{};
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    const std::uint64_t expected = static_cast<std::uint64_t>(width)
                                 * static_cast<std::uint64_t>(height) * 4ULL;
    if (!input || header.magic != kArtworkCacheMagic
        || header.version != kArtworkCacheVersion
        || header.width != static_cast<std::uint32_t>(width)
        || header.height != static_cast<std::uint32_t>(height)
        || header.sourceSize != stamp.size
        || header.payloadSize != expected) {
        return false;
    }

    rgba.resize(static_cast<std::size_t>(expected));
    if (!switchu::io::readChunked(input, rgba.data(), rgba.size())) {
        rgba.clear();
        return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] raw cache hit path=%s bytes=%llu read=%ldms",
                  cachePath.c_str(), static_cast<unsigned long long>(expected), elapsed);
    return true;
}

void save(const std::string& source, int width, int height,
          const std::vector<std::uint8_t>& rgba, float focusX, float focusY, bool fill,
          float zoom) {
    const SourceStamp stamp = sourceStamp(source);
    const std::uint64_t expected = static_cast<std::uint64_t>(width)
                                 * static_cast<std::uint64_t>(height) * 4ULL;
    if (!stamp.valid || rgba.size() != expected) return;

    ArtworkCacheHeader header;
    header.width = static_cast<std::uint32_t>(width);
    header.height = static_cast<std::uint32_t>(height);
    header.sourceSize = stamp.size;
    header.sourceWriteTime = stamp.writeTime;
    header.payloadSize = expected;

    const std::string cachePath = cachePathFor(source, width, height, focusX, focusY, fill, zoom);
    const std::string temporaryPath = cachePath + ".tmp";
    const auto started = std::chrono::steady_clock::now();
    std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!output) return;
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    switchu::io::writeChunked(output, rgba.data(), rgba.size());
    output.close();
    if (!output) {
        std::error_code cleanupEc;
        std::filesystem::remove(temporaryPath, cleanupEc);
        return;
    }
    std::error_code ec;
    std::filesystem::remove(cachePath, ec);
    ec.clear();
    std::filesystem::rename(temporaryPath, cachePath, ec);
    if (ec) {
        std::filesystem::remove(temporaryPath, ec);
        return;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] raw cache saved path=%s bytes=%llu write=%ldms",
                  cachePath.c_str(), static_cast<unsigned long long>(expected), elapsed);
}

void snapshotBc7(const std::string& cachePath, const Bc7CacheHeader& header,
                 const std::vector<std::uint8_t>& blocks) {
    // Full-screen art reads about as fast from its own file as from the bundle.
    if (!switchu::return_snapshot::active() || blocks.size() > 300u * 1024u)
        return;
    switchu::return_snapshot::Blob blob(sizeof(header) + blocks.size());
    std::memcpy(blob.data(), &header, sizeof(header));
    std::memcpy(blob.data() + sizeof(header), blocks.data(), blocks.size());
    switchu::return_snapshot::put(cachePath, header.sourceSize, blob);
}

bool loadBc7FromSnapshot(const std::string& cachePath, std::uint64_t sourceSize,
                         std::uint32_t sourceHash, steamgriddb::artwork::CompressedImage& out,
                         float* luminance) {
    switchu::return_snapshot::Blob blob;
    if (!switchu::return_snapshot::get(cachePath, sourceSize, blob)
        || blob.size() <= sizeof(Bc7CacheHeader))
        return false;
    Bc7CacheHeader header;
    std::memcpy(&header, blob.data(), sizeof(header));
    const auto format = static_cast<steamgriddb::artwork::BlockFormat>(header.format);
    const std::uint64_t expected = bc7PayloadBytes(
        static_cast<int>(header.gpuWidth), static_cast<int>(header.gpuHeight), format);
    if (header.magic != kBc7CacheMagic || header.version != kBc7CacheVersion
        || header.width == 0 || header.height == 0
        || header.gpuWidth != static_cast<std::uint32_t>(align4(static_cast<int>(header.width)))
        || header.gpuHeight != static_cast<std::uint32_t>(align4(static_cast<int>(header.height)))
        || (format != steamgriddb::artwork::BlockFormat::Bc7
            && format != steamgriddb::artwork::BlockFormat::Bc1)
        || expected == 0 || header.payloadSize != expected
        || blob.size() - sizeof(header) != expected
        || (sourceHash != 0 && header.sourceHash != sourceHash))
        return false;
    out.blocks.assign(blob.begin() + sizeof(header), blob.end());
    out.format = format;
    out.width = static_cast<int>(header.width);
    out.height = static_cast<int>(header.height);
    out.gpuWidth = static_cast<int>(header.gpuWidth);
    out.gpuHeight = static_cast<int>(header.gpuHeight);
    if (luminance)
        *luminance = header.luminance;
    return true;
}

bool loadBc7FileFromDisk(const std::string& cachePath, std::uint64_t sourceSize,
                         std::uint32_t sourceHash, steamgriddb::artwork::CompressedImage& out,
                         float* luminance) {
    out = {};
    const auto started = std::chrono::steady_clock::now();
    std::ifstream input(cachePath, std::ios::binary);
    if (!input)
        return false;

    Bc7CacheHeader header{};
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    const auto format = static_cast<steamgriddb::artwork::BlockFormat>(header.format);
    const std::uint64_t expected = bc7PayloadBytes(
        static_cast<int>(header.gpuWidth), static_cast<int>(header.gpuHeight), format);
    if (!input || header.magic != kBc7CacheMagic
        || header.version != kBc7CacheVersion
        || header.width == 0 || header.height == 0
        || header.gpuWidth != static_cast<std::uint32_t>(align4(static_cast<int>(header.width)))
        || header.gpuHeight != static_cast<std::uint32_t>(align4(static_cast<int>(header.height)))
        || (format != steamgriddb::artwork::BlockFormat::Bc7
            && format != steamgriddb::artwork::BlockFormat::Bc1)
        || expected == 0 || header.payloadSize != expected
        || (sourceSize != 0 && header.sourceSize != sourceSize)
        || (sourceHash != 0 && header.sourceHash != sourceHash)) {
        return false;
    }

    out.blocks.resize(static_cast<std::size_t>(header.payloadSize));
    if (!switchu::io::readChunked(input, out.blocks.data(), out.blocks.size())) {
        out = {};
        return false;
    }
    out.format = format;
    out.width = static_cast<int>(header.width);
    out.height = static_cast<int>(header.height);
    out.gpuWidth = static_cast<int>(header.gpuWidth);
    out.gpuHeight = static_cast<int>(header.gpuHeight);
    if (luminance)
        *luminance = header.luminance;
    if (sourceSize != 0)
        snapshotBc7(cachePath, header, out.blocks);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] bc7 cache hit path=%s %dx%d bytes=%llu read=%ldms",
                  cachePath.c_str(), out.width, out.height,
                  static_cast<unsigned long long>(header.payloadSize), elapsed);
    return true;
}

bool writeBc7File(const std::string& cachePath, std::uint64_t sourceSize,
                  std::uint32_t sourceHash,
                  const steamgriddb::artwork::CompressedImage& compressed,
                  float luminance) {
    const std::uint64_t expected = compressed.blocks.size();

    Bc7CacheHeader header;
    header.width = static_cast<std::uint32_t>(compressed.width);
    header.height = static_cast<std::uint32_t>(compressed.height);
    header.gpuWidth = static_cast<std::uint32_t>(compressed.gpuWidth);
    header.gpuHeight = static_cast<std::uint32_t>(compressed.gpuHeight);
    header.format = static_cast<std::uint32_t>(compressed.format);
    header.sourceHash = sourceHash;
    header.sourceSize = sourceSize;
    header.payloadSize = expected;
    header.luminance = luminance;

    const std::string temporaryPath = cachePath + ".tmp";
    const auto started = std::chrono::steady_clock::now();
    std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
    if (!output)
        return false;
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    switchu::io::writeChunked(output, compressed.blocks.data(), compressed.blocks.size());
    output.close();
    if (!output) {
        std::error_code cleanupEc;
        std::filesystem::remove(temporaryPath, cleanupEc);
        return false;
    }
    std::error_code ec;
    std::filesystem::remove(cachePath, ec);
    ec.clear();
    std::filesystem::rename(temporaryPath, cachePath, ec);
    if (ec) {
        std::filesystem::remove(temporaryPath, ec);
        return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    DebugLog::log("[steamgriddb-ui] bc7 cache saved path=%s %dx%d bytes=%llu write=%ldms",
                  cachePath.c_str(), compressed.width, compressed.height,
                  static_cast<unsigned long long>(expected), elapsed);
    return true;
}

constexpr std::size_t kBc7QueueMaxBytes = 12ull * 1024ull * 1024ull;
constexpr std::int64_t kBc7QuietMs = 600;
constexpr std::int64_t kBc7WriteGapMs = 120;

struct Bc7Write {
    std::string cachePath;
    std::string sourcePath; // empty for path-keyed files
    std::uint64_t sourceSize = 0;
    std::uint32_t sourceHash = 0;
    float luminance = -1.f;
    steamgriddb::artwork::CompressedImage image;
    std::int64_t queuedAt = 0;
    bool cancelled = false;
};

struct Bc7Written {
    std::uint64_t sourceSize = 0;
    std::uint32_t sourceHash = 0;
    bool hasLuminance = false;
};

bool startsWith(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

// One background writer for every BC7 sidecar. Callers return immediately and
// loads of a queued sidecar are served from RAM.
class Bc7Writer {
public:
    void enqueue(const std::string& cachePath, const std::string& sourcePath,
                 std::uint64_t sourceSize, std::uint32_t sourceHash,
                 const steamgriddb::artwork::CompressedImage& compressed, float luminance) {
        if (compressed.blocks.empty() || compressed.width <= 0 || compressed.height <= 0)
            return;
        const std::uint64_t expected = bc7PayloadBytes(
            compressed.gpuWidth, compressed.gpuHeight, compressed.format);
        if (expected == 0 || compressed.blocks.size() != expected)
            return;
        if (sourceSize != 0 && switchu::return_snapshot::active()) {
            Bc7CacheHeader header;
            header.width = static_cast<std::uint32_t>(compressed.width);
            header.height = static_cast<std::uint32_t>(compressed.height);
            header.gpuWidth = static_cast<std::uint32_t>(compressed.gpuWidth);
            header.gpuHeight = static_cast<std::uint32_t>(compressed.gpuHeight);
            header.format = static_cast<std::uint32_t>(compressed.format);
            header.sourceHash = sourceHash;
            header.sourceSize = sourceSize;
            header.payloadSize = expected;
            header.luminance = luminance;
            snapshotBc7(cachePath, header, compressed.blocks);
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stop)
            return;
        const auto same = [&](const Bc7Write& w) {
            return !w.cancelled && w.sourceSize == sourceSize && w.sourceHash == sourceHash
                && (luminance < 0.f || w.luminance >= 0.f);
        };
        if (m_active && m_active->cachePath == cachePath && same(*m_active))
            return;
        for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
            if ((*it)->cachePath != cachePath)
                continue;
            if (same(**it))
                return;
            m_bytes -= (*it)->image.blocks.size();
            m_queue.erase(it);
            break;
        }
        const auto done = m_written.find(cachePath);
        if (done != m_written.end() && done->second.sourceSize == sourceSize
            && done->second.sourceHash == sourceHash
            && (luminance < 0.f || done->second.hasLuminance))
            return;
        if (m_bytes + compressed.blocks.size() > kBc7QueueMaxBytes)
            return; // Rebuilt on a later visit.
        if (!switchu::return_snapshot::active())
            switchu::return_snapshot::invalidateKnown(cachePath);

        auto write = std::make_shared<Bc7Write>();
        write->cachePath = cachePath;
        write->sourcePath = sourcePath;
        write->sourceSize = sourceSize;
        write->sourceHash = sourceHash;
        write->luminance = luminance;
        write->image = compressed;
        write->queuedAt = nowMs();
        m_bytes += compressed.blocks.size();
        m_queue.push_back(std::move(write));
        if (!m_thread.joinable())
            m_thread = std::thread([this]() { run(); });
        m_cv.notify_one();
    }

    bool tryGet(const std::string& cachePath, std::uint64_t sourceSize,
                std::uint32_t sourceHash, steamgriddb::artwork::CompressedImage& out,
                float* luminance) {
        std::lock_guard<std::mutex> lock(m_mutex);
        const Bc7Write* found = nullptr;
        for (const auto& w : m_queue) {
            if (w->cachePath == cachePath) {
                found = w.get();
                break;
            }
        }
        if (!found && m_active && !m_active->cancelled && m_active->cachePath == cachePath)
            found = m_active.get();
        if (!found)
            return false;
        if ((sourceSize != 0 && found->sourceSize != sourceSize)
            || (sourceHash != 0 && found->sourceHash != sourceHash))
            return false;
        out = found->image;
        if (luminance)
            *luminance = found->luminance;
        return true;
    }

    void forgetWritten(const std::string& cachePath) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_written.erase(cachePath);
    }

    void drop(const std::string& prefix) {
        switchu::return_snapshot::invalidate(prefix);
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_queue.begin(); it != m_queue.end();) {
            if (startsWith((*it)->cachePath, prefix)) {
                m_bytes -= (*it)->image.blocks.size();
                it = m_queue.erase(it);
            } else {
                ++it;
            }
        }
        if (m_active && startsWith(m_active->cachePath, prefix))
            m_active->cancelled = true;
        for (auto it = m_written.begin(); it != m_written.end();) {
            if (startsWith(it->first, prefix))
                it = m_written.erase(it);
            else
                ++it;
        }
    }

    void wake() {
        m_cv.notify_all();
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
            m_queue.clear();
            m_bytes = 0;
        }
        m_cv.notify_all();
        if (m_thread.joinable())
            m_thread.join();
    }

private:
    void run() {
        bool iconDirReady = false;
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_stop) {
            if (m_queue.empty()) {
                m_cv.wait(lock, [this]() { return m_stop || !m_queue.empty(); });
                continue;
            }
            const std::int64_t now = nowMs();
            const std::int64_t quiet = now - g_lastCacheActivityMs.load(std::memory_order_relaxed);
            // Stay off the SD while HOME is still loading or the player is
            // browsing. The old 4s max-defer forced writes during folder open
            // and those writes stalled the UI for seconds.
            if (g_compressedWritesPaused.load(std::memory_order_relaxed)
                || quiet < kBc7QuietMs) {
                const std::int64_t waitMs = g_compressedWritesPaused.load(std::memory_order_relaxed)
                    ? 50
                    : (kBc7QuietMs - quiet);
                m_cv.wait_for(lock, std::chrono::milliseconds(std::max<std::int64_t>(1, waitMs)),
                    [this]() { return m_stop; });
                continue;
            }

            m_active = std::move(m_queue.front());
            m_queue.pop_front();
            m_bytes -= m_active->image.blocks.size();
            const std::shared_ptr<Bc7Write> write = m_active;
            lock.unlock();

            bool ok = false;
            std::error_code ec;
            bool sourceMatches = true;
            if (!write->sourcePath.empty()) {
                const auto size = std::filesystem::file_size(write->sourcePath, ec);
                sourceMatches = !ec && size == write->sourceSize;
            }
            if (sourceMatches) {
                constexpr const char* kIconDir = "sdmc:/config/SwitchU/icon_bc7";
                if (!iconDirReady && startsWith(write->cachePath, kIconDir)) {
                    ec.clear();
                    std::filesystem::create_directories(kIconDir, ec);
                    iconDirReady = !ec;
                }
                ok = writeBc7File(write->cachePath, write->sourceSize, write->sourceHash,
                                  write->image, write->luminance);
            }

            lock.lock();
            if (write->cancelled) {
                lock.unlock();
                ec.clear();
                std::filesystem::remove(write->cachePath, ec);
                lock.lock();
            } else if (ok) {
                m_written[write->cachePath] = Bc7Written{
                    write->sourceSize, write->sourceHash, write->luminance >= 0.f};
            }
            m_active.reset();
            if (!m_stop && !m_queue.empty()) {
                m_cv.wait_for(lock, std::chrono::milliseconds(kBc7WriteGapMs),
                              [this]() { return m_stop; });
            }
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<std::shared_ptr<Bc7Write>> m_queue;
    std::shared_ptr<Bc7Write> m_active;
    std::unordered_map<std::string, Bc7Written> m_written;
    std::size_t m_bytes = 0;
    std::thread m_thread;
    bool m_stop = false;
};

Bc7Writer& bc7Writer() {
    // Intentionally leaked: stopCompressedWriter() joins the thread at exit.
    static Bc7Writer* writer = new Bc7Writer();
    return *writer;
}

bool loadBc7File(const std::string& cachePath, std::uint64_t sourceSize,
                 std::uint32_t sourceHash, steamgriddb::artwork::CompressedImage& out,
                 float* luminance) {
    markCacheActivity();
    if (bc7Writer().tryGet(cachePath, sourceSize, sourceHash, out, luminance))
        return true;
    if (sourceSize != 0 && loadBc7FromSnapshot(cachePath, sourceSize, sourceHash, out, luminance))
        return true;
    if (loadBc7FileFromDisk(cachePath, sourceSize, sourceHash, out, luminance))
        return true;
    bc7Writer().forgetWritten(cachePath);
    return false;
}

} // namespace

namespace steamgriddb::artwork {

DecodedImage decode(const std::string& source, int outputWidth, int outputHeight,
                    bool fill, float focusX, float focusY, float zoom, bool writeCache) {
    DecodedImage out;
    out.width = std::max(1, outputWidth);
    out.height = std::max(1, outputHeight);
    focusX = std::clamp(focusX, 0.f, 1.f);
    focusY = std::clamp(focusY, 0.f, 1.f);
    zoom = std::clamp(zoom, 1.f, 2.5f);
    if (load(source, out.width, out.height, out.rgba, focusX, focusY, fill, zoom)) return out;

    const auto loadStarted = std::chrono::steady_clock::now();
    int width = 0, height = 0, channels = 0;
    stbi_uc* raw = loadSourceRgba(source, width, height, channels);
    if (!raw || width <= 0 || height <= 0) {
        if (raw) stbi_image_free(raw);
        return out;
    }
    const auto loadedAt = std::chrono::steady_clock::now();

    if (width == out.width && height == out.height && zoom <= 1.001f) {
        out.rgba.assign(raw, raw + static_cast<std::size_t>(width) * height * 4);
        stbi_image_free(raw);
        if (writeCache)
            save(source, out.width, out.height, out.rgba, focusX, focusY, fill, zoom);
        DebugLog::log("[steamgriddb-ui] image path=%s source=%dx%d load=%ldms scale=0ms",
                      source.c_str(), width, height,
                      std::chrono::duration_cast<std::chrono::milliseconds>(
                          loadedAt - loadStarted).count());
        return out;
    }

    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height * 4, 0);
    const float scaleX = static_cast<float>(out.width) / width;
    const float scaleY = static_cast<float>(out.height) / height;
    const float scale = (fill ? std::max(scaleX, scaleY) : std::min(scaleX, scaleY)) * zoom;
    const float drawnWidth = width * scale;
    const float drawnHeight = height * scale;
    // Focus pans cover crops (fill) and letterbox placement (contain).
    const float offsetX = (out.width - drawnWidth) * focusX;
    const float offsetY = (out.height - drawnHeight) * focusY;
    const float inverseScale = 1.f / scale;

    std::vector<int> sourceXs(static_cast<std::size_t>(out.width), -1);
    std::vector<int> sourceYs(static_cast<std::size_t>(out.height), -1);
    for (int x = 0; x < out.width; ++x) {
        const float pixel = (x - offsetX) * inverseScale;
        if (fill || (pixel >= 0.f && pixel < width))
            sourceXs[static_cast<std::size_t>(x)] =
                std::clamp(static_cast<int>(pixel), 0, width - 1);
    }
    for (int y = 0; y < out.height; ++y) {
        const float pixel = (y - offsetY) * inverseScale;
        if (fill || (pixel >= 0.f && pixel < height))
            sourceYs[static_cast<std::size_t>(y)] =
                std::clamp(static_cast<int>(pixel), 0, height - 1);
    }

    const auto* sourcePixels = reinterpret_cast<const std::uint32_t*>(raw);
    auto* destinationPixels = reinterpret_cast<std::uint32_t*>(out.rgba.data());
    for (int y = 0; y < out.height; ++y) {
        const int sourceY = sourceYs[static_cast<std::size_t>(y)];
        if (sourceY < 0) continue;
        auto* destinationRow = destinationPixels + static_cast<std::size_t>(y) * out.width;
        const auto* sourceRow = sourcePixels + static_cast<std::size_t>(sourceY) * width;
        for (int x = 0; x < out.width; ++x) {
            const int sourceX = sourceXs[static_cast<std::size_t>(x)];
            if (sourceX >= 0) destinationRow[x] = sourceRow[sourceX];
        }
    }
    const auto scaledAt = std::chrono::steady_clock::now();
    stbi_image_free(raw);
    if (writeCache)
        save(source, out.width, out.height, out.rgba, focusX, focusY, fill, zoom);
    DebugLog::log("[steamgriddb-ui] image path=%s source=%dx%d load=%ldms scale=%ldms",
                  source.c_str(), width, height,
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      loadedAt - loadStarted).count(),
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      scaledAt - loadedAt).count());
    return out;
}

bool prepare(const std::string& source, int outputWidth, int outputHeight, bool fill,
             float focusX, float focusY, float zoom) {
    if (!loadCompressed(source, outputWidth, outputHeight, fill, focusX, focusY, zoom).blocks.empty())
        return true;
    const auto decoded = decode(source, outputWidth, outputHeight, fill, focusX, focusY, zoom,
                                /*writeCache=*/false);
    if (decoded.rgba.empty())
        return false;
    persistCompressed(source, decoded.width, decoded.height, fill, focusX, focusY, zoom,
                      compressRgba(decoded.rgba.data(), decoded.width, decoded.height));
    return true;
}

void remove(const std::string& source, int outputWidth, int outputHeight) {
    std::error_code ec;
    std::filesystem::remove(cachePathFor(source, outputWidth, outputHeight), ec);
    removeCompressed(source, outputWidth, outputHeight);
}

DecodedImage decodeFit(const std::string& source, int maxWidth, int maxHeight,
                       bool writeCache) {
    DecodedImage out;
    const int limitW = std::max(1, maxWidth);
    const int limitH = std::max(1, maxHeight);
    if (loadFit(source, limitW, limitH, out.rgba, out.width, out.height))
        return out;

    const auto loadStarted = std::chrono::steady_clock::now();
    int width = 0, height = 0, channels = 0;
    stbi_uc* raw = loadSourceRgba(source, width, height, channels);
    if (!raw || width <= 0 || height <= 0) {
        if (raw) stbi_image_free(raw);
        return out;
    }
    const auto loadedAt = std::chrono::steady_clock::now();

    int dstW = width;
    int dstH = height;
    if (width > limitW || height > limitH) {
        const float scale = std::min(static_cast<float>(limitW) / static_cast<float>(width),
                                     static_cast<float>(limitH) / static_cast<float>(height));
        dstW = std::max(1, static_cast<int>(static_cast<float>(width) * scale + 0.5f));
        dstH = std::max(1, static_cast<int>(static_cast<float>(height) * scale + 0.5f));
    }

    out.width = dstW;
    out.height = dstH;
    const SourceStamp stamp = sourceStamp(source);
    const std::string ramKey = fitRamKey(source, limitW, limitH);
    if (dstW == width && dstH == height) {
        out.rgba.assign(raw, raw + static_cast<std::size_t>(width) * height * 4);
        stbi_image_free(raw);
        if (writeCache)
            saveFit(source, limitW, limitH, out.width, out.height, out.rgba);
        fitRamCache().put(ramKey, stamp, out.width, out.height, out.rgba);
        DebugLog::log("[steamgriddb-ui] fit path=%s source=%dx%d load=%ldms scale=0ms",
                      source.c_str(), width, height,
                      std::chrono::duration_cast<std::chrono::milliseconds>(
                          loadedAt - loadStarted).count());
        return out;
    }

    out.rgba.assign(static_cast<std::size_t>(dstW) * dstH * 4, 0);
    const float scaleX = static_cast<float>(width) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(height) / static_cast<float>(dstH);
    for (int y = 0; y < dstH; ++y) {
        const float srcYf = (static_cast<float>(y) + 0.5f) * scaleY - 0.5f;
        int y0 = static_cast<int>(srcYf);
        if (y0 < 0) y0 = 0;
        int y1 = y0 + 1;
        if (y1 >= height) y1 = height - 1;
        const float fy = srcYf - static_cast<float>(y0);
        for (int x = 0; x < dstW; ++x) {
            const float srcXf = (static_cast<float>(x) + 0.5f) * scaleX - 0.5f;
            int x0 = static_cast<int>(srcXf);
            if (x0 < 0) x0 = 0;
            int x1 = x0 + 1;
            if (x1 >= width) x1 = width - 1;
            const float fx = srcXf - static_cast<float>(x0);
            const std::uint8_t* p00 = raw + (static_cast<std::size_t>(y0) * width + x0) * 4;
            const std::uint8_t* p10 = raw + (static_cast<std::size_t>(y0) * width + x1) * 4;
            const std::uint8_t* p01 = raw + (static_cast<std::size_t>(y1) * width + x0) * 4;
            const std::uint8_t* p11 = raw + (static_cast<std::size_t>(y1) * width + x1) * 4;
            std::uint8_t* dst = out.rgba.data()
                + (static_cast<std::size_t>(y) * dstW + x) * 4;
            for (int c = 0; c < 4; ++c) {
                dst[c] = static_cast<std::uint8_t>(
                    p00[c] * (1.f - fx) * (1.f - fy)
                    + p10[c] * fx * (1.f - fy)
                    + p01[c] * (1.f - fx) * fy
                    + p11[c] * fx * fy + 0.5f);
            }
        }
    }
    stbi_image_free(raw);
    if (writeCache)
        saveFit(source, limitW, limitH, out.width, out.height, out.rgba);
    fitRamCache().put(ramKey, stamp, out.width, out.height, out.rgba);
    DebugLog::log("[steamgriddb-ui] fit path=%s source=%dx%d -> %dx%d load=%ldms scale=%ldms",
                  source.c_str(), width, height, dstW, dstH,
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      loadedAt - loadStarted).count(),
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - loadedAt).count());
    return out;
}

bool prepareFit(const std::string& source, int maxWidth, int maxHeight) {
    if (!loadCompressedFit(source, maxWidth, maxHeight).blocks.empty())
        return true;
    const auto decoded = decodeFit(source, maxWidth, maxHeight, /*writeCache=*/false);
    if (decoded.rgba.empty())
        return false;
    persistCompressedFit(source, maxWidth, maxHeight,
                         compressRgba(decoded.rgba.data(), decoded.width, decoded.height));
    return true;
}

void removeFit(const std::string& source, int maxWidth, int maxHeight) {
    fitRamCache().erase(fitRamKey(source, maxWidth, maxHeight));
    std::error_code ec;
    std::filesystem::remove(fitCachePathFor(source, maxWidth, maxHeight), ec);
    removeCompressedFit(source, maxWidth, maxHeight);
}

CompressedImage loadCompressed(const std::string& source, int width, int height,
                               bool fill, float focusX, float focusY, float zoom,
                               float* luminance) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid)
        return {};
    CompressedImage out;
    if (!loadBc7File(bc7PathFromRgba(cachePathFor(source, width, height, focusX, focusY, fill, zoom)),
                     stamp.size, 0, out, luminance))
        return {};
    if (out.width != width || out.height != height)
        return {};
    return out;
}

CompressedImage loadCompressedFit(const std::string& source, int maxWidth, int maxHeight) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid)
        return {};
    CompressedImage out;
    if (!loadBc7File(bc7PathFromRgba(fitCachePathFor(source, maxWidth, maxHeight)),
                     stamp.size, 0, out, nullptr))
        return {};
    if (out.width <= 0 || out.height <= 0
        || out.width > maxWidth || out.height > maxHeight)
        return {};
    return out;
}

void persistCompressed(const std::string& source, int width, int height,
                       bool fill, float focusX, float focusY, float zoom,
                       const CompressedImage& compressed, float luminance) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid || compressed.blocks.empty())
        return;
    if (compressed.width != width || compressed.height != height)
        return;
    bc7Writer().enqueue(
        bc7PathFromRgba(cachePathFor(source, width, height, focusX, focusY, fill, zoom)),
        source, stamp.size, 0, compressed, luminance);
}

void persistCompressedFit(const std::string& source, int maxWidth, int maxHeight,
                          const CompressedImage& compressed) {
    const SourceStamp stamp = sourceStamp(source);
    if (!stamp.valid || compressed.blocks.empty())
        return;
    if (compressed.width <= 0 || compressed.height <= 0
        || compressed.width > maxWidth || compressed.height > maxHeight)
        return;
    bc7Writer().enqueue(bc7PathFromRgba(fitCachePathFor(source, maxWidth, maxHeight)),
                        source, stamp.size, 0, compressed, -1.f);
}

CompressedImage loadCompressedFile(const std::string& cachePath,
                                   std::uint64_t sourceSize,
                                   std::uint32_t sourceHash) {
    CompressedImage out;
    if (!loadBc7File(cachePath, sourceSize, sourceHash, out, nullptr))
        return {};
    return out;
}

void persistCompressedFile(const std::string& cachePath, std::uint64_t sourceSize,
                           const CompressedImage& compressed,
                           std::uint32_t sourceHash, float luminance) {
    bc7Writer().enqueue(cachePath, {}, sourceSize, sourceHash, compressed, luminance);
}

void dropPendingCompressedWrites(const std::string& pathPrefix) {
    bc7Writer().drop(pathPrefix);
}

void stopCompressedWriter() {
    bc7Writer().stop();
}

void noteCacheActivity() {
    markCacheActivity();
}

void setCompressedWritesPaused(bool paused) {
    const bool previous = g_compressedWritesPaused.exchange(paused, std::memory_order_relaxed);
    if (previous != paused)
        bc7Writer().wake();
}

std::uint32_t hashBytes(const std::uint8_t* data, std::size_t size) {
    std::uint32_t hash = 2166136261u;
    if (!data)
        return hash;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

void removeCompressed(const std::string& source, int outputWidth, int outputHeight) {
    const std::string path = bc7PathFromRgba(cachePathFor(source, outputWidth, outputHeight));
    bc7Writer().drop(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void removeCompressedFit(const std::string& source, int maxWidth, int maxHeight) {
    const std::string path = bc7PathFromRgba(fitCachePathFor(source, maxWidth, maxHeight));
    bc7Writer().drop(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

} // namespace steamgriddb::artwork
