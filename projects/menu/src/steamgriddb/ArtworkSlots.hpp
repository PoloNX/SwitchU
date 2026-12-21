#pragma once

#include "ArtworkCache.hpp"
#include "SteamGridDbManager.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>

// Per-tile-size artwork slots. Parents: square → GridSquare (→ Icon),
// wide → GridWide (→ Hero), tall → Poster. Backdrop is Hero + Logo.
namespace steamgriddb::slots {

using SlotPresentation = SteamGridDbManager::HeroPresentation;
using ArtworkKind = SteamGridDbManager::ArtworkKind;

enum class ArtFamily { Square, Wide, Tall, Backdrop };

// Shared-art keys. Wide sizes fall back to gridwide.img and the 2x1 crop.
// Tall sizes fall back to poster.img and the 2x3 crop. Each span may also keep
// its own face override (slot_CxR.img). 2x2 owns an optional square override
// (slot_2x2.img) inheriting the 1x1 art.
inline constexpr int kWideCropCols = 2;
inline constexpr int kWideCropRows = 1;
inline constexpr int kTallCropCols = 2;
inline constexpr int kTallCropRows = 3;
inline constexpr int kSquareSmallCols = 1;
inline constexpr int kSquareSmallRows = 1;
inline constexpr int kSquareLargeCols = 2;
inline constexpr int kSquareLargeRows = 2;

struct TileSpan {
    int cols = 1;
    int rows = 1;
    bool operator==(const TileSpan&) const = default;
};

// Canonical order shared by the Tile Size tab and every sizeIndex clamp.
// Append-only: existing sizeIndex values in layouts must not shift.
inline constexpr std::array<TileSpan, 10> kGameTileSizes{{
    {1, 1}, {2, 1}, {4, 2}, {2, 2}, {2, 3}, {4, 1}, {1, 2}, {1, 3}, {3, 2},
    {3, 1},
}};
inline constexpr int kGameTileSizeCount = static_cast<int>(kGameTileSizes.size());
inline constexpr int kStandardTileSizeCount = 5;

inline std::string spanKey(int cols, int rows) {
    return std::to_string(cols) + "x" + std::to_string(rows);
}

inline bool parseSpanKey(const std::string& key, int& cols, int& rows) {
    const auto x = key.find('x');
    if (x == std::string::npos || x == 0 || x + 1 >= key.size())
        return false;
    char* end = nullptr;
    const long c = std::strtol(key.c_str(), &end, 10);
    if (end != key.c_str() + x)
        return false;
    const long r = std::strtol(key.c_str() + x + 1, &end, 10);
    if (*end != '\0' || c <= 0 || r <= 0 || c > 16 || r > 16)
        return false;
    cols = static_cast<int>(c);
    rows = static_cast<int>(r);
    return true;
}

inline constexpr ArtFamily familyForSpan(int cols, int rows) {
    if ((cols == 2 && rows == 1) || (cols == 4 && rows == 2) ||
        (cols == 4 && rows == 1) || (cols == 3 && rows == 2) ||
        (cols == 3 && rows == 1))
        return ArtFamily::Wide;
    if ((cols == 2 && rows == 3) || (cols == 1 && rows == 2) ||
        (cols == 1 && rows == 3))
        return ArtFamily::Tall;
    return ArtFamily::Square;
}

inline constexpr ArtworkKind parentKindForFamily(ArtFamily family) {
    switch (family) {
    case ArtFamily::Wide: return ArtworkKind::GridWide;
    case ArtFamily::Tall: return ArtworkKind::Poster;
    case ArtFamily::Backdrop: return ArtworkKind::Hero;
    case ArtFamily::Square:
    default: return ArtworkKind::GridSquare;
    }
}

inline constexpr ArtworkKind parentKindForSpan(int cols, int rows) {
    return parentKindForFamily(familyForSpan(cols, rows));
}

inline constexpr bool familyOwnsKind(ArtFamily family, ArtworkKind kind) {
    switch (family) {
    case ArtFamily::Wide: return kind == ArtworkKind::GridWide;
    case ArtFamily::Tall: return kind == ArtworkKind::Poster;
    case ArtFamily::Square:
        return kind == ArtworkKind::GridSquare || kind == ArtworkKind::Icon;
    case ArtFamily::Backdrop:
        return kind == ArtworkKind::Hero || kind == ArtworkKind::Logo;
    }
    return false;
}

inline constexpr bool isKnownGameTileSize(int cols, int rows) {
    for (const TileSpan& span : kGameTileSizes)
        if (span.cols == cols && span.rows == rows) return true;
    return false;
}

inline constexpr bool isStandardTileSize(int cols, int rows) {
    for (int i = 0; i < kStandardTileSizeCount; ++i)
        if (kGameTileSizes[i].cols == cols && kGameTileSizes[i].rows == rows)
            return true;
    return false;
}

inline constexpr int sizeIndexForSpan(int cols, int rows) {
    for (int i = 0; i < kGameTileSizeCount; ++i)
        if (kGameTileSizes[i].cols == cols && kGameTileSizes[i].rows == rows)
            return i;
    return 0;
}

inline constexpr TileSpan spanForSizeIndex(int index) {
    if (index < 0 || index >= kGameTileSizeCount) return kGameTileSizes[0];
    return kGameTileSizes[index];
}

/// HOME grid span aspect (cell + pad), matching IconGrid::gridSpanRect with
/// WiiUMenuApp kGridBaseCell*/Pad*. Crop preview and decode use this so 1x2 /
/// 4x1 frames match the live tile instead of a shared 2x3 / 2x1 proxy.
inline constexpr float gameTileSpanWidth(int cols) {
    constexpr float kCell = 150.f;
    constexpr float kPadX = 20.f;
    const int c = cols < 1 ? 1 : cols;
    return kCell * static_cast<float>(c) + kPadX * static_cast<float>(c - 1);
}

inline constexpr float gameTileSpanHeight(int rows) {
    constexpr float kCell = 150.f;
    constexpr float kPadY = 16.f;
    const int r = rows < 1 ? 1 : rows;
    return kCell * static_cast<float>(r) + kPadY * static_cast<float>(r - 1);
}

inline constexpr float gameTileAspect(int cols, int rows) {
    const float w = gameTileSpanWidth(cols);
    const float h = gameTileSpanHeight(rows);
    return w / (h > 1.f ? h : 1.f);
}

/// GlossyIcon draws the face inside the span: 8px on 1x1, 10px on every
/// larger game tile. Crop preview frame and decode use this card, not the outer span.
inline constexpr float homeTileFaceInset(int cols, int rows) {
    return (cols <= 1 && rows <= 1) ? 8.f : 10.f;
}

inline constexpr float gameTileFaceAspect(int cols, int rows) {
    const float inset = homeTileFaceInset(cols, rows);
    const float w = gameTileSpanWidth(cols) - 2.f * inset;
    const float h = gameTileSpanHeight(rows) - 2.f * inset;
    return w / (h > 1.f ? h : 1.f);
}

/// Shared presentation key for a family (wide→2x1, tall→2x3).
inline constexpr TileSpan familyCropSpan(ArtFamily family) {
    switch (family) {
    case ArtFamily::Wide: return {kWideCropCols, kWideCropRows};
    case ArtFamily::Tall: return {kTallCropCols, kTallCropRows};
    case ArtFamily::Square:
    default: return {kSquareSmallCols, kSquareSmallRows};
    }
}

inline std::string familyLabel(ArtFamily family) {
    switch (family) {
    case ArtFamily::Wide: return "Wide";
    case ArtFamily::Tall: return "Poster";
    case ArtFamily::Backdrop: return "Backdrop";
    case ArtFamily::Square:
    default: return "Square";
    }
}

// HOME face source for a wide / tall game tile: slot override, else the family
// parent (wide falls back to the backdrop hero), cropped by the slot presentation.
struct SlotFace {
    std::string path;
    SlotPresentation presentation;
    int width = 0;
    int height = 0;
    bool tall = false;
    // Override / grid art is a finished card face (hero needs a logo overlay).
    bool complete = false;
};

SlotFace resolveSlotFace(std::uint64_t titleId, int cols, int rows);
steamgriddb::artwork::DecodedImage decodeSlotFace(const SlotFace& face);

/// Drop cached resolveSlotFace answers (artwork add/remove / presentation edits).
void invalidateSlotFaceCache();

/// True when a wide/tall span has an override or resolvable parent (incl. hero fallback).
inline bool hasFaceArt(std::uint64_t titleId, int cols, int rows) {
    return !resolveSlotFace(titleId, cols, rows).path.empty();
}

} // namespace steamgriddb::slots
