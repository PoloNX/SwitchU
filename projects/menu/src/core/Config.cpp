#include "Config.hpp"
#include "FolderStore.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <mutex>
#include <system_error>

namespace {

static constexpr const char* kLegacyConfigPath = "sdmc:/config/SwitchU/config.json";
static constexpr const char* kLegacyBackupPath = "sdmc:/config/SwitchU/config.json.bak";
std::mutex g_configSaveMutex;

template <typename T>
void readJsonOpt(const nlohmann::json& j, const char* key, T& out) {
    auto it = j.find(key);
    if (it != j.end() && !it->is_null()) {
        try {
            out = it->get<T>();
        } catch (...) {
        }
    }
}

} // namespace

bool AppConfig::load() {
    // The previous copy is tried when the current one is missing or unreadable.
    // A crash used to cost the player every setting they had ever chosen --
    // including tutorialCompleted, which is why the tutorial greeted them again
    // after the theme crash. Losing the last change is acceptable; losing the
    // whole file is not. Legacy paths remain last so existing installations
    // migrate without taking precedence over the new settings file.
    nlohmann::json j;
    bool parsed = false;
    for (const char* path : {kConfigPath, kBackupPath,
                             kLegacyConfigPath, kLegacyBackupPath}) {
        std::ifstream f(path);
        if (!f.is_open()) continue;
        try {
            f >> j;
            parsed = true;
            break;
        } catch (...) {
            // Truncated or half-written: fall through to the backup.
        }
    }
    if (!parsed) return false;

    readJsonOpt(j, "musicEnabled", musicEnabled);
    readJsonOpt(j, "musicVolume", musicVolume);
    readJsonOpt(j, "sfxVolume", sfxVolume);
    readJsonOpt(j, "musicTrackIndex", musicTrackIndex);
    readJsonOpt(j, "musicTrackKey", musicTrackKey);
    readJsonOpt(j, "musicPositionSeconds", musicPositionSeconds);
    readJsonOpt(j, "musicResumePosition", musicResumePosition);
    readJsonOpt(j, "musicShuffle", musicShuffle);
    readJsonOpt(j, "musicRepeatMode", musicRepeatMode);
    musicPlaylistOrder.clear();
    if (auto it = j.find("musicPlaylistOrder"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (item.is_string())
                musicPlaylistOrder.push_back(item.get<std::string>());
        }
    }
    readJsonOpt(j, "gridColumns", gridColumns);
    readJsonOpt(j, "gridRows", gridRows);
    {
        std::string modeStr;
        readJsonOpt(j, "appLayoutMode", modeStr);
        if (modeStr == "dynamic_line" || modeStr == "line")
            appLayoutMode = AppLayoutMode::DynamicLine;
        else if (modeStr == "grid")
            appLayoutMode = AppLayoutMode::Grid;
    }
    {
        std::string orientStr;
        readJsonOpt(j, "homeOrientation", orientStr);
        if (!orientStr.empty())
            homeOrientation = homeOrientationFromString(orientStr);
    }
    readJsonOpt(j, "homeOrientationButton", homeOrientationButton);
    {
        int cycle = static_cast<int>(kHomeOrientationCycleAll);
        readJsonOpt(j, "homeOrientationCycle", cycle);
        homeOrientationCycle = sanitizeHomeOrientationCycle(
            static_cast<std::uint8_t>(std::clamp(cycle, 0, 15)),
            homeOrientation,
            homeOrientationButton);
    }
    readJsonOpt(j, "separatePortraitLayout", separatePortraitLayout);
    readJsonOpt(j, "albumAction", albumAction);
    albumAction = std::clamp(albumAction, 0, 3);
    readJsonOpt(j, "configSchemaVersion", configSchemaVersion);
    readJsonOpt(j, "fastCloseSoftware", fastCloseSoftware);
    readJsonOpt(j, "unifiedCartridgeTile", unifiedCartridgeTile);
    readJsonOpt(j, "cartridgeAutoArtwork", cartridgeAutoArtwork);
    readJsonOpt(j, "cartridgeEmptyArt", cartridgeEmptyArt);
    constexpr int kConfigSchemaCurrent = 2;
    if (configSchemaVersion < kConfigSchemaCurrent) {
        fastCloseSoftware = true;
        configSchemaVersion = kConfigSchemaCurrent;
        migrationSavePending = true;
    }
    readJsonOpt(j, "launchAnimationStyle", launchAnimationStyle);
    launchAnimationStyle = std::clamp(launchAnimationStyle, 0, 1);
    readJsonOpt(j, "folderListSort", folderListSort);
    folderListSort = std::clamp(folderListSort, 0, 5);
    readJsonOpt(j, "folderSoftwareSort", folderSoftwareSort);
    folderSoftwareSort = std::clamp(folderSoftwareSort, 0, 5);
    readJsonOpt(j, "folderSoftwareFilter", folderSoftwareFilter);
    folderSoftwareFilter = std::clamp(folderSoftwareFilter, 0, 3);
    readJsonOpt(j, "folderSoftwareOrigin", folderSoftwareOrigin);
    folderSoftwareOrigin = std::clamp(folderSoftwareOrigin, 0, 2);
    readJsonOpt(j, "overlayTabLayoutVersion", overlayTabLayoutVersion);
    readJsonOpt(j, "actionHintStyle", actionHintStyle);
    readJsonOpt(j, "cursorMotionMode", cursorMotionMode);
    readJsonOpt(j, "pageTransitionMode", pageTransitionMode);
    readJsonOpt(j, "uiLanguageOverride", uiLanguageOverride);
    readJsonOpt(j, "soundPreset", soundPreset);
    readJsonOpt(j, "defaultProfileEnabled", defaultProfileEnabled);
    readJsonOpt(j, "defaultProfileUid", defaultProfileUid);
    readJsonOpt(j, "tutorialCompleted", tutorialCompleted);
    readJsonOpt(j, "clockUse12Hour", clockUse12Hour);
    readJsonOpt(j, "actionHintsVisible", actionHintsVisible);
    readJsonOpt(j, "showPageArrows", showPageArrows);
    readJsonOpt(j, "infiniteScrollGrid", infiniteScrollGrid);
    readJsonOpt(j, "infiniteScrollDynamicLine", infiniteScrollDynamicLine);
    readJsonOpt(j, "pageEdgeJumpHold", pageEdgeJumpHold);
    readJsonOpt(j, "giftWrapNewInstalls", giftWrapNewInstalls);
    readJsonOpt(j, "hideSideRails", hideSideRails);
    readJsonOpt(j, "rememberMenuPosition", rememberMenuPosition);
    readJsonOpt(j, "rememberedSettingsTab", rememberedSettingsTab);
    readJsonOpt(j, "rememberedThemeShopTab", rememberedThemeShopTab);
    readJsonOpt(j, "rememberedGameOptionsTab", rememberedGameOptionsTab);
    readJsonOpt(j, "rememberedFolderOptionsTab", rememberedFolderOptionsTab);
    readJsonOpt(j, "tileSizePreview", tileSizePreview);
    readJsonOpt(j, "heroBlurPreview", heroBlurPreview);
    rememberedSettingsTab = std::max(0, rememberedSettingsTab);
    rememberedThemeShopTab = std::max(0, rememberedThemeShopTab);
    rememberedGameOptionsTab = std::max(0, rememberedGameOptionsTab);
    rememberedFolderOptionsTab = std::max(0, rememberedFolderOptionsTab);
    if (overlayTabLayoutVersion < 2) {
        // Public 1.6.1 folder: Management, Appearance, Tile Size, Artwork.
        // 1.6.2: Management, Appearance, Artwork, Tile Size, Software.
        static constexpr int kFolderTabMap[] = {0, 1, 3, 2};
        if (rememberedFolderOptionsTab >= 0 && rememberedFolderOptionsTab < 4)
            rememberedFolderOptionsTab = kFolderTabMap[rememberedFolderOptionsTab];
        rememberedFolderOptionsTab = std::clamp(rememberedFolderOptionsTab, 0, 4);
        // Old title: Data, Tile Size, Artwork, … — swap Tile Size and Artwork.
        if (rememberedGameOptionsTab == 1)
            rememberedGameOptionsTab = 2;
        else if (rememberedGameOptionsTab == 2)
            rememberedGameOptionsTab = 1;
        overlayTabLayoutVersion = 2;
        migrationSavePending = true;
    }
    readJsonOpt(j, "webClockSyncEnabled", webClockSyncEnabled);
    readJsonOpt(j, "checkForUpdatesEnabled", checkForUpdatesEnabled);
    readJsonOpt(j, "dismissedUpdateVersion", dismissedUpdateVersion);
    readJsonOpt(j, "accessibilityEnabled", accessibilityEnabled);
    readJsonOpt(j, "accessibilitySpeakHints", accessibilitySpeakHints);
    readJsonOpt(j, "accessibilitySpeakContextEveryFocus", accessibilitySpeakContextEveryFocus);
    readJsonOpt(j, "accessibilitySpeakPosition", accessibilitySpeakPosition);
    readJsonOpt(j, "accessibilitySpeechRate", accessibilitySpeechRate);
    readJsonOpt(j, "steamGridDbEnabled", steamGridDbEnabled);
    readJsonOpt(j, "steamGridDbShowInGrid", steamGridDbShowInGrid);
    readJsonOpt(j, "steamGridDbShowInDynamicLine", steamGridDbShowInDynamicLine);
    readJsonOpt(j, "steamGridDbShowInFolders", steamGridDbShowInFolders);
    readJsonOpt(j, "steamGridDbShowPosterInDynamicLine", steamGridDbShowPosterInDynamicLine);
    readJsonOpt(j, "steamGridDbShowLogoInDynamicLine", steamGridDbShowLogoInDynamicLine);
    readJsonOpt(j, "steamGridDbHeroQuality", steamGridDbHeroQuality);
    {
        int qualityScale = 0;
        readJsonOpt(j, "steamGridDbHeroQualityScale", qualityScale);
        if (qualityScale < 4) {
            // v1: 0 Standard, 1 Sharp → Medium / High.
            steamGridDbHeroQuality = (steamGridDbHeroQuality == 1) ? 3 : 2;
        }
        steamGridDbHeroQuality = std::clamp(steamGridDbHeroQuality, 0, 3);
    }
    if (auto it = j.find("steamGridDbHeroBlur"); it != j.end() && !it->is_null()) {
        try {
            if (it->is_boolean())
                steamGridDbHeroBlur = it->get<bool>() ? 6 : 0;
            else
                steamGridDbHeroBlur = it->get<int>();
        } catch (...) {
        }
    }
    {
        int blurSteps = 0;
        readJsonOpt(j, "steamGridDbHeroBlurSteps", blurSteps);
        if (blurSteps != 10) {
            static constexpr int kMap[] = {0, 3, 6, 10};
            steamGridDbHeroBlur = kMap[std::clamp(steamGridDbHeroBlur, 0, 3)];
        }
        steamGridDbHeroBlur = std::clamp(steamGridDbHeroBlur, 0, 10);
    }
    readJsonOpt(j, "steamGridDbScanHeroes", steamGridDbScanHeroes);
    readJsonOpt(j, "steamGridDbScanLogos", steamGridDbScanLogos);
    readJsonOpt(j, "steamGridDbScanPosters", steamGridDbScanPosters);
    readJsonOpt(j, "steamGridDbScanGridWide", steamGridDbScanGridWide);
    readJsonOpt(j, "steamGridDbApiKey", steamGridDbApiKey);
    readJsonOpt(j, "sortMode", sortMode);
    readJsonOpt(j, "sortLargeTiles", sortLargeTiles);
    readJsonOpt(j, "iconContrastAdapt", iconContrastAdapt);
    readJsonOpt(j, "batterySaver", batterySaver);
    readJsonOpt(j, "backgroundShapesEnabled", backgroundShapesEnabled);
    readJsonOpt(j, "lockScreenEnabled", lockScreenEnabled);
    readJsonOpt(j, "powerButtonAction", powerButtonAction);
    powerButtonAction = std::clamp(powerButtonAction, 0, 2);
    readJsonOpt(j, "lockAuthMode", lockAuthMode);
    lockAuthMode = std::clamp(lockAuthMode, 0, 4);
    readJsonOpt(j, "lockAuthGuardSettings", lockAuthGuardSettings);
    readJsonOpt(j, "lockScreenClockFont", lockScreenClockFont);
    readJsonOpt(j, "lockScreenTransition", lockScreenTransition);
    lockScreenTransition = std::clamp(lockScreenTransition, 0, 3);
    readJsonOpt(j, "lockScreenZoomDir", lockScreenZoomDir);
    lockScreenZoomDir = std::clamp(lockScreenZoomDir, 0, 1);
    readJsonOpt(j, "lockScreenWipeDir", lockScreenWipeDir);
    lockScreenWipeDir = std::clamp(lockScreenWipeDir, 0, 3);
    readJsonOpt(j, "themeLockClockFontOverride", themeLockClockFontOverride);
    readJsonOpt(j, "themeIconPackOverride", themeIconPackOverride);
    readJsonOpt(j, "customizeBackgroundOverride", customizeBackgroundOverride);
    readJsonOpt(j, "customizePaletteOverride", customizePaletteOverride);
    readJsonOpt(j, "rememberedCustomizePage", rememberedCustomizePage);
    rememberedCustomizePage = std::clamp(rememberedCustomizePage, 0, 1);
    readJsonOpt(j, "themeMusicOverride", themeMusicOverride);
    readJsonOpt(j, "themeMusicAddToPlaylist", themeMusicAddToPlaylist);
    readJsonOpt(j, "themeMusicPlayOnApply", themeMusicPlayOnApply);
    iconPackTints.clear();
    if (auto it = j.find("iconPackTints"); it != j.end() && it->is_object()) {
        for (auto& [packId, value] : it->items()) {
            if (!value.is_object() || packId.empty())
                continue;
            IconPackTint tint;
            readJsonOpt(value, "enabled", tint.enabled);
            readJsonOpt(value, "flatten", tint.flatten);
            readJsonOpt(value, "grayscale", tint.grayscale);
            readJsonOpt(value, "matchTheme", tint.matchTheme);
            readJsonOpt(value, "hue", tint.hue);
            readJsonOpt(value, "sat", tint.sat);
            readJsonOpt(value, "light", tint.light);
            if (tint.matchTheme)
                tint.enabled = true;
            tint.hue = std::clamp(tint.hue, 0.f, 1.f);
            tint.sat = std::clamp(tint.sat, 0.f, 1.f);
            tint.light = std::clamp(tint.light, 0.f, 1.f);
            // Legacy pack ids (grayscale/solid/tinted) → atmos.
            std::string id = packId;
            if (id == "tinted" || id == "grayscale" || id == "solid")
                id = "atmos";
            iconPackTints[id] = tint;
        }
    } else {
        bool legacyEnabled = false;
        float legacyHue = 0.5f, legacySat = 0.5f, legacyLight = 0.5f;
        readJsonOpt(j, "iconCustomTint", legacyEnabled);
        readJsonOpt(j, "iconTintHue", legacyHue);
        readJsonOpt(j, "iconTintSat", legacySat);
        readJsonOpt(j, "iconTintLight", legacyLight);
        if (legacyEnabled
            || std::fabs(legacyHue - 0.5f) > 0.0005f
            || std::fabs(legacySat - 0.5f) > 0.0005f
            || std::fabs(legacyLight - 0.5f) > 0.0005f) {
            IconPackTint tint;
            tint.enabled = legacyEnabled;
            tint.hue = std::clamp(legacyHue, 0.f, 1.f);
            tint.sat = std::clamp(legacySat, 0.f, 1.f);
            tint.light = std::clamp(legacyLight, 0.f, 1.f);
            std::string packId = "default";
            readJsonOpt(j, "iconPack", packId);
            if (packId.empty())
                packId = "default";
            iconPackTints[packId] = tint;
        }
    }
    readJsonOpt(j, "lastOpenedSequence", lastOpenedSequence);
    lastOpened.clear();
    if (auto it = j.find("lastOpened"); it != j.end() && it->is_object()) {
        for (auto& [key, value] : it->items()) {
            if (!value.is_number_unsigned()) continue;
            const auto titleId = std::strtoull(key.c_str(), nullptr, 16);
            if (titleId != 0)
                lastOpened.emplace_back(titleId, value.get<std::uint64_t>());
        }
    }
    readJsonOpt(j, "themePreset", themePreset);
    readJsonOpt(j, "iconPack", iconPack);
    if (iconPack.empty())
        iconPack = "default";
    else if (iconPack == "tinted" || iconPack == "grayscale" || iconPack == "solid")
        iconPack = "atmos";
    readJsonOpt(j, "autoThemeMode", autoThemeMode);
    readJsonOpt(j, "autoThemeDayPreset", autoThemeDayPreset);
    readJsonOpt(j, "autoThemeNightPreset", autoThemeNightPreset);
    readJsonOpt(j, "autoThemeDayStartHour", autoThemeDayStartHour);
    readJsonOpt(j, "autoThemeNightStartHour", autoThemeNightStartHour);
    readJsonOpt(j, "autoThemeGeoResolved", autoThemeGeoResolved);
    readJsonOpt(j, "autoThemeGeoLat", autoThemeGeoLat);
    readJsonOpt(j, "autoThemeGeoLon", autoThemeGeoLon);
    readJsonOpt(j, "autoThemeGeoCity", autoThemeGeoCity);
    readJsonOpt(j, "folderStyle", folderStyle);
    const bool hasShowCoverKey = j.find("folderShowCover") != j.end();
    readJsonOpt(j, "folderShowCover", folderShowCover);
    readJsonOpt(j, "folderDefaultView", folderDefaultView);
    folderDefaultView = std::clamp(folderDefaultView, 0, 2);

    if (musicVolume < 0.f) musicVolume = 0.f;
    if (musicVolume > 1.f) musicVolume = 1.f;
    if (sfxVolume   < 0.f) sfxVolume   = 0.f;
    if (sfxVolume   > 1.f) sfxVolume   = 1.f;
    gridColumns = std::clamp(gridColumns, 1, 8);
    gridRows = std::clamp(gridRows, 1, 5);
    if (actionHintStyle != "panel" && actionHintStyle != "capsules")
        actionHintStyle = "capsules";
    cursorMotionMode = std::clamp(cursorMotionMode, 0, 1);
    pageTransitionMode = std::clamp(pageTransitionMode, 0, 1);
    launchAnimationStyle = std::clamp(launchAnimationStyle, 0, 1);
    if (uiLanguageOverride.empty()) uiLanguageOverride = "auto";
    if (soundPreset.empty()) soundPreset = "wiiu";
    if (!defaultProfileEnabled) defaultProfileUid.clear();
    accessibilitySpeechRate = std::clamp(accessibilitySpeechRate, 120, 320);
    sortMode = std::clamp(sortMode, 0, 2);
    if (themePreset.empty()) themePreset = "Default Light";
    if (!hasShowCoverKey) {
        // Local 9-style table used while vetting Cover/Plate as separate styles.
        switch (folderStyle) {
            case 0: // Classic
            case 1: // Simple
                break;
            case 2: // Cover → Simple + cover
                folderStyle = switchu::folders::kFolderStyleSimple;
                folderShowCover = true;
                break;
            case 3: folderStyle = switchu::folders::kFolderStyleMinimal; break;
            case 4: folderStyle = switchu::folders::kFolderStyleManila; break; // was Tab
            case 5: folderStyle = switchu::folders::kFolderStyleRing; break;
            case 6: folderStyle = switchu::folders::kFolderStyleManila; break;
            case 7: folderStyle = switchu::folders::kFolderStyleClassic; break; // Plate
            case 8: folderStyle = switchu::folders::kFolderStyleLabel; break;
            default:
                folderStyle = switchu::folders::kDefaultFolderStyle;
                break;
        }
    }
    folderStyle = switchu::folders::normalizeFolderStyle(folderStyle);

    if (autoThemeMode != "off" && autoThemeMode != "manual" && autoThemeMode != "geo")
        autoThemeMode = "off";
    autoThemeDayStartHour = std::clamp(autoThemeDayStartHour, 0, 23);
    autoThemeNightStartHour = std::clamp(autoThemeNightStartHour, 0, 23);
    if (autoThemeGeoLat < -90.0 || autoThemeGeoLat > 90.0
        || autoThemeGeoLon < -180.0 || autoThemeGeoLon > 180.0) {
        autoThemeGeoResolved = false;
        autoThemeGeoLat = 0.0;
        autoThemeGeoLon = 0.0;
        autoThemeGeoCity.clear();
    }

    return true;
}

