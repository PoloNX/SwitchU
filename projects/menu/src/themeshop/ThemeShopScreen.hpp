#pragma once

#include "ThemeCatalogClient.hpp"
#include "core/ThemePreset.hpp"
#include "settings/TabbedOverlayScreen.hpp"
#include "widgets/AdaptiveIconLoad.hpp"
#include "widgets/LockClockFonts.hpp"

#include <nxui/core/Input.hpp>
#include <nxui/core/Texture.hpp>

#include <cstdint>
#include <algorithm>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace themeshop::tabs {
class InstalledTab;
class CommunityTab;
class IconsTab;
class SoundsTab;
class InterfaceTab;
class LockScreenTab;
class CustomizeTab;
}

namespace nxui {
class GpuDevice;
class Renderer;
}

class ThemeShopScreen : public TabbedOverlayScreen {
public:
    struct ThemeShopEntry {
        std::string id;
        std::string name;
        std::string author;
        std::string version;
        std::string source;
        std::string soundPreset;
        std::string coverPath;
        bool active = false;
        bool removable = false;
        // Colour glyph pack (spectrum badge + custom tint controls in detail).
        bool colourPack = false;
        // Theme ships sidebar/chrome icons (Community/Installed badge).
        bool hasIcons = false;
        // Theme ships bundled BGM / SFX folders (Music / Sounds badges).
        bool hasMusic = false;
        bool hasSounds = false;
        // Icon packs: present on the console / shipped with SwitchU / online.
        bool installed = true;
        bool builtin = false;
        bool catalog = false;
        // Remote preview for catalog packs that are not installed yet.
        std::string coverUrl;
        std::string description;
        // Unix seconds for Newest sort (catalog stamps or local mtime).
        std::int64_t sortStamp = 0;
    };

    enum class CatalogSortMode : int {
        Newest = 0,
        NameAsc = 1,
    };

    ThemeShopScreen();
    ~ThemeShopScreen() override = default;

