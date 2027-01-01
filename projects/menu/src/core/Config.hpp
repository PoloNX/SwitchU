#pragma once
#include "core/AppLayoutMode.hpp"
#include "core/HomeOrientation.hpp"
#include <cstdint>
#include <cmath>
#include <unordered_map>
#include <limits>
#include <string>
#include <utility>
#include <vector>

struct AppConfig {
    bool  musicEnabled = true;
    float musicVolume  = 0.4f;
    float sfxVolume    = 0.7f;
    int   musicTrackIndex = 0;
    // Stable id ("track.mp3" or "Album/track.mp3"). Preferred over musicTrackIndex
    // when users add/remove/reorder files between boots.
    std::string musicTrackKey;
    float musicPositionSeconds = 0.f;
    // Theme Shop → Sounds: resume mid-track after HOME / reboot when safe.
    // Off always restarts from 0 (OGG/etc still cheap; MP3 hard-seeks skip).
    bool  musicResumePosition = true;
    bool  musicShuffle = false;
    int   musicRepeatMode = 1; // MusicRepeatMode::All
    std::vector<std::string> musicPlaylistOrder;
    int   gridColumns  = 5;
    int   gridRows     = 3;
    AppLayoutMode appLayoutMode = AppLayoutMode::Grid;
    // Flip-Grip / TATE: NWindow transform for HOME (UI stays 1280x720).
    HomeOrientation homeOrientation = HomeOrientation::Landscape0;
    // Show a Change-View sibling that cycles homeOrientationCycle.
    bool homeOrientationButton = false;
    // Bitmask of HomeOrientation values the HOME button may visit (default all).
    std::uint8_t homeOrientationCycle = kHomeOrientationCycleAll;
    // When false, portrait HOME is a dense projection of the landscape layout
    // (landscape slots stay untouched). When true, portrait keeps its own slots.
    bool separatePortraitLayout = false;
    std::string actionHintStyle = "capsules";
    // 0 = animated translation, 1 = immediate jump.
    int cursorMotionMode = 0;
    // 0 = pages slide sideways, 1 = pages swap instantly.
    int pageTransitionMode = 0;
    std::string uiLanguageOverride = "auto";
    std::string soundPreset = "wiiu";
    bool  defaultProfileEnabled = false;
    std::string defaultProfileUid;
    bool  tutorialCompleted = false;
    bool  clockUse12Hour = false;
    // R3 "Info" toggle: show/hide the controller-button legend (Info stays).
    bool  actionHintsVisible = true;
    // HOME page chevrons beside the grid. ZL/ZR and swipe still page when off;
    // the add-page (+) and delete-page affordances stay visible.
    bool  showPageArrows = true;
    // Wrap first↔last HOME/folder page (grid) or first↔last title (single-row).
    bool  infiniteScrollGrid = false;
    bool  infiniteScrollDynamicLine = false;
    // Hold ZL/ZR past the tap threshold → first / last HOME page (opt-in).
    bool  pageEdgeJumpHold = false;
    // Theme Shop → Interface: wrap newly installed titles as 3DS-style gifts.
    // On by default; only titles seen after the first catalog seed are wrapped.
    bool  giftWrapNewInstalls = true;
    // Theme Shop → Interface / clock menu: hide both side rails without
    // changing slot contents or per-button hide settings.
    bool  hideSideRails = false;
    // Theme Shop → Interface: reopen Settings / Theme Shop / title / folder
    // options on the last tab used (shared per menu type, not per title).
    bool  rememberMenuPosition = false;
    int   rememberedSettingsTab = 0;
    int   rememberedThemeShopTab = 0;
    int   rememberedGameOptionsTab = 0;
    int   rememberedFolderOptionsTab = 0;
    // Title / folder Tile Size tab: Preview peeks HOME while browsing sizes.
    bool  tileSizePreview = false;
    // Settings → SteamGridDB → Hero blur: Preview peeks HOME while adjusting.
    bool  heroBlurPreview = false;
    // Alternate to Nintendo auto clock correction: HTTPS Date sync on boot.
    bool  webClockSyncEnabled = false;
    // Quiet GitHub release check on boot + About → Check for updates.
    bool  checkForUpdatesEnabled = true;
    // Album sidebar button default: 0 = Applet Mode, 1 = Full RAM, 2 = Show menu,
    // 3 = Nintendo Album.
    int   albumAction = 2;
    // Close Software without leaving HOME. On by default. Turn off for the
    // safer path that exits the menu first, if fast close freezes on a setup.
    bool  fastCloseSoftware = true;
    // One HOME tile for the cartridge slot instead of a tile per ejected cart.
    bool  unifiedCartridgeTile = false;
    // When a cart is inserted and SteamGridDB is on, fetch the missing-art-scan kinds.
    bool  cartridgeAutoArtwork = true;
    // Empty unified cartridge tile uses default/custom art. Off keeps the blank slot.
    bool  cartridgeEmptyArt = true;
    // 0 = current tile zoom, 1 = expand: fade the tile border and open the crop
    // into the source image. Default keeps the current launch.
    int   launchAnimationStyle = 0;
    // Game Options -> Folders tab sort: 0=A-Z, 1=Z-A, 2=Selected first,
    // 3=Most titles, 4=Fewest titles, 5=Created.
    int   folderListSort = 0;
    // Folder Options -> Add/Remove Software: 0=A-Z, 1=Z-A, 2=Selected first,
    // 3=Last played, 4=Total play time, 5=Publisher.
    int   folderSoftwareSort = 0;
    // 0=All, 1=In this folder, 2=Not in this folder, 3=Downloaded only.
    int   folderSoftwareFilter = 0;
    // 0=All, 1=Official, 2=Homebrew.
    int   folderSoftwareOrigin = 0;
    // 2 = Folder Options Management/Appearance/Artwork/Tile Size/Software
    // and Game Options Data/Artwork/Tile Size/Folders/Information.
    int   overlayTabLayoutVersion = 0;
    // When set to a release tag, skip nagging until a newer tag appears.
    std::string dismissedUpdateVersion;
    bool  accessibilityEnabled = true;
    bool  accessibilitySpeakHints = true;
    bool  accessibilitySpeakContextEveryFocus = false;
    bool  accessibilitySpeakPosition = true;
    int   accessibilitySpeechRate = 190;
    bool  steamGridDbEnabled = true;
    // Sub-toggles used when steamGridDbEnabled is on. Defaults keep prior
    // behaviour (artwork everywhere the focused title allows).
    bool  steamGridDbShowInGrid = true;
    bool  steamGridDbShowInDynamicLine = true;
    bool  steamGridDbShowInFolders = true;
    // Tall SteamGridDB portrait covers (Poster) on the single-row carousel only.
    // Settings → SteamGridDB toggle; Change View stays grid ↔ single-row.
    bool  steamGridDbShowPosterInDynamicLine = true;
    // Logo overlay above / beside the single-row carousel.
    bool  steamGridDbShowLogoInDynamicLine = true;
    // Fullscreen hero GPU canvas. Tiles/posters are unchanged.
    // 0 = Off (no backdrop; skip new hero downloads), 1 = Low 320×180,
    // 2 = Medium 640×360, 3 = High 1280×720. Default Medium.
    int   steamGridDbHeroQuality = 2;
    // Decode-time blur on the fullscreen hero, 0–10. 0 = off; 10 matches
    // the music-player / leave-splash frost. Default off.
    int   steamGridDbHeroBlur = 0;
    // Missing-art scan kind checklist (Settings → SteamGridDB).
    bool  steamGridDbScanHeroes = true;
    bool  steamGridDbScanLogos = true;
    bool  steamGridDbScanPosters = true;
    bool  steamGridDbScanGridWide = true;
    std::string steamGridDbApiKey;