bool AppConfig::save() const {
    // Settings closes are persisted by a worker while launch actions
    // can save on the UI thread. Both use the same staging filename, so those
    // writes must never overlap.
    const std::lock_guard<std::mutex> saveLock(g_configSaveMutex);
    std::error_code ec;
    std::filesystem::create_directory("sdmc:/config", ec);
    ec.clear();
    std::filesystem::create_directory(kConfigDir, ec);

    nlohmann::json j;
    j["musicEnabled"] = musicEnabled;
    j["musicVolume"] = musicVolume;
    j["sfxVolume"] = sfxVolume;
    j["musicTrackIndex"] = musicTrackIndex;
    j["musicTrackKey"] = musicTrackKey;
    j["musicPositionSeconds"] = musicPositionSeconds;
    j["musicResumePosition"] = musicResumePosition;
    j["musicShuffle"] = musicShuffle;
    j["musicRepeatMode"] = std::clamp(musicRepeatMode, 0, 2);
    j["musicPlaylistOrder"] = musicPlaylistOrder;
    j["gridColumns"] = std::clamp(gridColumns, 1, 8);
    j["gridRows"] = std::clamp(gridRows, 1, 5);
    j["appLayoutMode"] = (appLayoutMode == AppLayoutMode::DynamicLine) ? "dynamic_line" : "grid";
    j["homeOrientation"] = homeOrientationToString(homeOrientation);
    j["homeOrientationButton"] = homeOrientationButton;
    j["homeOrientationCycle"] = static_cast<int>(sanitizeHomeOrientationCycle(
        homeOrientationCycle, homeOrientation, homeOrientationButton));
    j["separatePortraitLayout"] = separatePortraitLayout;
    j["albumAction"] = std::clamp(albumAction, 0, 3);
    j["configSchemaVersion"] = configSchemaVersion;
    j["fastCloseSoftware"] = fastCloseSoftware;
    j["unifiedCartridgeTile"] = unifiedCartridgeTile;
    j["cartridgeAutoArtwork"] = cartridgeAutoArtwork;
    j["cartridgeEmptyArt"] = cartridgeEmptyArt;
    j["launchAnimationStyle"] = std::clamp(launchAnimationStyle, 0, 1);
    j["folderListSort"] = std::clamp(folderListSort, 0, 5);
    j["folderSoftwareSort"] = std::clamp(folderSoftwareSort, 0, 5);
    j["folderSoftwareFilter"] = std::clamp(folderSoftwareFilter, 0, 3);
    j["folderSoftwareOrigin"] = std::clamp(folderSoftwareOrigin, 0, 2);
    j["overlayTabLayoutVersion"] = overlayTabLayoutVersion;
    j["actionHintStyle"] = actionHintStyle == "panel" ? "panel" : "capsules";
    j["cursorMotionMode"] = std::clamp(cursorMotionMode, 0, 1);
    j["pageTransitionMode"] = std::clamp(pageTransitionMode, 0, 1);
    j["uiLanguageOverride"] = uiLanguageOverride;
    j["soundPreset"] = soundPreset;
    j["defaultProfileEnabled"] = defaultProfileEnabled;
    j["defaultProfileUid"] = defaultProfileEnabled ? defaultProfileUid : std::string();
    j["tutorialCompleted"] = tutorialCompleted;
    j["clockUse12Hour"] = clockUse12Hour;
    j["actionHintsVisible"] = actionHintsVisible;
    j["showPageArrows"] = showPageArrows;
    j["infiniteScrollGrid"] = infiniteScrollGrid;
    j["infiniteScrollDynamicLine"] = infiniteScrollDynamicLine;
    j["pageEdgeJumpHold"] = pageEdgeJumpHold;
    j["giftWrapNewInstalls"] = giftWrapNewInstalls;
    j["hideSideRails"] = hideSideRails;
    j["rememberMenuPosition"] = rememberMenuPosition;
    j["rememberedSettingsTab"] = std::max(0, rememberedSettingsTab);
    j["rememberedThemeShopTab"] = std::max(0, rememberedThemeShopTab);
    j["rememberedGameOptionsTab"] = std::max(0, rememberedGameOptionsTab);
    j["rememberedFolderOptionsTab"] = std::max(0, rememberedFolderOptionsTab);
    j["tileSizePreview"] = tileSizePreview;
    j["heroBlurPreview"] = heroBlurPreview;
    j["webClockSyncEnabled"] = webClockSyncEnabled;
    j["checkForUpdatesEnabled"] = checkForUpdatesEnabled;
    j["dismissedUpdateVersion"] = dismissedUpdateVersion;
    j["accessibilityEnabled"] = accessibilityEnabled;
    j["accessibilitySpeakHints"] = accessibilitySpeakHints;
    j["accessibilitySpeakContextEveryFocus"] = accessibilitySpeakContextEveryFocus;
    j["accessibilitySpeakPosition"] = accessibilitySpeakPosition;
    j["accessibilitySpeechRate"] = std::clamp(accessibilitySpeechRate, 120, 320);
    j["steamGridDbEnabled"] = steamGridDbEnabled;
    j["steamGridDbShowInGrid"] = steamGridDbShowInGrid;
    j["steamGridDbShowInDynamicLine"] = steamGridDbShowInDynamicLine;
    j["steamGridDbShowInFolders"] = steamGridDbShowInFolders;
    j["steamGridDbShowPosterInDynamicLine"] = steamGridDbShowPosterInDynamicLine;
    j["steamGridDbShowLogoInDynamicLine"] = steamGridDbShowLogoInDynamicLine;
    j["steamGridDbHeroQuality"] = std::clamp(steamGridDbHeroQuality, 0, 3);
    j["steamGridDbHeroQualityScale"] = 4;
    j["steamGridDbHeroBlur"] = std::clamp(steamGridDbHeroBlur, 0, 10);
    j["steamGridDbHeroBlurSteps"] = 10;
    j["steamGridDbScanHeroes"] = steamGridDbScanHeroes;
    j["steamGridDbScanLogos"] = steamGridDbScanLogos;
    j["steamGridDbScanPosters"] = steamGridDbScanPosters;
    j["steamGridDbScanGridWide"] = steamGridDbScanGridWide;
    j["steamGridDbApiKey"] = steamGridDbApiKey;
    j["sortMode"] = std::clamp(sortMode, 0, 2);
    j["sortLargeTiles"] = sortLargeTiles;
    j["iconContrastAdapt"] = iconContrastAdapt;
    j["batterySaver"] = batterySaver;
    j["backgroundShapesEnabled"] = backgroundShapesEnabled;
    j["lockScreenEnabled"] = lockScreenEnabled;
    j["powerButtonAction"] = std::clamp(powerButtonAction, 0, 2);
    j["lockAuthMode"] = std::clamp(lockAuthMode, 0, 4);
    j["lockAuthGuardSettings"] = lockAuthGuardSettings;
    j["lockScreenClockFont"] = lockScreenClockFont;
    j["lockScreenTransition"] = std::clamp(lockScreenTransition, 0, 3);
    j["lockScreenZoomDir"] = std::clamp(lockScreenZoomDir, 0, 1);
    j["lockScreenWipeDir"] = std::clamp(lockScreenWipeDir, 0, 3);
    j["themeLockClockFontOverride"] = themeLockClockFontOverride;
    j["themeIconPackOverride"] = themeIconPackOverride;
    j["customizeBackgroundOverride"] = customizeBackgroundOverride;
    j["customizePaletteOverride"] = customizePaletteOverride;
    j["rememberedCustomizePage"] = std::clamp(rememberedCustomizePage, 0, 1);
    j["themeMusicOverride"] = themeMusicOverride;
    j["themeMusicAddToPlaylist"] = themeMusicAddToPlaylist;
    j["themeMusicPlayOnApply"] = themeMusicPlayOnApply;
    {
        nlohmann::json tints = nlohmann::json::object();
        for (const auto& [packId, tint] : iconPackTints) {
            if (packId.empty())
                continue;
            tints[packId] = {
                {"enabled", tint.enabled},
                {"flatten", tint.flatten},
                {"grayscale", tint.grayscale},
                {"matchTheme", tint.matchTheme},
                {"hue", std::clamp(tint.hue, 0.f, 1.f)},
                {"sat", std::clamp(tint.sat, 0.f, 1.f)},
                {"light", std::clamp(tint.light, 0.f, 1.f)},
            };
        }
        j["iconPackTints"] = std::move(tints);
    }
    j["lastOpenedSequence"] = lastOpenedSequence;
    {
        nlohmann::json opened = nlohmann::json::object();
        char key[17];
        for (const auto& entry : lastOpened) {
            std::snprintf(key, sizeof(key), "%016llX",
                          static_cast<unsigned long long>(entry.first));
            opened[key] = entry.second;
        }
        j["lastOpened"] = std::move(opened);
    }
    j["themePreset"] = themePreset;
    j["iconPack"] = iconPack.empty() ? "default" : iconPack;
    j["autoThemeMode"] = (autoThemeMode == "manual" || autoThemeMode == "geo") ? autoThemeMode : "off";
    j["autoThemeDayPreset"] = autoThemeDayPreset;
    j["autoThemeNightPreset"] = autoThemeNightPreset;
    j["autoThemeDayStartHour"] = std::clamp(autoThemeDayStartHour, 0, 23);
    j["autoThemeNightStartHour"] = std::clamp(autoThemeNightStartHour, 0, 23);
    j["autoThemeGeoResolved"] = autoThemeGeoResolved;
    j["autoThemeGeoLat"] = autoThemeGeoLat;
    j["autoThemeGeoLon"] = autoThemeGeoLon;
    j["autoThemeGeoCity"] = autoThemeGeoCity;
    j["folderStyle"] = switchu::folders::normalizeFolderStyle(folderStyle);
    j["folderShowCover"] = folderShowCover;
    j["folderDefaultView"] = std::clamp(folderDefaultView, 0, 2);

    // Written beside the real file and swapped in, never over it. Truncating
    // the live config and then dying mid-write is how a crash used to reset
    // every setting to its default: load() found a half-written file, failed to
    // parse it, and started from scratch. The staging file absorbs that risk.
    const std::string staging = std::string(kConfigPath) + ".part";

    {
        std::ofstream f(staging, std::ios::trunc);
        if (!f.is_open()) return false;
        f << j.dump(2);
        f.flush();
        if (!f.good()) {
            f.close();
            std::remove(staging.c_str());
            return false;
        }
    }

    // The outgoing copy becomes the backup rather than being deleted, so the
    // window in which neither file is complete costs nothing.
    std::remove(kBackupPath);
    std::rename(kConfigPath, kBackupPath);   // absent on the very first save
    if (std::rename(staging.c_str(), kConfigPath) != 0) {
        std::remove(staging.c_str());
        std::rename(kBackupPath, kConfigPath);
        return false;
    }
    // No commit here: save() is submitted to the thread pool, so this ran on a
    // worker while the main thread was also writing. Committing an fs session
    // from two threads at once is its own hazard, and the author's build -
    // which does not corrupt - commits nowhere.
    return true;
}
