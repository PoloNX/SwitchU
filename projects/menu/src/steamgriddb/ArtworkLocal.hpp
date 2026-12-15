#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// User-supplied artwork from sdmc:/config/SwitchU/artwork/ (JPG / PNG / WebP).
namespace steamgriddb::local {

enum class LocalImageFormat { Jpeg, Png, Webp, Unknown };

inline constexpr const char* kLocalArtworkRoot = "sdmc:/config/SwitchU/artwork";
inline constexpr std::uint64_t kLocalArtworkMaxBytes = 12ull * 1024ull * 1024ull;
inline constexpr int kLocalArtworkMaxWidth = 3840;
inline constexpr int kLocalArtworkMaxHeight = 2160;

LocalImageFormat sniffLocalImageFormat(const std::uint8_t* bytes, std::size_t size);
LocalImageFormat sniffLocalImageFormat(const std::string& path);

struct LocalValidation {
    bool ok = false;
    std::string error;
    LocalImageFormat format = LocalImageFormat::Unknown;
    int width = 0;
    int height = 0;
    std::uint64_t bytes = 0;
};

LocalValidation validateLocalArtworkFile(const std::string& path);

/// Shallow, sorted list of files in kLocalArtworkRoot with an allowed extension.
std::vector<std::string> listLocalArtworkFiles();

/// Bytes to store as a *.img: JPEG / PNG copied as-is, WebP re-encoded to PNG.
bool readLocalArtworkForStorage(const std::string& path, std::vector<std::uint8_t>& out,
                                std::string& error);

/// Decoded RGBA for picker thumbnails (any allowed format), at most maxSide per side.
bool decodeLocalThumbnail(const std::string& path, int maxSide,
                          std::vector<std::uint8_t>& rgba, int& width, int& height);

} // namespace steamgriddb::local
