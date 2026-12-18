#pragma once

#include "core/ThemePreset.hpp"
#include "steamgriddb/SteamGridDbManager.hpp"

#include <cstdint>
#include <string>
#include <vector>

// User Customize layer (Theme Shop → Customize). Does not mutate installed themes.
// v1: wallpaper slots + palette + UI font. Animation shapes page = follow-up release.
namespace themeshop::customize {

inline constexpr const char* kRootDir = "sdmc:/config/SwitchU/customize";

enum class WallpaperSlot : int {
    HomeLandscape = 0,
    HomePortrait = 1,
    LockLandscape = 2,
    LockPortrait = 3,
    Count = 4,
};

using Presentation = SteamGridDbManager::HeroPresentation;

struct ResolvedWallpaper {
    std::string path;          // absolute file to load (may be empty)
    Presentation presentation; // crop for Adjust / bake
    bool fromCustom = false;   // true when a customize slot (not theme package)
};

void ensureDirs();

std::string slotKey(WallpaperSlot slot);
std::string originalPath(WallpaperSlot slot); // editable source
std::string displayPath(WallpaperSlot slot);  // baked / active display file

bool hasCustomImage(WallpaperSlot slot);
/// Copy any image into the slot (orig + display). Returns false on IO failure.
bool importImage(WallpaperSlot slot, const std::string& sourcePath);
/// Write downloaded image bytes into the slot (orig + display).
bool importImageBytes(WallpaperSlot slot, const std::vector<std::uint8_t>& bytes);
void clearImage(WallpaperSlot slot);

Presentation presentation(WallpaperSlot slot);
void savePresentation(WallpaperSlot slot, const Presentation& presentation);
/// Bake presentation into displayPath (1280×720 land / 720×1280 port).
bool bakeDisplay(WallpaperSlot slot);

/// Cascade: custom slot → inherit → theme package background.
ResolvedWallpaper resolveHome(bool portrait, const ThemePreset& theme);
ResolvedWallpaper resolveLock(bool portrait, const ThemePreset& theme);

ThemeColorSet loadPalette();
void savePalette(const ThemeColorSet& colors);
bool hasSavedPalette();
void clearPalette();

/// Light/Dark rides with the palette override layer (Customize → Palette).
nxui::ThemeMode loadMode(nxui::ThemeMode fallback = nxui::ThemeMode::Dark);
void saveMode(nxui::ThemeMode mode);
bool hasSavedMode();
void clearMode();

std::string loadUiFontId();
std::string loadUiFontSmallId();
void saveUiFontIds(const std::string& regularId, const std::string& smallId);

} // namespace themeshop::customize