    void onMusicEnabledChange(BoolCb cb) { m_musicEnabledCb = std::move(cb); }
    void onMusicVolumeChange(FloatCb cb) { m_musicVolumeCb = std::move(cb); }
    void onSfxVolumeChange(FloatCb cb)   { m_sfxVolumeCb = std::move(cb); }
    void onGridColumnsChange(IntCb cb)   { m_gridColumnsCb = std::move(cb); }
    void onGridRowsChange(IntCb cb)      { m_gridRowsCb = std::move(cb); }
    void onActionHintStyleChange(IntCb cb) { m_actionHintStyleCb = std::move(cb); }
    void onSortLargeTilesChange(BoolCb cb) { m_sortLargeTilesCb = std::move(cb); }
    void onBatterySaverChange(BoolCb cb) { m_batterySaverCb = std::move(cb); }
    void onLockScreenChange(BoolCb cb) { m_lockScreenCb = std::move(cb); }
    void onPowerButtonActionChange(IntCb cb) { m_powerButtonActionCb = std::move(cb); }
    void onLockScreenClockFontChange(StringCb cb) { m_lockScreenClockFontCb = std::move(cb); }
    void onIconContrastAdaptChange(BoolCb cb) { m_iconContrastAdaptCb = std::move(cb); }
    void onLockScreenTransitionChange(IntCb cb) {
        m_lockScreenTransitionCb = std::move(cb);
    }
    void onLockScreenZoomDirChange(IntCb cb) { m_lockScreenZoomDirCb = std::move(cb); }
    void onLockScreenWipeDirChange(IntCb cb) { m_lockScreenWipeDirCb = std::move(cb); }
    void onLockAuthModeChange(IntCb cb) { m_lockAuthModeCb = std::move(cb); }
    void onLockAuthGuardChange(BoolCb cb) { m_lockAuthGuardCb = std::move(cb); }
    void onLockAuthSetup(IntCb cb) { m_lockAuthSetupCb = std::move(cb); } // mode to enroll
    void onLockAuthDisable(VoidCb cb) { m_lockAuthDisableCb = std::move(cb); }
    void onThemeLockClockFontOverrideChange(BoolCb cb) {
        m_themeLockClockFontOverrideCb = std::move(cb);
    }
    void onThemeIconPackOverrideChange(BoolCb cb) {
        m_themeIconPackOverrideCb = std::move(cb);
    }
    void onCustomizeBackgroundOverrideChange(BoolCb cb) {
        m_customizeBackgroundOverrideCb = std::move(cb);
    }
    void onCustomizePaletteOverrideChange(BoolCb cb) {
        m_customizePaletteOverrideCb = std::move(cb);
    }
    void onCustomizePageChange(IntCb cb) { m_customizePageCb = std::move(cb); }
    void onCustomizeWallpaperSelect(IntCb cb) {
        m_customizeWallpaperSelectCb = std::move(cb);
    }
    void onCustomizeWallpaperAdjust(IntCb cb) {
        m_customizeWallpaperAdjustCb = std::move(cb);
    }
    void onCustomizeWallpaperClear(IntCb cb) {
        m_customizeWallpaperClearCb = std::move(cb);
    }
    void onCustomizeUiFontChange(std::function<void(const std::string&, const std::string&)> cb) {
        m_customizeUiFontCb = std::move(cb);
    }
    void onCustomizePaletteAdjust(IntCb cb) {
        m_customizePaletteAdjustCb = std::move(cb);
    }
    void onCustomizePaletteChange(std::function<void(const ThemeColorSet&)> cb) {
        m_customizePaletteChangeCb = std::move(cb);
    }
    void onCustomizePaletteReset(VoidCb cb) { m_customizePaletteResetCb = std::move(cb); }
    void onCustomizeModeChange(IntCb cb) { m_customizeModeCb = std::move(cb); }
    void setCustomizeBackgroundOverrideState(bool enabled) {
        m_customizeBackgroundOverride = enabled;
    }
    void setCustomizePaletteOverrideState(bool enabled) {
        m_customizePaletteOverride = enabled;
    }
    void setCustomizePageState(int page) {
        m_customizePage = std::clamp(page, 0, 1);
    }
    void setCustomizePaletteState(const ThemeColorSet& colors) {
        m_customizePalette = colors;
    }
    /// 0 = Dark, 1 = Light (Customize → Palette).
    void setCustomizeModeState(int modeIndex) {
        m_customizeModeIndex = modeIndex ? 1 : 0;
    }
    void setCustomizeFontChoices(std::vector<std::string> ids,
                                 std::vector<std::string> labels,
                                 int selectedIndex) {
        m_customizeFontIds = std::move(ids);
        m_customizeFontLabels = std::move(labels);
        m_customizeFontIndex = selectedIndex;
    }
    void setCustomizeWallpaperThumbs(nxui::Texture* thumbs[4], const bool hasImage[4]) {
        for (int i = 0; i < 4; ++i) {
            m_customizeThumbs[i] = thumbs ? thumbs[i] : nullptr;
            m_customizeHasImage[i] = hasImage ? hasImage[i] : false;
        }
    }
    void onThemeMusicOverrideChange(BoolCb cb) { m_themeMusicOverrideCb = std::move(cb); }
    void onThemeMusicAddToPlaylistChange(BoolCb cb) { m_themeMusicAddToPlaylistCb = std::move(cb); }
    void onThemeMusicPlayOnApplyChange(BoolCb cb) { m_themeMusicPlayOnApplyCb = std::move(cb); }
    void onMusicResumePositionChange(BoolCb cb) { m_musicResumePositionCb = std::move(cb); }
    struct IconPackTintState {
        bool enabled = false;
        bool flatten = false;
        bool grayscale = false;
        bool matchTheme = false;
        float hue = 0.5f;
        float sat = 0.5f;
        float light = 0.5f;
    };
    using IconPackTintCb = std::function<void(const std::string& packId, const IconPackTintState& tint)>;
    void onIconPackTintChange(IconPackTintCb cb) { m_iconPackTintCb = std::move(cb); }
    bool detailOpen() const { return m_detailOpen; }
    // Leave the product sheet and return focus to the shelf grid.
    void closeDetailView() { closeDetail(); }
    void setInputSource(const nxui::Input* input) { m_input = input; }
    void onAutoThemeOpen(VoidCb cb) { m_autoThemeOpenCb = std::move(cb); }
    void onCursorMotionModeChange(IntCb cb) { m_cursorMotionModeCb = std::move(cb); }
    void onShowPageArrowsChange(BoolCb cb) { m_showPageArrowsCb = std::move(cb); }
    void onInfiniteScrollGridChange(BoolCb cb) { m_infiniteScrollGridCb = std::move(cb); }
    void onInfiniteScrollDynamicLineChange(BoolCb cb) {
        m_infiniteScrollDynamicLineCb = std::move(cb);
    }
    void onPageEdgeJumpHoldChange(BoolCb cb) { m_pageEdgeJumpHoldCb = std::move(cb); }
    void onGiftWrapNewInstallsChange(BoolCb cb) { m_giftWrapNewInstallsCb = std::move(cb); }
    void onHideSideRailsChange(BoolCb cb) { m_hideSideRailsCb = std::move(cb); }
    void onRememberMenuPositionChange(BoolCb cb) {
        m_rememberMenuPositionCb = std::move(cb);
    }
    void setRememberMenuPositionState(bool enabled) {
        m_rememberMenuPosition = enabled;
    }
    void onBackgroundShapesChange(BoolCb cb) { m_backgroundShapesCb = std::move(cb); }
    void onPageTransitionModeChange(IntCb cb) { m_pageTransitionModeCb = std::move(cb); }
    void onLaunchAnimationStyleChange(IntCb cb) { m_launchAnimationStyleCb = std::move(cb); }
    void onNextTrack(VoidCb cb)          { m_nextTrackCb = std::move(cb); }
    void onThemeShopApply(StringCb cb)   { m_themeShopApplyCb = std::move(cb); }
    void onIconPackApply(StringCb cb)    { m_iconPackApplyCb = std::move(cb); }
    void onIconPackDownload(StringCb cb) { m_iconPackDownloadCb = std::move(cb); }
    void onIconPackDownloadApply(StringCb cb) { m_iconPackDownloadApplyCb = std::move(cb); }
    void onIconPackDelete(StringCb cb)   { m_iconPackDeleteCb = std::move(cb); }
    // Catalog icons finished (re)loading; the app rebuilds the pack list.
    void onIconCatalogUpdated(VoidCb cb) { m_iconCatalogUpdatedCb = std::move(cb); }
    void onThemeShopDelete(StringCb cb)  { m_themeShopDeleteCb = std::move(cb); }
    void onThemeShopDownload(StringCb cb) { m_themeShopDownloadCb = std::move(cb); }
    void onThemeShopDownloadInstall(StringCb cb) { m_themeShopDownloadInstallCb = std::move(cb); }
    void onNetConnectRequest(VoidCb cb)  { m_netConnectCb = std::move(cb); }
    void onSearchRequest(StringCb cb) { m_searchRequestCb = std::move(cb); }
    void setSearchQuery(std::string query);
    void clearSearchQuery();
    CatalogSortMode catalogSortMode() const { return m_catalogSortMode; }
    void cycleCatalogSortMode();

