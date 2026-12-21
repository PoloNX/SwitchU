#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// User-supplied artwork from sdmc:/switch/SwitchU/artwork/ (JPG / PNG / WebP / ICO).
// Side-rail Icon Files browse uses kLocalIconsRoot (icon packs tree).
namespace steamgriddb::local {

enum class LocalImageFormat { Jpeg, Png, Webp, Ico, Unknown };

inline constexpr const char* kLocalArtworkRoot = "sdmc:/switch/SwitchU/artwork";
inline constexpr const char* kLocalIconsRoot = "sdmc:/switch/SwitchU/icons";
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

struct LocalEntry {
    std::string path;
    std::string name;
    bool isDirectory = false;
};

/// Create kLocalArtworkRoot if missing (best-effort).
bool ensureLocalArtworkRoot();
/// Create any browse root directory if missing (best-effort).
bool ensureLocalBrowseRoot(const std::string& root);

/// Shallow, sorted list of image files + subfolders in `directory`
/// (defaults to kLocalArtworkRoot). Folders first, then files.
std::vector<LocalEntry> listLocalArtworkEntries(
    const std::string& directory = kLocalArtworkRoot);

/// Image files only (no folders) in kLocalArtworkRoot — legacy helper.
std::vector<std::string> listLocalArtworkFiles();

/// Bytes to store as a *.img: JPEG / PNG copied as-is, WebP / ICO re-encoded to PNG.
bool readLocalArtworkForStorage(const std::string& path, std::vector<std::uint8_t>& out,
                                std::string& error);

/// Decoded RGBA for picker thumbnails (any allowed format), at most maxSide per side.
bool decodeLocalThumbnail(const std::string& path, int maxSide,
                          std::vector<std::uint8_t>& rgba, int& width, int& height);

} // namespace steamgriddb::local
