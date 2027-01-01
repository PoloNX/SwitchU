#pragma once
#include <nxui/Activity.hpp>
#include <nxui/Application.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/Theme.hpp>
#include "widgets/IconGrid.hpp"
#include "widgets/GlossyIcon.hpp"
#include "core/GridModel.hpp"
#include "widgets/SelectionCursor.hpp"
#include "widgets/WaraWaraBackground.hpp"
#include "widgets/DateTimeWidget.hpp"
#include "widgets/LayoutFlipButton.hpp"
#include "widgets/OrientationButton.hpp"
#include "widgets/BatteryWidget.hpp"
#include "widgets/TitlePillWidget.hpp"
#include "core/AudioManager.hpp"
#include "core/AccessibilityManager.hpp"
#include "widgets/LaunchAnimation.hpp"
#include "widgets/OverlayDialog.hpp"
#include "widgets/QuickSettingsOverlay.hpp"
#include "widgets/ContextMenu.hpp"
#include "widgets/HomeLayoutMenu.hpp"
#include "widgets/ProgressDialog.hpp"
#include "widgets/LockScreen.hpp"
#include "lockauth/LockAuthStore.hpp"
#include "lockauth/LockAuthOverlay.hpp"
#include "widgets/AppletButton.hpp"
#include "widgets/PageIndicator.hpp"
#include "widgets/ProfileCarouselScreen.hpp"
#include "widgets/ProfileLockButton.hpp"
#include "widgets/FolderBackdrop.hpp"
#include "widgets/SteamGridDbBackdrop.hpp"
#include "widgets/FolderZoom.hpp"
#include "steamgriddb/SteamGridDbManager.hpp"
#include "steamgriddb/ArtworkCache.hpp"
#include "steamgriddb/ArtworkSlots.hpp"
#include "steamgriddb/BlockCompress.hpp"
#include "settings/SettingsScreen.hpp"
#include "settings/GameOptionsScreen.hpp"
#include "settings/SteamGridDbPickerScreen.hpp"
#include "settings/HeroCustomizeScreen.hpp"
#include "settings/PaletteCustomizeScreen.hpp"
#include "settings/FolderOptionsScreen.hpp"
#include "settings/AutoThemeScreen.hpp"
#include "settings/ControllerTestScreen.hpp"
#include "settings/TextEntryScreen.hpp"
#include "themeshop/ThemeShopScreen.hpp"
#include "core/Config.hpp"
#include "core/FrameHealth.hpp"
#include "core/HomeLayoutMetrics.hpp"
#include "core/SideRail.hpp"
#include "core/FolderStore.hpp"
#include "core/GiftWrapStore.hpp"
#include "core/TitleNameStore.hpp"
#include "core/FolderPeekComposite.hpp"
#include "core/WidgetStore.hpp"
#include "core/CartridgeSlot.hpp"
#include "core/ThemePreset.hpp"
#include "widgets/LockClockFonts.hpp"
#include "core/LeaveFrameCache.hpp"
#include "sidebar/SidebarManager.hpp"
#include "launcher/AppletLauncher.hpp"
#include "launcher/AppListLoader.hpp"
#include "launcher/IconStreamer.hpp"
#include "core/SystemMessages.hpp"
#include "navigation/MenuNavigator.hpp"
#include "services/ClockService.hpp"
#include "services/AutoThemeService.hpp"
#include "services/FrameTapStatus.hpp"
#ifdef SWITCHU_DEBUG_UI
#include "debug/DebugImGuiOverlay.hpp"
#endif
#include <nxui/widgets/Background.hpp>
#include <nxui/widgets/Box.hpp>
#include <nxui/widgets/GlassPanel.hpp>
#include <nxui/widgets/Label.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <mutex>
#include <atomic>
#include <cstdlib>
#include <future>
#include <utility>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <switch.h>
/* Common SMI types (ParentalAuthMode, …). Needed for Lock/PlayGuard decls in
 * homebrew builds too — those still compile requestParentalUnlock (stub body). */
#include <switchu/smi_protocol.hpp>


#ifdef SWITCHU_HOMEBREW
static constexpr const char* SD_ASSETS = "romfs:";
#else
static constexpr const char* SD_ASSETS = "sdmc:/switch/SwitchU";
#endif

class WiiUMenuApp : public nxui::Activity {
public:
    WiiUMenuApp();
    ~WiiUMenuApp();

    void setTutorialStartupFade(bool enabled);

#ifdef SWITCHU_MENU
    void setStartupStatus(const switchu::smi::SystemStatus& status, bool fastReturn = false,
                          bool startLocked = false, bool startupBoot = false);
#endif

    bool onCreate() override;
    void onDestroy() override;
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& ren) override;
    bool presentInitialFrame(nxui::Renderer& ren) override;
    void onAfterPresent(nxui::Renderer& ren) override;

    nxui::Widget* focusRoot() override;
    bool allowDpadFocusNavigation(nxui::Button button) override;

private:
    struct GridLayoutMetrics {
        float cellW = 150.f;
        float cellH = 150.f;
        float padX = 20.f;
        float padY = 16.f;
    };

    void loadResources();
    void loadStaticTextures();
    GridLayoutMetrics computeGridLayoutMetrics() const;
    GridLayoutMetrics computeGridLayoutMetrics(int columns, int rows) const;
    std::pair<int, int> folderGridDimensions(std::uint32_t folderId) const;
    /// Portrait display dims for an open folder (storage dims stay landscape).
    std::pair<int, int> folderViewDimensions(std::uint32_t folderId) const;
    bool applyFolderGridLayout(std::uint32_t folderId, int columns, int rows);
    void reflowHomeGrid();
    void reflowHomeShell();
    int activeGridColumns() const;
    int activeGridRows() const;
    int landscapeGridColumns() const;
    int landscapeGridRows() const;
    /// Portrait with separatePortraitLayout off — view-only dense projection.
    bool portraitLayoutDerived() const;
    const std::vector<std::uint64_t>& viewLayoutSlots() const;
    /// Landscape slots, separate portrait slots, or the linked portrait view.
    std::vector<std::uint64_t>& mutableLayoutSlots();
    void refreshDerivedPortraitLayout(bool forceRebuildFromLandscape = false);
    void ensurePortraitLayoutEditable();
    /// Write linked portrait slots into landscape (spatial). Save uses force.
    void projectLinkedPortraitLayout(bool force = false);
    void setSeparatePortraitLayout(bool enabled);
    bool isTitleOnLandscapeHome(std::uint64_t titleId) const;
    bool isTitleOnPortraitHome(std::uint64_t titleId) const;
    bool isTitleOnActiveHome(std::uint64_t titleId) const;
    bool ensureAllTitlesHaveMembership();
    std::vector<std::uint64_t> packDenseLayout(
        const std::vector<std::uint64_t>& source,
        int sourceCols, int sourceRows,
        int destCols, int destRows) const;
    nxui::Rect homeGridRect() const;
    void buildGrid();
    void loadProfiles(bool loadImmediately = true);
    void loadNextProfile();
    void finishProfileLoading();
    void refreshProfileLockButton();
    void wireProfileLockNavigation();
    void wireClockNavigation();
    void showHomeLayoutMenu();
    void restoreHomeLayoutMenuFocus();
    void syncHomeLayoutMenuTitlePill();
    bool infiniteScrollActive() const;
    void focusHomeGridFallback();
    bool portraitSingleRowRailNav() const;
    nxui::Widget* railButtonBelow(nxui::Widget* from) const;
    void focusPortraitSingleRowRailBelow(nxui::Widget* from);
    void wirePortraitSingleRowRailUp();
    void ensureHomeTitleFocus(std::uint64_t preferredTitleId = 0);
    std::uint64_t mostRecentlyOpenedTitleId() const;
    void createProfileCarousel();
    void openProfileCarousel();
    void setLockedProfile(std::optional<AccountUid> uid);
    void composeRootPending(std::vector<PendingApp>& apps);
    GridModel buildRootFolderModel();
    GridModel buildOpenFolderModel(std::uint32_t folderId) const;
    void applyDisplayModel(GridModel model, std::uint64_t focusId, bool animate,
                           const IconAppearOptions& appear = {},
                           bool instantFocus = false,
                           bool morphLayout = false);
    // Shared tail of applyDisplayModel (reconcile → setup → focus). Used by the
    // one-shot path and by the chunked single-row commit after icons are built.
    void completeDisplayModelApply(std::vector<std::shared_ptr<GlossyIcon>> icons,
                                   std::vector<std::uint64_t> titleIds,
                                   std::uint64_t focusId, bool animate,
                                   const IconAppearOptions& appear,
                                   bool instantFocus, bool morphLayout);
    void prepareRetainedImagePins(const GridModel& newModel);
    std::shared_ptr<GlossyIcon> makeDisplayIcon(const AppEntry& entry);
    nxui::Rect folderTileRect(std::uint32_t folderId) const;
    void snapCursorToFocus();
    bool touchPointerActive();
    void syncCursorMotionForInput();
    void syncEditJiggle();
    void syncPageIndicator();
    void flipPageFromEdge(int dir);
    void requestOpenFolder(std::uint32_t folderId, std::uint64_t focusTitleId = 0);
    void openCapturedFolder();
    // Applies folderDefaultView without writing appLayoutMode to config.
    void applyFolderDefaultViewOnOpen();
    // Restores HOME layout from config if open forced a temporary mode.
    void restoreHomeLayoutAfterFolder();
    // `animated` plays the mirrored close (icons fly back into the tile, then
    // the root grid is rebuilt); otherwise the root grid is rebuilt right away.
    void closeFolder(bool preserveEditMode = false, bool animated = false);
    void finishCloseFolder(std::uint32_t oldId, bool preserveEditMode);
    // 3DS-style gift wrap for newly installed titles (Theme Shop → Interface).
    void syncGiftWrapFromCatalog(const std::vector<std::uint64_t>& titleIds);
    // Shared by Theme Shop Interface + Game Options Data Management toggles.
    void setGiftWrapNewInstalls(bool enabled);
    void setHideSideRails(bool hidden);
    bool sideRailsShown() const;
    void applySideRailVisibility();
    // Live portrait rail bottom so page arrows follow 1–5 occupied slots.
    float portraitRailBottomY() const;
    void reloadGiftTexture();
    void rebindGiftTextures();
    bool hasCustomGiftImage() const;
    void openGiftWrapPicker();
    void applyGiftWrapImage(const std::string& path);
    void openGiftWrapCustomize();
    void clearGiftWrapImage();
    void refreshGiftWrapOptions();
    void applyGiftPresentation(GlossyIcon& icon, std::uint64_t titleId,
                               const std::string& realTitle);
    void unwrapGift(std::uint64_t titleId, GlossyIcon* icon);
    void finishUnwrapGift(std::uint64_t titleId, GlossyIcon* icon);
    void unwrapAllGifts();
    // Persist wrap + rebuild HOME so the title becomes a 1×1 gift again.
    bool rewrapGift(std::uint64_t titleId);
    void showGiftOptionsDialog(GlossyIcon* icon);
    void renderRewrapHoldProgress(nxui::Renderer& ren);
    std::uint64_t focusedRewappableTitleId();
    // Soft-land streamer + paced hero preload after focus dumps back onto the
    // poster shelf (folder / keyboard / SGDB / settings leave / HOME return).
    void paceShelfAfterOverlayClose();
    // True while D-pad / recent focus motion should keep folder fills and
    // game-artwork GPU uploads off the navigation frames.
    bool holdHomeBrowseHeavyWork();
    nxui::Rect folderPanelRect() const;
    // Re-anchor open-folder glass + title after leave-splash / layout settles.
    void refreshOpenFolderChrome();
    void placeFolderHeader(const nxui::Rect& panel);
    void syncSteamGridDbLogoArea();
    void syncFolderHeader();
    void createFolder(int targetSlot = -1);
    void showAddContextMenu(int targetSlot, const nxui::Rect& anchor);
    // Touch hold / hold Plus: compact popup for tiles, folders, and rail buttons.
    void showTileHoldContextMenu();
    void showRailHoldContextMenu();
    void showHoldActionMenu();
    void renameTitle(std::uint64_t titleId);
    void confirmDeleteSoftware(std::uint64_t titleId, const std::string& title,
                               bool closeGameOptionsOnSuccess);
    void confirmDeleteFolder(std::uint32_t folderId);
    // Album button: default action (Applet / Full RAM / Menu), popup, and settings.
    void handleAlbumAction();
    void launchAlbumAppletMode();
    void launchAlbumFullRamMode();
    void launchAlbumNativeMode();
    void showAlbumActionMenu();
    void showAlbumSettingsDialog();
    nxui::Widget* albumUiAnchor();
    std::uint64_t resolveAlbumFullRamDonorTitleId() const;
    void showWidgetTypeMenu(int targetSlot, const nxui::Rect& anchor);
    void showWidgetSizeMenu(int targetSlot, const nxui::Rect& anchor,
                            switchu::widgets::WidgetType type);
    void showWidgetAssetMenu(int targetSlot, const nxui::Rect& anchor,
                             switchu::widgets::WidgetType type,
                             switchu::widgets::WidgetSize size);
    void showWidgetOptionsMenu(std::uint32_t widgetId, int slot,
                               const nxui::Rect& anchor);
    void createWidget(int targetSlot, switchu::widgets::WidgetType type,
                      switchu::widgets::WidgetSize size,
                      const std::string& assetRef = {});
    bool saveWidgetsOrReport(const char* operation);
    bool canPlaceWidget(int targetSlot, switchu::widgets::WidgetSize size,
                        std::uint32_t ignoringWidgetId = 0) const;
    void normalizeWidgetPlacements();
    std::vector<std::pair<std::string, std::string>> listWidgetAssets(bool screenshotsOnly) const;
    std::string resolveWidgetAssetRef(const std::string& assetRef) const;
    void syncWidgetPageAssets();
    std::string randomScreenshotPath(std::uint32_t widgetId) const;
    std::string widgetTypeLabel(switchu::widgets::WidgetType type) const;
    std::string widgetDurationLabel(std::uint64_t seconds) const;
    void refreshRecentActivityDuration();
    void ensureRecentWidgetAssets(std::uint64_t titleId);
    void pollRecentWidgetAssets();
    void ensureLockArtPrefetch();
    void pollLockArtPrefetch();
    void ensureLaunchExpandPrefetch();
    void pollLaunchExpandPrefetch();
    bool consumeLaunchExpandPrefetch(std::uint64_t titleId, const std::string& path);
    void syncRecentWidgetTextures();
    /// Queue tall/wide face decode. `forceReload` re-decodes even when a face
    /// is already resident (Tile Size change) without dropping the old GPU
    /// textures until the replacement uploads.
    void ensureGameArtwork(std::uint64_t titleId, bool forceReload = false);
    void startNextGameArtworkDecode();
    void pollGameArtworkAssets();
    void syncGameArtworkTextures(std::uint64_t titleId);
    switchu::widgets::WidgetSize gameGridSize(std::uint64_t titleId,
                                               AppLayoutMode mode) const;
    // Preferred tile footprint saved in layout.json (before view demotion).
    switchu::widgets::WidgetSize layoutStorageSpan(std::uint64_t titleId) const;
    // Footprint a title occupies in the grid layout. Widgets carry their own
    // size; games may be configured as 2x1, 4x2, 2x2, or 2x3 tiles.
    switchu::widgets::WidgetSize layoutSlotSpan(std::uint64_t titleId) const;
    // Live HOME span after grid-fit demotion. Artwork decode must follow this,
    // not the saved 2×2 / 2×3 preference, or a reflowed 2×1 stays blank.
    switchu::widgets::WidgetSize artworkFaceSize(std::uint64_t titleId) const;
    // Anchor cell of the tile covering `cell`, or -1 when the cell is free.
    int layoutSpanAnchorFor(int cell) const;
    int layoutSpanAnchorFor(const std::vector<std::uint64_t>& slots, int cell) const;
    // True when a tile of `size` can be anchored at `anchor` in `slots`
    // (page bounds respected, every covered cell empty).
    bool layoutFitsAt(const std::vector<std::uint64_t>& slots, int anchor,
                      switchu::widgets::WidgetSize size) const;
    // Best top-left for dropping `size` so the footprint covers `dropCell`
    // (or is nearest to it). -1 when nothing fits.
    int layoutDropAnchorFor(const std::vector<std::uint64_t>& slots, int dropCell,
                            switchu::widgets::WidgetSize size) const;
    bool canPlaceGridItem(int targetSlot, switchu::widgets::WidgetSize size,
                          std::uint64_t ignoringTitleId = 0,
                          std::uint64_t alsoIgnoringTitleId = 0) const;
