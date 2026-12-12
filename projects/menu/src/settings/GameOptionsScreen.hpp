#pragma once

#include "TabbedOverlayScreen.hpp"
#include <nxui/core/Texture.hpp>
#include <cstdint>
#include <vector>

class GameOptionsScreen final : public TabbedOverlayScreen {
public:
    enum class ArtworkKind { Hero, Logo, Icon, Poster, PosterWide, SquareCover };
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
        int sizeIndex = 0;
        bool onLandscapeHome = true;
        bool onPortraitHome = true;
        bool separatePortraitLayout = false;
        int folderSort = 0;
        std::vector<FolderEntry> folders;
        bool hasHeroArt = false;
        bool hasHeroPresentation = false;
        bool hasLogoArt = false;
        bool hasIconArt = false;
        bool hasPosterArt = false;
        bool hasPosterWideArt = false;
        bool hasSquareCoverArt = false;
    };

    GameOptionsScreen();

    void setGame(const GameInfo& info);
    void setGameIcon(nxui::Texture* icon) { m_game.icon = icon; }
    /// Rebuild SteamGridDB rows so × only appears when that kind has art.
    void refreshArtworkPresence(bool hasHero, bool hasLogo, bool hasIcon,
                                bool hasPoster, bool hasPosterWide,
                                bool hasHeroPresentation = false,
                                bool hasSquareCover = false);
    /// Rebuild Folders tab in place so last-membership locks / portrait sync update live.
    void refreshFolderMembership(bool onLandscapeHome,
                                 bool onPortraitHome,
                                 bool separatePortraitLayout,
                                 std::vector<FolderEntry> folders);
    void onMove(VoidCb cb) { m_moveCb = std::move(cb); }
    void onResize(IntCb cb) { m_resizeCb = std::move(cb); }
    void onGiftWrapNewInstallsChange(BoolCb cb) {
        m_giftWrapNewInstallsCb = std::move(cb);
    }
    void onRewrapGift(VoidCb cb) { m_rewrapGiftCb = std::move(cb); }
    void onLandscapeHomeChange(BoolCb cb) { m_landscapeHomeCb = std::move(cb); }
    void onPortraitHomeChange(BoolCb cb) { m_portraitHomeCb = std::move(cb); }
    void onSeparatePortraitLayoutChange(BoolCb cb) {
        m_separatePortraitLayoutCb = std::move(cb);
    }
    void onFolderMembershipChange(std::function<void(std::uint32_t, bool)> cb) {
        m_folderMembershipCb = std::move(cb);
    }
    void onFolderSortChange(IntCb cb) { m_folderSortCb = std::move(cb); }
    void onCloseSoftware(VoidCb cb) { m_closeSoftwareCb = std::move(cb); }
    void onDeleteSoftware(VoidCb cb) { m_deleteSoftwareCb = std::move(cb); }
    void onSelectArtwork(std::function<void(ArtworkKind)> cb) {
        m_selectArtworkCb = std::move(cb);
    }
    void onClearArtwork(std::function<void(ArtworkKind)> cb) {
        m_clearArtworkCb = std::move(cb);
    }
    void onCustomizeHero(VoidCb cb) { m_customizeHeroCb = std::move(cb); }
    void onClearHeroPresentation(VoidCb cb) {
        m_clearHeroPresentationCb = std::move(cb);
    }

protected:
    void buildTabs() override;
    float overlayHeaderHeight() const override { return 132.f; }
    // Wide enough for "Data Management" beside its tab icon without shrinking the label.
    float overlayTabWidth() const override { return 282.f; }
    void drawOverlayHeader(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) override;

private:
    void rebuildTabsPreservingFocus();

    GameInfo m_game;
    VoidCb m_moveCb;
    IntCb m_resizeCb;
    BoolCb m_giftWrapNewInstallsCb;
    VoidCb m_rewrapGiftCb;
    BoolCb m_landscapeHomeCb;
    BoolCb m_portraitHomeCb;
    BoolCb m_separatePortraitLayoutCb;
    std::function<void(std::uint32_t, bool)> m_folderMembershipCb;
    IntCb m_folderSortCb;
    VoidCb m_closeSoftwareCb;
    VoidCb m_deleteSoftwareCb;
    std::function<void(ArtworkKind)> m_selectArtworkCb;
    std::function<void(ArtworkKind)> m_clearArtworkCb;
    VoidCb m_customizeHeroCb;
    VoidCb m_clearHeroPresentationCb;
};
