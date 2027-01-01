#pragma once

#include "TabbedOverlayScreen.hpp"
#include "steamgriddb/ArtworkSlots.hpp"
#include "steamgriddb/SteamGridDbManager.hpp"

#include <functional>
#include <vector>

// Simplified Artwork tab: Current (if not 1x1) → Icon → Poster → Wide Poster → Hero → Logo.
namespace settings::artwork {

using ArtworkKind = SteamGridDbManager::ArtworkKind;

struct ArtTarget {
    ArtworkKind kind = ArtworkKind::None;
    // cols/rows > 0: slot override (tall face = 2x3, square 2x2 = 2x2).
    int cols = 0;
    int rows = 0;
    bool slot() const { return cols > 0 && rows > 0; }
};

struct State {
    bool hasHero = false;
    bool hasLogo = false;
    bool hasIcon = false;
    bool hasPoster = false;
    bool hasGridWide = false;
    bool hasGridSquare = false;
    bool hasTallOverride = false;
    bool hasSquare2x2 = false;
    /// Per-span crop under sizeSlots["CxR"] for the current tile size.
    bool hasCurrentSlotPresentation = false;
    /// This span has its own face file (slot_CxR.img), not the family parent.
    bool hasCurrentSlotOverride = false;
    nxui::Texture* heroThumb = nullptr;
    nxui::Texture* logoThumb = nullptr;
    nxui::Texture* squareThumb = nullptr;   // custom 1x1 (gridsquare/icon)
    nxui::Texture* systemIconThumb = nullptr; // installed title icon fallback
    nxui::Texture* wideThumb = nullptr;          // shared Wide Poster parent
    nxui::Texture* wideFaceThumb = nullptr;      // current wide span face
    nxui::Texture* posterThumb = nullptr;
    nxui::Texture* tallOverrideThumb = nullptr;
    nxui::Texture* square2x2Thumb = nullptr;
    bool hasRail = false;
    bool hasRailPresentation = false;
    nxui::Texture* railThumb = nullptr;
    int currentSizeIndex = 0;
    /// Empty unified cartridge tile: show the Art on/off row at the top.
    bool showEmptySlotArtToggle = false;
    bool emptySlotArt = true;
    /// Bundled empty-slot faces: Clear stays off until the user sets custom art.
    bool bundledDefaultIcon = false;
    bool bundledDefaultPoster = false;
    bool bundledDefaultWide = false;
    bool bundledDefaultHero = false;
};

struct Callbacks {
    std::function<void(const ArtTarget&)> select;
    std::function<void(const ArtTarget&)> adjust;
    std::function<void(const ArtTarget&)> clear;
    std::function<void(bool)> emptySlotArt;
};

void appendArtworkItems(std::vector<TabbedOverlayScreen::SettingItem>& items,
                        const State& state, const Callbacks& callbacks,
                        bool iconOnly = false, bool railOnly = false,
                        bool includeRail = false);

/// Tile Size tab: optional Preview toggle + 2-column size grid (small→large).
/// intVal on choices = canonical size index into kGameTileSizes.
/// gridColumns/Rows = live HOME layout so span schematics stay to scale (default 5×3).
void appendTileSizeItems(std::vector<TabbedOverlayScreen::SettingItem>& items,
                         int selectedIndex, std::function<void(int)> onSelect,
                         bool previewEnabled = false,
                         std::function<void(bool)> onPreviewChange = {},
                         int gridColumns = 5, int gridRows = 3);

/// Map Current-row Edit to the live tile span (preview matches HOME).
ArtTarget adjustTargetForCurrent(int sizeIndex);

} // namespace settings::artwork