    void setMusicState(bool enabled, float musicVol, float sfxVol) {
        m_musicEnabled = enabled;
        m_musicVolume = musicVol;
        m_sfxVolume = sfxVol;
    }
    void setGridLayoutState(int columns, int rows) {
        m_gridColumns = std::clamp(columns, 1, 8);
        m_gridRows = std::clamp(rows, 1, 5);
    }
    void setSortLargeTilesState(bool enabled) { m_sortLargeTiles = enabled; }
    void setBatterySaverState(bool enabled) { m_batterySaver = enabled; }
    void setLockScreenState(bool enabled) { m_lockScreenEnabled = enabled; }
    void setPowerButtonAction(int action) { m_powerButtonAction = action; }
    void setLockScreenClockFontState(std::string id) { m_lockScreenClockFont = std::move(id); }
    void setLockClockFontContext(std::string assetsRoot, std::string themeFontPath) {
        if (themeFontPath != m_lockClockThemeFontPath)
            m_lockClockPreviewFonts.erase("theme");
        m_lockClockAssetsRoot = std::move(assetsRoot);
        m_lockClockThemeFontPath = std::move(themeFontPath);
    }
    void setLockClockFontEntries(std::vector<switchu::lockfonts::Entry> entries) {
        m_lockClockFontEntries = std::move(entries);
    }
    nxui::Font* ensureLockClockPreviewFont(const std::string& id);
    void setFrameTapLiteEngaged(bool engaged) { m_frameTapLiteEngaged = engaged; }
    void setIconContrastAdaptState(bool enabled) { m_iconContrastAdapt = enabled; }
    void setLockScreenTransitionState(int mode) {
        m_lockScreenTransition = std::clamp(mode, 0, 3);
    }
    void setLockScreenZoomDirState(int dir) {
        m_lockScreenZoomDir = std::clamp(dir, 0, 1);
    }
    void setLockScreenWipeDirState(int dir) {
        m_lockScreenWipeDir = std::clamp(dir, 0, 3);
    }
    void setLockAuthModeState(int mode) {
        m_lockAuthMode = std::clamp(mode, 0, 4);
    }
    void setLockAuthGuardState(bool enabled) { m_lockAuthGuardSettings = enabled; }
    void setLockAuthEnabledState(bool enabled) { m_lockAuthEnabled = enabled; }
    void setThemeLockClockFontOverrideState(bool enabled) {
        m_themeLockClockFontOverride = enabled;
    }
    void setThemeIconPackOverrideState(bool enabled) {
        m_themeIconPackOverride = enabled;
    }
    void setThemeMusicOverrideState(bool enabled) { m_themeMusicOverride = enabled; }
    void setThemeMusicAddToPlaylistState(bool enabled) { m_themeMusicAddToPlaylist = enabled; }
    void setThemeMusicPlayOnApplyState(bool enabled) { m_themeMusicPlayOnApply = enabled; }
    void setMusicResumePositionState(bool enabled) { m_musicResumePosition = enabled; }
    void setIconPackTintState(const std::unordered_map<std::string, IconPackTintState>& tints) {
        m_iconPackTints = tints;
    }
    // Theme accent used by Match theme (app refreshes on theme apply / shop open).
    void setThemeMatchAccent(float h, float s, float l) {
        m_themeMatchAccentH = h;
        m_themeMatchAccentS = s;
        m_themeMatchAccentL = l;
        m_themeMatchAccentValid = true;
    }
    // Soft-invalidate adaptive icon previews (optional cover-path filter).
    void invalidateIconPackPreviews(const std::string& coverPathFilter = {});
    // Cancel in-flight installed/icon decodes so Community can use the pool.
    void pauseInstalledPreviewDecodes();
    // Stop in-flight preview workers without destroying GPU textures (sleep-safe).
    void pausePreviewWorkForSleep();
    // Persist draft tint (Theme Shop → config/HOME). Call before Apply.
    void commitDraftIconPackTint();
    void setActionHintStyleState(const std::string& style) {
        m_actionHintStyle = style == "panel" ? 0 : 1;
    }
    void setAutoThemeSummary(std::string summary) {
        m_autoThemeSummary = std::move(summary);
    }
    void setCursorMotionModeState(int mode) {
        m_cursorMotionMode = std::clamp(mode, 0, 1);
    }
    void setShowPageArrowsState(bool enabled) {
        m_showPageArrows = enabled;
    }
    void setInfiniteScrollGridState(bool enabled) { m_infiniteScrollGrid = enabled; }
    void setInfiniteScrollDynamicLineState(bool enabled) {
        m_infiniteScrollDynamicLine = enabled;
    }
    void setPageEdgeJumpHoldState(bool enabled) { m_pageEdgeJumpHold = enabled; }
    void setGiftWrapNewInstallsState(bool enabled) {
        m_giftWrapNewInstalls = enabled;
    }
    void setHideSideRailsState(bool hidden) {
        m_hideSideRails = hidden;
    }
    void setBackgroundShapesState(bool enabled) {
        m_backgroundShapesEnabled = enabled;
    }
    void setPageTransitionModeState(int mode) {
        m_pageTransitionMode = std::clamp(mode, 0, 1);
    }
    void setLaunchAnimationStyleState(int style) {
        m_launchAnimationStyle = std::clamp(style, 0, 1);
    }

