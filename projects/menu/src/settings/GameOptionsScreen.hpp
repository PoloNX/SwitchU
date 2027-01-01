#pragma once

#include "ArtworkTabItems.hpp"
#include "TabbedOverlayScreen.hpp"
#include <nxui/core/Texture.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

class GameOptionsScreen final : public TabbedOverlayScreen {
public:
    using ArtTarget = settings::artwork::ArtTarget;
    struct FolderEntry {
        std::uint32_t id = 0;
        std::string name;
        std::size_t titleCount = 0;
        bool member = false;
        bool full = false;
    };
    struct GameInfo {
        std::uint64_t titleId = 0;
        std::string name;
        std::string version;
        std::string publisher;
        nxui::Texture* icon = nullptr;
        bool gameCard = false;
        bool suspended = false;
        bool canMove = true;
        bool canResize = true;
        /// Mirrors Theme Shop → Interface → Gift wrap new installs.
        bool giftWrapNewInstalls = true;
        /// Nested Rewrap row: feature on and this title is not already wrapped.
        bool canRewrapTitle = false;
        /// Current global gift-wrap face (custom or bundled).
        nxui::Texture* giftThumb = nullptr;
        /// True when a custom gift image is stored; Clear restores the default.
        bool hasCustomGiftImage = false;
        int sizeIndex = 0;
        bool onLandscapeHome = true;
        bool onPortraitHome = true;
        bool separatePortraitLayout = false;
        int folderSort = 0;
        std::vector<FolderEntry> folders;
        settings::artwork::State art;
        /// Empty unified cartridge tile — Artwork tab starts with the Art toggle.
        bool emptyCartridgeSlot = false;
        bool emptyCartridgeArt = true;
        /// Side-rail system chrome (Album / Settings / …): Artwork + Siderail only.
        bool systemChrome = false;
        /// Title opened from a side-rail pin — show Siderail tab (Move + pack tint).
        bool sideRailChrome = false;
        /// Artwork tab edits only the rail face. Folder / grid options keep the title art.
        bool railArtwork = false;
        /// Pack HSL on this rail face (system: global flag; title: per-pin).
        bool railPackTint = true;
        bool showAlbumSettings = false;
        /// Album button default action: 0 applet, 1 full RAM, 2 action menu, 3 Nintendo Album.
        int albumAction = 2;
        struct SystemVisibility {
            int systemIndex = 0;
            std::string label;
            bool visible = true;
        };
        std::vector<SystemVisibility> systemVisibility;
    };

    GameOptionsScreen();