    // 0 keeps the hand-made layout. The other modes are display-only
    // projections and never overwrite layout.json.
    int sortMode = 0;
    // A-Z / Recent also reorder applications that use a larger tile size.
    bool sortLargeTiles = true;
    // Colour HOME chrome icons follow single-row hero light/dark chrome when on
    // (Theme > Options). Default on — matches pre-PoloNX enjoyment.
    bool iconContrastAdapt = true;
    // Battery Saver = user-forced lite HOME path (same reclaim as Frame Tap
    // coexistence). Quick Settings + Theme Shop → Interface, synced.
    bool batterySaver = false;
    // Wara-wara / animated glass shapes over the theme wallpaper
    // (Theme Shop → Interface + HOME clock layout menu). Wallpaper stays.
    bool backgroundShapesEnabled = true;
    // Lock view (Theme Shop → Lock Screen). Gates Power→Lock entries too.
    bool lockScreenEnabled = false;
    // Hardware power short-press when Lock Screen is enabled:
    // 0 = Sleep (stock; still presents Lock before sleep when enabled)
    // 1 = Lock only (stay awake)
    // 2 = Lock then Sleep (handoff then sleep)
    int powerButtonAction = 0;
    // Sign-in on Lock: 0 Off, 1 PIN, 2 Password, 3 Pattern, 4 Combo.
    int lockAuthMode = 0;
    // Require current Sign-in secret before changing Sign-in settings.
    bool lockAuthGuardSettings = true;
    // Lock clock face id (see LockClockFonts.hpp). Empty / "theme" = theme regular.
    std::string lockScreenClockFont;
    // Lock enter/exit motion: 0 = Curtain, 1 = Dissolve, 2 = Zoom, 3 = Wipe.
    int lockScreenTransition = 0;
    // Zoom: 0 = Out (grow away), 1 = In (shrink in).
    int lockScreenZoomDir = 0;
    // Wipe exit direction: 0 = Up, 1 = Right, 2 = Down, 3 = Left.
    int lockScreenWipeDir = 1;
    // Theme Shop → Lock Screen: applying a theme with fonts may set clock face.
    bool themeLockClockFontOverride = true;
    // Theme Shop → Interface: applying a theme with icons may switch icon pack.
    bool themeIconPackOverride = true;
    // Theme Shop → Customize: independent layers over the active theme.
    bool customizeBackgroundOverride = false;
    bool customizePaletteOverride = false;
    // Customize tab page: 0 = Background, 1 = Palette.
    int rememberedCustomizePage = 0;
    // Theme Shop → Sounds: applying a theme with bundled music.
    // Override on = replace the current playlist (legacy). Off = keep the
    // user's library; optionally append theme tracks and/or start them.
    bool themeMusicOverride = true;
    bool themeMusicAddToPlaylist = true;
    bool themeMusicPlayOnApply = true;
    // Per-pack Photoshop-style HSL adjust (0.5 pivots = leave original) plus
    // Solid / Grayscale presentation toggles. matchTheme keeps pivots synced
    // to the active theme accent until the user edits HSL or turns it off.
    struct IconPackTint {
        bool enabled = false;
        bool flatten = false;
        bool grayscale = false;
        bool matchTheme = false;
        float hue = 0.5f;
        float sat = 0.5f;
        float light = 0.5f;
    };
    std::unordered_map<std::string, IconPackTint> iconPackTints;