    void setThreadPool(nxui::ThreadPool* pool);
    void setRenderContext(nxui::GpuDevice* gpu, nxui::Renderer* renderer);
    void show() override;
    void refreshCommunityCatalog(bool forceNetwork = false);
    void requestRenderDiagnostics(int frames = 6) {
        if (frames > m_renderDebugFrames)
            m_renderDebugFrames = frames;
    }
    enum class ShelfMode {
        Installed = 0,
        Shop = 1,
    };

    bool showsCatalogRefresh() const;
    bool showsShelfBranch() const;
    ShelfMode activeShelfMode() const;
    void setActiveShelfMode(ShelfMode mode);
    // Themes / Theme Shop / Icons / Icon Shop as always-visible rail slots.
    void focusRailSlot(int tabIndex, bool shopBranch);
    // Icons → Installed → applied pack detail, with focus on the tint controls.
    void openAppliedIconPackDetail(const std::string& packId);
    // Linear focus order including inset shop rows, then Sounds/Interface/Lock.
    int currentRailFocusIndex() const;
    bool stepRailFocus(int delta);
    // Shelf / Customize sub-pages for legend (ZL/ZR Page when > 1).
    int shelfPageCount() const {
        if (m_tabIndex == 0)
            return 2;
        return pageCount();
    }
    bool isCustomizeTab() const { return m_tabIndex == 0; }

    void setThemeShopState(const std::vector<ThemeShopEntry>& entries,
                           const std::string& activeId);
    void setIconPackState(const std::vector<ThemeShopEntry>& entries,
                          const std::string& activeId);
    void setPackageTransferState(const ThemeTransferState& state,
                                 std::string themeId,
                                 bool installMode);
    const ThemeShopEntry* selectedThemeShopEntry() const;
    const ThemeCatalogClient::Entry* selectedCommunityThemeEntry() const;
    const ThemeCatalogClient::Entry* findCommunityThemeEntry(const std::string& themeId) const;
    const std::vector<ThemeCatalogClient::IconEntry>& catalogIconEntries() const {
        return m_catalogIconEntries;
    }
    const std::string& communityCatalogUrl() const {
        return m_catalogClient.catalogUrl();
    }

protected:
    void buildTabs() override;
    // Themes + Icons shelves (Customize is a settings list at index 0).
    bool usesCustomContentLayout() const override {
        return m_tabIndex == 1 || m_tabIndex == 2;
    }
    void drawCustomContent(nxui::Renderer& ren, const nxui::Rect& panel, const nxui::Rect& content, float opacity) override;
    void updateCustomContent(float dt) override;
    bool handleCustomPressA() override;
    bool handleCustomPressB() override;
    bool handleCustomPressX() override;
    bool handleCustomNavUp() override;
    bool handleCustomNavDown() override;
    bool handleCustomNavLeft() override;
    bool handleCustomNavRight() override;
    bool handleCustomTouch(nxui::Input& input, const nxui::Rect& panel, const nxui::Rect& tabs, const nxui::Rect& content) override;
    float contentStickyHeaderHeight() const override;
    void drawContentStickyHeader(nxui::Renderer& ren, const nxui::Rect& content,
                                 float opacity) override;
    bool handleContentStickyHeaderTouch(nxui::Input& input,
                                        const nxui::Rect& content) override;
    bool contentItemFocusActive() const override;
    bool railUsesPeerSlots() const override { return true; }
    float tabBranchExtraHeight(int tabIndex) const override;
    float topTabRailBranchStripHeight() const override;
    void drawTabBranch(nxui::Renderer& ren, int tabIndex, const nxui::Rect& branchRect, float opacity) override;
    bool tabBranchConsumesFocus() const override;
    bool tabBranchHitTest(float x, float y, int& outTabIndex) const override;
    bool tabFocusCursorRect(nxui::Rect& outRect) const override;
    void onTabRailParentActivated(int tabIndex) override;
    bool onTabRailBranchActivated(int parentTabIndex) override;
    int topRailSlotCount() const override;
    TabGlyph topRailSlotGlyph(int slot) const override;
    std::string topRailSlotTitle(int slot) const override;
    int topRailFocusIndex() const override;
    void activateTopRailSlot(int slot) override;
    int shelfGridCols() const;
    int shelfVisibleRows() const;
    int shelfEntriesPerPage() const;
    void currentAccessibilityParts(std::string& context,
                                   std::string& position,
                                   std::string& summary,
                                   bool& forceRepeat) const override;
    std::string currentAccessibilitySummary() const override;

private:
    friend class themeshop::tabs::InstalledTab;
    friend class themeshop::tabs::CommunityTab;
    friend class themeshop::tabs::IconsTab;
    friend class themeshop::tabs::SoundsTab;
    friend class themeshop::tabs::InterfaceTab;
    friend class themeshop::tabs::LockScreenTab;
    friend class themeshop::tabs::CustomizeTab;