    void setGame(const GameInfo& info);
    void setDisplayName(std::string name) { m_game.name = std::move(name); }
    void setGameIcon(nxui::Texture* icon) { m_game.icon = icon; }
    /// Rebuild Artwork rows (thumbnails, override / crop presence).
    void refreshArtwork(const settings::artwork::State& art);
    bool railArtwork() const { return m_game.railArtwork; }
    /// Rebuild Folders tab in place so last-membership locks / portrait sync update live.
    void refreshFolderMembership(bool onLandscapeHome,
                                 bool onPortraitHome,
                                 bool separatePortraitLayout,
                                 std::vector<FolderEntry> folders);
    void onRename(VoidCb cb) { m_renameCb = std::move(cb); }
    void onMove(VoidCb cb) { m_moveCb = std::move(cb); }
    void onResize(IntCb cb) { m_resizeCb = std::move(cb); }
    void setTileSizePreviewState(bool enabled) { m_tileSizePreview = enabled; }
    void setGridLayoutState(int columns, int rows) {
        m_gridColumns = std::max(1, columns);
        m_gridRows = std::max(1, rows);
    }
    void onTileSizePreviewChange(BoolCb cb) {
        m_tileSizePreviewCb = std::move(cb);
    }
    void onGiftWrapNewInstallsChange(BoolCb cb) {
        m_giftWrapNewInstallsCb = std::move(cb);
    }
    void onRewrapGift(VoidCb cb) { m_rewrapGiftCb = std::move(cb); }
    void onSelectGiftWrap(VoidCb cb) { m_selectGiftWrapCb = std::move(cb); }
    void onAdjustGiftWrap(VoidCb cb) { m_adjustGiftWrapCb = std::move(cb); }
    void onClearGiftWrap(VoidCb cb) { m_clearGiftWrapCb = std::move(cb); }
    void refreshGiftWrapImage(nxui::Texture* thumb, bool hasCustom);
    void onLandscapeHomeChange(BoolCb cb) { m_landscapeHomeCb = std::move(cb); }
    void onPortraitHomeChange(BoolCb cb) { m_portraitHomeCb = std::move(cb); }
    void onFolderMembershipChange(std::function<void(std::uint32_t, bool)> cb) {
        m_folderMembershipCb = std::move(cb);
    }
    void onFolderSortChange(IntCb cb) { m_folderSortCb = std::move(cb); }
    void onCloseSoftware(VoidCb cb) { m_closeSoftwareCb = std::move(cb); }
    void onDeleteSoftware(VoidCb cb) { m_deleteSoftwareCb = std::move(cb); }
    void onSelectArtwork(std::function<void(const ArtTarget&)> cb) {
        m_selectArtworkCb = std::move(cb);
    }
    void onAdjustArtwork(std::function<void(const ArtTarget&)> cb) {
        m_adjustArtworkCb = std::move(cb);
    }
    void onClearArtwork(std::function<void(const ArtTarget&)> cb) {
        m_clearArtworkCb = std::move(cb);
    }
    void onEmptyCartridgeArtChange(BoolCb cb) {
        m_emptyCartridgeArtCb = std::move(cb);
    }
    void onSystemVisibilityChange(std::function<void(int, bool)> cb) {
        m_systemVisibilityCb = std::move(cb);
    }
    void onRailPackTintChange(BoolCb cb) { m_railPackTintCb = std::move(cb); }
    void onOpenPackTint(VoidCb cb) { m_openPackTintCb = std::move(cb); }
    void onAlbumActionChange(IntCb cb) { m_albumActionCb = std::move(cb); }
    /// Update the top-left header glyph (e.g. after toggling side-rail pack tint).
    void setHeaderIcon(nxui::Texture* icon) { m_game.icon = icon; }

protected:
    void buildTabs() override;
    float overlayHeaderHeight() const override { return 132.f; }
    void drawOverlayHeader(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) override;

private:
    void rebuildTabsPreservingFocus();

    GameInfo m_game;
    bool m_tileSizePreview = false;
    int m_gridColumns = 5;
    int m_gridRows = 3;
    VoidCb m_renameCb;
    VoidCb m_moveCb;
    IntCb m_resizeCb;
    BoolCb m_tileSizePreviewCb;
    BoolCb m_giftWrapNewInstallsCb;
    VoidCb m_rewrapGiftCb;
    VoidCb m_selectGiftWrapCb;
    VoidCb m_adjustGiftWrapCb;
    VoidCb m_clearGiftWrapCb;
    BoolCb m_landscapeHomeCb;
    BoolCb m_portraitHomeCb;
    std::function<void(std::uint32_t, bool)> m_folderMembershipCb;
    IntCb m_folderSortCb;
    VoidCb m_closeSoftwareCb;
    VoidCb m_deleteSoftwareCb;
    std::function<void(const ArtTarget&)> m_selectArtworkCb;
    std::function<void(const ArtTarget&)> m_adjustArtworkCb;
    std::function<void(const ArtTarget&)> m_clearArtworkCb;
    BoolCb m_emptyCartridgeArtCb;
    std::function<void(int, bool)> m_systemVisibilityCb;
    BoolCb m_railPackTintCb;
    VoidCb m_openPackTintCb;
    IntCb m_albumActionCb;
};