#ifdef SWITCHU_MENU
    void activateApplication(GlossyIcon* source, AppEntry* entry,
                             std::uint64_t titleId,
                             const std::string& launchTitle,
                             bool skipCloseConfirm = false);
    void resumeSuspendedApplication(std::uint64_t titleId,
                                    const std::string& launchTitle);
#endif
    void scheduleLeaveCapture(std::function<void()> afterCapture,
                              std::uint64_t previewSuspendedTitleId = 0);
    /// Show Closing Software… then terminate after a couple of paints (same-frame
    /// terminate freezes on the old Close buttons).
    void beginCloseSoftwareBusy();
    void tickPendingCloseSoftwareTerminate();
    bool hasActiveLeaveCaptureOverlay() const;
    /// Settings / Theme Shop / Game·Folder Options and related tabbed windows.
    bool settingsLikeWindowActive() const;
    /// Active TabbedOverlayScreen window, else nullptr (non-tabbed keep screen legend).
    const TabbedOverlayScreen* activeTabbedWindow() const;
    void pollDeferredLeaveCapture();
    /// Visual-only suspended outline for leave-frame capture (no focus move).
    void setSuspendedIconVisuals(std::uint64_t titleId);
    /// Align green pulse + blue cursor + leave-session focus to the launching
    /// title before the splash frame is captured (does not open folders).
    void previewLeaveCaptureTitle(std::uint64_t titleId);
    LeaveFrameSession captureLeaveSession() const;
    /// Hash of on-screen tile order / sizes / sort — resume misses when HOME moved.
    std::uint64_t leaveLayoutFingerprint() const;
    bool saveLeaveFrame(nxui::Renderer& ren);
    void restoreLeaveSession();
    void setLeaveMotionFrozen(bool frozen);
    void updateLeaveSplashHandoff(float dt);
    bool leaveSplashActive() const;
    void renameFolder(std::uint32_t folderId);
    std::string catalogTitleFor(std::uint64_t titleId) const;
    std::string displayTitleFor(std::uint64_t titleId, const std::string& catalogTitle) const;
    bool unifiedCartridgeEnabled() const { return m_config.unifiedCartridgeTile; }
    const AppEntry* insertedGameCard() const;
    bool hidesClassicGameCard(const AppEntry& app) const;
    AppEntry makeCartridgeSlotEntry() const;
    std::uint64_t cartridgeArtworkTitleId(std::uint64_t titleId) const;
    std::uint64_t cartridgeHomeArtworkTitleId(std::uint64_t titleId) const;
    std::uint64_t cartridgeLaunchTitleId(std::uint64_t titleId) const;
    std::uint64_t cartridgeFocusTitleId(std::uint64_t titleId) const;
    void maybeFetchCartridgeArtwork();
    void ensureCartridgeSlotDefaultArtwork();
    bool m_cartridgeSlotHeroChecked = false;
    void rememberCartridgeHomeArt();
    bool captureCartridgeSlotSwap(std::uint64_t previousArtId, bool inserting);
    void beginCartridgeSlotSwap();
    void releaseCartridgeSlotSwapIfIdle();
    bool m_cartridgeHomeArtKnown = false;
    bool m_cartridgeSwapPending = false;
    bool m_cartridgeSwapInsert = true;
    bool m_cartridgeInsertClickPending = false;
    std::uint64_t m_lastCartridgeHomeArtId = 0;
    std::unique_ptr<nxui::Texture> m_cartridgeSwapTexture;
    std::unique_ptr<nxui::Texture> m_cartridgeRailSwapTexture;
    void invalidateCartridgeRailFace();
    void applyTitleDisplayName(std::uint64_t titleId);
    void showFolderContextMenu(std::uint32_t folderId);
    bool saveFoldersOrReport(const char* operation);
    void createTextEntry();
    void requestTextEntry(const std::string& title, const std::string& guide,
                          const std::string& initial, int maxLength, bool password,
                          std::function<void(const std::string&)> onAccept);
    void editSteamGridDbApiKey();
    void startSteamGridDbScrape();
    void cancelSteamGridDbScrape();
    void confirmSteamGridDbClearDecodeCaches();
    void confirmSteamGridDbClearUnused();
    void confirmSteamGridDbClearAll();
    using ArtTarget = settings::artwork::ArtTarget;
    void openSteamGridDbPicker(const ArtTarget& target,
                               const std::string& query = std::string());
    void openSteamGridDbPickerForTitle(std::uint64_t titleId,
                                       const std::string& title,
                                       const ArtTarget& target,
                                       const std::string& query = std::string());
    void startSteamGridDbBrowse(SteamGridDbManager::ArtworkKind kind);
    void openHeroCustomize(std::uint64_t titleId = 0,
                           const std::string& titleName = {});
    void openSlotCustomize(std::uint64_t titleId, int cols, int rows);
    void openParentCustomize(std::uint64_t titleId, SteamGridDbManager::ArtworkKind kind);
    /// Multi-tab crop for every available art kind on a title/folder.
    void openArtworkCustomize(std::uint64_t titleId, const ArtTarget& initial);
    void raiseHeroCustomizeOverlay();
    void clearSteamGridDbArtwork(std::uint64_t titleId, const ArtTarget& target);
    // Confirms first when clearing a family parent that still has size children.
    void requestClearSteamGridDbArtwork(std::uint64_t titleId, const ArtTarget& target);
    void applyLocalArtwork(const std::string& path);
    settings::artwork::State buildArtworkState(std::uint64_t titleId, int sizeIndex);
    void fillFolderOptionsInfo(FolderOptionsScreen::FolderInfo& info,
                               const switchu::folders::Folder& folder,
                               std::uint64_t pseudo);
    // Re-push artwork rows to whichever options screen shows this title / folder.
    void refreshArtworkOptions(std::uint64_t titleId);
    void refreshGameOptionsHeaderIcon(std::uint64_t titleId);
    void refreshFolderOptionsHeaderIcon();
    void onArtworkCropSaved(std::uint64_t titleId, bool posterPresentation = false,
                            bool railPresentation = false);
    void showArtworkToast(const std::string& msg, float seconds = 2.6f);
    std::string artworkTitleFor(std::uint64_t titleId, const std::string& hint) const;
    void editSteamGridDbPickerQuery();
    void applySteamGridDbCandidate(const SteamGridDbManager::BrowseResult& browse,
                                   const SteamGridDbManager::Candidate& candidate);
    void syncSteamGridDb();
    void showFocusedSteamGridDbArtwork(bool forceReload = false);
    bool steamGridDbArtworkAllowedHere() const;
    void applySteamGridDbHeroPresentation();
    // Layout the user still sees (grid stays up during poster prefetch).
    AppLayoutMode presentationLayoutMode() const;
    void applyTheme();
    // Recolor HOME chrome (HUD / sidebars / hints) from m_homeChrome.
    void applyHomeChrome();
    // When full-opacity heroes fight the active theme, temporarily flip chrome
    // contrast (light theme + dark hero → dark chrome, and vice versa).
    void updateHeroAwareChrome(bool force = false);
    void syncHeroBackdropPresentation();
    void applyThemeResources(const ThemePreset& preset);
    void retryPendingBackgroundImage();
    void applyUiLanguage();
    void rebuildThemeFromColors();
    ThemePreset buildEffectiveThemePreset();
    void refreshCustomizeThemeShopState();
    /// Drop cached Customize wallpaper thumbs so the next refresh reloads from disk.
    void invalidateCustomizeWallpaperThumbs();
    void openCustomizeWallpaperPicker(int slot);
    void openCustomizeWallpaperAdjust(int slot);
    void openCustomizePaletteAdjust(int colorIndex);
    void clearCustomizeWallpaperSlot(int slot);
    void syncLockCustomizeWallpaper();
    std::string resolveThemeAssetPath(const ThemePreset& preset, const std::string& rawPath) const;
    ThemePreset* findPresetPtr(const std::string& name);
    void deletePreset(const std::string& presetId);
    void startSoftwareDeletion(uint64_t titleId, const std::string& title,
                               bool closeGameOptionsOnSuccess);
    void syncSoftwareDeletion();
    // Drop a title from the local HOME model immediately after uninstall so the
    // tile does not linger until the daemon catalog rebuild finishes.
    void forgetUninstalledTitle(std::uint64_t titleId);
    void updateCursor();
    struct ActionHint {
        std::string icon;
        std::string label;
    };
    std::vector<ActionHint> buildActionHints();
    std::vector<ActionHint> buildScreenActionHints();
    const std::vector<ActionHint>& cachedActionHints();

    struct HintCapsule {
        std::string icon;
        std::string label;
        std::string outgoing;              // label fading out during a swap
        float width = 0.f;
        float widthFrom = 0.f, widthTo = 0.f;
        float widthT = 1.f;                // 0..1
        float swapT  = 1.f;                // 0..1
    };
    std::vector<HintCapsule> m_hintCapsules;
    std::vector<ActionHint> m_actionHintsFrame;
    bool m_actionHintsFrameValid = false;
    void  syncHintCapsules(float dt);
    float hintCapsuleWidth(const std::string& icon, const std::string& label);
    void renderActionHintBar(nxui::Renderer& ren);
    void renderActionHintPanel(nxui::Renderer& ren);
    void renderPageArrows(nxui::Renderer& ren);
    void renderDeletePageButton(nxui::Renderer& ren);
    bool pagingAvailable();

    struct PageArrowAnim {
        float show  = 0.f;   // 0..1
        float press = 0.f;   // 1 -> 0
    };
    PageArrowAnim m_arrowAnimLeft, m_arrowAnimRight;
    bool m_touchArrowLeft = false, m_touchArrowRight = false;
    bool m_touchBattery = false;
    bool m_touchClock = false;
    bool m_touchLayoutFlip = false;
    bool m_touchOrientationBtn = false;
    bool m_touchHintInfo = false;
    // Last-drawn R3 Info chip (empty if legend omitted this frame).
    nxui::Rect m_hintInfoHitRect{};

    nxui::Rect pageArrowRect(bool left);
    nxui::Rect deletePageButtonRect() const;
    void kickPageArrow(int dir);
    bool flipPage(int dir);
    void retargetEditDropAfterPageFlip(int page);
    // Hold ZL/ZR: first / last page (or shelf ends in single-row).
    // Skips last-page ZR when add-page owns that hold.
    bool jumpToPageEdge(int dir);
    // Single-row: jump by grid page size (same local cell when possible).
    bool flipDynamicLinePage(int dir);
    // Move mode: keep the carried tile on the single-row landing slot.
    void followSingleRowEditFocus(int index);
    bool addPageAvailable();
    bool currentPageEmpty() const;
    bool deletePageAvailable() const;
    void createPage();
    void showDeletePageDialog();
    void deleteCurrentPage();
    void deleteAllUnusedPages();
    float m_addPageHold = 0.f;
    bool  m_addPageMode = false;
    bool  m_addPageTouchHold = false;
    // Hold ZL/ZR past tap threshold → first/last page (opt-in) or page walk.
    float m_pageEdgeHoldSec = 0.f;
    int   m_pageEdgeHoldDir = 0; // -1 ZL, +1 ZR, 0 idle
    bool  m_pageEdgeHoldFired = false;
    float m_pageWalkRepeatSec = 0.f; // interval between walk flips when jump off
    // Move-mode D-pad at grid edge: short → pin to rail, hold → page.
    float m_editEdgeHoldSec = 0.f;
    int   m_editEdgeHoldDir = 0; // -1 left, +1 right, 0 idle
    bool  m_editEdgeHoldPaged = false;
    bool  m_editEdgeHoldArmed = false;
    // Hold Minus (Select) on an unwrapped title → rewrap with Add Page-style ring.
    // m_rewrapPressSec tracks raw Minus time; ring progress starts only after
    // kHomeChordTapMaxSec so a tap that switches view never paints the gift ring.
    float m_rewrapHold = 0.f;
    float m_rewrapPressSec = 0.f;
    std::uint64_t m_rewrapHoldTitleId = 0;
    float m_deletePageShow = 0.f;
    float m_deletePageHold = 0.f;
    bool  m_touchDeletePage = false;
    bool  m_deletePageMinusArmed = false; // Minus pressed while empty-page delete is available
    int findTitleIndex(uint64_t titleId) const;
    bool focusTitle(uint64_t titleId, bool instantFocus = false);
    bool focusSideRailTitle(std::uint64_t titleId);
    void markSuspendedIcon(uint64_t titleId);
    void closeActiveOverlays(bool closeFolders = true);
    void handleTouch();
    std::shared_ptr<GlossyIcon> makeIcon(const AppEntry& entry);
    nxui::Texture* folderCoverTexture(std::uint64_t titleId, bool preferPoster = false,
                                      bool allowColdLoad = true);
    /// Small square icon for folder peek stacks (never loads posters).
    /// When allowBorrow is true, may return a live IconStreamer/grid texture
    /// (tracked in m_folderPeekBorrowed) to avoid sync decode on morph commit.
    nxui::Texture* folderPeekTexture(std::uint64_t titleId, bool allowBorrow = true,
                                     bool allowColdLoad = true);
    /// GPU texture already resident on an Application tile, if any.
    nxui::Texture* findResidentAppTexture(std::uint64_t titleId) const;
    /// Decode borrowed peeks into m_folderPeekCache (budgeted) so streamer
    /// poster swaps cannot overwrite folder stacks mid-display.
    int promoteBorrowedFolderPeeks(int maxPromotions);
    /// Promote a few borrows, then allow streamer recycle only when none remain.
    bool streamerMayRecycleTextures();
    void streamerOnPageChanged(int currentPage, int iconsPerPage,
                               nxui::GpuDevice& gpu, nxui::Renderer& ren,
                               const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);
    void streamerForceReload(int currentPage, int iconsPerPage,
                             nxui::GpuDevice& gpu, nxui::Renderer& ren,
                             const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);
    void streamerReloadTitle(std::uint64_t titleId, int currentPage, int iconsPerPage,
                             nxui::GpuDevice& gpu, nxui::Renderer& ren,
                             const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);
    std::uint64_t resolveFolderCoverTitleId(const switchu::folders::Folder& folder,
                                            bool preferPoster) const;
    bool preferSingleRowPosters() const;
    /// Single-row streamer posters. Grid 2x3 uses dedicated game-artwork instead.
    bool preferPosterIconData(std::uint64_t titleId) const;
    // centerIndex < 0 or radius < 0 → all folders; otherwise only nearby slots
    // (used by slim layout morph so commit stays cheap).
    // allowColdLoad == false keeps SD-card reads and GPU uploads off the frame:
    // tiles whose art is not cached already stay queued for the incremental
    // one-folder-per-frame fill instead of stalling the view toggle.
    void applyFolderCoversToIcons(int centerIndex = -1, int radius = -1,
                                  bool allowColdLoad = true);
    // Battery Saver / Frame Tap reclaim: drop peeks/composites/covers.
    void clearFolderCoversForFrameTapLight();
    bool folderTileNeedsArt(int index) const;
    void markFolderCoverFilled(int index);
    void ensureFolderCoverFillDoneSize();
    /// Sync-fill the focused folder (and optional neighbours) when peeks are empty.
    void warmFolderPeeksAroundFocus(int radius = 0);
    /// Cold/cached fill for every folder on the current grid page (or ±4 in
    /// single-row). Call after page turns and streamer churn.
    void warmFolderCoversOnCurrentPage(bool allowColdLoad);
    /// At splash handoff: disk-attach nearby composites, queue-bake the rest.
    void warmFolderCompositesEarly();
    /// Cap peeks/composites/covers; drip-destroy far-from-focus entries.
    void trimFolderArtCachesDrip();
    int nextFolderCoverFillIndex(int focus) const;
    /// Start worker decodes for the nearest unfilled custom-poster folders.
    void prefetchFolderCoverDecodes(int focus, int maxInFlight);
    /// Grid: on first/last page, ZL/ZR snaps to start/end of the current row.
    bool snapGridRowEdge(int dir);
    nxui::Texture* folderPeekCompositeTexture(std::uint32_t folderId,
                                              bool allowColdLoad = true);
    void requestFolderPeekCompositeBake(std::uint32_t folderId);
    void pumpFolderPeekComposites();
    void invalidateFolderPeekComposite(std::uint32_t folderId);
    void invalidateFolderPeekCompositesForTitle(std::uint64_t titleId);
    /// Drop cache and re-queue bake/attach for one folder tile.
    void refreshFolderPeekComposite(std::uint32_t folderId);
    void attachFolderPeekComposite(GlossyIcon& icon, std::uint32_t folderId,
                                   nxui::Texture* composite);
    void wireFocusCallback();
    void wireGlobalActions();
    // HOME button shortcuts arm on press. Shoulder/face actions fire only as
    // clean taps (press+release under kHomeChordTapMaxSec) so holding L/R/A/…
    // for Sphaira / Ultrahand / HOS overlays does not open Quick Settings etc.
    // R+A is Atmosphere title override (hbmenu, full RAM) — Activate still
    // launches while R is held. D-pad settles after a short grace while held.
    enum class HomeChordShortcut : std::uint8_t {
        QuickSettings = 0, // L
        Sort,              // R
        EditMove,          // Y
        Activate,          // A
        PagePrev,          // ZL
        PageNext,          // ZR
        Properties,        // Plus
        ChangeView,        // Minus
        Orientation,       // L3 — Flip-Grip cycle (chord-grace like shoulders)
        ActionHints,       // R3 — legend show/hide (solo tap only)
        NavLeft,           // D-pad Left
        NavRight,          // D-pad Right
        NavUp,             // D-pad Up
        NavDown,           // D-pad Down
        Count
    };
    void armHomeChordShortcut(HomeChordShortcut which);
    void cancelHomeChordShortcuts();
    void tickHomeChordShortcutGuards(float dt);
    void tryActivateFocusedHomeIcon();
    void openFocusedSelectionProperties();
    void toggleAccessibilitySpeech();
    bool handleAccessibilityToggleCombo();
    bool isCurrentFocusableWidget(nxui::Widget* w) const;
    std::string accessibilityPositionFor(nxui::Widget* w) const;
    void createSettings();
    void createQuickSettings();
    void openQuickSettings();
    void persistMusicPlaybackState(bool updateEnabledFlag = false);
    void resumeMenuMusicAfterReturn();
    // Console sleep: the daemon announces the sleep before the system goes
    // under, because an applet left running keeps presenting frames, playing
    // music and doing its frame work for the whole sleep.
    void enterSystemSleep();
    void leaveSystemSleep();
    /// Sleep-only Lock view (not AppLayoutMode). Curtain unlock restores HOME.
    void enterLockView(bool instant = false);
    void finishExitLockView(bool resumeSuspended);
    bool lockViewActive() const { return m_lockViewActive; }
    /// Lock covers HOME/customize; Sign-in must stay above Lock; launch anim on top.
    void raiseLockInputStack();
    void applyLockScreenClockFont();
    void refreshLockClockFontEntries();
    void restoreFocusAfterLock();
    void pollSleepNotifications();
    void onUpdateAwake(float dt);
    void tickFrameTapLightPath(float dt);
    // Soft-land back to lite browse radius after NeedHeadroom focus-only.
    void restoreFrameTapLightBrowse(const char* reason);
    void enterFrameTapLightPath(const char* reason);
    void leaveFrameTapLightPath(const char* reason);
    // WaraWara shapes off while Battery Saver / reclaim holds art down.
    // Idle Frame Tap viewing keeps the animation.
    void applyFrameTapLiteBackground(bool lite);
    // Folder faces + WaraWara follow frameTapArtSuppressed(), not the
    // viewer light path itself.
    void syncFrameTapVisualLite();
    // Persist + sync QS/Theme Shop; enter/leave lite when FT viewer is not holding it.
    void applyBatterySaver(bool enabled);
    void applyConsoleBatteryStatus(int percent, bool charging);
    // Slow local PSM sample for HOME/Lock chrome (daemon SMI can stall; QS
    // already polls and was the only path that refreshed %).
    void sampleConsoleBatteryNow();
    void tickConsoleBattery(float dt);
    void tickControllerBatteries(float dt);
    void tickDisplayMode();
    void logFrameTapLightSoak(const char* tag);
    // Free GPU icon/poster memory before resume/launch so FT can remount.
    void reclaimForFrameTapLaunch(const char* reason);
    // Clamp GpuDevice refuse headroom to free − UI reserve (never brick chrome).
    void applyFrameTapLightHeadroom(bool preferHigherTarget);
    // Temporary soak inventory — gated by sdmc:/config/SwitchU/mem_inventory.
    void tickMemInventory(float dt);
    void logMemInventory(const char* tag);
    void releaseLeaveSplashGpu(const char* reason);
    void closeQuickSettings();
    void createThemeShop();
    void createGameOptions();
    void createFolderOptions();
    void createAutoThemeScreen();
    void openAutoThemeSettings();
    void refreshAutoThemeSummary();
    void pushGeoDisplayToScreen();
    void createControllerTest();
    void reloadThemePresets();
    void loadStartupThemePresets();
    void ensureAllThemePresets();
    void pollThemePresetScan();
    // rebuildTab=false: update selection/tints without rebuildCurrentTab (Apply path).
    // forceEntries=false (Theme Shop open path) skips the SD-heavy theme / icon-pack
    // entry scans when nothing they depend on has changed since the last build.
    void refreshThemeShopState(bool rebuildTab = true, bool forceEntries = true);
    void refreshThemeShopIconPackEntries();
    void warmThemeShopScan();
    std::string m_themeShopEntriesSig;
    std::vector<ThemeShopScreen::ThemeShopEntry> buildThemeShopEntries();
    std::vector<ThemeShopScreen::ThemeShopEntry> buildIconPackEntries();
    std::string resolvedIconPackId() const;
    void persistMissingIconPackHeal();
    std::string iconsDirectoryForPack(const std::string& packId) const;
    void applyIconPack(const std::string& packId);
    void syncColourIconContrast();
    // Apply rematched Match-theme HSL to sidebar state before reloadAssets.
    void applyActivePackHslToSidebar();
    // Recompute HSL pivots for packs with Match theme when accent colours change.
    // syncSidebar=false: config/shop only (Activate rematches before one sidebar bake).
    void rematchIconPackTintsToTheme(bool syncSidebar = true);
    void reloadSidebarIcons();
    std::string resolveActiveIconGlyphPath(const char* fileName) const;
    void startThemePackageTransfer(const ThemeCatalogClient::Entry& entry, bool installMode);
    void syncThemePackageTransfer();
    // Icon shop: installs a catalog pack (reusing the theme transfer slot).
    void startIconPackTransfer(const ThemeCatalogClient::IconEntry& entry, bool applyAfter);
    const ThemeCatalogClient::IconEntry* findCatalogIconEntry(const std::string& packId) const;
    void removeIconPack(const std::string& packId);
    // Older theme packages ship assets/icons; move them into the shared icon
    // directory so they behave exactly like a downloaded pack.
    void extractThemeIconPack(const std::string& packId, const std::string& themeRoot);
    void activateThemePreset(ThemePreset* preset, bool applyBundledSound);
    void applyAutoThemeConfig();
    void evaluateAutoTheme(bool force);
    void maybeFetchGeoLocation();
    void pollGeoLocationFetch();
    std::string resolveSoundPresetId(const std::string& preset) const;
    void loadSoundPreset(const std::string& preset);
    void changeSoundPreset(const std::string& preset);
    std::vector<std::string> scanAvailablePresets();
    void loadMenuLayout();
    void saveMenuLayout();
    void applySideRailState(bool rebuildGrid = false);
    void remountSidebarButtons();
    void syncSideRailTitleIcons();
    // Drop rail pins whose titles left the catalog (uninstall / ejected card).
    bool pruneMissingSideRailTitles();
    // Remount after a pin drop, otherwise just restyle gift faces.
    void refreshSideRailAfterCatalog();
    IconStreamer::DecodedIcon decodeRailTitleFace(std::uint64_t titleId) const;
    void setEditRailSlotsVisible(bool show);
    bool setEditTargetRail(int side, int slotIndex);
    bool singleRowSideRailEdit() const;
    bool moveEditAlongSingleRowRail(int delta);
    bool leaveSingleRowRailToTitles();
    bool moveEditTowardNearestRail();
    bool commitEditToRailTarget();
    bool enterEditModeFromRail();
    void showSideRailOptions();
    void showSystemRailOptions(switchu::siderail::SystemId sysId);
    void showRailTitleOptions(std::uint64_t titleId, nxui::Texture* icon);
    void handleEmptyCartridgeArtChange(std::uint64_t titleId, std::uint64_t artTitleId,
                                       bool enabled);
    void bindGameOptionsFolderControls(std::uint64_t titleId, bool railPin);
    // Shared Game Options / Folder Options membership write. Game Options locks
    // the last location; Folder Options restores HOME when this folder was last.
    bool setTitleFolderMembership(std::uint32_t folderId, std::uint64_t titleId,
                                  bool member, bool restoreHomeIfLast);
    void bindFolderOptionsSoftwareControls(std::uint32_t folderId);
    void fillFolderSoftwareCatalog(std::uint32_t folderId);
    void queryFolderSoftwarePlayStats(bool lastPlayed, bool playtime);
    void openAppliedIconPackTint();
    void fillSideRailSystemVisibility(GameOptionsScreen::GameInfo& game) const;
    void bindSideRailSystemVisibility();
    void activateRailTitle(std::uint64_t titleId);
    bool isRailButton(nxui::Widget* w) const;
    bool resolveFocusedRailSlot(int& side, int& slotIndex) const;
    const SidebarManager::ButtonSlotMeta* focusedRailMeta() const;
    void bindEditRailActions(AppletButton* btn);
    void unbindEditRailActions();
    bool moveEditTowardRail(bool leftSide);
    bool quiesceWritersForPowerAction();
    void applyMenuLayoutToPending(std::vector<PendingApp>& apps);
    void startEditGhost(GlossyIcon* sourceIcon);
    nxui::Texture* adoptEditGhostTexture(GlossyIcon* sourceIcon);
    void detachEditSourceIcon();
    void reattachEditSourceIcon();
    void stopEditGhost();
    void updateEditGhost(float dt);
    // Re-anchor move-mode placement after the grid model changes (folder
    // open/close, rebuild). preferEmptySlot picks a free cell on the *current*
    // page only — never yank the user onto a later blank page when page 0 is full.
    void syncEditPlacementAfterModelChange(bool preferEmptySlot);
    bool commitEditModePlacement();
    bool activateEditModeTarget();
    // Multi-cell folders only store Folder at the top-left; other cells are
    // WidgetContinuation. Resolve any cell inside the footprint to that anchor
    // so drop / hover-open / cursor highlight work across the whole folder.
    int resolveEditFolderDropAnchor(int cell) const;
    bool moveFocusedIcon(nxui::FocusDirection dir);
    void enterEditMode();
    void exitEditMode();
    void bindEditActions(GlossyIcon* icon);
    void unbindEditActions();
    bool isEditableIcon(nxui::Widget* w) const;
    void announceFocusedWidget(nxui::Widget* w);
    std::string accessibilityContextFor(nxui::Widget* w) const;
    std::string accessibilityActionsFor(nxui::Widget* w) const;

    void toggleAppLayoutMode();
    void setAppLayoutMode(AppLayoutMode mode);
    // Keeps the Change View button's three-way hint in sync with the view.
    void syncLayoutFlipState();
    // Apply NWindow transform + Input remap + HOME shell reflow.
    void applyHomeOrientationState(bool saveConfig = false);
    void cycleHomeOrientation();
    void syncOrientationButtonState();
    void placeOrientationButton();
    void placeTitlePill();
    void wireOrientationButtonNavigation();
    // Tall Poster tiles + icon loader preference for single-row only.
    void syncSingleRowPosterPresentation(bool forceReloadIcons = false);
    bool preferPosterForMode(AppLayoutMode mode) const;
    // Posters / heroes down: Battery Saver, or Frame Tap mapping its capture
    // memory. A viewer merely watching HOME keeps the art.
    bool frameTapArtSuppressed() const;
    // NeedHeadroom that free memory already covers (logs when true).
    bool frameTapHeadroomCoveredWithoutReclaim(std::uint32_t needMb) const;
    // Shrink unused heap first, then test whether free memory covers FT.
    // A heavy title can leave ~80 MB free; returning the unused tail often
    // covers 42 MB + margin without dropping cards, art, or the leave splash.
    bool prepareFrameTapHeadroom(std::uint32_t needMb);
    // Present at start: a connected viewer always gets the hard reclaim again.
    static constexpr const char* kFtViewerReclaimFlag =
        "sdmc:/config/SwitchU/ft_viewer_reclaim";
    bool m_ftViewerReclaimForced = false;
    void beginLayoutArtPrefetch();
    void beginVisibleArtWait();
    void commitPendingLayoutVisuals();
    // Grid→single-row slim morph: reuse icons, no completeDisplayModelApply /
    // neighbor art burst. False → full rebuild (edit / line→grid / mismatch).
    bool tryCommitInPlaceLayoutMorph(std::uint64_t focused);
    void updateLayoutTransition(float dt);
    void layoutPrefetchWindow(int& page, int& pageSize) const;
    void configureDynamicLineNavigation(bool animateSidebar = true);
    void cycleSortMode();
    std::string sortModeLabel() const;
    AppLayoutMode appLayoutMode() const { return m_appLayoutMode; }