    IconPackTint iconPackTintFor(const std::string& packId) const {
        auto it = iconPackTints.find(packId.empty() ? "default" : packId);
        if (it != iconPackTints.end())
            return it->second;
        return {};
    }
    void setIconPackTint(const std::string& packId, const IconPackTint& tint) {
        const std::string id = packId.empty() ? "default" : packId;
        if (!tint.enabled && !tint.flatten && !tint.grayscale && !tint.matchTheme
            && std::fabs(tint.hue - 0.5f) < 0.0005f
            && std::fabs(tint.sat - 0.5f) < 0.0005f
            && std::fabs(tint.light - 0.5f) < 0.0005f) {
            iconPackTints.erase(id);
            return;
        }
        iconPackTints[id] = tint;
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> lastOpened;
    std::uint64_t lastOpenedSequence = 0;

    std::uint64_t lastOpenedAt(std::uint64_t titleId) const {
        for (const auto& entry : lastOpened)
            if (entry.first == titleId) return entry.second;
        return 0;
    }
    void noteOpened(std::uint64_t titleId) {
        for (const auto& entry : lastOpened)
            lastOpenedSequence = std::max(lastOpenedSequence, entry.second);
        if (lastOpenedSequence != std::numeric_limits<std::uint64_t>::max())
            ++lastOpenedSequence;
        for (auto& entry : lastOpened) {
            if (entry.first == titleId) {
                entry.second = lastOpenedSequence;
                return;
            }
        }
        lastOpened.emplace_back(titleId, lastOpenedSequence);
    }

    std::string themePreset = "Default Light";
    // HOME sidebar glyph pack under romfs:/icons/<id>/.
    // Missing files fall back to the "default" pack.
    std::string iconPack = "default";
    // See switchu::folders::kFolderStyle*. Applies to every folder tile.
    int folderStyle = 0;
    // First-game icon overlay. Ignored by Classic (the mosaic is the cover).
    bool folderShowCover = false;
    // Layout when opening a folder: 0 = Auto (keep current), 1 = Grid,
    // 2 = Single-row. Does not change the HOME layout preference on its own.
    int folderDefaultView = 0;

    // Automatic day/night theme switching.
    std::string autoThemeMode = "off";       // "off" | "manual" | "geo"
    std::string autoThemeDayPreset;          // preset id/name used during the day
    std::string autoThemeNightPreset;        // preset id/name used during the night
    int         autoThemeDayStartHour = 7;   // manual boundary [0..23]
    int         autoThemeNightStartHour = 19;// manual boundary [0..23]
    // Cached IP-geolocated position for the geolocation mode.
    bool        autoThemeGeoResolved = false;
    double      autoThemeGeoLat = 0.0;       // degrees, north positive
    double      autoThemeGeoLon = 0.0;       // degrees, east positive
    std::string autoThemeGeoCity;            // human-readable resolved location

    int configSchemaVersion = 0;
    bool migrationSavePending = false;

    bool load();

    bool save() const;

    static constexpr const char* kConfigDir  = "sdmc:/config/SwitchU";
    static constexpr const char* kConfigPath = "sdmc:/config/SwitchU/settings.json";
    // The copy that was current before the last save. Read only when the live
    // settings file is missing or does not parse.
    static constexpr const char* kBackupPath = "sdmc:/config/SwitchU/settings.json.bak";
};
