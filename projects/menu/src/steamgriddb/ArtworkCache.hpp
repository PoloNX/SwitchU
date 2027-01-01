#pragma once

#include "BlockCompress.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace steamgriddb::artwork {

struct DecodedImage {
    std::vector<std::uint8_t> rgba;
    int width = 0;
    int height = 0;
};

// GPU-ready BC7 sidecar next to the matching *.rgba-cache. Same source stamp
// rules as the RGBA decode cache so a recrop or art apply misses both.
CompressedImage loadCompressed(const std::string& source, int width, int height,
                               bool fill = true, float focusX = 0.5f,
                               float focusY = 0.5f, float zoom = 1.f,
                               float* luminance = nullptr);
CompressedImage loadCompressedFit(const std::string& source, int maxWidth,
                                  int maxHeight);
void persistCompressed(const std::string& source, int width, int height,
                       bool fill, float focusX, float focusY, float zoom,
                       const CompressedImage& compressed,
                       float luminance = -1.f);
void persistCompressedFit(const std::string& source, int maxWidth, int maxHeight,
                          const CompressedImage& compressed);

// Path-keyed BC7 files (wallpaper, catalog icons). sourceSize 0 skips the stamp.
CompressedImage loadCompressedFile(const std::string& cachePath,
                                   std::uint64_t sourceSize = 0,
                                   std::uint32_t sourceHash = 0);
void persistCompressedFile(const std::string& cachePath, std::uint64_t sourceSize,
                           const CompressedImage& compressed,
                           std::uint32_t sourceHash = 0,
                           float luminance = -1.f);
std::uint32_t hashBytes(const std::uint8_t* data, std::size_t size);

// persistCompressed* queues the SD write on one background thread.
// Drop queued writes under pathPrefix before deleting those sidecars.
void dropPendingCompressedWrites(const std::string& pathPrefix);
void stopCompressedWriter();
// SD reads/decodes call this so background BC7 writes wait for a quiet gap.
void noteCacheActivity();
// Hold queued BC7 writes while HOME is still filling icons or the user is browsing.
void setCompressedWritesPaused(bool paused);

// focusX/focusY: cover-crop anchor in [0,1] (0.5 = center). Values <0.5 bias
// toward the left/top of the source when the fill crop has leftover on that axis.
// zoom >= 1 multiplies the fill/fit scale (1 = normal).
DecodedImage decode(const std::string& source, int outputWidth, int outputHeight,
                    bool fill, float focusX = 0.5f, float focusY = 0.5f,
                    float zoom = 1.f, bool writeCache = true);
bool prepare(const std::string& source, int outputWidth, int outputHeight, bool fill,
             float focusX = 0.5f, float focusY = 0.5f, float zoom = 1.f);
void remove(const std::string& source, int outputWidth, int outputHeight);

// Scale to fit inside maxWidth×maxHeight (no letterbox). Cache key is
// source.fit{maxW}x{maxH}.rgba-cache; payload size is the tight output.
DecodedImage decodeFit(const std::string& source, int maxWidth, int maxHeight,
                    bool writeCache = true);
bool prepareFit(const std::string& source, int maxWidth, int maxHeight);
void removeFit(const std::string& source, int maxWidth, int maxHeight);
void removeCompressed(const std::string& source, int width, int height);
void removeCompressedFit(const std::string& source, int maxWidth, int maxHeight);

} // namespace steamgriddb::artwork