#ifdef SWITCHU_MENU
    void refreshAppList();
    void finalizeRefresh();
    void handleSystemAction(SysAction a);
    void showGameContextMenu(GlossyIcon* icon);
#endif

    nxui::Font  m_fontNormal;
    nxui::Font  m_fontSmall;
    nxui::Font  m_fontIcons;      // Switch controller glyphs (hints)
    nxui::Font  m_fontMaterial;   // Material Icons (Settings / Theme Shop tabs)

    GridModel    m_model;
    nxui::Theme  m_theme;
    // HUD / sidebar / hint colors — usually mirrors m_theme, but may swap to
    // Theme::dark()/light() while a full-opacity hero needs contrast.
    nxui::Theme  m_homeChrome;
    enum class HeroChromeAdapt : std::uint8_t { Off, ForceDark, ForceLight };
    HeroChromeAdapt m_heroChromeAdapt = HeroChromeAdapt::Off;
    switchu::services::ClockService m_clockService;
    switchu::services::AutoThemeService m_autoTheme;
    switchu::services::FrameTapStatus m_frameTapStatus;
    bool                     m_frameTapLightActive = false;
    // Last applied folder/WaraWara lite look. Tracks frameTapArtSuppressed().
    bool                     m_ftVisualLite = false;
    // Focus ±4 while a viewer is connected: every card the single row shows
    // (pitch 158 px on 1280) has its art; ~8 posters of 600 KB extra.
    static constexpr int     kFrameTapLightBrowseRadius = 4;
    // Delay leave-light on brief viewer drops so soft-land cannot refill
    // past FT remount needs (soak: LEAVE→img 34MB→free 8KB).
    float                    m_frameTapViewerGoneSec = 0.f;
    // Inputs of the per-frame showFocusedSteamGridDbArtwork() call.
    struct BackdropSyncKey {
        const void*   focus = nullptr;
        int           focusIndex = -1;
        std::uint64_t held = 0;
        int           layout = -1;
        int           modelCount = -1;
        bool          edit = false;
        bool          deferPreload = false;
        bool          allowed = false;
        bool operator==(const BackdropSyncKey&) const = default;
    };
    BackdropSyncKey          m_lastBackdropSync{};
    bool                     m_backdropSyncValid = false;
    float                    m_backdropSyncSec = 0.f;
    // need_capture_remount poll (first tick checks at once).
    float                    m_ftRemountFilePollSec = 1e9f;
    float                    m_ftBootElapsedSec = 0.f;
    bool                     m_ftConfigDirPresent = false;
    bool                     m_ftAsksRemountFile = false;
    static constexpr float   kFrameTapViewerGoneLeaveSec = 4.f;
    // After NeedHeadroom reclaim+ACK, hold focus-only and skip re-reclaim so
    // restore→reload→hard-release does not flash icons (soak: 659 ACKs).
    // Matches FT anti-thrash re-ask interval (~30 s).
    bool                     m_ftHeadroomHoldActive = false;
    float                    m_ftHeadroomHoldSec = 0.f;
    static constexpr float   kFtHeadroomHoldSec = 30.f;
    // Keep focus-only only long enough for FT donor map; full 30s hold stays
    // ACK-only (no re-reclaim). Soak: 30s at cap=0 → empty until visited then dump.
    static constexpr float   kFtRemountBrowseGraceSec = 2.5f;
    // After Applet-heap shrink, wait longer before ±3 refill so the donor map
    // isn't racing icon uploads (stuck-spinner soak).
    static constexpr float   kFtDonorMapBrowseGraceSec = 6.f;
    bool                     m_ftRemountBrowseRestored = false;
    // Boot only: window often opens before FT's vi mitm. Arm when FT is absent
    // at first probe; skip on HOME return (process restart with mitm already up).
    // See GpuDevice::remountDisplayForCaptureMitm.
    bool                     m_ftCaptureRemountProbed = false;
    bool                     m_ftCaptureRemountNeeded = false;
    bool                     m_ftCaptureRemountDone = false;
    // Normal-path idle: drip-destroy unbound streamer MemBlocks.
    float                    m_streamerIdleSec = 0.f;
    int                      m_streamerIdleLastPage = -1;
    int                      m_streamerIdleLastFocus = -1;
    static constexpr float   kStreamerIdleReleaseSec = 8.f;
    // Presence of this file enables periodic [mem] inventory lines (delete to stop).
    static constexpr const char* kMemInventoryFlag =
        "sdmc:/config/SwitchU/mem_inventory";
    float                    m_memInventoryAccumSec = 0.f;
    bool                     m_memInventoryEnabled = false;
    float                    m_memInventoryRecheckSec = 0.f;
    static constexpr float   kMemInventoryIntervalSec = 15.f;
    static constexpr float   kMemInventoryFlagRecheckSec = 5.f;
    float                    m_autoThemeCheckTimer = 0.f;

    struct GeoFetchResult {
        bool ok = false;
        double lat = 0.0;
        double lon = 0.0;
        std::string city;
    };
    std::future<void>        m_geoFetchFuture;
    std::shared_ptr<GeoFetchResult> m_geoFetchResult;
    bool                     m_geoFetchInFlight = false;

    std::string              m_activePresetName = "Default Light";
    ThemeColorSet            m_activeColors;
    nxui::ThemeMode          m_activeMode = nxui::ThemeMode::Light;
    std::vector<ThemePreset> m_allPresets;
    std::string              m_themePresetFingerprint;
    // True while m_allPresets only holds the themes HOME needs at startup.
    bool                     m_themePresetsPartial = false;
    struct ThemePresetScan {
        std::string fingerprint;
        std::vector<ThemePreset> presets;
        std::vector<switchu::lockfonts::Entry> themeFonts;
    };
    std::shared_ptr<ThemePresetScan> m_themePresetScan;
    std::future<void>        m_themePresetScanFuture;
    ThemePreset              m_effectivePreset;

    std::shared_ptr<WaraWaraBackground> m_background;
    std::shared_ptr<IconGrid>          m_grid;
    std::shared_ptr<SelectionCursor>   m_cursor;
    std::shared_ptr<DateTimeWidget>    m_clock;
    std::shared_ptr<LayoutFlipButton>  m_layoutFlip;
    std::shared_ptr<OrientationButton> m_orientationBtn;
    std::shared_ptr<BatteryWidget>     m_battery;
    std::shared_ptr<TitlePillWidget>   m_titlePill;
    std::shared_ptr<PageIndicator>     m_pageIndicator;
    std::shared_ptr<LaunchAnimation>   m_launchAnim;
    std::shared_ptr<OverlayDialog>     m_userSelect;
    std::shared_ptr<OverlayDialog>     m_dialog;
    std::shared_ptr<QuickSettingsOverlay> m_quickSettings;
    std::shared_ptr<ContextMenu>       m_contextMenu;
    std::shared_ptr<HomeLayoutMenu>    m_homeLayoutMenu;
    bool m_homeLayoutMenuRebuild = false;
    std::shared_ptr<ProgressDialog>    m_progressDialog;
    std::shared_ptr<SettingsScreen>    m_settings;
    std::shared_ptr<ThemeShopScreen>   m_themeShop;
    std::shared_ptr<GameOptionsScreen> m_gameOptions;
    std::vector<std::unique_ptr<nxui::Texture>> m_artworkThumbs;
    /// Options header 1x1 face. Owned here so artwork-thumb rebuilds and
    /// streamer reloads cannot leave the chip pointing at a freed texture.
    std::unique_ptr<nxui::Texture> m_gameOptionsHeaderIcon;
    /// Folder-options header cover. Owned here so folder-cover cache clears
    /// cannot leave the preview pointing at a freed texture.
    std::unique_ptr<nxui::Texture> m_folderOptionsHeaderIcon;
    std::uint64_t m_folderOptionsCoverTitleId = 0;
    std::unique_ptr<nxui::Texture> m_customizeThumbs[4];
    std::string m_customizeThumbPaths[4];
    /// path + mtime/size fingerprint — same path with new bytes must reload.
    std::string m_customizeThumbKeys[4];
    std::unique_ptr<nxui::Texture> m_lockCustomizeWallpaper;
    int m_customizePendingSlot = -1;
    std::shared_ptr<SteamGridDbPickerScreen> m_steamGridDbPicker;
    std::shared_ptr<HeroCustomizeScreen> m_heroCustomize;
    std::shared_ptr<PaletteCustomizeScreen> m_paletteCustomize;
    std::shared_ptr<FolderOptionsScreen> m_folderOptions;
    std::shared_ptr<AutoThemeScreen>   m_autoThemeScreen;
    std::shared_ptr<ControllerTestScreen> m_controllerTest;
    std::shared_ptr<ProfileCarouselScreen> m_profileCarousel;
    std::shared_ptr<LockScreen> m_lockScreen;
    switchu::lockauth::LockAuthStore m_lockAuthStore;
    std::shared_ptr<switchu::lockauth::LockAuthOverlay> m_lockAuthOverlay;
    int m_lockAuthPendingMode = 0; // enroll target while verifying guard
    enum class LockAuthFlow : std::uint8_t {
        None,
        Unlock,
        Enroll,
        Disable,
        ChangeGuard,
    };
    LockAuthFlow m_lockAuthFlow = LockAuthFlow::None;
    std::function<void()> m_lockAuthPendingAfterVerify;
    bool m_lockAuthResumeIntent = false;
    bool m_lockAuthPasswordConfirm = false;
    std::string m_lockAuthPasswordFirst;
    int m_lockAuthPasswordFails = 0;
    float m_lockAuthPasswordLockout = 0.f;
    void syncLockAuthToThemeShop();
    void beginLockAuthEnroll(int mode);
    void beginLockAuthDisable();
    bool gateLockAuthSettingsChange(std::function<void()> afterVerify,
                                    bool force = false);
    void handleLockAuthDone(switchu::lockauth::LockAuthOverlay::PendingAction action);
    void promptLockAuthPassword();
    void handleLockAuthPasswordAccepted(const std::string& value);
    void handleLockAuthPasswordCancelled();
    bool beginLockAuthOverlayOrPassword(switchu::lockauth::Mode mode, bool resumeIntent);
    std::vector<switchu::lockfonts::Entry> m_lockClockFontEntries;
    nxui::Widget* m_lockReturnFocus = nullptr;
    std::uint64_t m_lockReturnTitleId = 0;
    int m_lockExitCursorHoldFrames = 0;
    bool m_lockViewActive = false;
    float m_sleepHoldSec = 0.f;
    std::shared_ptr<TextEntryScreen>      m_textEntry;

    nxui::Texture m_gameCardTex;
    nxui::Texture m_giftTex;
    bool m_giftWrapPickPending = false;
    nxui::Texture m_arrowTexLeft;
    nxui::Texture m_arrowTexRight;
    nxui::Texture m_batteryConsoleTex;
    nxui::Texture m_batteryJoyconLeftTex;
    nxui::Texture m_batteryJoyconRightTex;
    nxui::Texture m_batteryProTex;
    nxui::Color m_batteryRailLeft{0.043f, 0.725f, 0.902f, 1.f};
    nxui::Color m_batteryRailRight{0.902f, 0.f, 0.071f, 1.f};
    nxui::AnimatedFloat m_arrowCenterY;
    bool m_arrowCenterInit = false;

    std::shared_ptr<nxui::Box> m_bgLayer;
    std::shared_ptr<nxui::Box> m_contentLayer;
    std::shared_ptr<nxui::Box> m_overlayLayer;
    std::shared_ptr<nxui::Box> m_topHud;
    std::shared_ptr<nxui::Box> m_leftSidebar;
    std::shared_ptr<nxui::Box> m_rightSidebar;
    std::shared_ptr<ProfileLockButton> m_profileLock;
    std::shared_ptr<FolderBackdrop> m_folderBackdrop;
    std::shared_ptr<SteamGridDbBackdrop> m_steamGridDbBackdrop;
    std::shared_ptr<FolderZoom>     m_folderZoom;
    nxui::Rect                      m_folderZoomOriginRect{};
    std::shared_ptr<nxui::GlassPanel> m_folderHeader;
    std::shared_ptr<nxui::Label> m_folderHeaderLabel;
    std::vector<HomeProfile> m_profiles;
    bool m_profilesComplete = false;
    nxui::AnimatedFloat m_folderHeaderAnim{0.f};
    nxui::Rect m_folderHeaderRest{410.f, 78.f, 460.f, 58.f};

    AudioManager m_audio;
    std::uint64_t m_qsPlaylistRevision = 0;
    AccessibilityManager m_accessibility;
    std::future<void>    m_audioFuture;
    std::future<void>    m_configSaveFuture;
    bool                 m_configSaveDeferred = false;
    std::future<void>    m_themeDeleteFuture;
    bool                 m_audioStarted = false;
    bool  m_audioPlaybackRestorePending = false;
    bool  m_audioSeekAfterHoldoff = false;
    int   m_audioPlaybackRestoreDelayFrames = 0;
    bool                 m_musicFadeActive = false;
    std::vector<std::string> m_availablePresets;
    bool                 m_presetChangePending = false;
    std::string          m_loadedSoundPreset;
    std::string          m_pendingSoundPreset;
    // After a theme sound swap / merge, delay Mix_PlayMusic off the Apply frame.
    bool                 m_themeMusicStartPending = false;
    int                  m_themeMusicStartDelayFrames = 0;
    int                  m_themeMusicStartTrackIndex = 0;
    bool                 m_themeMusicMergePending = false;
    bool                 m_themeMusicMergePlay = false;
    int                  m_themeMusicMergeFirstIndex = 0;

    struct ThemePackageTransferShared {
        std::mutex mutex;
        ThemeTransferState state;
        std::string themeId;
        bool installMode = false;
        bool isIconPack = false;
        std::string destinationPath;
        std::uint64_t revision = 0;
    };

    struct SteamGridDbApplyProgressShared {
        std::mutex mutex;
        std::atomic<bool> cancelRequested{false};
        std::string message;
        float progress01 = 0.f;
        std::uint64_t revision = 0;
    };

    void raiseProgressDialogAboveOverlays();
    void cancelSteamGridDbApply();

    nxui::ThreadPool m_threadPool{2};
    SidebarManager  m_sidebar;
    switchu::siderail::State m_sideRail = switchu::siderail::makeDefaultState();
    bool m_sideRailNeedsRemount = false;
    /// Owned GPU faces for title pins (AppletButton holds raw pointers).
    std::unordered_map<std::uint64_t, std::unique_ptr<nxui::Texture>> m_sideRailTitleIcons;
    /// Adaptive-contrast twins for colour rail title/system override faces.
    std::unordered_map<std::uint64_t, std::unique_ptr<nxui::Texture>> m_sideRailTitleContrastMasks;
    /// Pack-HSL bake fingerprint per rail face (avoids stale tint after theme apply).
    std::unordered_map<std::uint64_t, std::string> m_sideRailTitleIconKeys;
    void invalidateSideRailPackTintedFaces();
    /// Header preview for Game Options when side-rail pack tint is on.
    nxui::Texture* sideRailTintedTitleFace(std::uint64_t titleId);
    /// Unified move target on a side rail (−1 = grid target).
    int m_editTargetRailSide = -1;
    int m_editTargetRailSlot = -1;
    bool m_editFromRail = false;
    int m_editOriginRailSide = -1;
    int m_editOriginRailSlot = -1;
    switchu::siderail::Slot m_editHeldRailSlot{};
    HomeLayoutMetrics m_homeLayout;
    AppletLauncher  m_launcher;
    AppListLoader   m_appLoader;
    IconStreamer    m_iconStreamer;
    FrameHealth     m_frameHealth;
    SystemMessages  m_sysMsg;
    switchu::navigation::MenuNavigator m_navigator;

    bool m_showDebugOverlay  = false;