    enum class PreviewPhase {
        Idle,
        Loading,
        Downloaded,
        Ready,
        Failed,
    };

    struct PreviewImageState {
        std::mutex mutex;
        PreviewPhase phase = PreviewPhase::Idle;
        int failureCount = 0;
        bool cancelled = false;
        bool adaptiveRequested = false; // load via AdaptiveIconLoad
        bool adaptive = false;          // mono result -> tint with chrome
        bool hasContrastMask = false;   // colour pack coverage twin for chrome follow
        std::uint32_t hslKey = 0;       // custom-tint fingerprint for cache reuse
        int maxSide = 0;                // decode budget used for this slot
        int pixelW = 0;
        int pixelH = 0;
        std::string url;
        std::vector<std::uint8_t> bytes;       // compressed community download
        std::vector<std::uint8_t> pixels;      // decoded RGBA (installed/icons)
        std::vector<std::uint8_t> maskPixels;  // optional contrast twin
        std::future<void> future;
        nxui::Texture texture;
        nxui::Texture contrastMask;
    };

    enum class ThemeTouchTarget {
        None,
        Search,
        Sort,
        ClearSearch,
        Refresh,
        PageDots,
        GridCard,
        DetailPreviewControl,
        DetailButton,
        DetailTintToggle,
        DetailMatchThemeToggle,
        DetailFlattenToggle,
        DetailGrayscaleToggle,
        DetailTintHue,
        DetailTintSat,
        DetailTintLight,
        FullscreenPreview,
        DetailBackdrop,
    };

    enum class DetailFocusArea {
        Preview,
        TintToggle,
        MatchThemeToggle,
        FlattenToggle,
        GrayscaleToggle,
        TintHue,
        TintSat,
        TintLight,
        Buttons,
    };

    enum class ContentFocusArea {
        Grid,
        Header,
        Pager,
    };