#ifdef SWITCHU_DEBUG_UI
    std::unique_ptr<DebugImGuiOverlay> m_debugOverlay;
#endif
    bool m_showWireframe     = false;
    // Console sleep: set by the daemon's sleep notification, cleared on wake.
    bool m_systemAsleep      = false;
    bool m_musicWasPlayingBeforeSleep = false;
    // After recreateSwapchain, underscan / music / cursor run over a few frames
    // so a hang in any of them still leaves "console awake" + step logs.
    int  m_wakePostSwapchainFrames = 0;
    // Mix_PlayMusic on the wake frame soft-locks the UI thread (Lock frozen).
    // Count down after unlock (or after wake when Lock is off), then restore.
    int  m_wakeMusicResumeFrames = 0;
    bool m_editMode          = false;
    // Same-frame A after edit place: icon action exits edit, then bubbled root
    // A would arm Activate and open/launch the tile — suppress that press.
    bool m_editPlacementConsumedA = false;
    // Same-frame B after folder leave: icon action closes the folder and keeps
    // move mode, then bubbled root B would cancel the grab — suppress that press.
    bool m_editConsumedB = false;
    // Overlay A/B hides the menu before bubbled root sees the same press.
    bool m_overlayActionConsumed = false;
    int  m_editSourceIndex   = -1;
    int  m_editTargetIndex   = -1;
    int  m_editOriginRootSlot = -1;
    int  m_editOriginFolderIndex = -1;
    std::uint32_t m_editOriginFolderId = 0;
    std::uint64_t m_editHeldTitleId = 0;
    std::string m_editHeldTitle;
    GlossyIcon* m_editBoundIcon = nullptr;
    GlossyIcon* m_editSourceIcon = nullptr;
    /// Rail face dimmed while carrying (not vacated mid-gesture).
    AppletButton* m_editSourceRailButton = nullptr;
    AppletButton* m_editBoundRailButton = nullptr;
    std::shared_ptr<GlossyIcon> m_editGhostIcon;
    std::unique_ptr<nxui::Texture> m_editGhostTexture;
    nxui::Rect m_editGhostTargetRect {0.f, 0.f, 0.f, 0.f};
    nxui::AnimatedRect m_editGhostRect;
    bool m_editGhostRectInit = false;
    float m_editGhostPulse = 0.f;
    // Touch drag: the ghost follows the finger instead of snapping to slots.
    bool m_editGhostTouchFollow = false;
    nxui::Vec2 m_editGhostTouchPos {0.f, 0.f};
    // Dragging past the grid edge flips pages; holding keeps flipping.
    float m_editDragEdgeHold = 0.f;
    int   m_editDragEdgeDir = 0;
    // Dragging a game over a folder tile opens it after a short hover.
    float m_editDragFolderHold = 0.f;
    // Countdown while the hover-opened folder swaps in.
    float m_editDragFolderOpenWait = 0.f;
    std::vector<uint64_t> m_layoutSlots;          // canonical landscape
    std::vector<uint64_t> m_portraitLayoutSlots;  // when separatePortraitLayout
    std::vector<uint64_t> m_derivedPortraitSlots; // ephemeral dense projection
    bool m_linkedPortraitLayoutDirty = false;
    // The A-Z / Recent grid as shown (empty when the personal layout is shown).
    std::vector<uint64_t> m_lastProjectedSlots;
    std::unordered_map<std::uint64_t, switchu::widgets::WidgetSize> m_gameSizes;
    bool m_layoutDirty = false;
    bool m_applyingDisplayModel = false;
    struct FolderCoverCacheEntry {
        std::unique_ptr<nxui::Texture> texture;
        bool preferPoster = false;
        // Cold load found no usable bytes — do not retry every fill frame (#251).
        bool missing = false;
    };
    std::unordered_map<std::uint64_t, FolderCoverCacheEntry> m_folderCoverCache;
    // Custom folder posters decoded on a worker so the one-folder-per-frame
    // fill only has the GPU upload left to do on the main thread.
    struct FolderCoverPrefetch {
        std::atomic<bool> done{false};
        bool poster = false;  // poster-sized (512) vs square cover/icon (192)
        std::uint8_t* pixels = nullptr;
        int w = 0;
        int h = 0;
        steamgriddb::artwork::CompressedImage compressed;
        ~FolderCoverPrefetch() { if (pixels) std::free(pixels); }
    };
    std::unordered_map<std::uint64_t, std::shared_ptr<FolderCoverPrefetch>>
        m_folderCoverPrefetch;
    std::unordered_map<std::uint64_t, std::unique_ptr<nxui::Texture>> m_folderPeekCache;
    // Baked 2×3 folder mosaics (GPU), keyed by folderId.
    std::unordered_map<std::uint32_t, std::unique_ptr<nxui::Texture>> m_folderPeekCompositeCache;
    struct FolderPeekCompositeBakeState {
        std::uint32_t folderId = 0;
        switchu::folders::Folder folderSnapshot{};
        switchu::folders::peek_composite::BakedImage image;
        steamgriddb::artwork::CompressedImage compressed;
        std::atomic<bool> cancelled{false};
        bool failed = false;
        long elapsedMs = 0;
    };
    struct PendingFolderPeekCompositeBake {
        std::shared_ptr<FolderPeekCompositeBakeState> state;
        std::future<void> future;
    };
    std::vector<PendingFolderPeekCompositeBake> m_pendingFolderPeekComposites;
    std::unordered_set<std::uint32_t> m_folderPeekCompositeBakeQueued;
    // titleIds whose peek pointers currently alias a streamer/grid Texture
    // (not owned by m_folderPeekCache). Must be promoted before art swaps.
    std::unordered_set<std::uint64_t> m_folderPeekBorrowed;
    switchu::folders::FolderStore m_folderStore;
    switchu::gifts::GiftWrapStore m_giftStore;
    switchu::names::TitleNameStore m_titleNameStore;
    std::unordered_map<std::uint64_t, std::string> m_catalogTitles;
    switchu::widgets::WidgetStore m_widgetStore;
    std::uint64_t m_recentWidgetAssetTitleId = 0;
    std::uint64_t m_recentWidgetLoadedTitleId = 0;
    std::unique_ptr<nxui::Texture> m_recentWidgetHero;
    std::unique_ptr<nxui::Texture> m_recentWidgetLogo;
    std::unique_ptr<nxui::Texture> m_recentWidgetIcon;
    struct RecentWidgetAssetDecodeState {
        std::uint64_t titleId = 0;
        steamgriddb::artwork::DecodedImage hero;
        steamgriddb::artwork::DecodedImage logo;
        steamgriddb::artwork::CompressedImage heroCompressed;
        steamgriddb::artwork::CompressedImage logoCompressed;
        IconStreamer::DecodedIcon icon;
        std::atomic<bool> cancelled{false};
        std::int64_t elapsedMs = 0;
    };
    std::shared_ptr<RecentWidgetAssetDecodeState> m_recentWidgetAssetDecode;
    std::shared_ptr<RecentWidgetAssetDecodeState> m_recentWidgetAssetReady;
    std::future<void> m_recentWidgetAssetFuture;
    int m_recentWidgetAssetUploadStage = 0;
    struct LockArtPrefetchState {
        std::uint64_t titleId = 0;
        std::vector<std::uint8_t> hero;
        steamgriddb::artwork::CompressedImage heroCompressed;
        int heroW = 0;
        int heroH = 0;
        std::vector<std::uint8_t> icon;
        int iconW = 0;
        int iconH = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> done{false};
    };
    std::shared_ptr<LockArtPrefetchState> m_lockArtPrefetch;
    std::future<void> m_lockArtPrefetchFuture;
    struct LaunchExpandPrefetchState {
        std::uint64_t titleId = 0;
        std::string path;
        std::vector<std::uint8_t> rgba;
        steamgriddb::artwork::CompressedImage compressed;
        int w = 0;
        int h = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> done{false};
    };
    std::shared_ptr<LaunchExpandPrefetchState> m_launchExpandPrefetch;
    std::future<void> m_launchExpandPrefetchFuture;
    struct GameArtworkTextures {
        std::unique_ptr<nxui::Texture> hero;
        std::unique_ptr<nxui::Texture> logo;
        std::unique_ptr<nxui::Texture> poster;
        bool decodedWide = false;
        bool decodedTall = false;
    };
    std::unordered_map<std::uint64_t, GameArtworkTextures> m_gameArtwork;
    struct GameArtworkDecodeState {
        std::uint64_t titleId = 0;
        bool wantWide = false;
        bool wantTall = false;
        steamgriddb::artwork::DecodedImage hero;
        steamgriddb::artwork::DecodedImage logo;
        steamgriddb::artwork::DecodedImage poster;
        steamgriddb::artwork::CompressedImage heroCompressed;
        steamgriddb::artwork::CompressedImage logoCompressed;
        steamgriddb::artwork::CompressedImage posterCompressed;
        std::atomic<bool> cancelled{false};
        std::int64_t elapsedMs = 0;
    };
    std::vector<std::uint64_t> m_gameArtworkDecodeQueue;
    std::shared_ptr<GameArtworkDecodeState> m_gameArtworkDecode;
    std::shared_ptr<GameArtworkDecodeState> m_gameArtworkReady;
    std::future<void> m_gameArtworkFuture;
    GameArtworkTextures m_gameArtworkUploadTextures;
    int m_gameArtworkUploadStage = 0;
    struct RetainedImagePin {
        std::string assetRef;
        std::string assetPath;
        std::shared_ptr<GlossyIcon> icon;
    };
    std::unordered_map<std::uint64_t, RetainedImagePin> m_retainedImagePins;
    // HOME tiles kept alive while a folder is open so close can put the same
    // textured icons back instead of flashing an empty grid.
    std::unordered_map<std::uint64_t, std::shared_ptr<GlossyIcon>> m_parkedHomeIcons;
    int m_widgetAssetPage = -1;
    bool m_widgetAssetsWereSliding = false;
    std::vector<std::uint8_t> m_widgetAssetCurrentScratch;
    std::vector<std::uint8_t> m_widgetAssetKeepScratch;
    int m_consoleBatteryPercent = 0;
    bool m_consoleBatteryCharging = false;
    float m_consoleBatteryAge = 15.f; // first sample soon after boot
    std::vector<GlossyIcon::ControllerBattery> m_controllerBatteries;
    float m_controllerBatteryAge = 8.f;
    int m_lastOperationMode = -1;
    std::vector<AppEntry> m_allApps;
    std::uint32_t m_openFolderId = 0;
    std::uint32_t m_requestedFolderId = 0;
    // Last page the user was on inside a given folder (restored on reopen).
    std::uint32_t m_folderResumePageId = 0;
    int m_folderResumePage = 0;
    // HOME page when a folder was opened; rail closes restore this because
    // the pin is not a grid tile that focusTitle can jump back to.
    int m_homePageBeforeFolder = 0;
    std::uint64_t m_folderOpenFocusTitleId = 0;
    /// Leave-splash folder restore deferred until HUD/layers exist (frosted capture).
    std::uint32_t m_leaveRestoreFolderId = 0;
    std::uint64_t m_leaveRestoreFolderFocus = 0;
    /// Rail launch: restore focus onto the pin after sidebars exist.
    std::uint64_t m_leaveRestoreRailTitleId = 0;
    bool m_folderCaptureRequested = false;
    bool m_folderCaptureReady = false;
    bool m_folderClosing = false;
    bool m_folderOriginStale = false;
    bool m_gridSliding = false;
    bool m_iconGridSlideActive = false;

    // Prefetch correct icon/poster art, then morph (or reveal).
    enum class LayoutTransitionKind : std::uint8_t {
        Idle,
        PrefetchThenMorph,
        WaitForVisibleArt,
    };
    struct LayoutTransitionState {
        LayoutTransitionKind kind = LayoutTransitionKind::Idle;
        AppLayoutMode visualMode = AppLayoutMode::Grid;
        std::uint64_t focusId = 0;
        bool editing = false;
        float elapsed = 0.f;
        // Prefetch finished / fit-cache armed — ready to morph.
        bool commitNextFrame = false;
    };
    LayoutTransitionState m_layoutTransition{};
    // Focused title only — neighbours lazy-load after the morph.
    static constexpr float kLayoutArtPrefetchTimeout = 0.70f;
    bool m_pendingNeighborArtBurst = false;
    // Spread remaining folder peek/cover decodes across frames after morph.
    bool m_pendingFolderCoverFill = false;
    int m_pendingFolderCoverNext = 0; // legacy linear cursor (unused by outward fill)
    // Folders within this radius of focus were already warmed; fill skips them.
    // Negative = warm nothing yet (fill every folder, including focus).
    int m_pendingFolderCoverSkipRadius = 4;
    // Per-slot "already applied" so outward fill + focus-warm do not redo work
    // (including empty folders that legitimately have zero peeks).
    std::vector<std::uint8_t> m_folderCoverFillDone;
    int m_lastFolderPeekWarmFocus = -1;
    int m_lastFolderCoverWarmPage = -1;
    // Fast-return: arm folder peek fill after leave-splash handoff, not in buildGrid.
    bool m_armFolderCoverFillAfterSplash = false;
    // Extra frames after splash before peeks start (keeps first input frames free).
    int m_folderCoverFillDelayFrames = 0;
    // Keep D-pad/touch focus on the flip control across a view toggle.
    bool m_retainLayoutFlipFocus = false;
    void placeLayoutFlipButton();
    void wireLayoutFlipNavigation();
    // True while a view toggle started from the Change View button must leave
    // focus on it: the grid rebuild must not hand focus to a tile and drag the
    // ring off the button and back.
    bool keepLayoutFlipFocus() const;
    void restoreLayoutFlipFocusIfNeeded();
    // Cursor snap when a layout morph just finished (index remap safety).
    bool m_wasLayoutMorphing = false;
    /// One-shot: next updateCursor places instantly (folder close / leave restore).
    bool m_snapHomeFocus = false;
    /// Hold instant cursor from leave preview until framebuffer capture finishes.
    bool m_leaveCaptureLockCursor = false;
    /// Temporarily force Teleport regardless of Theme Shop Cursor movement.
    bool m_forceCursorTeleport = false;
    bool m_savedCursorInstantMotion = false;

    void beginForcedCursorTeleport();
    void endForcedCursorTeleport();
    // Suppress neighbour hero/logo preload until morph + a beat of input settle.
    float m_deferBackdropPreloadSec = 0.f;
    // After HOME return: keep paced hero prefetch for a few seconds past defer.
    float m_returnPreloadPaceSec = 0.f;

    int  m_touchHitIndex     = -1;
    bool m_touchOnFocused    = false;
    bool m_touchEditDragActive = false;
    bool m_touchProfileLock = false;
    // Hold-on-tile opened Plus-style options; ignore the matching touchUp.
    bool m_touchLongPressOpenedMenu = false;
    int  m_deferredRefreshFrames = 0;
    bool m_refreshQueued         = false;
    int  m_refreshCooldownFrames = 0;
    bool m_asyncRefreshPending   = false;
    int  m_refreshPrevPage       = 0;
    std::uint64_t m_refreshPrevFocusTitleId = 0;

    AppConfig m_config;
    SteamGridDbManager m_steamGridDb;
    std::future<SteamGridDbManager::BrowseResult> m_steamGridDbBrowseFuture;
    std::vector<std::future<SteamGridDbManager::BrowseResult>> m_steamGridDbRetiredBrowses;
    std::uint64_t m_steamGridDbBrowseGeneration = 0;
    std::uint64_t m_steamGridDbBrowseFutureGeneration = 0;
    std::future<SteamGridDbManager::ApplyResult> m_steamGridDbApplyFuture;
    std::shared_ptr<SteamGridDbApplyProgressShared> m_steamGridDbApplyProgress;
    std::uint64_t m_steamGridDbApplyProgressUiRevision = 0;
    std::uint64_t m_steamGridDbUiRevision = 0;
    std::uint64_t m_steamGridDbLastCompletedTitleId = 0;
    bool m_steamGridDbWasRunning = false;
    AppLayoutMode m_appLayoutMode = AppLayoutMode::Grid;
    bool m_settingsNeedRefresh        = false;
    std::string m_loadedRegularFontPath;
    std::string m_loadedSmallFontPath;
    std::string m_loadedGameCardPath;
    std::string m_loadedBackgroundImagePath;
    bool m_backgroundImageLoaded      = false;
    std::string m_pendingBackgroundImagePath;
    int m_backgroundImageRetryFrames = 0;
    int m_backgroundImageRetryAttempts = 0;
    bool m_forceThemeResourceReload   = false;
    std::uint64_t m_gameOptionsTitleId = 0;
    bool m_gameOptionsMembershipChanged = false;
    std::uint32_t m_folderOptionsId = 0;
    bool m_folderOptionsMembershipChanged = false;
    bool m_pdmQueryReady = false;
    struct FolderSoftwarePlayCache {
        bool lastPlayedLoaded = false;
        bool playtimeLoaded = false;
        std::uint64_t playtimeSeconds = 0;
        std::uint32_t lastPlayedMinutes = 0xFFFFFFFFu;
    };
    std::unordered_map<std::uint64_t, FolderSoftwarePlayCache> m_folderSoftwarePlayCache;
    bool m_folderSoftwarePlayStatsLogging = false;
    std::uint64_t m_folderSoftwarePlayStatsStartTick = 0;
    int m_folderSoftwarePlayStatsTotal = 0;
    nxui::Widget* m_contextMenuReturnFocus = nullptr;
    nxui::Widget* m_homeLayoutMenuReturnFocus = nullptr;
    nxui::Widget* m_dialogReturnFocus = nullptr;
    bool m_dialogWasActive            = false;
    bool m_suppressNextNavigateSfx    = false;
    bool m_pendingNetConnect          = false;
    int  m_deferredInitialAssetFrames = 0;
    bool m_posterPresenceWarmStarted  = false;
    bool m_themeShopScanWarmStarted   = false;
    int  m_themeShopScanWarmDelay     = 150;
    // Orientation (1=portrait, 0=landscape) the theme wallpaper/resources were
    // last applied for; -1 until the first applyThemeResources(). Lets
    // reflowHomeShell() skip a redundant full re-apply when nothing flipped.
    int  m_themeResourcesPortrait = -1;
    bool m_webClockBootSyncStarted = false;
    int  m_webClockBootSyncDelayFrames = 0;
    int  m_webClockBootSyncFailures = 0;
    int  m_webClockBootInternetChecks = 0;
    bool m_updateBootCheckStarted = false;
    int  m_updateBootCheckDelayFrames = 0;
    int  m_updateBootInternetChecks = 0;
    bool m_deferredStaticTextures = false;
    float m_returnSnapshotSettleSec = 0.f;
    std::future<void> m_returnSnapshotSaveFuture;
    bool  m_returnSnapshotSaveWaiting = false;
    float m_returnSnapshotQuietSec = 0.f;
    float m_returnSnapshotWaitSec = 0.f;
    int  m_deferredProfileFrames = 0;
    struct DeferredProfileList {
        std::vector<AccountUid> uids;
        Result result = 0;
    };
    std::shared_ptr<DeferredProfileList> m_deferredProfileList;
    std::future<void> m_deferredProfileListFuture;
    std::vector<AccountUid> m_pendingProfileUids;
    std::size_t m_pendingProfileIndex = 0;
    std::future<void> m_accessibilityFuture;
    bool m_accessibilityReady = false;
    std::uint64_t m_fastReturnStartupTick = 0;

    bool m_leaveCapturePending = false;
    std::function<void()> m_leaveCaptureAfter;
    /// Frames to wait after showBusy before SMI terminate (0 = idle).
    int m_pendingCloseSoftwareTerminateFrames = 0;
    bool m_leaveCaptureDeferred = false;
    std::function<void()> m_leaveCaptureDeferredAfter;
    std::uint64_t m_leaveCaptureDeferredSuspendedTitleId = 0;
    std::uint64_t m_leaveCaptureFocusTitleId = 0;
    LeaveFrameSession m_leaveSession;
    nxui::Texture m_leaveSplashTex;
    /// Poster uploaded for launch zoom when the grid tile shows icon/wide art.
    nxui::Texture m_launchPosterTex;
    /// Uncropped parent art for the optional Expand launch style.
    nxui::Texture m_launchExpandTex;
    enum class LeaveSplashPhase { None, Hold, Fade };
    LeaveSplashPhase m_leaveSplashPhase = LeaveSplashPhase::None;
    float m_leaveSplashHoldRemaining = 0.f;
    float m_leaveSplashFade = 0.f;
    float m_leaveSplashIconWaitSec = 0.f;
    bool m_leaveSplashDrawn = false;
    bool m_leaveMotionFrozen = false;
    bool m_leaveMotionFreezePending = false;
    bool m_leaveSplashPendingSidebarReload = false;
    // HOME suspend return: enough opaque cover for the 1.02× punch to settle,
    // then a longer dissolve so hitchy frames don't read as stepped alpha.
    static constexpr float kLeaveSplashHoldDur = 0.14f;
    static constexpr float kLeaveSplashFadeDur = 0.42f;
    // Close Software AppletReturn: first frames hitch while FS settles. Hold
    // opaque through that spike, then a longer fade so alpha isn't 3 giant steps.
    static constexpr float kCloseReturnSplashHoldDur = 0.28f;
    static constexpr float kCloseReturnSplashFadeDur = 0.45f;
    // After min hold, keep cover up until visible tiles + sidebar have art.
    static constexpr float kLeaveSplashIconWaitMaxSec = 0.90f;
    bool heavyReturnPace() const {
        return m_heavyAppExitReturn || m_lowMemoryHomeReturn;
    }
    float leaveSplashHoldDur() const {
        return heavyReturnPace() ? kCloseReturnSplashHoldDur : kLeaveSplashHoldDur;
    }
    float leaveSplashFadeDur() const {
        return m_heavyAppExitReturn ? kCloseReturnSplashFadeDur : kLeaveSplashFadeDur;
    }
    bool leaveSplashVisibleIconsReady() const;

    bool  m_audioInitPending = false;
    bool  m_audioHeldLogged  = false;
    bool m_fastReturnRequested = false;
    // True for AppletReturn after the title fully exited (not HOME suspend).
    bool m_heavyAppExitReturn = false;
    // HOME suspend return that still had to reclaim for Frame Tap headroom.
    // Keeps splash/pacing conservative without changing the normal zoom path.
    bool m_lowMemoryHomeReturn = false;
    bool m_startLocked = false; // MenuStartMode::LockScreen with suspended game
    bool m_parentalLockActive = false; // PlayGuard / stock pctl play-timer lockout
    void requestParentalUnlock(switchu::smi::ParentalAuthMode mode,
                               std::uint64_t titleId = 0,
                               AccountUid uid = {});
    std::future<void> m_themePackageTransferFuture;
    std::future<void> m_softwareDeleteFuture;
    Result m_softwareDeleteResult = 0;
    std::uint64_t m_softwareDeleteTitleId = 0;
    std::string m_softwareDeleteTitle;
    bool m_softwareDeleteClosesGameOptions = false;
    // Titles deleted locally while the daemon catalog may still list them.
    // Filtered out of composeRootPending until a refresh no longer reports them.
    std::unordered_set<std::uint64_t> m_pendingUninstalledIds;
    std::shared_ptr<ThemePackageTransferShared> m_themePackageTransfer;
    std::uint64_t m_themePackageTransferUiRevision = 0;
    std::uint64_t m_themePackageTransferHandledRevision = 0;
#ifdef SWITCHU_MENU
    switchu::smi::OperationOutcome m_startupFailure{};
#endif
    int m_themeRenderDebugFrames = 0;

    float m_returnFadeTimer = 0.f;
    float m_tutorialStartupFadeTimer = 0.f;
    std::uint64_t m_tutorialStartupFadeDeadlineTick = 0;
    bool  m_tutorialStartupFade = false;
    bool m_hintPanelInitialized = false;
    bool m_hintCapsulesInitialized = false;
    bool m_accessibilityToggleComboHeld = false;
    bool m_plusExitPending = false;
    float m_plusExitPendingTimer = 0.f;
    // >=0 while an armed HOME shortcut is pending; <0 idle.
    float m_pendingHomeChordSec[static_cast<std::size_t>(HomeChordShortcut::Count)] = {
        -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f, -1.f,
        -1.f, -1.f, -1.f, -1.f, -1.f, -1.f
    };
    // D-pad: fire once after this grace while held, then Application repeats.
    static constexpr float kHomeChordGraceSec = 0.08f;
    // L/R/Y/A/ZL/ZR/Plus/Minus: release under this = tap; hold longer = modifier.
    static constexpr float kHomeChordTapMaxSec = 0.35f;
    nxui::AnimatedFloat m_hintPanelW{0.f};
    nxui::AnimatedFloat m_hintPanelH{0.f};
    nxui::AnimatedFloat m_hintContentReveal{1.f};
    std::string m_hintSignature;
    static constexpr float kReturnFadeInDur = 0.22f;
    static constexpr float kTutorialStartupFadeDur = 0.34f;
};