    bool pollCommunityCatalog();
    void syncCommunityCatalog(const ThemeCatalogClient::Snapshot& snapshot);
    // Warm catalog + shelf covers while still on Installed so Community
    // first-focus / page flips do not pay disk/HTTP bootstrap on the focus frame.
    void ensureCommunityCatalogWarm();
    // First shelf + last Community scroll neighborhood (±1 page).
    void prefetchCommunityShelfNeighborhood();
    bool isThemesTab() const;
    bool isCommunityTab() const; // Themes tab + Shop shelf
    bool isIconsTab() const;
    bool isInstalledTab() const; // Themes tab + Installed shelf
    bool isIconsShopMode() const;
    bool isIconsInstalledMode() const;
    int currentEntryCount() const;
    int currentSelectedIndex() const;
    void setCurrentSelectedIndex(int idx);
    int currentPage() const;
    int pageCount() const;
    void setCurrentPage(int page);
    void stepPage(int delta);
    void stepCustomizePage(int delta);
    void enterCustomizeSubTabsFocus();
    bool customizeSubTabsFocused() const;
    void drawCustomizeSubTabs(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    bool customizeSubTabRects(const nxui::Rect& content, nxui::Rect outRects[2]) const;
    void applySearchFilter();
    bool promptSearchQuery();
    int detailScreenshotCount() const;
    std::string currentDetailCommunityPreviewPath() const;
    void clampDetailScreenshotIndex();
    void stepDetailScreenshot(int delta);
    int& currentScrollRowRef();
    void ensureSelectionVisible();
    void openDetail();
    void closeDetail();
    int detailButtonCount() const;
    void activateDetailButton(int buttonIndex);
    int hitTestGridCard(const nxui::Rect& content, float x, float y) const;
    std::string resolveCommunityPreviewUrl(const std::string& previewPath) const;
    std::string resolveCommunityPreviewUrl(const ThemeCatalogClient::Entry& entry) const;
    std::shared_ptr<PreviewImageState> communityPreviewState(const std::string& previewPath) const;
    std::shared_ptr<PreviewImageState> communityPreviewState(const ThemeCatalogClient::Entry& entry) const;
    PreviewPhase communityPreviewPhase(const std::string& previewPath) const;
    PreviewPhase communityPreviewPhase(const ThemeCatalogClient::Entry& entry) const;
    const nxui::Texture* communityPreviewTexture(const std::string& previewPath) const;
    const nxui::Texture* communityPreviewTexture(const ThemeCatalogClient::Entry& entry) const;
    std::string installedPreviewCacheKey(const std::string& previewPath,
                                         bool adaptiveLoad,
                                         const std::string& iconPackId,
                                         const switchu::icons::HslAdjust* hslOverride = nullptr) const;
    PreviewPhase installedPreviewPhase(const std::string& previewPath,
                                       bool adaptiveLoad = false,
                                       const std::string& iconPackId = {},
                                       const switchu::icons::HslAdjust* hslOverride = nullptr) const;
    const nxui::Texture* installedPreviewTexture(const std::string& previewPath,
                                                 bool adaptiveLoad = false,
                                                 const std::string& iconPackId = {},
                                                 const switchu::icons::HslAdjust* hslOverride = nullptr) const;
    bool installedPreviewAdaptive(const std::string& previewPath,
                                  bool adaptiveLoad = false,
                                  const std::string& iconPackId = {},
                                  const switchu::icons::HslAdjust* hslOverride = nullptr) const;
    const nxui::Texture* installedPreviewContrastMask(const std::string& previewPath,
                                                      bool adaptiveLoad = false,
                                                      const std::string& iconPackId = {},
                                                      const switchu::icons::HslAdjust* hslOverride = nullptr) const;
    void primeInstalledPreview(const std::string& previewPath,
                               bool adaptiveLoad = false,
                               const std::string& iconPackId = {},
                               const switchu::icons::HslAdjust* hslOverride = nullptr,
                               int maxSide = 0);
    void syncFinishedInstalledPreviewLoads();
    void trimInstalledPreviewCache();
    // Drop all installed/Icons GPU frames + CPU pixels (Frame Tap Applet headroom).
    void clearInstalledPreviewCache();
    bool selectedIconPackIsColour() const;
    // Installed Icons-tab pack: Custom tint / Flatten / Grayscale controls.
    bool showSelectedIconTintControls() const;
    bool selectedIconShowsHueSat() const;
    IconPackTintState iconPackTintFor(const std::string& packId) const;
    IconPackTintState& selectedIconPackTint();
    const IconPackTintState& selectedIconPackTint() const;
    bool selectedIconCustomTint() const { return selectedIconPackTint().enabled; }
    void beginIconPackTintDraft();
    void discardIconPackTintDraft();
    void setIconCustomTintEnabled(bool enabled);
    void setIconMatchThemeEnabled(bool enabled);
    void setIconFlattenEnabled(bool enabled);
    void setIconGrayscaleEnabled(bool enabled);
    void setIconTintHue(float hue01);
    void setIconTintSat(float sat01);
    void setIconTintLight(float light01);
    bool applyMatchThemePivotsToTint(IconPackTintState& tint,
                                     const std::string& meanSamplePath) const;
    void nudgeIconTintHue(float delta);
    void nudgeIconTintSat(float delta);
    void nudgeIconTintLight(float delta);
    void emitIconPackTint(const std::string& packId, const IconPackTintState& tint);
    switchu::icons::HslAdjust hslAdjustForPack(const std::string& packId) const;
    switchu::icons::HslAdjust hslAdjustFromTint(const IconPackTintState& tint) const;
    void maybeSeedFlattenLightDefault();
    void updateTintSliderAnalog(float dt);
    void primeCommunityPreview(const std::string& previewPath);
    void primeCommunityPreview(const ThemeCatalogClient::Entry& entry);
    void primeVisibleCommunityPreviews();
    void primeVisibleInstalledPreviews();
    void syncFinishedCommunityPreviewLoads();
    void clearCommunityPreviewCache();
    // Hard-drop community + installed preview GPU (blocking). Prefer drip on hide.
    void releasePreviewCachesOnHide();
    // Retire a few preview textures per frame after hide so HOME nav is not
    // stalled by serial Texture::~Texture waitIdle calls.
    bool dripReleasePreviewCachesOnHide(int maxEntries = 2);
    /* pressure=true: reclaim screenshots / excess covers while browsing under
     * GPU pressure. Hide path drips via dripReleasePreviewCachesOnHide(). */
    void trimCommunityPreviewCache(bool pressure = false);
    int previewUploadsBudgetThisFrame() const;

    BoolCb m_musicEnabledCb;
    FloatCb m_musicVolumeCb;
    FloatCb m_sfxVolumeCb;
    IntCb m_gridColumnsCb;
    IntCb m_gridRowsCb;
    IntCb m_actionHintStyleCb;
    BoolCb m_sortLargeTilesCb;
    BoolCb m_batterySaverCb;
    BoolCb m_lockScreenCb;
    IntCb m_powerButtonActionCb;
    StringCb m_lockScreenClockFontCb;
    BoolCb m_iconContrastAdaptCb;
    IntCb m_lockScreenTransitionCb;
    IntCb m_lockScreenZoomDirCb;
    IntCb m_lockScreenWipeDirCb;
    IntCb m_lockAuthModeCb;
    BoolCb m_lockAuthGuardCb;
    IntCb m_lockAuthSetupCb;
    VoidCb m_lockAuthDisableCb;
    BoolCb m_themeLockClockFontOverrideCb;
    BoolCb m_themeIconPackOverrideCb;
    BoolCb m_customizeBackgroundOverrideCb;
    BoolCb m_customizePaletteOverrideCb;
    IntCb m_customizePageCb;
    IntCb m_customizeWallpaperSelectCb;
    IntCb m_customizeWallpaperAdjustCb;
    IntCb m_customizeWallpaperClearCb;
    std::function<void(const std::string&, const std::string&)> m_customizeUiFontCb;
    IntCb m_customizePaletteAdjustCb;
    std::function<void(const ThemeColorSet&)> m_customizePaletteChangeCb;
    VoidCb m_customizePaletteResetCb;
    IntCb m_customizeModeCb;
    BoolCb m_themeMusicOverrideCb;
    BoolCb m_themeMusicAddToPlaylistCb;
    BoolCb m_themeMusicPlayOnApplyCb;
    BoolCb m_musicResumePositionCb;
    IconPackTintCb m_iconPackTintCb;
    VoidCb m_autoThemeOpenCb;
    IntCb m_cursorMotionModeCb;
    BoolCb m_showPageArrowsCb;
    BoolCb m_infiniteScrollGridCb;
    BoolCb m_infiniteScrollDynamicLineCb;
    BoolCb m_pageEdgeJumpHoldCb;
    BoolCb m_giftWrapNewInstallsCb;
    BoolCb m_hideSideRailsCb;
    BoolCb m_rememberMenuPositionCb;
    BoolCb m_backgroundShapesCb;
    IntCb m_pageTransitionModeCb;
    IntCb m_launchAnimationStyleCb;
    VoidCb m_nextTrackCb;
    StringCb m_themeShopApplyCb;
    StringCb m_iconPackApplyCb;
    StringCb m_iconPackDownloadCb;
    StringCb m_iconPackDownloadApplyCb;
    StringCb m_iconPackDeleteCb;
    VoidCb m_iconCatalogUpdatedCb;
    StringCb m_themeShopDeleteCb;
    StringCb m_themeShopDownloadCb;
    StringCb m_themeShopDownloadInstallCb;
    VoidCb m_netConnectCb;
    StringCb m_searchRequestCb;

    bool m_musicEnabled = true;
    float m_musicVolume = 0.4f;
    float m_sfxVolume = 0.7f;
    int m_gridColumns = 5;
    int m_gridRows = 3;
    int m_actionHintStyle = 1;
    bool m_sortLargeTiles = true;
    bool m_batterySaver = false;
    bool m_lockScreenEnabled = false;
    int m_powerButtonAction = 0;
    std::string m_lockScreenClockFont;
    std::string m_lockClockAssetsRoot;
    std::string m_lockClockThemeFontPath;
    std::vector<switchu::lockfonts::Entry> m_lockClockFontEntries;
    std::unordered_map<std::string, std::unique_ptr<nxui::Font>> m_lockClockPreviewFonts;
    bool m_frameTapLiteEngaged = false;
    bool m_iconContrastAdapt = true;
    int m_lockScreenTransition = 0;
    int m_lockScreenZoomDir = 0;
    int m_lockScreenWipeDir = 1;
    int m_lockAuthMode = 0;
    bool m_lockAuthGuardSettings = true;
    bool m_lockAuthEnabled = false;
    bool m_themeLockClockFontOverride = true;
    bool m_themeIconPackOverride = true;
    bool m_customizeBackgroundOverride = false;
    bool m_customizePaletteOverride = false;
    int m_customizePage = 0;
    int m_customizePaletteColorIndex = 0;
    float m_customizeHue = 0.f;
    float m_customizeSat = 0.55f;
    float m_customizeLight = 0.55f;
    ThemeColorSet m_customizePalette{};
    int m_customizeModeIndex = 0; // 0 Dark, 1 Light
    nxui::Texture* m_customizeThumbs[4] = {};
    bool m_customizeHasImage[4] = {};
    std::vector<std::string> m_customizeFontIds;
    std::vector<std::string> m_customizeFontLabels;
    int m_customizeFontIndex = 0;
    bool m_themeMusicOverride = true;
    bool m_themeMusicAddToPlaylist = true;
    bool m_themeMusicPlayOnApply = true;
    bool m_musicResumePosition = true;
    bool m_themeMatchAccentValid = false;
    float m_themeMatchAccentH = 0.f;
    float m_themeMatchAccentS = 0.55f;
    float m_themeMatchAccentL = 0.55f;
    // Committed tints (match config / HOME / Icons grid cards).
    std::unordered_map<std::string, IconPackTintState> m_iconPackTints;
    // Live HSL edit while the detail sheet is open - preview only until Apply.
    bool m_draftTintActive = false;
    std::string m_draftTintPackId;
    IconPackTintState m_draftTint;
    float m_tintSliderHoldTime = 0.f;
    const nxui::Input* m_input = nullptr;
    std::string m_autoThemeSummary;
    int m_cursorMotionMode = 0;
    bool m_showPageArrows = true;
    bool m_infiniteScrollGrid = false;
    bool m_infiniteScrollDynamicLine = false;
    bool m_pageEdgeJumpHold = false;
    bool m_giftWrapNewInstalls = true;
    bool m_hideSideRails = false;
    bool m_rememberMenuPosition = false;
    bool m_backgroundShapesEnabled = true;
    int m_pageTransitionMode = 0;
    int m_launchAnimationStyle = 0;
    std::string m_searchQuery;
    CatalogSortMode m_catalogSortMode = CatalogSortMode::Newest;
    std::vector<ThemeShopEntry> m_allThemeShopEntries;
    std::vector<ThemeShopEntry> m_themeShopEntries;
    std::string m_themeShopSelectedId;
    std::vector<ThemeShopEntry> m_allIconPackEntries;
    std::vector<ThemeShopEntry> m_iconPackEntries;
    std::string m_iconPackSelectedId;

    nxui::ThreadPool* m_threadPool = nullptr;
    nxui::GpuDevice* m_gpu = nullptr;
    nxui::Renderer* m_renderer = nullptr;
    ThemeCatalogClient m_catalogClient;
    ThemeTransferState m_communityTransferState;
    ThemeTransferState m_packageTransferState;
    std::unordered_map<std::string, std::shared_ptr<PreviewImageState>> m_communityPreviewCache;
    std::unordered_map<std::string, std::shared_ptr<PreviewImageState>> m_installedPreviewCache;
    std::vector<ThemeCatalogClient::Entry> m_allCommunityEntries;
    std::vector<ThemeCatalogClient::Entry> m_communityEntries;
    std::vector<ThemeCatalogClient::IconEntry> m_catalogIconEntries;
    std::string m_communitySelectedId;
    std::string m_packageTransferThemeId;
    bool m_packageTransferInstallMode = false;
    bool m_hasPendingCommunityPreviewWork = false;
    bool m_hasPendingInstalledPreviewWork = false;
    std::uint64_t m_communityRevision = 0;
    // Set on each Theme Shop open so Community/Icons re-pull index.json even
    // when a disk cache already exists (renames, new themes, badge flags).
    bool m_catalogNeedsNetworkRefresh = true;
    bool m_detailOpen = false;
    bool m_detailFullscreen = false;
    // Snap blue ring to grid selection after detail close (no Apply->card lerp).
    bool m_snapGridFocus = false;
    ContentFocusArea m_contentFocusArea = ContentFocusArea::Grid;
    DetailFocusArea m_detailFocusArea = DetailFocusArea::Buttons;
    int m_headerButtonIndex = 0;
    int m_detailButtonIndex = 0;
    int m_detailPreviewButtonIndex = 0;
    int m_detailScreenshotIndex = 0;
    nxui::AnimatedFloat m_detailSheetAnim{0.f};
    nxui::AnimatedFloat m_detailFullscreenAnim{0.f};
    // Soft eShop page flip: 1 → 0 after stepPage (sign in m_pageSlideFrom).
    nxui::AnimatedFloat m_pageSlideAnim{0.f};
    float m_pageSlideFrom = 0.f;
    bool m_previewPausedWhileHidden = false;
    int m_installedScrollRow = 0;
    int m_communityScrollRow = 0;
    int m_iconPackScrollRow = 0;
    ShelfMode m_themesShelfMode = ShelfMode::Installed;
    ShelfMode m_iconsShelfMode = ShelfMode::Installed;
    bool m_shopBranchFocused = false;
    nxui::Rect m_shopBranchRect{};
    nxui::Rect m_themeShopBranchRect{};
    nxui::Rect m_iconShopBranchRect{};
    int m_lastCustomTabIndex = -1;
    std::string m_lastPreviewPrimeKey;
    ThemeTouchTarget m_themeTouchTarget = ThemeTouchTarget::None;
    int m_themeTouchIndex = -1;
    float m_themeTouchStartX = 0.f;
    float m_themeTouchStartY = 0.f;
    int m_renderDebugFrames = 0;
};
