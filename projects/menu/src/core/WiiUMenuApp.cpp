#include "WiiUMenuApp.hpp"
#include "UiMetrics.hpp"
#include "icons/IconPackManager.hpp"
#include <switchu/sd_commit.hpp>
#include "widgets/GlossyIcon.hpp"
#include "widgets/FolderPalette.hpp"
#include "widgets/LockClockFonts.hpp"
#include "themeshop/ThemeHttp.hpp"
#include "themeshop/ThemeCustomize.hpp"
#include <nxui/core/Animation.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/SharedFonts.hpp>
#include "DebugLog.hpp"
#include "ReturnSnapshot.hpp"
#include <switchu/control_cache.hpp>
#include "widgets/AdaptiveIconLoad.hpp"
#include "steamgriddb/ArtworkCache.hpp"
#include "core/ChunkedIo.hpp"
#include "steamgriddb/ArtworkLocal.hpp"
#include "steamgriddb/BlockCompress.hpp"
#include "steamgriddb/FaceUpload.hpp"
#include "PerfProbe.hpp"
#include <nxui/core/ImageDecode.hpp>
#include "HeapControl.hpp"
#include "bluetooth/BluetoothManager.hpp"
#include "LeaveFrameCache.hpp"
#include "screen_fit.hpp"
#include "usb/Mtp.hpp"
#include <switch.h>
#ifdef SWITCHU_MENU
#include "smi_commands.hpp"
#include <switchu/pctl_honor.hpp>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <chrono>
#include <vector>
#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <system_error>
#include <tuple>
#include <ctime>
#include <random>
#include <optional>
#include <limits>

#ifndef SWITCHU_HOMEBREW
extern "C" u64 __nx_vi_layer_id;
#endif

namespace {

// First empty slot not covered by a multi-cell tile anchored earlier (those
// cells also hold 0). Returns slots.size() when none is free.
template <typename SpanOf>
std::size_t firstFreeSlot(const std::vector<std::uint64_t>& slots, int columns,
                          int perPage, bool grid, SpanOf spanOf) {
    const int rows = std::max(1, perPage / std::max(1, columns));
    std::vector<bool> covered(slots.size(), false);
    if (grid) {
        for (std::size_t index = 0; index < slots.size(); ++index) {
            if (slots[index] == 0) continue;
            const auto [spanColumns, spanRows] = spanOf(slots[index]);
            if (spanColumns <= 1 && spanRows <= 1) continue;
            const int local = static_cast<int>(index) % perPage;
            if (local % columns + spanColumns > columns) continue;
            if (local / columns + spanRows > rows) continue;
            for (int dy = 0; dy < spanRows; ++dy)
                for (int dx = 0; dx < spanColumns; ++dx) {
                    const std::size_t cell = index + static_cast<std::size_t>(dy * columns + dx);
                    if (cell < covered.size()) covered[cell] = true;
                }
        }
    }
    for (std::size_t index = 0; index < slots.size(); ++index)
        if (slots[index] == 0 && !covered[index]) return index;
    return slots.size();
}

bool regularFileNonEmpty(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec)
        && std::filesystem::file_size(path, ec) > 0;
}

std::string folderCoverFilePath(std::uint64_t titleId, bool preferPoster) {
    // Presence is cached, so titles without custom art skip the SD stats.
    if (preferPoster && SteamGridDbManager::hasPoster(titleId)) {
        const std::string poster = SteamGridDbManager::posterPath(titleId);
        if (regularFileNonEmpty(poster))
            return poster;
    }
    if (SteamGridDbManager::hasGridSquare(titleId)) {
        const std::string square = SteamGridDbManager::gridSquarePath(titleId);
        if (regularFileNonEmpty(square))
            return square;
    }
    if (SteamGridDbManager::hasIcon(titleId)) {
        const std::string icon = SteamGridDbManager::iconPath(titleId);
        if (regularFileNonEmpty(icon))
            return icon;
    }
    return {};
}

// Catalog icons used as folder covers / peeks share the icon_bc7 directory.
std::string catalogFaceBc7Path(std::uint64_t titleId, int maxSide) {
    char name[64];
    std::snprintf(name, sizeof(name), "%016llX.face%d.bc7-cache",
                  static_cast<unsigned long long>(titleId), maxSide);
    return std::string("sdmc:/config/SwitchU/icon_bc7/") + name;
}

steamgriddb::artwork::CompressedImage loadCatalogFaceBc7(
    std::uint64_t titleId, const std::vector<std::uint8_t>& data, int maxSide) {
    if (titleId == 0 || data.empty())
        return {};
    return steamgriddb::artwork::loadCompressedFile(
        catalogFaceBc7Path(titleId, maxSide), data.size(),
        steamgriddb::artwork::hashBytes(data.data(), data.size()));
}

void persistCatalogFaceBc7(std::uint64_t titleId, const std::vector<std::uint8_t>& data,
                           int maxSide, const steamgriddb::artwork::CompressedImage& compressed) {
    if (titleId == 0 || data.empty() || compressed.blocks.empty())
        return;
    steamgriddb::artwork::persistCompressedFile(
        catalogFaceBc7Path(titleId, maxSide), data.size(), compressed,
        steamgriddb::artwork::hashBytes(data.data(), data.size()));
}

bool loadFolderCoverCompressed(std::uint64_t titleId, bool preferPoster,
                               steamgriddb::artwork::CompressedImage& compressed,
                               int& w, int& h) {
    compressed = {};
    w = h = 0;
    const int maxSide = preferPoster ? 512 : 192;
    const std::string path = folderCoverFilePath(titleId, preferPoster);
    if (path.empty())
        compressed = loadCatalogFaceBc7(
            titleId, AppListLoader::loadIconData(titleId, preferPoster), maxSide);
    else
        compressed = steamgriddb::artwork::loadCompressedFit(path, maxSide, maxSide);
    if (compressed.blocks.empty())
        return false;
    w = compressed.width;
    h = compressed.height;
    return true;
}

void persistFolderCoverBc7(std::uint64_t titleId, bool preferPoster,
                           const steamgriddb::artwork::CompressedImage& compressed) {
    if (compressed.blocks.empty())
        return;
    const int maxSide = preferPoster ? 512 : 192;
    const std::string path = folderCoverFilePath(titleId, preferPoster);
    if (!path.empty())
        steamgriddb::artwork::persistCompressedFit(path, maxSide, maxSide, compressed);
    else
        persistCatalogFaceBc7(titleId, AppListLoader::loadIconData(titleId, preferPoster),
                              maxSide, compressed);
}

bool decodeFolderCoverPixels(std::uint64_t titleId, bool preferPoster,
                             std::vector<std::uint8_t>& rgba, int& w, int& h) {
    rgba.clear();
    w = h = 0;
    const int maxSide = preferPoster ? 512 : 192;
    const std::string path = folderCoverFilePath(titleId, preferPoster);
    if (!path.empty()) {
        auto img = steamgriddb::artwork::decodeFit(path, maxSide, maxSide, /*writeCache=*/false);
        if (!img.rgba.empty() && img.width > 0 && img.height > 0) {
            rgba = std::move(img.rgba);
            w = img.width;
            h = img.height;
            return true;
        }
    }
    const auto data = AppListLoader::loadIconData(titleId, preferPoster);
    if (data.empty())
        return false;
    std::uint8_t* pixels = nxui::image::decodeMemory(
        data.data(), data.size(), maxSide, w, h);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels)
            std::free(pixels);
        return false;
    }
    rgba.assign(pixels, pixels + static_cast<std::size_t>(w) * h * 4);
    std::free(pixels);
    return true;
}

#ifdef SWITCHU_MENU
std::optional<std::uint64_t> queryApplicationPlaytimeSeconds(std::uint64_t titleId) {
    if (titleId == 0) return std::nullopt;
    PdmApplicationPlayStatistics statistics{};
    s32 total = 0;
    const u64 applicationId = titleId;
    const Result result = appletQueryApplicationPlayStatistics(
        &statistics, &applicationId, 1, &total);
    if (R_FAILED(result) || total <= 0 || statistics.application_id != titleId)
        return std::nullopt;
    constexpr std::uint64_t kNanosecondsPerSecond = 1000000000ULL;
    return statistics.playtime / kNanosecondsPerSecond;
}
#endif

static constexpr const char* kLayoutPath = "sdmc:/config/SwitchU/layout.json";
static constexpr int kMinHomePages = 1;
static constexpr int kMaxHomePages = switchu::folders::kMaxFolderPages;
static constexpr const char* kBuiltInSoundPreset = "wiiu";

static constexpr float kGridRectX = 0.f;
static constexpr float kGridRectY = 90.f;
static constexpr float kGridRectW = 1280.f;
static constexpr float kGridRectH = 540.f;
// The profile tile keeps the clock / battery height but stays square, so the
// HUD row reads as one set of chips while the avatar is not stretched.
static constexpr float kProfileLockWidth = 62.f;
static constexpr float kProfileLockHeight = 62.f;
// Clock keeps a roomy chip; battery is the tighter overlay-bolt pill.
static constexpr float kClockHudWidth = 150.f;
static constexpr float kBatteryHudWidth = 118.f;

static const nxui::Rect kFolderGridRect{kGridRectX, 148.f, kGridRectW, 470.f};
static constexpr float kFolderPanelPadX = 22.f;
static constexpr float kFolderPanelPadY = 16.f;
// The title pill sits at y=630 below the folder grid.
static constexpr float kFolderPanelMaxBottom = 622.f;
// The folder title floats just above the panel; the top HUD is hidden then.
static constexpr float kFolderHeaderGap  = 10.f;
static constexpr float kFolderHeaderMinY = 14.f;
static constexpr float kFolderHeaderSlide = 14.f;

// Icons start once the panel has taken shape, and on close they are all back
// inside the tile by the time the panel has shrunk into it.
static constexpr float kFolderZoomCascadeDelay   = 0.12f;
static constexpr float kFolderZoomCascadeStagger = 0.20f;
static constexpr float kFolderCloseStagger       = 0.10f;

static constexpr float kGridBaseCellW = 150.f;
static constexpr float kGridBaseCellH = 150.f;
static constexpr float kGridBasePadX  = 20.f;
static constexpr float kGridBasePadY  = 16.f;

GridModel compactDynamicLineEntries(const GridModel& source) {
    GridModel compacted;
    for (const auto& entry : source.entries()) {
        if (entry.kind == GridEntryKind::Empty ||
            entry.kind == GridEntryKind::WidgetContinuation)
            continue;
        compacted.addEntry(entry);
    }
    // Single-row view: omit trailing empty pads (they stay useful in grid).
    return compacted;
}

bool isPackageSoundPreset(const std::string& preset) {
    return preset.rfind("package:", 0) == 0;
}

bool pathExists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

bool directoryExists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}


bool isMp3Filename(const std::string& name) {
    if (name.size() < 4)
        return false;
    const auto ext = name.substr(name.size() - 4);
    return ext == ".mp3" || ext == ".MP3";
}

std::vector<uint8_t> readBinaryFileLimited(const std::string& path, size_t maxBytes = 2 * 1024 * 1024) {
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return {};
    f.seekg(0, std::ios::end);
    const auto sz = static_cast<size_t>(f.tellg());
    if (sz == 0 || sz > maxBytes)
        return {};
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(sz);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
    if (!f)
        return {};
    return bytes;
}

std::vector<uint8_t> loadAlbumFolderCover(const std::string& albumDir) {
    static const char* kNames[] = {
        "cover.jpg", "cover.png", "folder.jpg", "folder.png",
        "AlbumArt.jpg", "AlbumArt.png", "albumart.jpg", "albumart.png"
    };
    for (const char* name : kNames) {
        auto bytes = readBinaryFileLimited(albumDir + "/" + name);
        if (!bytes.empty())
            return bytes;
    }
    return {};
}

void sortMusicTrackNames(std::vector<std::string>& names) {
    std::sort(names.begin(), names.end(), [](const std::string& left, const std::string& right) {
        const bool leftIsHome = (left == "home.mp3" || left == "home.MP3");
        const bool rightIsHome = (right == "home.mp3" || right == "home.MP3");
        if (leftIsHome != rightIsHome)
            return leftIsHome;
        return left < right;
    });
}

std::string resolveAudioOverridePath(const std::string& preferredBase,
                                    const std::string& fallbackBase,
                                    const char* relativePath) {
    if (!preferredBase.empty()) {
        const std::string preferredPath = preferredBase + "/" + relativePath;
        if (pathExists(preferredPath))
            return preferredPath;
    }
    return fallbackBase + "/" + relativePath;
}

std::string installedThemePathFromPackagePreset(const std::string& preset) {
    if (!isPackageSoundPreset(preset))
        return {};

    return ThemePreset::resolveInstalledThemePath(preset);
}

// Landscape side clearance for tile scale (matches HomeLayoutMetrics).
// Kept in sync with kGridSafeSideLandscape — side buttons + page-arrow gutter.
static constexpr float kGridSafeSideMargin =
    HomeLayoutMetrics::kGridSafeSideLandscape;

// Contextual action capsules, bottom-right.
static constexpr float kHintIconScale = ui::fontScale(ui::kHintIconPx, ui::kIconFontPx);
static constexpr float kHintTextScale = ui::fontScale(ui::kCaptionPx, ui::kSmallFontPx);
static constexpr float kHintCapH      = 30.f;
static constexpr float kHintCapPadX   = 12.f;
static constexpr float kHintIconGap   = 6.f;
static constexpr float kHintCapGap    = 8.f;
static constexpr float kHintRowGap    = 4.f;
static constexpr float kHintEdgeX     = ui::kMargin;
static constexpr float kHintEdgeY     = ui::kMargin;
// Stop short of the page dots, centred and reaching x = 721 at eight pages.
static constexpr int   kHintMaxItems  = 8;
static constexpr float kHintWidthDur  = 0.22f;
static constexpr float kHintSwapDur   = 0.18f;

// Page arrows flanking the grid (~60% of the old triangle).
// Landscape fallback when the grid content rect is not ready yet; live layout
// parks arrows in the side-button → tile gutter (#243).
static constexpr float kPageArrowInset = 108.f;
static constexpr float kPageArrowW     = 32.f;
static constexpr float kPageArrowH     = 43.f;
// Landscape side applet column inner edge (margin + 70px button).
static constexpr float kLandscapeSideBtnInner =
    ui::kMargin + HomeLayoutMetrics::kSidebarBtn;
static constexpr float kPageArrowFade  = 0.20f;
static constexpr float kPageArrowKick  = 0.32f;
static constexpr float kAddPageHoldDur = 1.0f;

static constexpr float kGridSafeTopBottomMargin = 20.f;

std::string titleIdToHex(uint64_t v) {
    char buf[17] = {};
    std::snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)v);
    return std::string(buf);
}

bool hexToTitleId(const std::string& s, uint64_t& out) {
    if (s.empty()) {
        out = 0;
        return false;
    }
    char* end = nullptr;
    unsigned long long v = std::strtoull(s.c_str(), &end, 16);
    if (end == s.c_str() || *end != '\0') {
        out = 0;
        return false;
    }
    out = (uint64_t)v;
    return true;
}

int hexNibble(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool hexToAccountUid(const std::string& s, AccountUid& out) {
    if (s.size() != 32)
        return false;

    AccountUid uid{};
    for (int part = 0; part < 2; ++part) {
        uint64_t value = 0;
        for (int i = 0; i < 16; ++i) {
            int nibble = hexNibble(s[(size_t)(part * 16 + i)]);
            if (nibble < 0)
                return false;
            value = (value << 4) | (uint64_t)nibble;
        }
        uid.uid[part] = value;
    }

    if (!accountUidIsValid(&uid))
        return false;
    out = uid;
    return true;
}

std::string accountUidToHex(const AccountUid& uid) {
    char buf[33] = {};
    std::snprintf(buf, sizeof(buf), "%016llX%016llX",
                  (unsigned long long)uid.uid[0],
                  (unsigned long long)uid.uid[1]);
    return std::string(buf);
}

const char* safeTag(const nxui::Widget* widget) {
    if (!widget || widget->tag().empty())
        return "<none>";
    return widget->tag().c_str();
}

std::string utf8Codepoint(uint32_t cp) {
    std::string out;
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
    return out;
}

std::string buttonGlyph(nxui::Button button) {
    switch (button) {
        case nxui::Button::A: return utf8Codepoint(0xE0E0);
        case nxui::Button::B: return utf8Codepoint(0xE0E1);
        case nxui::Button::X: return utf8Codepoint(0xE0E2);
        case nxui::Button::Y: return utf8Codepoint(0xE0E3);
        case nxui::Button::L: return utf8Codepoint(0xE0E4);
        case nxui::Button::R: return utf8Codepoint(0xE0E5);
        case nxui::Button::ZL: return utf8Codepoint(0xE0E6);
        case nxui::Button::ZR: return utf8Codepoint(0xE0E7);
        case nxui::Button::Plus: return utf8Codepoint(0xE0F1);
        case nxui::Button::Minus: return utf8Codepoint(0xE0F2);
        case nxui::Button::LStick: return utf8Codepoint(0xE0C4);
        case nxui::Button::RStick: return utf8Codepoint(0xE0C5);
        default: return {};
    }
}

std::string dpadGlyph() {
    return utf8Codepoint(0xE0EA);
}

bool appEntriesRefreshEquivalent(const AppEntry& a, const AppEntry& b) {
    return a.id == b.id &&
           a.title == b.title &&
           a.titleId == b.titleId &&
           a.viewFlags == b.viewFlags &&
           a.userRequired == b.userRequired &&
           a.startupUserKnown == b.startupUserKnown &&
           a.startupUserAccount == b.startupUserAccount &&
           a.startupUserAccountOption == b.startupUserAccountOption &&
           a.kind == b.kind &&
           a.folderId == b.folderId &&
           a.folderPreviewCount == b.folderPreviewCount &&
           a.folderColorIndex == b.folderColorIndex &&
           a.folderCoverTitleId == b.folderCoverTitleId &&
           a.widgetId == b.widgetId &&
           a.widgetType == b.widgetType &&
           a.widgetColumns == b.widgetColumns &&
           a.widgetRows == b.widgetRows &&
           a.widgetAssetRef == b.widgetAssetRef;
}

bool gridModelsRefreshEquivalent(const GridModel& a, const GridModel& b) {
    if (a.count() != b.count())
        return false;
    for (int i = 0; i < a.count(); ++i) {
        if (!appEntriesRefreshEquivalent(a.at(i), b.at(i)))
            return false;
    }
    return true;
}

switchu::icons::FollowPackTintRequest makeFollowPackTintRequest(
    const AppConfig& config, const std::string& packId,
    const ThemeColorSet& colors) {
    const AppConfig::IconPackTint packTint = config.iconPackTintFor(packId);
    switchu::icons::FollowPackTintRequest req;
    req.pack.enabled = packTint.enabled;
    req.pack.flatten = packTint.flatten;
    req.pack.grayscale = packTint.grayscale;
    req.pack.hue = std::clamp(packTint.hue, 0.f, 1.f);
    req.pack.sat = std::clamp(packTint.sat, 0.f, 1.f);
    req.pack.light = std::clamp(packTint.light, 0.f, 1.f);
    req.matchTheme = packTint.matchTheme;
    req.accentH = colors.accentH;
    req.accentS = colors.accentS;
    req.accentL = colors.accentL;
    if (req.accentS < 0.05f && req.accentL < 0.08f
        && (colors.cursorS >= 0.05f || colors.cursorL >= 0.08f)) {
        req.accentH = colors.cursorH;
        req.accentS = std::max(0.f, colors.cursorS);
        req.accentL = std::max(0.f, colors.cursorL);
    }
    const std::string sample =
        switchu::icons::resolveGlyphPath(SD_ASSETS, packId, "album.png");
    if (!sample.empty())
        switchu::icons::probeIconMeanHsl(
            sample, req.packMeanH, req.packMeanS, req.packMeanL);
    return req;
}

} // namespace

// Official user drop folder (not the bundled wiiu sound preset).
static constexpr const char* kUserMusicDir = "sdmc:/switch/SwitchU/music";

void ensureUserMusicDirectory() {
    std::error_code ec;
    std::filesystem::create_directories(kUserMusicDir, ec);
    if (ec)
        DebugLog::log("[audio] create user music dir failed: %s (%s)",
                      kUserMusicDir, ec.message().c_str());
}

// Shared with WiiUMenuAppSettings.cpp (theme Apply music merge). Kept outside
// the anonymous namespace so the Settings TU can link them.
size_t appendMp3TracksFromDir(AudioManager& audio,
                              const std::string& musicDir,
                              const std::string& albumFolder) {
    std::error_code ec;
    if (!std::filesystem::is_directory(musicDir, ec))
        return 0;
    std::vector<std::string> rootTracks;
    ec.clear();
    for (const auto& entry : std::filesystem::directory_iterator(musicDir, ec)) {
        if (ec)
            break;
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc))
            continue;
        const auto name = entry.path().filename().string();
        if (name.empty() || name[0] == '.' || !isMp3Filename(name))
            continue;
        rootTracks.push_back(name);
    }
    sortMusicTrackNames(rootTracks);
    size_t loaded = 0;
    for (const auto& t : rootTracks) {
        if (audio.loadTrack(musicDir + "/" + t, albumFolder, false))
            ++loaded;
    }
    if (loaded > 0)
        audio.refreshShuffleOrder();
    return loaded;
}

// Root .mp3s + album subfolders (folder.jpg / embedded art). Used for the
// active sound-preset library and the user drop folder.
struct MusicLibraryLoadResult {
    size_t tracks = 0;
    size_t albums = 0;
};

MusicLibraryLoadResult loadMusicLibraryFromDir(AudioManager& audio,
                                               const std::string& musicDir) {
    MusicLibraryLoadResult result;
    std::error_code ec;
    if (!std::filesystem::is_directory(musicDir, ec))
        return result;

    std::vector<std::string> rootTracks;
    std::vector<std::string> albumFolders;
    ec.clear();
    for (const auto& entry : std::filesystem::directory_iterator(musicDir, ec)) {
        if (ec)
            break;
        const auto name = entry.path().filename().string();
        if (name.empty() || name[0] == '.')
            continue;
        std::error_code entryEc;
        if (entry.is_directory(entryEc)) {
            albumFolders.push_back(name);
        } else if (entry.is_regular_file(entryEc) && isMp3Filename(name)) {
            rootTracks.push_back(name);
        }
    }
    sortMusicTrackNames(rootTracks);
    std::sort(albumFolders.begin(), albumFolders.end());

    for (const auto& t : rootTracks) {
        if (audio.loadTrack(musicDir + "/" + t, {}, false))
            ++result.tracks;
    }
    for (const auto& folder : albumFolders) {
        const std::string albumDir = musicDir + "/" + folder;
        std::vector<std::string> albumTracks;
        ec.clear();
        for (const auto& entry : std::filesystem::directory_iterator(albumDir, ec)) {
            if (ec)
                break;
            std::error_code entryEc;
            if (!entry.is_regular_file(entryEc))
                continue;
            const auto name = entry.path().filename().string();
            if (isMp3Filename(name))
                albumTracks.push_back(name);
        }
        if (albumTracks.empty())
            continue;
        sortMusicTrackNames(albumTracks);
        auto cover = loadAlbumFolderCover(albumDir);
        if (!cover.empty())
            audio.setFolderCover(folder, std::move(cover));
        size_t albumLoaded = 0;
        for (const auto& t : albumTracks) {
            if (audio.loadTrack(albumDir + "/" + t, folder, false))
                ++albumLoaded;
        }
        if (albumLoaded == 0)
            continue;
        result.tracks += albumLoaded;
        ++result.albums;
        // If no folder.jpg, reuse the first track APIC as the album thumb.
        if (!audio.folderCoverArt(folder)) {
            for (const auto& track : audio.tracks()) {
                if (track.albumFolder == folder && !track.coverArt.empty()) {
                    audio.setFolderCover(folder, track.coverArt);
                    break;
                }
            }
        }
    }
    if (result.tracks > 0)
        audio.refreshShuffleOrder();
    return result;
}

std::string resolveThemeSoundBase(const std::string& installPath) {
    if (installPath.empty())
        return {};

    const std::string directSfx = installPath + "/sfx";
    const std::string directMusic = installPath + "/music";
    const std::string soundsRoot = installPath + "/sounds";

    const bool hasDirect = directoryExists(directSfx) || directoryExists(directMusic);
    if (hasDirect)
        return installPath;
    if (directoryExists(soundsRoot))
        return soundsRoot;
    return {};
}


WiiUMenuApp::WiiUMenuApp() {}
WiiUMenuApp::~WiiUMenuApp() {
    rootBox().clearChildren();
}

void WiiUMenuApp::setTutorialStartupFade(bool enabled) {
    m_tutorialStartupFade = enabled;
}

#ifdef SWITCHU_MENU
void WiiUMenuApp::setStartupStatus(const switchu::smi::SystemStatus& status, bool fastReturn,
                                   bool startLocked, bool startupBoot) {
    m_launcher.setStartupStatus(status.suspended_app_id, status.app_running);
    m_startupFailure = status.last_failure;
    m_parentalLockActive = status.parental_lock != 0;
    // Parental lockout shows Lock even with no suspended title.
    m_startLocked = (startLocked && status.suspended_app_id != 0) || m_parentalLockActive;
    // Wake→Lock must not reuse the HOME leave_frame.bin (stale grid capture).
    // Keep fast-return splash for normal AppletReturn / title resume only.
    m_fastReturnRequested = !m_startLocked
        && (fastReturn || status.suspended_app_id != 0);
    // AppletReturn after Close Software / homebrew Exit has no suspended title.
    // HOME return keeps the game resident; app-exit return contends with FS
    // teardown — use a heavier soft-land so nav stays smooth.
    m_heavyAppExitReturn = m_fastReturnRequested
        && status.suspended_app_id == 0
        && !startupBoot
        && !m_startLocked;
    // Public HTTPS Date once per console boot. HOME restarts after homebrew;
    // the daemon keeps the session flag and the RTC keeps ticking.
    // LockScreen wake often has a dead time:s session — always allow sync even
    // when the daemon already marked web_clock_synced (seed may be TZ-wrong).
    if (m_startLocked) {
        DebugLog::log("[boot] LockScreen wake — allow public clock sync (synced=%u)",
                      static_cast<unsigned>(status.web_clock_synced));
    } else if (status.web_clock_synced || !startupBoot) {
        m_webClockBootSyncStarted = true;
        DebugLog::log("[boot] skip public clock sync (synced=%u startupBoot=%d startLocked=0)",
                      static_cast<unsigned>(status.web_clock_synced),
                      startupBoot ? 1 : 0);
    }
}
#endif

bool WiiUMenuApp::presentInitialFrame(nxui::Renderer& ren) {
#ifdef SWITCHU_MENU
    // Lock launch: solid plate only — no Lock leave splash (clock/hero always
    // drift from any capture). Live Lock paints as soon as init finishes.
    if (m_startLocked) {
        ren.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.04f, 0.06f, 0.09f, 1.f));
        m_leaveSplashDrawn = true;
        m_leaveSplashPhase = LeaveSplashPhase::None;
        m_leaveSplashFade = 0.f;
        DebugLog::log("[leave] LockScreen — solid plate (no lock splash)");
        return true;
    }

    if (!m_fastReturnRequested)
        return false;

    LeaveFrameImage image;
    if (LeaveFrameCache::load(m_leaveSession, image) && image.valid()
        && steamgriddb::artwork::uploadRgbaBc7(
               m_leaveSplashTex, app().gpu(), ren,
               image.rgba.data(), image.width, image.height, "leave")) {
        // Close Software / app-exit AppletReturn: frosted cover only — no 1.02×
        // punch so it feels like the menu never left. Launch / HOME suspend keep zoom.
        const float punch = m_heavyAppExitReturn ? 1.f : 1.02f;
        const float w = 1280.f * punch;
        const float h = 720.f * punch;
        ren.drawTexture(&m_leaveSplashTex,
                        {(1280.f - w) * 0.5f, (720.f - h) * 0.5f, w, h});
        m_leaveSplashDrawn = true;
        m_leaveSplashPhase = LeaveSplashPhase::Hold;
        m_leaveSplashHoldRemaining = leaveSplashHoldDur();
        m_leaveSplashFade = 1.f;
        m_leaveSplashIconWaitSec = 0.f;
        m_leaveSplashPendingSidebarReload = false;
        m_leaveMotionFreezePending = true;
        DebugLog::log("[leave] splash %dx%d page=%d folder=%u focus=%016lX punch=%.2f closeReturn=%d hold=%.2f",
                      image.width, image.height, m_leaveSession.page,
                      m_leaveSession.openFolderId,
                      static_cast<unsigned long>(m_leaveSession.focusTitleId),
                      punch, m_heavyAppExitReturn ? 1 : 0,
                      leaveSplashHoldDur());
        return true;
    }

    // No cached frame — still avoid pure black while onCreate runs.
    ren.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.07f, 0.12f, 0.18f, 1.f));
    m_leaveSplashDrawn = true;
    m_leaveSplashPhase = LeaveSplashPhase::None;
    m_leaveSplashFade = 0.f;
    releaseLeaveSplashGpu("fallback");
    DebugLog::log("[leave] splash fallback solid");
    return true;
#else
    (void)ren;
    return false;
#endif
}

void WiiUMenuApp::scheduleLeaveCapture(std::function<void()> afterCapture,
                                       std::uint64_t previewSuspendedTitleId) {
    // Title launch (not resume): lock green pulse, blue cursor, and session focus to
    // the launching title before this frame renders. Without that, a fast
    // Spharia↔MPO hop can capture the previous tile's focus while the green
    // outline already moved.
    if (previewSuspendedTitleId != 0)
        previewLeaveCaptureTitle(previewSuspendedTitleId);
    else
        m_leaveCaptureFocusTitleId = 0;

    // User/profile/settings overlays animate out. Capturing the next frame
    // immediately would persist the fading overlay instead of the HOME scene.
    if (hasActiveLeaveCaptureOverlay()) {
        m_leaveCaptureDeferred = true;
        if (previewSuspendedTitleId != 0)
            m_leaveCaptureDeferredSuspendedTitleId = previewSuspendedTitleId;
        if (afterCapture) {
            if (m_leaveCaptureDeferredAfter) {
                auto previous = std::move(m_leaveCaptureDeferredAfter);
                m_leaveCaptureDeferredAfter = [previous = std::move(previous),
                                               next = std::move(afterCapture)]() mutable {
                    if (previous) previous();
                    if (next) next();
                };
            } else {
                m_leaveCaptureDeferredAfter = std::move(afterCapture);
            }
        }
        return;
    }

    if (m_leaveCapturePending) {
        if (!afterCapture)
            return;
        if (m_leaveCaptureAfter) {
            auto prev = std::move(m_leaveCaptureAfter);
            m_leaveCaptureAfter = [prev = std::move(prev),
                                   next = std::move(afterCapture)]() mutable {
                if (prev) prev();
                if (next) next();
            };
        } else {
            m_leaveCaptureAfter = std::move(afterCapture);
        }
        return;
    }
    // Release optional SwitchU-MTP before titles/applets/homebrew need USB
    // (Sphaira MTP install, controllers, etc.). Reclaimed on HOME return.
    switchu::usb::mtpStop();
    m_leaveCapturePending = true;
    m_leaveCaptureAfter = std::move(afterCapture);
}

bool WiiUMenuApp::hasActiveLeaveCaptureOverlay() const {
    return (m_userSelect && m_userSelect->isActive())
        || (m_contextMenu && m_contextMenu->isActive())
        || (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        || (m_dialog && m_dialog->isActive())
        || (m_quickSettings && m_quickSettings->isActive())
        || (m_textEntry && m_textEntry->isActive())
        || (m_progressDialog && m_progressDialog->isActive())
        || m_lockViewActive
        || settingsLikeWindowActive();
}

bool WiiUMenuApp::settingsLikeWindowActive() const {
    return (m_settings && m_settings->isActive())
        || (m_themeShop && m_themeShop->isActive())
        || (m_gameOptions && m_gameOptions->isActive())
        || (m_folderOptions && m_folderOptions->isActive())
        || (m_profileCarousel && m_profileCarousel->isActive())
        || (m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        || (m_controllerTest && m_controllerTest->isActive())
        || (m_heroCustomize && m_heroCustomize->isActive())
        || (m_paletteCustomize && m_paletteCustomize->isActive())
        || (m_textEntry && m_textEntry->isActive());
}

const TabbedOverlayScreen* WiiUMenuApp::activeTabbedWindow() const {
    if (m_settings && m_settings->isActive())
        return m_settings.get();
    if (m_themeShop && m_themeShop->isActive())
        return m_themeShop.get();
    if (m_gameOptions && m_gameOptions->isActive())
        return m_gameOptions.get();
    if (m_folderOptions && m_folderOptions->isActive())
        return m_folderOptions.get();
    return nullptr;
}

void WiiUMenuApp::pollDeferredLeaveCapture() {
    if (!m_leaveCaptureDeferred || hasActiveLeaveCaptureOverlay())
        return;

    auto afterCapture = std::move(m_leaveCaptureDeferredAfter);
    const std::uint64_t previewTitleId = m_leaveCaptureDeferredSuspendedTitleId;
    m_leaveCaptureDeferred = false;
    m_leaveCaptureDeferredAfter = {};
    m_leaveCaptureDeferredSuspendedTitleId = 0;
    scheduleLeaveCapture(std::move(afterCapture), previewTitleId);
}

void WiiUMenuApp::setSuspendedIconVisuals(std::uint64_t titleId) {
    const std::uint64_t visualId = cartridgeFocusTitleId(titleId);
    if (m_grid) {
        for (auto& icon : m_grid->allIcons())
            icon->setSuspended(visualId != 0 && icon->titleId() == visualId);
    }
    // Side-rail title pins share the same suspended chrome as HOME tiles.
    AppletButton* railPin = (visualId != 0)
        ? m_sidebar.findButtonForTitle(visualId) : nullptr;
    if (!railPin && titleId != 0 && titleId != visualId)
        railPin = m_sidebar.findButtonForTitle(titleId);
    for (auto* side : {&m_sidebar.leftButtons(), &m_sidebar.rightButtons()}) {
        for (auto& btn : *side) {
            if (btn)
                btn->setSuspended(btn.get() == railPin);
        }
    }
}

void WiiUMenuApp::previewLeaveCaptureTitle(std::uint64_t titleId) {
    m_leaveCaptureFocusTitleId = titleId;
    setSuspendedIconVisuals(titleId);
    if (titleId == 0 || !m_grid)
        return;

    // Only retarget focus when the launching title is already on the current
    // grid (root page or open folder). Never open a folder here — that would
    // fight the splash composition.
    const int idx = findTitleIndex(titleId);
    if (idx < 0 || !m_grid->focusGlobalIndex(idx, /*instant=*/true))
        return;

    if (auto* cur = m_grid->focusManager().current()) {
        focusManager().setFocus(cur);
        // Always Teleport for leave-capture — Translate would bake a mid-journey
        // blue ring into the splash even when Cursor movement is Translate.
        beginForcedCursorTeleport();
        m_leaveCaptureLockCursor = true;
        m_snapHomeFocus = true;
        updateCursor();
    }
}

std::uint64_t WiiUMenuApp::leaveLayoutFingerprint() const {
    // FNV-1a 64 — cheap, order-sensitive. Covers rearrange, sort projection,
    // tile sizes, and open-folder interiors (m_model is what's on screen).
    auto mix = [](std::uint64_t hash, std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
        return hash;
    };

    std::uint64_t hash = 14695981039346656037ull;
    hash = mix(hash, static_cast<std::uint64_t>(m_config.sortMode));
    hash = mix(hash, m_config.sortLargeTiles ? 1ull : 0ull);
    hash = mix(hash, static_cast<std::uint64_t>(m_config.gridColumns));
    hash = mix(hash, static_cast<std::uint64_t>(m_config.gridRows));
    hash = mix(hash, m_config.separatePortraitLayout ? 1ull : 0ull);
    hash = mix(hash, static_cast<std::uint64_t>(m_openFolderId));
    hash = mix(hash, static_cast<std::uint64_t>(m_model.count()));
    for (int i = 0; i < m_model.count(); ++i) {
        const auto& entry = m_model.at(i);
        hash = mix(hash, entry.titleId);
        hash = mix(hash, static_cast<std::uint64_t>(entry.kind));
        hash = mix(hash, static_cast<std::uint64_t>(std::max(1, entry.widgetColumns)));
        hash = mix(hash, static_cast<std::uint64_t>(std::max(1, entry.widgetRows)));
        hash = mix(hash, static_cast<std::uint64_t>(entry.folderId));
    }
    return hash;
}

LeaveFrameSession WiiUMenuApp::captureLeaveSession() const {
    LeaveFrameSession session;
    session.valid = true;
    session.openFolderId = m_openFolderId;
    session.page = m_grid ? m_grid->currentPage() : 0;
    session.focusTitleId = 0;
    session.appLayoutMode = static_cast<std::uint32_t>(m_appLayoutMode);
    session.homeOrientation = static_cast<std::uint32_t>(m_config.homeOrientation);
    session.layoutFingerprint = leaveLayoutFingerprint();

    // Prefer the launching title stamped by scheduleLeaveCapture — focusManager
    // can still briefly report the previous icon after a fast hop.
    if (m_leaveCaptureFocusTitleId != 0) {
        session.focusTitleId = m_leaveCaptureFocusTitleId;
        return session;
    }

    if (auto* cur = focusManager().current()) {
        if (cur->tag() == "glossy_icon")
            session.focusTitleId = static_cast<const GlossyIcon*>(cur)->titleId();
    }
    if (session.focusTitleId == 0 && m_grid) {
        const int idx = m_grid->focusedGlobalIndex();
        const auto& icons = m_grid->allIcons();
        if (idx >= 0 && idx < static_cast<int>(icons.size()) && icons[idx])
            session.focusTitleId = icons[idx]->titleId();
    }
    return session;
}

bool WiiUMenuApp::saveLeaveFrame(nxui::Renderer& ren) {
    std::vector<std::uint8_t> rgba;
    int width = 0;
    int height = 0;
    // Half-res (~640×360): ~4× smaller GPU/disk splash; stretch-draw is fine
    // for the brief leave crossfade (MEMORY_OPTIMIZATION_PLAN).
    if (!ren.downloadFramebufferRgba(rgba, width, height, true)) {
        DebugLog::log("[leave] framebuffer download failed");
        m_leaveCaptureFocusTitleId = 0;
        m_leaveCaptureLockCursor = false;
        endForcedCursorTeleport();
        return false;
    }

    const LeaveFrameSession session = captureLeaveSession();
    m_leaveCaptureFocusTitleId = 0;
    m_leaveCaptureLockCursor = false;
    // Keep forced teleport through leave-splash folder restore; splash handoff
    // clears it when HOME is interactive again.
    if (!leaveSplashActive())
        endForcedCursorTeleport();
    if (!LeaveFrameCache::save(session, rgba.data(), width, height)) {
        DebugLog::log("[leave] cache write failed");
        return false;
    }

    DebugLog::log("[leave] saved %dx%d page=%d folder=%u focus=%016lX",
                  width, height, session.page, session.openFolderId,
                  static_cast<unsigned long>(session.focusTitleId));
    return true;
}

void WiiUMenuApp::onAfterPresent(nxui::Renderer& ren) {
    // Upload layout-prefetch textures after HOME has painted so GPU work
    // doesn't stall the first post-toggle frames.
    if (m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph) {
        m_iconStreamer.pumpShadowPrefetch(app().gpu(), ren);
    }

    if (!m_leaveCapturePending)
        return;

    m_leaveCapturePending = false;
    saveLeaveFrame(ren);
    if (m_leaveCaptureAfter) {
        auto after = std::move(m_leaveCaptureAfter);
        m_leaveCaptureAfter = {};
        after();
    }
}

void WiiUMenuApp::restoreLeaveSession() {
    if (!m_leaveSession.valid || !m_grid)
        return;

    const LeaveFrameSession session = m_leaveSession;
    m_leaveSession.valid = false;

    m_leaveRestoreRailTitleId = 0;
    if (session.openFolderId != 0 && m_folderStore.find(session.openFolderId)) {
        // Do NOT openCapturedFolder here — HUD/header/sidebars/offscreen blur
        // are not built yet. Defer through requestOpenFolder after layers exist
        // so the frosted root capture runs under the leave splash.
        // Do NOT focus the folder tile on root either — that plants the blue
        // ring on the HOME slot and forces a Translate into the open folder.
        m_leaveRestoreFolderId = session.openFolderId;
        m_leaveRestoreFolderFocus = session.focusTitleId;
        beginForcedCursorTeleport();
        DebugLog::log("[leave] deferred folder restore id=%u focus=%016lX",
                      session.openFolderId,
                      static_cast<unsigned long>(session.focusTitleId));
        return;
    }

    if (m_appLayoutMode == AppLayoutMode::Grid && session.page > 0)
        m_grid->setPage(session.page);

    // Ensure single-row is snapped (no leftover boot morph) before focus restore.
    m_grid->setLayoutMode(m_appLayoutMode, false);

    if (session.focusTitleId != 0) {
        const int idx = findTitleIndex(session.focusTitleId);
        const bool instant = m_appLayoutMode == AppLayoutMode::DynamicLine;
        if (idx >= 0 && m_grid->focusGlobalIndex(idx, instant)) {
            if (auto* focused = m_grid->focusManager().current())
                focusManager().setFocus(focused);
        } else if (switchu::siderail::holdsTitle(m_sideRail, session.focusTitleId)) {
            // Pin after sidebars exist. Do not open a folder that also
            // contains this title — the launch came from the rail.
            m_leaveRestoreRailTitleId = session.focusTitleId;
        }
    }

    DebugLog::log("[leave] restored page=%d focus=%016lX layout=%d",
                  session.page, static_cast<unsigned long>(session.focusTitleId),
                  static_cast<int>(m_appLayoutMode));
}

bool WiiUMenuApp::leaveSplashActive() const {
    return m_leaveSplashPhase != LeaveSplashPhase::None;
}

void WiiUMenuApp::setLeaveMotionFrozen(bool frozen) {
    if (m_leaveMotionFrozen == frozen)
        return;
    m_leaveMotionFrozen = frozen;

    if (m_background)
        m_background->setMotionPaused(frozen);
    if (m_cursor)
        m_cursor->setMotionPaused(frozen);
    if (m_grid) {
        for (auto& icon : m_grid->allIcons()) {
            if (icon)
                icon->setMotionPaused(frozen);
        }
    }
}

bool WiiUMenuApp::leaveSplashVisibleIconsReady() const {
    // Fast return skips sidebar/grid uploads until deferred drain under Hold.
    // Don't dissolve until that work finished — empty pages would otherwise
    // look "ready" and reveal blank side-panel glyphs.
    if (m_deferredInitialAssetFrames > 0 || m_leaveSplashPendingSidebarReload)
        return false;

    auto sidebarIconsReady = [](const auto& buttons) {
        for (const auto& btn : buttons) {
            if (!btn || btn->isEmptyHole())
                continue;
            const auto* icon = btn->icon();
            if (!icon || !icon->valid())
                return false;
        }
        return true;
    };
    if (sideRailsShown()
        && (!sidebarIconsReady(m_sidebar.leftButtons())
            || !sidebarIconsReady(m_sidebar.rightButtons())))
        return false;

    if (!m_grid)
        return true;
    int page = 0;
    int pageSize = 1;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        page = std::max(0, m_grid->focusedGlobalIndex());
        pageSize = 1;
    } else {
        page = m_grid->currentPage();
        pageSize = std::max(1, m_grid->iconsPerPage());
    }
    // Only the tiles on screen gate the reveal. Neighbouring pages keep
    // streaming, and folder covers are filled after the handoff.
    const auto& icons = m_grid->allIcons();
    const int total = static_cast<int>(icons.size());
    int begin = page * pageSize;
    int end = std::min(total, begin + pageSize);
    if (pageSize == 1) {
        begin = std::max(0, page - 2);
        end = std::min(total, page + 3);
    }
    for (int i = begin; i < end; ++i) {
        const auto& icon = icons[static_cast<size_t>(i)];
        if (!icon || icon->titleId() == 0)
            continue;
        if (icon->entryKind() == GridEntryKind::Folder) {
            // Folder peeks used to fill only after the splash lifted, so HOME
            // came back with blank folder tiles for a second or more.
            if (!frameTapArtSuppressed() && folderTileNeedsArt(i))
                return false;
            continue;
        }
        if (icon->entryKind() != GridEntryKind::Application)
            continue;
        const std::uint64_t titleId = cartridgeArtworkTitleId(icon->titleId());
        const bool facePending =
            (m_gameArtworkDecode && m_gameArtworkDecode->titleId == titleId)
            || (m_gameArtworkReady && m_gameArtworkReady->titleId == titleId)
            || std::find(m_gameArtworkDecodeQueue.begin(), m_gameArtworkDecodeQueue.end(),
                         titleId) != m_gameArtworkDecodeQueue.end();
        if (facePending)
            return false;
        const bool hasArt =
            (icon->texture() && icon->texture()->valid())
            || (icon->tallGamePoster() && icon->tallGamePoster()->valid())
            || (icon->isGifted() && icon->giftTexture() && icon->giftTexture()->valid())
            || (icon->wideGameHero() && icon->wideGameHero()->valid());
        if (!hasArt)
            return false;
    }
    return true;
}

void WiiUMenuApp::updateLeaveSplashHandoff(float dt) {
    if (m_leaveMotionFreezePending && m_background) {
        setLeaveMotionFrozen(true);
        m_leaveMotionFreezePending = false;
        // Snap the cursor so the live frame under the splash matches focus.
        // Skip when Lock is up — the ring would show through a settled Lock.
        if (m_cursor && focusManager().current() && !m_lockViewActive) {
            m_cursor->moveTo(focusManager().current()->focusRect().expanded(4.f), 0.f);
            m_cursor->setVisible(true);
        }
    }

    // First post-init frames often hitch (100–400ms). Don't let one dt eat the
    // whole hold/fade — that reads as a stepped/choppy splash. Fade uses a
    // tighter cap so HOME punch-dissolve keeps finer alpha steps under hitch.
    const float splashDt = std::min(dt,
        m_leaveSplashPhase == LeaveSplashPhase::Fade ? (1.f / 45.f) : (1.f / 30.f));

    if (m_leaveSplashPhase == LeaveSplashPhase::Hold) {
        m_leaveSplashHoldRemaining -= splashDt;
        if (m_leaveSplashHoldRemaining > 0.f)
            return;
        m_leaveSplashHoldRemaining = 0.f;

        // Fast return (HOME + Close): keep cover up until grid art is ready.
        // Loads run under opaque Hold; Fade stays upload-free + dt-clamped so
        // the dissolve/punch stays smooth.
        if (m_fastReturnRequested && !leaveSplashVisibleIconsReady()) {
            // Decode folder peeks under the opaque hold so the reveal is not
            // a blank Tools tile. Game faces already upload during splash.
            if (m_grid && m_openFolderId == 0
                && m_appLayoutMode == AppLayoutMode::Grid
                && !preferSingleRowPosters()
                && !frameTapArtSuppressed())
                warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
            m_leaveSplashIconWaitSec += splashDt;
            if (m_leaveSplashIconWaitSec < kLeaveSplashIconWaitMaxSec)
                return;
            DebugLog::log("[leave] splash icon wait timeout (%.2fs) — fading anyway",
                          m_leaveSplashIconWaitSec);
        }

        m_leaveSplashPhase = LeaveSplashPhase::Fade;
        DebugLog::log("[leave] splash crossfade begin iconWait=%.2fs ready=%d closeReturn=%d",
                      m_leaveSplashIconWaitSec,
                      leaveSplashVisibleIconsReady() ? 1 : 0,
                      m_heavyAppExitReturn ? 1 : 0);
        return;
    }

    if (m_leaveSplashPhase == LeaveSplashPhase::Fade) {
        m_leaveSplashFade = std::max(0.f, m_leaveSplashFade - splashDt / leaveSplashFadeDur());
        if (m_leaveSplashFade <= 0.f) {
            m_leaveSplashFade = 0.f;
            m_leaveSplashPhase = LeaveSplashPhase::None;
            releaseLeaveSplashGpu("fade-done");
            setLeaveMotionFrozen(false);
            if (m_leaveSplashPendingSidebarReload) {
                m_leaveSplashPendingSidebarReload = false;
                reloadSidebarIcons();
            }
            if (m_lockViewActive || m_startLocked) {
                DebugLog::log("[leave] splash handoff skipped (lock view)");
                return;
            }
            // Leave-restore can open the folder before the grid has its final
            // content rect; re-anchor glass + title once HOME is interactive.
            refreshOpenFolderChrome();
            if (m_grid) {
                m_grid->setLayoutMode(m_appLayoutMode, false);
                // Snap sidebars — gliding on splash handoff reads as a fly-in.
                configureDynamicLineNavigation(false);
            }
            // Splash blocks focusRoot() the whole hold/fade. Re-pin a title
            // when input returns so D-pad isn't stranded on chrome/spatial.
            // A rail pin is already the launch surface — do not fall through
            // to a grid title and then into a containing folder.
            {
                std::uint64_t pin = 0;
                if (!isRailButton(focusManager().current())) {
                    if (auto* cur = focusManager().current();
                        cur && cur->tag() == "glossy_icon")
                        pin = static_cast<GlossyIcon*>(cur)->titleId();
                    if (pin == 0 && m_grid) {
                        const int idx = m_grid->focusedGlobalIndex();
                        if (idx >= 0 && idx < m_model.count())
                            pin = m_model.at(idx).titleId;
                    }
                    ensureHomeTitleFocus(pin);
                }
                if (m_appLayoutMode == AppLayoutMode::DynamicLine && m_grid) {
                    for (auto& icon : m_grid->allIcons()) {
                        if (icon)
                            icon->forceVisible();
                    }
                }
                beginForcedCursorTeleport();
                snapCursorToFocus();
                endForcedCursorTeleport();
                DebugLog::log("[focus] splash handoff pin=%016lX cur=%s gridIdx=%d",
                              static_cast<unsigned long>(pin),
                              focusManager().current()
                                  ? focusManager().current()->tag().c_str()
                                  : "<none>",
                              m_grid ? m_grid->focusedGlobalIndex() : -1);
            }
            // Soft-land then pace the deferred burst: tight streamer → widen →
            // paced hero preload → peeks last (logs showed all three dumping
            // together when the old 2s gate opened).
            paceShelfAfterOverlayClose();
            m_streamerIdleSec = 0.f;
            if (m_armFolderCoverFillAfterSplash) {
                m_armFolderCoverFillAfterSplash = false;
                m_pendingFolderCoverFill = false;
                m_pendingFolderCoverNext = 0;
                m_pendingFolderCoverSkipRadius = -1;
                // Battery Saver / reclaim: skip folder covers. Idle viewer keeps them.
                m_frameTapStatus.probe(0.f, 0.f);
                if (frameTapArtSuppressed()) {
                    clearFolderCoversForFrameTapLight();
                } else {
                    warmFolderCompositesEarly();
                    if (m_grid && m_appLayoutMode == AppLayoutMode::Grid)
                        warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
                }
            }
            // Fast-return buildGrid can arm fill before splash ends. Hold cold
            // peeks off the first interactive frames. FT art-suppressed returns
            // re-arm the same delay when remount-grace restores browse.
            if (m_pendingFolderCoverFill || m_folderCoverFillDelayFrames <= 0) {
                m_pendingFolderCoverFill = false;
                m_folderCoverFillDelayFrames = 12;
            }
            // Splash is gone — stop treating later rebuilds as soft-return.
            m_fastReturnRequested = false;
            const auto handoffArt = std::chrono::steady_clock::now();
            // No-ops / clears heroes while lite (gated inside).
            showFocusedSteamGridDbArtwork();
            DebugLog::log("[leave] splash handoff complete art=%ldms fillDelay=%d softLand=2.00+1.75 pace=%.2f",
                          static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - handoffArt).count()),
                          m_folderCoverFillDelayFrames,
                          m_returnPreloadPaceSec);
        }
    }
}

bool WiiUMenuApp::onCreate() {
    const std::uint64_t initStartTick = armGetSystemTick();
    auto initElapsedMs = [initStartTick]() -> unsigned long {
        return static_cast<unsigned long>(
            armTicksToNs(armGetSystemTick() - initStartTick) / 1'000'000ULL);
    };
    DebugLog::log("[init] onCreate enter");
#ifdef SWITCHU_MENU
    std::future<void> snapshotPrefetch;
    if ((m_fastReturnRequested || m_launcher.suspendedTitleId() != 0) && !m_startLocked)
        snapshotPrefetch = m_threadPool.submit([]() { switchu::return_snapshot::prefetch(); });
#endif
    // FT's NeedHeadroom 2s window starts as soon as 100D is up — handshake
    // here before catalog/streamer fill so cold boot / first HOME can ACK.
    m_frameTapStatus.probe(0.f, 0.f);
    // Arm capture remount here (window already open via __nx_win_init):
    // cold boot → FT not up yet → need remount when viewer connects.
    // HOME return → FT already up → first window already through mitm → skip.
    // (Must NOT decide later in tickFrameTap — by then FT is always up.)
    // Opt-out for keeping art while a viewer streams (see
    // frameTapHeadroomCoveredWithoutReclaim): an empty file restores the reclaim.
    if (FILE* f = std::fopen(kFtViewerReclaimFlag, "rb")) {
        std::fclose(f);
        m_ftViewerReclaimForced = true;
    }
    DebugLog::log("[ft-light] viewer reclaim %s (%s)",
                  m_ftViewerReclaimForced ? "forced" : "only when memory is short",
                  kFtViewerReclaimFlag);
    m_ftCaptureRemountProbed = true;
    m_ftConfigDirPresent = directoryExists("sdmc:/config/switch-frame-tap");
    m_ftCaptureRemountNeeded = !m_frameTapStatus.available();
    DebugLog::log("[ft-light] capture remount %s (FT up at onCreate=%d cfgDir=%d)",
                  m_ftCaptureRemountNeeded ? "armed (boot-before-mitm)" : "not needed",
                  m_frameTapStatus.available() ? 1 : 0,
                  m_ftConfigDirPresent ? 1 : 0);
    {
        if (FILE* f = std::fopen("sdmc:/config/SwitchU/ft_capture_remount.txt", "w")) {
            std::fputs(m_ftCaptureRemountNeeded ? "armed\n" : "skip\n", f);
            std::fclose(f);
        }
    }
    if (m_frameTapStatus.needsHeadroom()) {
        // Shrink unused heap before the cover check. On a heavy-title return
        // free memory can sit just under the viewer margin; returning the
        // unused tail often covers FT without dropping HOME art.
        const bool covered = prepareFrameTapHeadroom(
            m_frameTapStatus.headroomNeedMb());
        if (!covered)
            reclaimForFrameTapLaunch("need-headroom");
        u32 freeKb = 0;
#ifdef NXUI_BACKEND_DEKO3D
        u64 total = 0, used = 0;
        if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            total > used)
            freeKb = static_cast<u32>((total - used) / 1024ull);
#endif
        m_frameTapStatus.ackHeadroom(freeKb);
        m_ftHeadroomHoldActive = true;
        m_ftHeadroomHoldSec = 0.f;
        m_ftRemountBrowseRestored = covered;
        DebugLog::log("[ft-light] early-ACK free=%uKB (pre-fill) heapShrunk=%d",
                      freeKb, switchu::menu::heapShrunkForFrameTap() ? 1 : 0);
    } else if (m_frameTapStatus.viewerConnected()) {
        // FT often asks NeedHeadroom within 2.5s of 100D — shrink before fill
        // so the Applet pool already has donor room when the bit arrives.
        enterFrameTapLightPath("viewer-prefill");
        const std::uint32_t needMb = m_frameTapStatus.headroomNeedMb()
            ? m_frameTapStatus.headroomNeedMb() : 42u;
        const bool covered = prepareFrameTapHeadroom(needMb);
        if (!covered)
            reclaimForFrameTapLaunch("need-headroom");
        m_ftHeadroomHoldActive = true;
        m_ftHeadroomHoldSec = 0.f;
        m_ftRemountBrowseRestored = covered;
        DebugLog::log("[ft-light] viewer-prefill heapShrunk=%d heap=%zuKB",
                      switchu::menu::heapShrunkForFrameTap() ? 1 : 0,
                      switchu::menu::currentHeapSizeBytes() / 1024u);
    }
    m_iconStreamer.setThreadPool(&m_threadPool);
    // Per-title poster query (single-row / legacy). Grid 2x3 uses dedicated
    // game-artwork posters instead of the streamer fit budget.
    m_iconStreamer.setPreferPosterQuery([this](uint64_t titleId) {
        return preferPosterIconData(cartridgeHomeArtworkTitleId(titleId));
    });
    m_config.load();
    if (m_config.migrationSavePending) {
        m_config.migrationSavePending = false;
        if (!m_config.save())
            DebugLog::log("[config] fast-close migration could not be saved");
    }
    persistMissingIconPackHeal();
    m_appLayoutMode = m_config.appLayoutMode;
    m_iconStreamer.setCarouselWarmFloor(m_appLayoutMode == AppLayoutMode::DynamicLine);
    m_iconStreamer.setPageWrap(infiniteScrollActive());
    loadMenuLayout();
    if (!m_folderStore.load())
        DebugLog::log("[folders] store unavailable; continuing with an empty folder list");
    if (!m_giftStore.load())
        DebugLog::log("[gifts] store unavailable; continuing with an empty gift list");
    if (!m_titleNameStore.load())
        DebugLog::log("[title-names] store unavailable; continuing with catalog names");
    if (!m_widgetStore.load())
        DebugLog::log("[widgets] store unavailable; continuing with an empty widget list");
    if (m_widgetStore.recentActivity().titleId != 0) {
        const auto before = m_widgetStore.recentActivity();
        refreshRecentActivityDuration();
        const auto& after = m_widgetStore.recentActivity();
        if (after.recentSeconds != before.recentSeconds
            || after.totalSeconds != before.totalSeconds
            || after.sessionMeasuredAt != before.sessionMeasuredAt) {
            // With no widgets placed, the next launch or widget creation saves this.
            if (!m_widgetStore.all().empty() && !m_widgetStore.save())
                DebugLog::log("[widgets] recent activity duration could not be saved");
        }
    }
    m_appLoader.setPendingTransform([this](std::vector<PendingApp>& apps) {
        applyMenuLayoutToPending(apps);
    });

    nxui::I18n::instance().initialize(std::string(SD_ASSETS) + "/i18n", "en-US");
    applyUiLanguage();
    // Lean boot when a title is suspended — but do NOT re-arm HOME leave-splash
    // restore on LockScreen wake (that forced the grid leave_frame over Lock).
    const bool leanBoot = m_fastReturnRequested || m_launcher.suspendedTitleId() != 0;
    if (!m_startLocked)
        m_fastReturnRequested = leanBoot;
    const bool fastReturn = leanBoot;
    m_fastReturnStartupTick = fastReturn ? initStartTick : 0;
#ifdef SWITCHU_MENU
    if (snapshotPrefetch.valid()) {
        try { snapshotPrefetch.get(); } catch (...) {}
        switchu::return_snapshot::begin();
        m_returnSnapshotSettleSec = 0.2f;
    }
#endif
    // Cold boot used to read every title's .meta + icon (~1.6s for 170 titles)
    // before the first frame. With the Lock view greeting boot the grid is
    // covered for a moment anyway, so stream icons in like the fast-return path
    // does and let the burst warm them under the Lock view. Without Lock (grid
    // visible straight away) keep the old eager prefetch so posters never pop in.
    const bool lazyBootIcons = !fastReturn && m_config.lockScreenEnabled && !m_startLocked;
    m_appLoader.setPrefetchIcons(!fastReturn && !lazyBootIcons);
    m_appLoader.setLeanCatalog(fastReturn);
    if (fastReturn || lazyBootIcons)
        m_iconStreamer.startBurst(1.5f);
    if (lazyBootIcons)
        DebugLog::log("[init] boot icons streamed lazily under Lock view");

    const std::string accessibilityVoice = nxui::I18n::instance().activeLanguageTag();
    const int accessibilityRate = m_config.accessibilitySpeechRate;
    m_accessibility.configure(m_config.accessibilityEnabled, accessibilityVoice);
    m_accessibility.setSpeakHints(m_config.accessibilitySpeakHints);
    m_accessibility.setSpeakContextEveryFocus(m_config.accessibilitySpeakContextEveryFocus);
    m_accessibility.setSpeechRate(m_config.accessibilitySpeechRate);
    if (fastReturn) {
        m_accessibilityFuture = m_threadPool.submit([this, accessibilityVoice, accessibilityRate]() {
            m_accessibility.initializeConfigured(SD_ASSETS, accessibilityVoice,
                                                  accessibilityRate);
        });
        DebugLog::log("[init] accessibility deferred for fast return at %lums",
                      initElapsedMs());
    } else {
        m_accessibilityReady = m_accessibility.initializeConfigured(
            SD_ASSETS, accessibilityVoice, accessibilityRate);
    }

    // Opening the audio session here froze the console when a game was still
    // suspended. Hold it back until the menu has rendered and settled.
    m_audioInitPending = true;
    DebugLog::log("[init] Audio initialisation deferred past the first frames");

    DebugLog::log("[init] Bluetooth audio manager deferred until its Settings tab is opened");
    DebugLog::log("[init] Theme Shop HTTP runtime deferred until first request");

    DebugLog::log("[init] Config loaded (theme=%s, musicVol=%.2f, sfxVol=%.2f)",
                  m_config.themePreset.c_str(), m_config.musicVolume, m_config.sfxVolume);

    m_launcher.init({
        .playSfxModalHide = [this]() { m_audio.playSfx(Sfx::ModalHide); },
        .requestExit = [this]() { app().requestExit(); },
        .beforePowerAction = [this]() { return quiesceWritersForPowerAction(); },
    });


    DebugLog::log("[init] loadResources...");
    loadResources();
    DebugLog::log("[init] loadResources done at %lums", initElapsedMs());
    DebugLog::log("[init] buildGrid...");
    buildGrid();
    DebugLog::log("[init] buildGrid done at %lums", initElapsedMs());

#ifdef SWITCHU_MENU
    // ParentalAuthenticate cancel / soft failures must never alarm on boot.
    if (m_startupFailure.result != 0
        && m_startupFailure.command
            == static_cast<uint32_t>(switchu::smi::SystemMessage::ParentalAuthenticate)) {
        DebugLog::log("[pctl] suppressing ParentalAuthenticate startup failure 0x%X",
                      m_startupFailure.result);
        m_startupFailure = {};
    }
    if (m_startupFailure.result != 0 && m_dialog) {
        auto commandName = [](uint32_t command) -> const char* {
            using Message = switchu::smi::SystemMessage;
            switch (static_cast<Message>(command)) {
                case Message::LaunchAlbum: return "Album";
                case Message::LaunchNativeAlbum: return "Nintendo Album";
                case Message::LaunchMiiEditor: return "MiiEditor";
                case Message::LaunchControllers: return "Controllers";
                case Message::LaunchNetConnect: return "NetConnect";
                case Message::LaunchUserPage: return "UserPage";
                case Message::LaunchControllerRemapping: return "ControllerRemapping";
                case Message::LaunchUserCreator: return "UserCreator";
                case Message::ParentalAuthenticate: return "ParentalAuth";
                default: return "SystemAction";
            }
        };
        char details[240]{};
        std::snprintf(details, sizeof(details),
                      "%s failed.\nCommand: %u ┬╖ Request: %lu\nResult: 0x%X ┬╖ Module: %u ┬╖ Description: %u",
                      commandName(m_startupFailure.command),
                      m_startupFailure.command,
                      static_cast<unsigned long>(m_startupFailure.request_id),
                      m_startupFailure.result,
                      R_MODULE(m_startupFailure.result),
                      R_DESCRIPTION(m_startupFailure.result));
        m_dialog->show(nxui::I18n::instance().tr("error.operation_failed", "Operation failed"),
                       details,
                       {{nxui::I18n::instance().tr("button.ok", "OK"), {}, true}});
        focusManager().setFocus(m_dialog.get());
    }
#endif

#ifdef SWITCHU_DEBUG_UI
    m_debugOverlay = std::make_unique<DebugImGuiOverlay>();
    if (!m_debugOverlay->initialize(app().gpu(), app().renderer())) {
        DebugLog::log("[debug] ImGui overlay init failed");
        m_debugOverlay.reset();
    } else {
        DebugLog::log("[debug] ImGui overlay ready");
    }
#endif

#ifdef SWITCHU_MENU
    m_sysMsg.setCallback([this](SysAction a) { handleSystemAction(a); });
    DebugLog::log("[init] async notifications via AppletStorage only");
    {
        const std::uint64_t readyStartTick = armGetSystemTick();
        switchu::menu::smi_cmd::menuReady();
        DebugLog::log("[init] smi menuReady push=%lums tick_ms=%lu",
                      static_cast<unsigned long>(
                          armTicksToNs(armGetSystemTick() - readyStartTick) / 1'000'000ULL),
                      static_cast<unsigned long>(armTicksToNs(armGetSystemTick()) / 1'000'000ULL));
    }
#endif

    DebugLog::log("[init] DONE total=%lums fastReturn=%d",
                  initElapsedMs(), fastReturn ? 1 : 0);

    // Frame timing in the log: what a stutter cost and which phase it was in.
    app().setFrameStatsSink([](const nxui::FrameStats& s) {
        if (s.slowFrame) {
            DebugLog::log("[perf] slow frame: update=%.1fms render=%.1fms interval=%.1fms",
                          s.maxUpdateMs, s.maxRenderMs, s.maxMs);
            return;
        }
        DebugLog::log("[perf] %u frames in %.1fs (%u idle, %u at 20 Hz): avg=%.1fms max=%.1fms "
                      "missed=%u maxUpdate=%.1fms maxRender=%.1fms",
                      s.frames, s.seconds, s.idleFrames, s.longIdleFrames, s.avgMs, s.maxMs,
                      s.missed, s.maxUpdateMs, s.maxRenderMs);
    });

#ifdef SWITCHU_MENU
    {
        const std::uint64_t lockStartTick = armGetSystemTick();
        switchu::menu::smi_cmd::setLockScreen(m_config.lockScreenEnabled,
                                              m_config.powerButtonAction);
        DebugLog::log("[init] smi setLockScreen push=%lums tick_ms=%lu",
                      static_cast<unsigned long>(
                          armTicksToNs(armGetSystemTick() - lockStartTick) / 1'000'000ULL),
                      static_cast<unsigned long>(armTicksToNs(armGetSystemTick()) / 1'000'000ULL));
    }
    if (m_startLocked) {
        enterLockView(true);
        if (!m_lockViewActive) {
            m_startLocked = false;
            m_launcher.resumeApplication();
        }
    } else if (m_config.lockScreenEnabled && !m_fastReturnRequested) {
        // Cold boot / StartupBoot with Lock enabled: greet at the Lock view.
        enterLockView(true);
    }
#endif
    return true;
}

bool WiiUMenuApp::quiesceWritersForPowerAction() {
    // Power actions do not destroy the activity first, so explicitly wait for
    // every SD writer owned by the menu. Keep the futures valid where normal
    // UI completion code still consumes their results.
    if (m_configSaveFuture.valid()) {
        m_configSaveFuture.wait();
        try { m_configSaveFuture.get(); } catch (...) {}
    }
    if (m_configSaveDeferred) {
        m_configSaveDeferred = false;
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
        m_configSaveFuture.wait();
        try { m_configSaveFuture.get(); } catch (...) {}
    }
    if (m_themeDeleteFuture.valid())
        m_themeDeleteFuture.wait();
    if (m_returnSnapshotSaveFuture.valid())
        m_returnSnapshotSaveFuture.wait();
    if (m_themePackageTransferFuture.valid())
        m_themePackageTransferFuture.wait();
    if (m_softwareDeleteFuture.valid())
        m_softwareDeleteFuture.wait();
    if (m_layoutDirty)
        saveMenuLayout();

    const bool committed = switchu::commitSdCard("power action");
    DebugLog::log("[power] writers quiesced; SD commit=%s",
                  committed ? "ok" : "failed");
    return committed;
}

void WiiUMenuApp::onDestroy() {
    // All background jobs may reference services or members owned by this
    // activity. Drain them while the entire object graph is still alive, and
    // only then shut down HTTP, Bluetooth, accessibility and audio.
    m_iconStreamer.cancelPending();
    if (m_recentWidgetAssetDecode)
        m_recentWidgetAssetDecode->cancelled.store(true);
    if (m_lockArtPrefetch)
        m_lockArtPrefetch->cancelled.store(true);
    if (m_launchExpandPrefetch)
        m_launchExpandPrefetch->cancelled.store(true);
    if (m_gameArtworkDecode)
        m_gameArtworkDecode->cancelled.store(true);
    switchu::return_snapshot::cancelSave();
    m_threadPool.shutdown();
    switchu::return_snapshot::finish();

    if (m_accessibilityFuture.valid()) {
        try {
            m_accessibilityFuture.get();
        } catch (const std::exception& ex) {
            DebugLog::log("[shutdown] accessibility task failed: %s", ex.what());
        } catch (...) {
            DebugLog::log("[shutdown] accessibility task failed: unknown exception");
        }
    }

    if (m_audioFuture.valid()) {
        try {
            m_audioFuture.get();
        } catch (const std::exception& ex) {
            DebugLog::log("[shutdown] audio task failed: %s", ex.what());
        } catch (...) {
            DebugLog::log("[shutdown] audio task failed: unknown exception");
        }
    }
    if (m_themePackageTransferFuture.valid()) {
        try {
            m_themePackageTransferFuture.get();
        } catch (const std::exception& ex) {
            DebugLog::log("[shutdown] theme transfer failed: %s", ex.what());
        } catch (...) {
            DebugLog::log("[shutdown] theme transfer failed: unknown exception");
        }
    }

#ifdef SWITCHU_DEBUG_UI
    if (m_debugOverlay) {
        m_debugOverlay->shutdown(app().gpu());
        m_debugOverlay.reset();
    }
#endif

    stopEditGhost();

    m_steamGridDb.cancelAndWait();
    if (m_steamGridDbBrowseFuture.valid()) m_steamGridDbBrowseFuture.wait();
    if (m_steamGridDbApplyFuture.valid()) m_steamGridDbApplyFuture.wait();
    if (m_steamGridDbPicker) m_steamGridDbPicker->wait();
    themeshop::http::shutdown();

    bluetooth::Finalize();

#ifdef SWITCHU_MENU
    // Clear system-wide TV magnification before yielding qlaunch so a docked
    // underscan / mistaken 720p-island pass cannot survive Disable SwitchU.
    switchu::menu::restoreTvDisplayMagnification();
    switchu::menu::smi_cmd::menuClosing();
#endif
    if (m_layoutDirty)
        saveMenuLayout();
    m_accessibility.shutdown();
    m_audio.shutdown();
}

void WiiUMenuApp::loadResources() {
    DebugLog::log("[init] loadResources: regular font");
    auto& gpu = app().gpu();
    auto& ren = app().renderer();
    const std::string dejavuPath = std::string(SD_ASSETS) + "/fonts/DejaVuSans.ttf";
    // Prefer Nintendo shared fonts so Japanese / Chinese / Korean titles render.
    // DejaVu stays as the last-resort Latin face when pl:u fonts are unavailable.
    if (nxui::shared_fonts::loadUiFont(m_fontNormal, gpu, ren, 24)) {
        m_loadedRegularFontPath = "pl:shared";
        DebugLog::log("[init] loadResources: regular font from shared fonts (%zu faces)",
                      nxui::shared_fonts::faceCount());
    } else if (m_fontNormal.load(gpu, ren, dejavuPath, 24)) {
        m_loadedRegularFontPath = dejavuPath;
        DebugLog::log("[init] loadResources: regular font DejaVu fallback");
    }
    DebugLog::log("[init] loadResources: small font");
    if (nxui::shared_fonts::loadUiFont(m_fontSmall, gpu, ren, 18)) {
        m_loadedSmallFontPath = "pl:shared";
    } else if (m_fontSmall.load(gpu, ren, dejavuPath, 18)) {
        m_loadedSmallFontPath = dejavuPath;
    }
    DebugLog::log("[init] loadResources: icon font");
    m_fontIcons.load(gpu, ren, std::string(SD_ASSETS) + "/fonts/switch_icons.ttf", 24);
    DebugLog::log("[init] loadResources: material icons font");
    m_fontMaterial.load(gpu, ren,
                        std::string(SD_ASSETS) + "/fonts/MaterialIcons-Regular.ttf", 24);

    if (m_fastReturnRequested) {
        m_deferredStaticTextures = true;
        DebugLog::log("[init] loadResources: static textures deferred past first frame");
    } else {
        loadStaticTextures();
    }

    DebugLog::log("[init] loadResources: application catalog");
    m_appLoader.load(m_model, m_iconStreamer);
    DebugLog::log("[init] loadResources: done");
}

void WiiUMenuApp::loadStaticTextures() {
    DebugLog::log("[init] loadResources: static textures");
    auto load = [this](nxui::Texture& tex, const std::string& path, int maxSide = 128) {
        return switchu::icons::loadPlainTexture(tex, app().gpu(), app().renderer(), path, maxSide);
    };
    const std::string base = std::string(SD_ASSETS) + "/icons/default/";
    std::string gameCardPath = base + "gamecard.png";
    // On HOME return the theme has already loaded this texture.
    if (!(switchu::return_snapshot::active() && m_gameCardTex.valid())
        && load(m_gameCardTex, gameCardPath))
        m_loadedGameCardPath = gameCardPath;

    load(m_arrowTexLeft, base + "page_arrow_left.png");
    load(m_arrowTexRight, base + "page_arrow_right.png");
    reloadGiftTexture();
    load(m_batteryConsoleTex, base + "widget_battery_switch.png", 256);
    load(m_batteryJoyconLeftTex, base + "widget_battery_joycon_left.png", 256);
    load(m_batteryJoyconRightTex, base + "widget_battery_joycon_right.png", 256);
    load(m_batteryProTex, base + "widget_battery_pro.png", 256);
}

void WiiUMenuApp::loadProfiles(bool loadImmediately) {
    m_profiles.clear();
    m_profilesComplete = false;
    m_pendingProfileUids.clear();
    m_pendingProfileIndex = 0;
    if (!loadImmediately && m_fastReturnRequested) {
        auto state = std::make_shared<DeferredProfileList>();
        m_deferredProfileList = state;
        m_deferredProfileListFuture = m_threadPool.submit([state]() {
            AccountUid uids[8] = {};
            s32 count = 0;
            state->result = accountListAllUsers(uids, 8, &count);
            if (R_SUCCEEDED(state->result) && count > 0)
                state->uids.assign(uids, uids + count);
        });
        DebugLog::log("[profiles] account enumeration deferred off fast-return path");
        return;
    }

    AccountUid uids[8] = {};
    s32 count = 0;
    Result rc = accountListAllUsers(uids, 8, &count);
    DebugLog::log("[profiles] accountListAllUsers rc=0x%X count=%d", rc, count);
    if (R_SUCCEEDED(rc) && count > 0)
        m_pendingProfileUids.assign(uids, uids + count);

    if (loadImmediately) {
        while (m_pendingProfileIndex < m_pendingProfileUids.size())
            loadNextProfile();
        finishProfileLoading();
    } else if (!m_pendingProfileUids.empty()) {
        m_deferredProfileFrames = 1;
        DebugLog::log("[profiles] %d avatars deferred until after first frame", count);
    } else {
        finishProfileLoading();
    }
}

void WiiUMenuApp::finishProfileLoading() {
    m_profilesComplete = true;
    refreshProfileLockButton();
    DebugLog::log("[profiles] loaded count=%d", static_cast<int>(m_profiles.size()));
}

void WiiUMenuApp::refreshProfileLockButton() {
    std::optional<AccountUid> locked;
    AccountUid lockedUid{};
    if (m_config.defaultProfileEnabled &&
        hexToAccountUid(m_config.defaultProfileUid, lockedUid))
        locked = lockedUid;

    if (m_profileLock) {
        const HomeProfile* match = nullptr;
        if (locked) {
            for (const auto& profile : m_profiles) {
                if (profile.uid.uid[0] == locked->uid[0] &&
                    profile.uid.uid[1] == locked->uid[1]) {
                    match = &profile;
                    break;
                }
            }
        }
        // A locked profile that was deleted from System Settings falls back
        // to the "ask" state without rewriting the user's config.
        if (match)
            m_profileLock->setLockedProfile(match->avatar, match->nickname);
        else
            m_profileLock->clearLockedProfile();
    }

    if (m_profileCarousel) {
        m_profileCarousel->setProfiles(m_profiles,
                                       m_profilesComplete && m_profiles.size() < 8);
        m_profileCarousel->setLockedUid(locked);
    }
}

void WiiUMenuApp::setLockedProfile(std::optional<AccountUid> uid) {
    m_config.defaultProfileEnabled = uid.has_value();
    m_config.defaultProfileUid = uid ? accountUidToHex(*uid) : std::string();
    m_config.save();
    refreshProfileLockButton();
    DebugLog::log("[profiles] launch profile %s", uid ? "locked" : "cleared");
}

void WiiUMenuApp::placeLayoutFlipButton() {
    if (!m_layoutFlip || !m_clock)
        return;
    constexpr float kSize = 52.f;
    constexpr float kGap = 12.f;
    const nxui::Rect clock = m_clock->rect();
    // Change View stays to the right of the clock.
    const float x = clock.x + clock.width + kGap;
    const float y = clock.y + (clock.height - kSize) * 0.5f;
    m_layoutFlip->setRect({x, y, kSize, kSize});
    // Visible on HOME and inside folders (touch + controller Change View).
    m_layoutFlip->setVisible(m_topHud && m_topHud->isVisible());
    placeOrientationButton();
}

void WiiUMenuApp::placeOrientationButton() {
    if (!m_orientationBtn || !m_clock)
        return;
    constexpr float kSize = 52.f;
    constexpr float kGap = 12.f;
    const nxui::Rect clock = m_clock->rect();
    // Left of the clock (portrait + landscape); UP from tiles prefers this.
    const float y = clock.y + (clock.height - kSize) * 0.5f;
    m_orientationBtn->setRect({clock.x - kGap - kSize, y, kSize, kSize});
    const bool show = m_config.homeOrientationButton
        && m_topHud && m_topHud->isVisible()
        && m_layoutFlip && m_layoutFlip->isVisible();
    m_orientationBtn->setVisible(show);
    if (show)
        syncOrientationButtonState();
}

void WiiUMenuApp::placeTitlePill() {
    if (!m_titlePill)
        return;
    const float canvasW = m_homeLayout.logicalW();
    m_titlePill->setCanvasWidth(canvasW);
    // Landscape keeps classic y=630 (~55px above page dots at 685).
    // Portrait: above the page-dot pill, clear of a 3-tall left/right legend.
    const float y = m_homeLayout.isPortrait()
        ? (m_homeLayout.pageIndicator().y - HomeLayoutMetrics::kPortraitTitleAboveDots)
        : 630.f;
    m_titlePill->setPosition(m_titlePill->rect().x, y);
    m_titlePill->relayoutForCanvas();
}

void WiiUMenuApp::applyHomeOrientationState(bool saveConfig) {
    m_config.homeOrientationCycle = sanitizeHomeOrientationCycle(
        m_config.homeOrientationCycle,
        m_config.homeOrientation,
        m_config.homeOrientationButton);

    // Remember focus before the logical canvas remaps. Off-page icons keep a
    // stale landscape rect after 6×N → 3×5 (etc.), and the blue ring would sit
    // on that ghost under the new portrait projector.
    nxui::Widget* prevFocus = focusManager().current();
    int preserveGridIdx = -1;
    std::uint64_t preserveTitleId = 0;
    if (m_grid && prevFocus && prevFocus->tag() == "glossy_icon") {
        preserveTitleId = static_cast<GlossyIcon*>(prevFocus)->titleId();
        const auto& icons = m_grid->allIcons();
        for (int i = 0; i < static_cast<int>(icons.size()); ++i) {
            if (icons[static_cast<std::size_t>(i)].get() == prevFocus) {
                preserveGridIdx = i;
                break;
            }
        }
    }

    switchu::menu::applyHomeOrientation(m_config.homeOrientation);
    app().input().setDisplayOrientation(
        static_cast<nxui::DisplayOrientation>(m_config.homeOrientation));
    reflowHomeShell();
    syncOrientationButtonState();
    placeOrientationButton();
    placeTitlePill();
    wireProfileLockNavigation();

    // Open folders use a different grid (and glass panel) per orientation —
    // rebuild the model + chrome so portrait transpose / landscape N×M don't stick.
    // HOME must rebuild too: tile spans demote to the active grid (transpose +
    // fit), and reconfigureLayout alone keeps stale widgetColumns from the
    // previous orientation (overlaps / off-screen large tiles).
    if (m_openFolderId != 0 && m_grid) {
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), preserveTitleId,
                          false, {}, true);
        refreshOpenFolderChrome();
        configureDynamicLineNavigation();
        syncPageIndicator();
    } else if (m_openFolderId == 0 && m_grid && !m_allApps.empty()) {
        reflowHomeGrid();
        configureDynamicLineNavigation();
        syncPageIndicator();
        if (preserveTitleId != 0) {
            if (focusTitle(preserveTitleId)) {
                if (auto* cur = m_grid->focusManager().current())
                    focusManager().setFocus(cur);
            } else if (preserveGridIdx >= 0 &&
                       m_grid->focusGlobalIndex(preserveGridIdx, true)) {
                if (auto* cur = m_grid->focusManager().current())
                    focusManager().setFocus(cur);
            } else {
                focusHomeGridFallback();
            }
        } else if (preserveGridIdx >= 0 &&
                   m_grid->focusGlobalIndex(preserveGridIdx, true)) {
            if (auto* cur = m_grid->focusManager().current())
                focusManager().setFocus(cur);
        }
    }

    // Chrome controls first: grid reflow above often parks focus on the
    // title/first tile, which is disorienting after an orientation flip.
    wireOrientationButtonNavigation();
    if (prevFocus && m_orientationBtn && prevFocus == m_orientationBtn.get()
        && m_orientationBtn->isVisible()) {
        focusManager().setFocus(m_orientationBtn.get());
    } else if (prevFocus && m_layoutFlip && prevFocus == m_layoutFlip.get()
               && m_layoutFlip->isVisible()) {
        focusManager().setFocus(m_layoutFlip.get());
    } else if (prevFocus && m_profileLock && prevFocus == m_profileLock.get()) {
        focusManager().setFocus(m_profileLock.get());
    } else if (prevFocus && m_battery && prevFocus == m_battery.get()
               && m_battery->isVisible()) {
        focusManager().setFocus(m_battery.get());
    } else if (preserveTitleId == 0 && preserveGridIdx < 0
               && prevFocus && prevFocus->isFocusable() && prevFocus->isVisible()) {
        focusManager().setFocus(prevFocus);
    }

    // Reflow flips portraitBackdrop; prefer a warm opposite-orientation crop
    // (no forced reload — that would discard the prefetch). Miss path still
    // reloads because setPortraitBackdrop cleared m_requestedTitleId.
    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
        m_backdropSyncValid = false;
        showFocusedSteamGridDbArtwork(false);
    }

    // Tile rects moved with the projection — snap the blue ring (no ease from
    // the pre-rotate ghost position).
    m_snapHomeFocus = true;
    m_forceCursorTeleport = true;
    updateCursor();
    m_forceCursorTeleport = false;
    if (saveConfig)
        m_config.save();
}

int WiiUMenuApp::activeGridColumns() const {
    return m_homeLayout.gridColumns(m_config.gridColumns, m_config.gridRows);
}

int WiiUMenuApp::activeGridRows() const {
    return m_homeLayout.gridRows(m_config.gridColumns, m_config.gridRows);
}

int WiiUMenuApp::landscapeGridColumns() const {
    return std::clamp(m_config.gridColumns, 1, 8);
}

int WiiUMenuApp::landscapeGridRows() const {
    return std::clamp(m_config.gridRows, 1, 5);
}

bool WiiUMenuApp::portraitLayoutDerived() const {
    return m_homeLayout.isPortrait() && !m_config.separatePortraitLayout;
}

const std::vector<std::uint64_t>& WiiUMenuApp::viewLayoutSlots() const {
    if (!m_homeLayout.isPortrait())
        return m_layoutSlots;
    if (m_config.separatePortraitLayout && !m_portraitLayoutSlots.empty())
        return m_portraitLayoutSlots;
    return m_derivedPortraitSlots;
}

std::vector<std::uint64_t>& WiiUMenuApp::mutableLayoutSlots() {
    if (m_homeLayout.isPortrait()) {
        if (m_config.separatePortraitLayout) {
            ensurePortraitLayoutEditable();
            return m_portraitLayoutSlots;
        }
        // Linked portrait is a projection of landscape. Edits land on the
        // derived view, then projectLinkedPortraitLayout writes the order back.
        // Separate Portrait Layout stays opt-in.
        if (m_derivedPortraitSlots.empty())
            refreshDerivedPortraitLayout();
        m_linkedPortraitLayoutDirty = true;
        return m_derivedPortraitSlots;
    }
    return m_layoutSlots;
}

void WiiUMenuApp::refreshDerivedPortraitLayout(bool forceRebuildFromLandscape) {
    if (portraitLayoutDerived()) {
        // Linked portrait: the derived grid is what the user edits; repacking
        // from landscape reshuffles multi-span shelves and evicts tiles.
        if (!forceRebuildFromLandscape && !m_derivedPortraitSlots.empty())
            return;
    }
    m_derivedPortraitSlots = packDenseLayout(
        m_layoutSlots,
        landscapeGridColumns(), landscapeGridRows(),
        activeGridColumns(), activeGridRows());
}

void WiiUMenuApp::ensurePortraitLayoutEditable() {
    if (!m_homeLayout.isPortrait() || !m_config.separatePortraitLayout)
        return;
    if (m_portraitLayoutSlots.empty()) {
        if (m_derivedPortraitSlots.empty())
            refreshDerivedPortraitLayout();
        m_portraitLayoutSlots = m_derivedPortraitSlots;
        m_layoutDirty = true;
    }
}

void WiiUMenuApp::projectLinkedPortraitLayout(bool force) {
    if (!portraitLayoutDerived())
        return;
    if (!force && !m_linkedPortraitLayoutDirty)
        return;
    m_linkedPortraitLayoutDirty = false;

    const int portCols = activeGridColumns();
    const int portRows = activeGridRows();
    const int portPerPage = std::max(1, portCols * portRows);
    const int landCols = landscapeGridColumns();
    const int landRows = landscapeGridRows();
    const int landPerPage = std::max(1, landCols * landRows);

    struct PortItem {
        int portAnchor = -1;
        std::uint64_t titleId = 0;
    };
    std::vector<PortItem> items;
    std::unordered_set<std::uint64_t> seen;
    for (int index = 0; index < static_cast<int>(m_derivedPortraitSlots.size()); ++index) {
        const std::uint64_t id =
            m_derivedPortraitSlots[static_cast<std::size_t>(index)];
        if (id == 0 || !seen.insert(id).second)
            continue;
        items.push_back({index, id});
    }
    std::sort(items.begin(), items.end(),
              [](const PortItem& a, const PortItem& b) {
                  return a.portAnchor < b.portAnchor;
              });
    if (items.empty())
        return;

    std::vector<std::uint64_t> land = m_layoutSlots;
    const int minLand =
        std::max(landPerPage * kMinHomePages, static_cast<int>(land.size()));
    const int roundedLand =
        ((std::max(minLand, static_cast<int>(land.size())) + landPerPage - 1)
         / landPerPage) * landPerPage;
    if (static_cast<int>(land.size()) < roundedLand)
        land.resize(static_cast<std::size_t>(roundedLand), 0);

    auto spanForLand = [&](std::uint64_t titleId) -> switchu::widgets::WidgetSize {
        if (titleId == 0)
            return {1, 1};
        const std::uint32_t widgetId =
            switchu::widgets::widgetIdFromTitleId(titleId);
        if (const auto* widget =
                widgetId != 0 ? m_widgetStore.find(widgetId) : nullptr)
            return switchu::widgets::demoteWidgetTileToFit(
                widget->type, widget->size, AppLayoutMode::Grid, landCols,
                landRows);
        return switchu::widgets::demoteGameTileToFit(
            gameGridSize(titleId, AppLayoutMode::Grid), landCols, landRows);
    };

    auto landSpanAnchorFor = [&](int cell) -> int {
        if (cell < 0 || cell >= static_cast<int>(land.size()))
            return -1;
        const int pageStart = (cell / landPerPage) * landPerPage;
        for (int anchor = pageStart; anchor <= cell; ++anchor) {
            const std::uint64_t value = land[static_cast<std::size_t>(anchor)];
            if (value == 0)
                continue;
            const auto span = spanForLand(value);
            const int anchorLocal = anchor % landPerPage;
            if (anchorLocal % landCols + span.columns > landCols ||
                anchorLocal / landCols + span.rows > landRows)
                continue;
            for (int dy = 0; dy < span.rows; ++dy)
                for (int dx = 0; dx < span.columns; ++dx)
                    if (anchor + dy * landCols + dx == cell)
                        return anchor;
        }
        return -1;
    };

    auto landFitsAt = [&](int anchor, switchu::widgets::WidgetSize size) {
        if (anchor < 0 || anchor >= static_cast<int>(land.size()))
            return false;
        const int local = anchor % landPerPage;
        size.columns = std::max(1, size.columns);
        size.rows = std::max(1, size.rows);
        if (local % landCols + size.columns > landCols ||
            local / landCols + size.rows > landRows)
            return false;
        for (int dy = 0; dy < size.rows; ++dy) {
            for (int dx = 0; dx < size.columns; ++dx) {
                const int cell = anchor + dy * landCols + dx;
                if (cell >= static_cast<int>(land.size()))
                    return false;
                if (landSpanAnchorFor(cell) >= 0)
                    return false;
            }
        }
        return true;
    };

    auto clearTitle = [&](std::uint64_t titleId) {
        for (auto& slot : land) {
            if (slot == titleId)
                slot = 0;
        }
    };

    auto firstFitOnPage = [&](int page, switchu::widgets::WidgetSize size) {
        const int pageStart = page * landPerPage;
        const int pageEnd = std::min(pageStart + landPerPage,
                                     static_cast<int>(land.size()));
        for (int anchor = pageStart; anchor < pageEnd; ++anchor) {
            if (landFitsAt(anchor, size))
                return anchor;
        }
        return -1;
    };

    for (const auto& item : items)
        clearTitle(item.titleId);

    for (const auto& item : items) {
        switchu::widgets::WidgetSize size = spanForLand(item.titleId);

        const int portPage = item.portAnchor / portPerPage;
        const int portLocal = item.portAnchor % portPerPage;
        const int portCol = portLocal % portCols;
        const int portRow = portLocal / portCols;
        const int preferCol =
            std::clamp(portCol, 0, std::max(0, landCols - size.columns));
        const int preferRow =
            std::clamp(portRow, 0, std::max(0, landRows - size.rows));
        const int preferAnchor =
            portPage * landPerPage + preferRow * landCols + preferCol;

        int placeAt = -1;
        if (preferAnchor >= 0
            && preferAnchor < static_cast<int>(land.size())
            && landFitsAt(preferAnchor, size))
            placeAt = preferAnchor;
        else
            placeAt = firstFitOnPage(portPage, size);

        while (placeAt < 0) {
            const std::size_t oldSize = land.size();
            land.resize(oldSize + static_cast<std::size_t>(landPerPage), 0);
            placeAt = firstFitOnPage(static_cast<int>(oldSize / landPerPage), size);
        }

        if (placeAt >= 0)
            land[static_cast<std::size_t>(placeAt)] = item.titleId;
    }

    m_layoutSlots = std::move(land);
    m_layoutDirty = true;
}

bool WiiUMenuApp::isTitleOnLandscapeHome(std::uint64_t titleId) const {
    return m_folderStore.isOnHome(
        titleId, switchu::folders::FolderStore::HomeSurface::Landscape);
}

bool WiiUMenuApp::isTitleOnPortraitHome(std::uint64_t titleId) const {
    if (!m_config.separatePortraitLayout)
        return isTitleOnLandscapeHome(titleId);
    return m_folderStore.isOnHome(
        titleId, switchu::folders::FolderStore::HomeSurface::Portrait);
}

bool WiiUMenuApp::isTitleOnActiveHome(std::uint64_t titleId) const {
    return m_homeLayout.isPortrait()
        ? isTitleOnPortraitHome(titleId)
        : isTitleOnLandscapeHome(titleId);
}

bool WiiUMenuApp::ensureAllTitlesHaveMembership() {
    std::vector<std::uint64_t> ids;
    ids.reserve(m_allApps.size());
    for (const auto& app : m_allApps) {
        if (app.titleId == 0 || !app.isApplication())
            continue;
        if (hidesClassicGameCard(app))
            continue;
        ids.push_back(app.titleId);
    }
    if (unifiedCartridgeEnabled())
        ids.push_back(kCartridgeSlotTitleId);
    if (m_folderStore.ensureAllMinimumMemberships(ids, m_config.separatePortraitLayout))
        m_folderStore.save();
    return true;
}

void WiiUMenuApp::setSeparatePortraitLayout(bool enabled) {
    if (m_config.separatePortraitLayout == enabled)
        return;
    m_config.separatePortraitLayout = enabled;
    m_config.save();
    if (enabled) {
        if (m_portraitLayoutSlots.empty()) {
            m_folderStore.seedPortraitOverridesFromLandscape();
            m_folderStore.save();
            refreshDerivedPortraitLayout();
            m_portraitLayoutSlots = m_derivedPortraitSlots;
            m_layoutDirty = true;
            saveMenuLayout();
        }
    } else {
        // Any title whose only membership was Portrait Home must not vanish
        // when Portrait falls back to Landscape.
        ensureAllTitlesHaveMembership();
        if (m_homeLayout.isPortrait()) {
            // Fall back to landscape-derived projection; keep portraitSlots stored
            // so re-enabling restores the user's portrait arrangement.
            refreshDerivedPortraitLayout(true);
        }
    }
    if (m_settings) {
        m_settings->setHomeOrientationState(m_config.homeOrientation,
                                            m_config.homeOrientationButton,
                                            m_config.homeOrientationCycle,
                                            m_config.separatePortraitLayout);
    }
    if (m_openFolderId == 0 && m_grid && !m_allApps.empty())
        reflowHomeGrid();
    else if (m_grid)
        reflowHomeShell();
}

std::vector<std::uint64_t> WiiUMenuApp::packDenseLayout(
    const std::vector<std::uint64_t>& source,
    int sourceCols, int sourceRows,
    int destCols, int destRows) const {
    sourceCols = std::max(1, sourceCols);
    sourceRows = std::max(1, sourceRows);
    destCols = std::max(1, destCols);
    destRows = std::max(1, destRows);
    const int srcPerPage = std::max(1, sourceCols * sourceRows);
    const int dstPerPage = std::max(1, destCols * destRows);

    auto spanOf = [&](std::uint64_t id) -> std::pair<int, int> {
        if (const auto* widget = m_widgetStore.find(
                switchu::widgets::widgetIdFromTitleId(id))) {
            const auto size = switchu::widgets::demoteWidgetTileToFit(
                widget->type, widget->size, AppLayoutMode::Grid,
                destCols, destRows);
            return {std::max(1, size.columns), std::max(1, size.rows)};
        }
        const auto size = switchu::widgets::demoteGameTileToFit(
            gameGridSize(id, AppLayoutMode::Grid), destCols, destRows);
        return {std::max(1, size.columns), std::max(1, size.rows)};
    };

    // Pack landscape page → portrait page (same index when it fits). Within a
    // page, first-fit only accepts cells where the demoted footprint fits —
    // never park a 2×3 on column 2 of a 3-wide grid (that forced 1×1 demotion).
    std::vector<std::uint64_t> out;
    std::vector<bool> reserved;
    auto ensurePages = [&](int pageCount) {
        const std::size_t need =
            static_cast<std::size_t>(std::max(1, pageCount) * dstPerPage);
        if (out.size() < need) {
            out.resize(need, 0);
            reserved.resize(need, false);
        }
    };
    auto fitsAt = [&](int index, int spanColumns, int spanRows) {
        if (index < 0 || index >= static_cast<int>(out.size()))
            return false;
        const int local = index % dstPerPage;
        const int column = local % destCols;
        const int row = local / destCols;
        if (column + spanColumns > destCols || row + spanRows > destRows)
            return false;
        for (int dy = 0; dy < spanRows; ++dy) {
            for (int dx = 0; dx < spanColumns; ++dx) {
                const int cell = index + dy * destCols + dx;
                if (cell >= static_cast<int>(out.size()) ||
                    out[static_cast<std::size_t>(cell)] != 0 ||
                    reserved[static_cast<std::size_t>(cell)])
                    return false;
            }
        }
        return true;
    };
    auto occupy = [&](int index, int spanColumns, int spanRows, std::uint64_t id) {
        out[static_cast<std::size_t>(index)] = id;
        for (int dy = 0; dy < spanRows; ++dy)
            for (int dx = 0; dx < spanColumns; ++dx)
                reserved[static_cast<std::size_t>(index + dy * destCols + dx)] =
                    true;
    };

    const int srcPages = std::max(1,
        (static_cast<int>(source.size()) + srcPerPage - 1) / srcPerPage);
    std::unordered_set<std::uint64_t> seen;
    seen.reserve(source.size());
    int spillPage = 0;

    for (int srcPage = 0; srcPage < srcPages; ++srcPage) {
        std::vector<std::uint64_t> pageItems;
        const int srcBegin = srcPage * srcPerPage;
        const int srcEnd = std::min(srcBegin + srcPerPage,
                                    static_cast<int>(source.size()));
        for (int i = srcBegin; i < srcEnd; ++i) {
            const std::uint64_t tid = source[static_cast<std::size_t>(i)];
            if (tid == 0 || !seen.insert(tid).second)
                continue;
            pageItems.push_back(tid);
        }
        std::sort(pageItems.begin(), pageItems.end(),
            [&source, srcBegin, srcEnd](std::uint64_t a, std::uint64_t b) {
                auto anchorOnPage = [&](std::uint64_t id) {
                    for (int j = srcBegin; j < srcEnd; ++j) {
                        if (source[static_cast<std::size_t>(j)] == id)
                            return j;
                    }
                    return srcEnd;
                };
                return anchorOnPage(a) < anchorOnPage(b);
            });
        if (pageItems.empty()) {
            // Keep page alignment so later landscape pages stay put.
            spillPage = std::max(spillPage, srcPage + 1);
            ensurePages(spillPage);
            continue;
        }

        // Prefer the matching portrait page index; never go backwards so prior
        // landscape pages keep their room (trailing empties OK, no reshuffle).
        int destPage = std::max(spillPage, srcPage);
        for (const std::uint64_t id : pageItems) {
            const auto [spanColumns, spanRows] = spanOf(id);
            bool placed = false;
            for (int page = destPage; !placed; ++page) {
                ensurePages(page + 1);
                const int pageStart = page * dstPerPage;
                for (int local = 0; local < dstPerPage; ++local) {
                    const int index = pageStart + local;
                    if (!fitsAt(index, spanColumns, spanRows))
                        continue;
                    occupy(index, spanColumns, spanRows, id);
                    destPage = page;
                    placed = true;
                    break;
                }
            }
        }
        spillPage = destPage;
        // Next landscape page prefers its own index when there's room.
        if (srcPage + 1 > spillPage)
            spillPage = srcPage + 1;
    }

    const int minSlots = std::max(dstPerPage * kMinHomePages,
                                  static_cast<int>(out.size()));
    const int rounded = ((minSlots + dstPerPage - 1) / dstPerPage) * dstPerPage;
    if (static_cast<int>(out.size()) < rounded) {
        out.resize(static_cast<std::size_t>(rounded), 0);
        reserved.resize(out.size(), false);
    }
    return out;
}

nxui::Rect WiiUMenuApp::homeGridRect() const {
    if (!m_homeLayout.isPortrait()) {
        if (m_openFolderId != 0)
            return kFolderGridRect;
        return {kGridRectX, kGridRectY, kGridRectW, kGridRectH};
    }
    const bool singleRowStrip = m_appLayoutMode == AppLayoutMode::DynamicLine
        && m_openFolderId == 0;
    return m_homeLayout.gridBand(m_openFolderId != 0, singleRowStrip);
}

void WiiUMenuApp::reflowHomeShell() {
    m_homeLayout.orientation = m_config.homeOrientation;
    const bool portrait = m_homeLayout.isPortrait();
    const float lw = m_homeLayout.logicalW();
    const float lh = m_homeLayout.logicalH();
    const auto orient =
        static_cast<nxui::DisplayOrientation>(m_config.homeOrientation);

    // Portrait: logical 720x1280 + Renderer projection (nwindow identity).
    // Landscape/180: classic 1280x720 + nwindow for 180 only.
    if (portrait) {
        app().renderer().setLayoutOrientation(orient, lw, lh);
        app().input().setLogicalLayoutSize(lw, lh);
    } else {
        app().renderer().setLayoutOrientation(
            nxui::DisplayOrientation::Landscape0, 0.f, 0.f);
        app().input().setLogicalLayoutSize(1280.f, 720.f);
    }

    if (!portrait) {
        if (m_bgLayer)
            m_bgLayer->setRect({0.f, 0.f, 1280.f, 720.f});
        if (m_contentLayer)
            m_contentLayer->setRect({0.f, 0.f, 1280.f, 720.f});
        if (m_overlayLayer)
            m_overlayLayer->setRect({0.f, 0.f, 1280.f, 720.f});
        if (m_folderBackdrop)
            m_folderBackdrop->setRect({0.f, 0.f, 1280.f, 720.f});
        if (m_folderZoom)
            m_folderZoom->setRect({0.f, 0.f, 1280.f, 720.f});
        if (m_background) {
            m_background->setRect({0.f, 0.f, 1280.f, 720.f});
            auto cfg = m_background->config();
            cfg.imageCover = m_effectivePreset.background.imageCover;
            cfg.imageFocusX = m_effectivePreset.background.imageFocusX;
            cfg.imageFocusY = m_effectivePreset.background.imageFocusY;
            m_background->setConfig(cfg);
        }
        if (m_steamGridDbBackdrop) {
            m_steamGridDbBackdrop->setRect({0.f, 0.f, 1280.f, 720.f});
            applySteamGridDbHeroPresentation();
        }
        if (m_topHud) {
            m_topHud->setRect({0.f, 0.f, 1280.f, 90.f});
            m_topHud->layout();
        }
        if (m_pageIndicator)
            m_pageIndicator->placeOnCanvas(1280.f, 685.f);
        m_sidebar.setCanvasSize(1280.f, 720.f);
    } else {
        if (m_bgLayer)
            m_bgLayer->setRect({0.f, 0.f, lw, lh});
        if (m_contentLayer)
            m_contentLayer->setRect({0.f, 0.f, lw, lh});
        if (m_overlayLayer)
            m_overlayLayer->setRect({0.f, 0.f, lw, lh});
        if (m_folderBackdrop)
            m_folderBackdrop->setRect({0.f, 0.f, lw, lh});
        if (m_folderZoom)
            m_folderZoom->setRect({0.f, 0.f, lw, lh});
        if (m_background) {
            m_background->setRect(m_homeLayout.contentCanvas());
            auto cfg = m_background->config();
            // Cover the tall canvas (no letterbox bars); landscape restores preset.
            cfg.imageCover = true;
            m_background->setConfig(cfg);
        }
        // Heroes use the same full logical canvas + cover fill as wallpaper.
        if (m_steamGridDbBackdrop) {
            m_steamGridDbBackdrop->setRect(m_homeLayout.contentCanvas());
            applySteamGridDbHeroPresentation();
        }
        if (m_topHud) {
            m_topHud->setRect(m_homeLayout.topHud());
            m_topHud->layout();
        }
        if (m_pageIndicator) {
            const nxui::Rect pi = m_homeLayout.pageIndicator();
            m_pageIndicator->placeOnCanvas(lw, pi.y);
        }
        m_sidebar.setCanvasSize(lw, lh);
    }

    // Swap landscape ↔ portrait theme wallpaper when Flip-Grip toggles.
    // Only when the orientation actually differs from what the resources were
    // applied for: buildGrid() calls this unconditionally after the first
    // apply, which re-ran the whole font/background pass for nothing.
    if (m_background && m_themeResourcesPortrait != (portrait ? 1 : 0))
        applyThemeResources(m_effectivePreset);

    // Dialogs / lock / launch / context menus use logical canvas bounds.
    const float canvasW = portrait ? lw : 1280.f;
    const float canvasH = portrait ? lh : 720.f;
    if (m_dialog) m_dialog->setCanvasSize(canvasW, canvasH);
    if (m_userSelect) m_userSelect->setCanvasSize(canvasW, canvasH);
    if (m_contextMenu) m_contextMenu->setCanvasSize(canvasW, canvasH);
    if (m_homeLayoutMenu) m_homeLayoutMenu->setCanvasSize(canvasW, canvasH);
    if (m_progressDialog) m_progressDialog->setCanvasSize(canvasW, canvasH);
    if (m_lockScreen) m_lockScreen->setCanvasSize(canvasW, canvasH);
    if (m_lockAuthOverlay) m_lockAuthOverlay->setCanvasSize(canvasW, canvasH);
    if (m_launchAnim) m_launchAnim->setCanvasSize(canvasW, canvasH);
    if (m_folderBackdrop) m_folderBackdrop->setCanvasSize(canvasW, canvasH);
    if (m_quickSettings) m_quickSettings->setCanvasSize(canvasW, canvasH);
    if (m_gameOptions) m_gameOptions->setCanvasSize(canvasW, canvasH);
    if (m_folderOptions) m_folderOptions->setCanvasSize(canvasW, canvasH);
    if (m_settings) m_settings->setCanvasSize(canvasW, canvasH);
    if (m_themeShop) m_themeShop->setCanvasSize(canvasW, canvasH);
    if (m_steamGridDbPicker) m_steamGridDbPicker->setCanvasSize(canvasW, canvasH);
    if (m_heroCustomize) m_heroCustomize->setCanvasSize(canvasW, canvasH);
    if (m_paletteCustomize) m_paletteCustomize->setCanvasSize(canvasW, canvasH);
    if (m_controllerTest) m_controllerTest->setCanvasSize(canvasW, canvasH);
    if (m_profileCarousel) m_profileCarousel->setCanvasSize(canvasW, canvasH);
    if (m_textEntry) m_textEntry->setCanvasSize(canvasW, canvasH);

    // Portrait single-row uses the strip under the HUD, same as landscape.
    const bool dynamicLine = m_appLayoutMode == AppLayoutMode::DynamicLine
        && m_openFolderId == 0;
    m_sidebar.setDynamicLineLayout(dynamicLine);
    placeLayoutFlipButton();

    if (m_grid) {
        m_grid->setRect(homeGridRect());
        if (m_appLayoutMode != AppLayoutMode::DynamicLine) {
            int cols = activeGridColumns();
            int rows = activeGridRows();
            if (m_openFolderId != 0)
                std::tie(cols, rows) = folderViewDimensions(m_openFolderId);
            const GridLayoutMetrics metrics =
                computeGridLayoutMetrics(cols, rows);
            m_grid->reconfigureLayout(cols, rows,
                                     metrics.cellW, metrics.cellH,
                                     metrics.padX, metrics.padY);
        }
    }
}

void WiiUMenuApp::cycleHomeOrientation() {
    m_config.homeOrientationCycle = sanitizeHomeOrientationCycle(
        m_config.homeOrientationCycle,
        m_config.homeOrientation,
        true);
    m_config.homeOrientation = nextHomeOrientation(
        m_config.homeOrientation, m_config.homeOrientationCycle);
    applyHomeOrientationState(true);
}

void WiiUMenuApp::syncOrientationButtonState() {
    if (!m_orientationBtn)
        return;
    m_orientationBtn->setOrientation(m_config.homeOrientation);
}

void WiiUMenuApp::wireOrientationButtonNavigation() {
    if (!m_orientationBtn || !m_orientationBtn->isVisible())
        return;
    auto* orient = m_orientationBtn.get();
    orient->setCustomNavigation(nxui::FocusDirection::UP, orient);
    orient->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
    orient->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
    orient->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
    orient->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        if (portraitSingleRowRailNav())
            focusPortraitSingleRowRailBelow(m_orientationBtn.get());
        else
            focusHomeGridFallback();
    });
}

bool WiiUMenuApp::keepLayoutFlipFocus() const {
    return m_retainLayoutFlipFocus && m_layoutFlip && m_layoutFlip->isVisible();
}

void WiiUMenuApp::restoreLayoutFlipFocusIfNeeded() {
    if (!m_retainLayoutFlipFocus || !m_layoutFlip)
        return;
    // Wait out the layout morph so focus isn't stolen by icon rebuilds.
    if (m_grid && m_grid->isLayoutMorphing())
        return;
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return;
    placeLayoutFlipButton();
    // Rebuild strip neighbors (flip LEFT/RIGHT) after the morph settles.
    wireProfileLockNavigation();
    if (m_layoutFlip->isVisible()) {
        focusManager().setFocus(m_layoutFlip.get());
        updateCursor();
    }
    m_retainLayoutFlipFocus = false;
}

bool WiiUMenuApp::portraitSingleRowRailNav() const {
    return m_appLayoutMode == AppLayoutMode::DynamicLine
        && m_homeLayout.isPortrait()
        && m_openFolderId == 0
        && sideRailsShown();
}

nxui::Widget* WiiUMenuApp::railButtonBelow(nxui::Widget* from) const {
    if (!from)
        return nullptr;
    const float cx = from->rect().x + from->rect().width * 0.5f;
    nxui::Widget* best = nullptr;
    float bestDist = 0.f;
    auto consider = [&](const std::shared_ptr<AppletButton>& btn) {
        if (!btn || !btn->isVisible() || !btn->isFocusable())
            return;
        const nxui::Rect r = btn->rect();
        // Parked empty holes sit above the canvas until move mode shows them.
        if (r.width <= 1.f || r.y < 1.f)
            return;
        const float bx = r.x + r.width * 0.5f;
        const float dist = std::fabs(bx - cx);
        if (!best || dist < bestDist) {
            best = btn.get();
            bestDist = dist;
        }
    };
    for (const auto& button : m_sidebar.leftButtons())
        consider(button);
    for (const auto& button : m_sidebar.rightButtons())
        consider(button);
    return best;
}

void WiiUMenuApp::focusPortraitSingleRowRailBelow(nxui::Widget* from) {
    if (auto* rail = railButtonBelow(from)) {
        focusManager().setFocus(rail);
        return;
    }
    focusHomeGridFallback();
}

void WiiUMenuApp::wirePortraitSingleRowRailUp() {
    if (!portraitSingleRowRailNav())
        return;
    nxui::Widget* hud[5] = {};
    int hudCount = 0;
    auto addHud = [&](nxui::Widget* w) {
        if (w && w->isVisible() && w->isFocusable() && hudCount < 5)
            hud[hudCount++] = w;
    };
    addHud(m_profileLock.get());
    addHud(m_orientationBtn.get());
    addHud(m_clock.get());
    addHud(m_layoutFlip.get());
    addHud(m_battery.get());
    if (hudCount == 0)
        return;
    auto nearestHud = [&](nxui::Widget* rail) -> nxui::Widget* {
        const float cx = rail->rect().x + rail->rect().width * 0.5f;
        nxui::Widget* best = hud[0];
        float bestDist = std::fabs((best->rect().x + best->rect().width * 0.5f) - cx);
        for (int i = 1; i < hudCount; ++i) {
            const float hx = hud[i]->rect().x + hud[i]->rect().width * 0.5f;
            const float dist = std::fabs(hx - cx);
            if (dist < bestDist) {
                best = hud[i];
                bestDist = dist;
            }
        }
        return best;
    };
    auto wireUp = [&](const std::shared_ptr<AppletButton>& btn) {
        if (!btn || !btn->isVisible() || !btn->isFocusable())
            return;
        if (btn->rect().y < 1.f)
            return;
        btn->setCustomNavigation(nxui::FocusDirection::UP, nearestHud(btn.get()));
    };
    for (const auto& button : m_sidebar.leftButtons())
        wireUp(button);
    for (const auto& button : m_sidebar.rightButtons())
        wireUp(button);
}

void WiiUMenuApp::focusHomeGridFallback() {
    if (!m_grid || m_navigator.route() != switchu::navigation::Route::Home)
        return;
    if (auto* target = m_grid->focusManager().current();
        target && target->isFocusable() && target->isVisible()) {
        focusManager().setFocus(target);
        return;
    }
    for (int i = 0; i < static_cast<int>(m_grid->allIcons().size()); ++i) {
        if (!m_grid->focusGlobalIndex(i, true))
            continue;
        if (auto* cur = m_grid->focusManager().current()) {
            focusManager().setFocus(cur);
            return;
        }
    }
}

std::uint64_t WiiUMenuApp::mostRecentlyOpenedTitleId() const {
    std::uint64_t bestId = 0;
    std::uint64_t bestSeq = 0;
    for (const auto& entry : m_config.lastOpened) {
        if (entry.second >= bestSeq && entry.first != 0) {
            bestSeq = entry.second;
            bestId = entry.first;
        }
    }
    return bestId;
}

void WiiUMenuApp::ensureHomeTitleFocus(std::uint64_t preferredTitleId) {
    if (!m_grid)
        return;

    auto focusOk = [this]() {
        auto* cur = focusManager().current();
        return cur && cur->isFocusable() && cur->isVisible()
            && isCurrentFocusableWidget(cur);
    };

    if (preferredTitleId != 0 && focusTitle(preferredTitleId, true) && focusOk())
        return;

#ifdef SWITCHU_MENU
    const std::uint64_t suspended = m_launcher.suspendedTitleId();
    if (suspended != 0 && focusTitle(suspended, true) && focusOk())
        return;
#endif

    const std::uint64_t recent = mostRecentlyOpenedTitleId();
    if (recent != 0 && focusTitle(recent, true) && focusOk())
        return;

    if (auto* gridCur = m_grid->focusManager().current();
        gridCur && gridCur->isFocusable()) {
        focusManager().setFocus(gridCur);
        if (focusOk())
            return;
    }

    for (int i = 0; i < static_cast<int>(m_grid->allIcons().size()); ++i) {
        if (m_grid->focusGlobalIndex(i, true)) {
            if (auto* cur = m_grid->focusManager().current()) {
                focusManager().setFocus(cur);
                if (focusOk())
                    return;
            }
        }
    }
    DebugLog::log("[focus] ensureHomeTitleFocus failed layout=%d",
                  static_cast<int>(m_appLayoutMode));
}

bool WiiUMenuApp::infiniteScrollActive() const {
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return m_config.infiniteScrollDynamicLine;
    return m_config.infiniteScrollGrid;
}

void WiiUMenuApp::restoreHomeLayoutMenuFocus() {
    if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        focusManager().setFocus(m_homeLayoutMenu.get());
    syncHomeLayoutMenuTitlePill();
}

void WiiUMenuApp::syncHomeLayoutMenuTitlePill() {
    if (!m_titlePill)
        return;
    if (!m_homeLayoutMenu || !m_homeLayoutMenu->isActive())
        return;
    const std::string caption = m_homeLayoutMenu->focusedIconCaption();
    if (caption.empty()) {
        m_titlePill->hideAnimated();
        return;
    }
    m_titlePill->setText(caption);
    m_titlePill->setVisible(true);
}

void WiiUMenuApp::showHomeLayoutMenu() {
    if (!m_homeLayoutMenu || !m_clock)
        return;
    auto& i18n = nxui::I18n::instance();
    const bool line = m_appLayoutMode == AppLayoutMode::DynamicLine;
    const bool inFolder = m_openFolderId != 0;
    const auto* openFolder = inFolder ? m_folderStore.find(m_openFolderId) : nullptr;
    std::vector<HomeLayoutMenu::Item> items;
    {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.hour12", "12-hour clock");
        it.boolVal = m_config.clockUse12Hour;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            m_config.clockUse12Hour = self.boolVal;
            if (m_clock)
                m_clock->setUse12HourClock(self.boolVal);
            if (m_lockScreen)
                m_lockScreen->setUse12HourClock(self.boolVal);
            if (m_settings)
                m_settings->setClockUse12HourState(self.boolVal);
            m_config.save();
        };
        items.push_back(std::move(it));
    }
    {
        // Shared by landscape + portrait (same clock menu in both orientations).
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.background_shapes", "Background shapes");
        it.boolVal = m_config.backgroundShapesEnabled;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            if (m_config.backgroundShapesEnabled == self.boolVal)
                return;
            m_config.backgroundShapesEnabled = self.boolVal;
            m_config.save();
            if (m_background) {
                auto backgroundConfig = m_background->config();
                backgroundConfig.shapesEnabled = self.boolVal;
                m_background->setConfig(backgroundConfig);
            }
            if (m_themeShop)
                m_themeShop->setBackgroundShapesState(self.boolVal);
        };
        items.push_back(std::move(it));
    }
    {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.infinite_scroll", "Infinite scroll");
        it.boolVal = line ? m_config.infiniteScrollDynamicLine
                          : m_config.infiniteScrollGrid;
        it.onChange = [this, line](HomeLayoutMenu::Item& self) {
            if (line) {
                m_config.infiniteScrollDynamicLine = self.boolVal;
                if (m_grid)
                    m_grid->setLineWrap(self.boolVal);
                if (m_themeShop)
                    m_themeShop->setInfiniteScrollDynamicLineState(self.boolVal);
            } else {
                m_config.infiniteScrollGrid = self.boolVal;
                if (m_themeShop)
                    m_themeShop->setInfiniteScrollGridState(self.boolVal);
            }
            m_iconStreamer.setPageWrap(infiniteScrollActive());
            m_config.save();
        };
        items.push_back(std::move(it));
    }
    {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.page_edge_jump", "Hold ZL/ZR first/last");
        it.boolVal = m_config.pageEdgeJumpHold;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            if (m_config.pageEdgeJumpHold == self.boolVal)
                return;
            m_config.pageEdgeJumpHold = self.boolVal;
            if (m_themeShop)
                m_themeShop->setPageEdgeJumpHoldState(self.boolVal);
            m_config.save();
        };
        items.push_back(std::move(it));
    }
    {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.icon_contrast", "Adaptive icon contrast");
        it.boolVal = m_config.iconContrastAdapt;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            if (m_config.iconContrastAdapt == self.boolVal)
                return;
            m_config.iconContrastAdapt = self.boolVal;
            if (m_themeShop)
                m_themeShop->setIconContrastAdaptState(self.boolVal);
            m_config.save();
            syncColourIconContrast();
        };
        items.push_back(std::move(it));
    }
    if (!inFolder) {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.rail_pack_tint", "Side rail pack tint");
        it.boolVal = m_sideRail.usePackTint;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            if (m_sideRail.usePackTint == self.boolVal)
                return;
            m_sideRail.usePackTint = self.boolVal;
            // System faces and Follow title pins bake HSL at load — drop cache.
            invalidateSideRailPackTintedFaces();
            applySideRailState(false);
            saveMenuLayout();
        };
        items.push_back(std::move(it));
    }
    if (!inFolder) {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.hide_siderails", "Hide Siderails");
        it.boolVal = m_config.hideSideRails;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            setHideSideRails(self.boolVal);
            m_homeLayoutMenuRebuild = true;
        };
        items.push_back(std::move(it));
    }
    auto syncSteamGridDbViewFlags = [this]() {
        if (m_settings) {
            m_settings->setSteamGridDbState(
                m_config.steamGridDbEnabled,
                !m_config.steamGridDbApiKey.empty(),
                m_config.steamGridDbShowInGrid,
                m_config.steamGridDbShowInDynamicLine,
                m_config.steamGridDbShowInFolders,
                m_config.steamGridDbShowPosterInDynamicLine,
                m_config.steamGridDbShowLogoInDynamicLine,
                m_config.steamGridDbHeroQuality,
                m_config.steamGridDbHeroBlur,
                m_config.steamGridDbScanHeroes,
                m_config.steamGridDbScanLogos,
                m_config.steamGridDbScanPosters,
                m_config.steamGridDbScanGridWide);
        }
        m_config.save();
        if (m_steamGridDbBackdrop) {
            m_steamGridDbBackdrop->invalidateArtworkCaches();
            m_steamGridDbBackdrop->setEnabled(m_config.steamGridDbEnabled
                                              && steamGridDbArtworkAllowedHere());
        }
        showFocusedSteamGridDbArtwork(true);
    };
    auto appendShowHero = [&](bool* flag) {
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.show_hero", "Heroes");
        it.boolVal = *flag;
        it.enabled = m_config.steamGridDbEnabled;
        it.onChange = [this, flag, syncSteamGridDbViewFlags](HomeLayoutMenu::Item& self) {
            if (!m_config.steamGridDbEnabled) {
                self.boolVal = *flag;
                return;
            }
            *flag = self.boolVal;
            syncSteamGridDbViewFlags();
        };
        items.push_back(std::move(it));
    };
    if (!line) {
        // Page arrows with the other toggles; Columns+Rows DualStepper last on
        // its own full-width row (never paired under / over a 2-col neighbor).
        {
            HomeLayoutMenu::Item it;
            it.kind = HomeLayoutMenu::Kind::Toggle;
            it.label = i18n.tr("clock.page_arrows", "Page arrows");
            it.boolVal = m_config.showPageArrows;
            it.onChange = [this](HomeLayoutMenu::Item& self) {
                m_config.showPageArrows = self.boolVal;
                if (m_themeShop)
                    m_themeShop->setShowPageArrowsState(self.boolVal);
                m_config.save();
            };
            items.push_back(std::move(it));
        }
        appendShowHero(inFolder ? &m_config.steamGridDbShowInFolders
                                : &m_config.steamGridDbShowInGrid);
        if (inFolder && openFolder) {
            const bool hasHero = SteamGridDbManager::hasHeroFile(folderTitleId(openFolder->id));
            HomeLayoutMenu::Item it;
            it.kind = HomeLayoutMenu::Kind::Toggle;
            it.label = i18n.tr("clock.override_title_heroes", "Override title heroes");
            it.boolVal = openFolder->overrideTitleHeroes && hasHero;
            it.enabled = hasHero;
            it.onChange = [this, folderId = openFolder->id, hasHero](HomeLayoutMenu::Item& self) {
                if (!hasHero) {
                    self.boolVal = false;
                    return;
                }
                if (!m_folderStore.setOverrideTitleHeroes(folderId, self.boolVal)
                    || !saveFoldersOrReport("folder_override_heroes")) {
                    self.boolVal = !self.boolVal;
                    return;
                }
                showFocusedSteamGridDbArtwork(true);
            };
            items.push_back(std::move(it));
        }
        {
            HomeLayoutMenu::Item it;
            it.kind = HomeLayoutMenu::Kind::DualStepper;
            it.label = i18n.tr("clock.columns", "Columns");
            it.label2 = i18n.tr("clock.rows", "Rows");
            it.intMin = 1;
            it.intMax = 8;
            it.intMin2 = 1;
            it.intMax2 = 5;
            if (inFolder && openFolder) {
                it.intVal = switchu::folders::clampFolderGridColumns(openFolder->gridColumns);
                it.intVal2 = switchu::folders::clampFolderGridRows(openFolder->gridRows);
                it.onChange = [this](HomeLayoutMenu::Item& self) {
                    const int cols = switchu::folders::clampFolderGridColumns(self.intVal);
                    const int rows = switchu::folders::clampFolderGridRows(self.intVal2);
                    self.intVal = cols;
                    self.intVal2 = rows;
                    if (!applyFolderGridLayout(m_openFolderId, cols, rows)) {
                        const auto stored = folderGridDimensions(m_openFolderId);
                        self.intVal = stored.first;
                        self.intVal2 = stored.second;
                        return;
                    }
                    restoreHomeLayoutMenuFocus();
                };
            } else {
                it.intVal = std::clamp(m_config.gridColumns, 1, 8);
                it.intVal2 = std::clamp(m_config.gridRows, 1, 5);
                it.onChange = [this](HomeLayoutMenu::Item& self) {
                    const int cols = std::clamp(self.intVal, 1, 8);
                    const int rows = std::clamp(self.intVal2, 1, 5);
                    self.intVal = cols;
                    self.intVal2 = rows;
                    if (m_config.gridColumns == cols && m_config.gridRows == rows)
                        return;
                    m_config.gridColumns = cols;
                    m_config.gridRows = rows;
                    if (m_themeShop)
                        m_themeShop->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
                    if (m_settings)
                        m_settings->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
                    reflowHomeGrid();
                    m_config.save();
                    restoreHomeLayoutMenuFocus();
                };
            }
            items.push_back(std::move(it));
        }
    } else {
        appendShowHero(inFolder ? &m_config.steamGridDbShowInFolders
                                : &m_config.steamGridDbShowInDynamicLine);
        if (inFolder && openFolder) {
            const bool hasHero = SteamGridDbManager::hasHeroFile(folderTitleId(openFolder->id));
            HomeLayoutMenu::Item overrideHeroes;
            overrideHeroes.kind = HomeLayoutMenu::Kind::Toggle;
            overrideHeroes.label = i18n.tr("clock.override_title_heroes", "Override title heroes");
            overrideHeroes.boolVal = openFolder->overrideTitleHeroes && hasHero;
            overrideHeroes.enabled = hasHero;
            overrideHeroes.onChange = [this, folderId = openFolder->id, hasHero](HomeLayoutMenu::Item& self) {
                if (!hasHero) {
                    self.boolVal = false;
                    return;
                }
                if (!m_folderStore.setOverrideTitleHeroes(folderId, self.boolVal)
                    || !saveFoldersOrReport("folder_override_heroes")) {
                    self.boolVal = !self.boolVal;
                    return;
                }
                showFocusedSteamGridDbArtwork(true);
            };
            items.push_back(std::move(overrideHeroes));
        }
        HomeLayoutMenu::Item it;
        it.kind = HomeLayoutMenu::Kind::Toggle;
        it.label = i18n.tr("clock.posters", "Posters");
        it.boolVal = m_config.steamGridDbShowPosterInDynamicLine;
        it.onChange = [this](HomeLayoutMenu::Item& self) {
            m_config.steamGridDbShowPosterInDynamicLine = self.boolVal;
            if (m_settings)
                m_settings->setSteamGridDbState(
                    m_config.steamGridDbEnabled,
                    !m_config.steamGridDbApiKey.empty(),
                    m_config.steamGridDbShowInGrid,
                    m_config.steamGridDbShowInDynamicLine,
                    m_config.steamGridDbShowInFolders,
                    m_config.steamGridDbShowPosterInDynamicLine,
                    m_config.steamGridDbShowLogoInDynamicLine,
                    m_config.steamGridDbHeroQuality,
                    m_config.steamGridDbHeroBlur,
                    m_config.steamGridDbScanHeroes,
                    m_config.steamGridDbScanLogos,
                    m_config.steamGridDbScanPosters,
                    m_config.steamGridDbScanGridWide);
            m_config.save();
            syncSingleRowPosterPresentation(true);
            restoreHomeLayoutMenuFocus();
        };
        items.push_back(std::move(it));
        HomeLayoutMenu::Item logo;
        logo.kind = HomeLayoutMenu::Kind::Toggle;
        logo.label = i18n.tr("clock.logos", "Logos");
        logo.boolVal = m_config.steamGridDbShowLogoInDynamicLine;
        logo.onChange = [this](HomeLayoutMenu::Item& self) {
            m_config.steamGridDbShowLogoInDynamicLine = self.boolVal;
            if (m_settings)
                m_settings->setSteamGridDbState(
                    m_config.steamGridDbEnabled,
                    !m_config.steamGridDbApiKey.empty(),
                    m_config.steamGridDbShowInGrid,
                    m_config.steamGridDbShowInDynamicLine,
                    m_config.steamGridDbShowInFolders,
                    m_config.steamGridDbShowPosterInDynamicLine,
                    m_config.steamGridDbShowLogoInDynamicLine,
                    m_config.steamGridDbHeroQuality,
                    m_config.steamGridDbHeroBlur,
                    m_config.steamGridDbScanHeroes,
                    m_config.steamGridDbScanLogos,
                    m_config.steamGridDbScanPosters,
                    m_config.steamGridDbScanGridWide);
            m_config.save();
            syncSteamGridDbLogoArea();
            restoreHomeLayoutMenuFocus();
        };
        items.push_back(std::move(logo));
    }

    // Hidden system buttons — HOME only. Folders already hide the rails.
    if (!inFolder) {
        HomeLayoutMenu::Item row;
        row.kind = HomeLayoutMenu::Kind::IconRow;
        row.label = m_config.hideSideRails
            ? i18n.tr("siderail.system_buttons", "System Buttons")
            : i18n.tr("siderail.hidden", "Hidden System Buttons");
        for (int i = 0; i < static_cast<int>(switchu::siderail::SystemId::Count); ++i) {
            const auto sysId = static_cast<switchu::siderail::SystemId>(i);
            if (!m_config.hideSideRails && switchu::siderail::holdsSystem(m_sideRail, sysId))
                continue;
            HomeLayoutMenu::IconChip chip;
            chip.label = i18n.tr(switchu::siderail::systemLabelKey(sysId),
                                 switchu::siderail::systemLabelFallback(sysId));
            chip.icon = m_sidebar.systemIcon(sysId);
            chip.onActivate = [this, sysId]() {
                if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
                    m_homeLayoutMenu->hide();
                m_sidebar.invokeSystem(sysId);
            };
            chip.onOptions = [this, sysId]() {
                if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
                    m_homeLayoutMenu->hide();
                showSystemRailOptions(sysId);
            };
            row.icons.push_back(std::move(chip));
        }
        if (!row.icons.empty())
            items.push_back(std::move(row));
    }

    if (!m_homeLayoutMenu->isActive())
        m_homeLayoutMenuReturnFocus = focusManager().current();
    std::string title = line
        ? i18n.tr("clock.menu_line", "Single-row view")
        : i18n.tr("clock.menu_grid", "Grid view");
    if (inFolder) {
        title = (openFolder && !openFolder->name.empty())
            ? openFolder->name
            : i18n.tr("clock.menu_folder", "Folder");
    }
    // Rebuilds (Hide Siderails updates the system-button well) keep the cursor
    // on the option that changed, the same way Columns/Rows reflow does.
    if (m_homeLayoutMenu->isActive())
        m_homeLayoutMenu->refreshItems(std::move(items));
    else
        m_homeLayoutMenu->show(m_clock->rect(), title, std::move(items));
    focusManager().setFocus(m_homeLayoutMenu.get());
    updateCursor();
    syncHomeLayoutMenuTitlePill();
}

void WiiUMenuApp::wireClockNavigation() {
    if (!m_clock)
        return;
    auto* clock = m_clock.get();
    clock->setCustomNavigation(nxui::FocusDirection::UP, clock);
    clock->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
    clock->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
    clock->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
    clock->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        focusHomeGridFallback();
    });
}

void WiiUMenuApp::wireLayoutFlipNavigation() {
    if (!m_layoutFlip)
        return;
    auto* flip = m_layoutFlip.get();
    // UP/DOWN only — LEFT/RIGHT neighbors are owned by wireProfileLockNavigation
    // so this helper cannot clobber the chrome strip.
    flip->setCustomNavigation(nxui::FocusDirection::UP, flip);
    flip->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
    flip->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
    flip->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
    flip->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        if (portraitSingleRowRailNav())
            focusPortraitSingleRowRailBelow(m_layoutFlip.get());
        else
            focusHomeGridFallback();
    });
}

void WiiUMenuApp::wireProfileLockNavigation() {
    if (!m_profileLock)
        return;
    auto* lock = m_profileLock.get();
    // Landscape single-row walks the HUD strip. Portrait single-row keeps the
    // HUD row, with the rail strip sitting under it.
    const bool lineStrip = m_appLayoutMode == AppLayoutMode::DynamicLine
        && !m_homeLayout.isPortrait();
    const auto& leftButtons = m_sidebar.leftButtons();
    const auto& rightButtons = m_sidebar.rightButtons();
    const bool railsOn = sideRailsShown();
    auto* flip = (m_layoutFlip && m_layoutFlip->isVisible()) ? m_layoutFlip.get() : nullptr;
    auto* orient = (m_orientationBtn && m_orientationBtn->isVisible())
        ? m_orientationBtn.get() : nullptr;
    auto* clock = (m_clock && m_clock->isVisible()) ? m_clock.get() : nullptr;
    auto* battery = (m_battery && m_battery->isVisible()) ? m_battery.get() : nullptr;
    nxui::Widget* firstLeft = (!railsOn || leftButtons.empty()) ? nullptr : leftButtons.front().get();
    nxui::Widget* lastLeft = (!railsOn || leftButtons.empty()) ? nullptr : leftButtons.back().get();
    nxui::Widget* firstRight = (!railsOn || rightButtons.empty()) ? nullptr : rightButtons.front().get();
    nxui::Widget* lastRight = (!railsOn || rightButtons.empty()) ? nullptr : rightButtons.back().get();

    // UP from tiles: clock first (layout menu), then orientation / Change View.
    nxui::Widget* chromeUp = clock
        ? static_cast<nxui::Widget*>(clock)
        : (orient ? static_cast<nxui::Widget*>(orient)
                  : (flip ? static_cast<nxui::Widget*>(flip)
                          : static_cast<nxui::Widget*>(lock)));

    lock->setCustomNavigation(nxui::FocusDirection::LEFT, lock);
    lock->setCustomNavigation(nxui::FocusDirection::UP, lock);
    lock->setCustomNavigation(nxui::FocusDirection::DOWN, nullptr);
    lock->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
    lock->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
    lock->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));

    if (battery) {
        battery->setCustomNavigation(nxui::FocusDirection::UP, battery);
        battery->setCustomNavigation(nxui::FocusDirection::RIGHT, battery);
        battery->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
        battery->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
        battery->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
    }

    wireLayoutFlipNavigation();
    wireOrientationButtonNavigation();
    wireClockNavigation();

    if (lineStrip) {
        // Strip: [profile] → [left…] → [orient?] → [flip] → [right…] → [battery]
        nxui::Widget* lockRight = firstLeft
            ? firstLeft
            : (orient ? static_cast<nxui::Widget*>(orient)
                      : (flip ? static_cast<nxui::Widget*>(flip)
                              : (battery ? static_cast<nxui::Widget*>(battery)
                                         : static_cast<nxui::Widget*>(lock))));
        lock->setCustomNavigation(nxui::FocusDirection::RIGHT, lockRight);
        m_sidebar.setDynamicLineProfileTarget(lock);

        nxui::Widget* afterLeft = orient
            ? static_cast<nxui::Widget*>(orient)
            : (clock ? static_cast<nxui::Widget*>(clock)
                     : (flip ? static_cast<nxui::Widget*>(flip)
                             : (firstRight ? firstRight
                                           : (battery ? static_cast<nxui::Widget*>(battery)
                                                      : lastLeft))));
        if (lastLeft && afterLeft)
            lastLeft->setCustomNavigation(nxui::FocusDirection::RIGHT, afterLeft);

        if (orient) {
            orient->setCustomNavigation(nxui::FocusDirection::LEFT,
                lastLeft ? lastLeft : static_cast<nxui::Widget*>(lock));
            nxui::Widget* orientRight = clock
                ? static_cast<nxui::Widget*>(clock)
                : (flip ? static_cast<nxui::Widget*>(flip)
                        : (firstRight ? firstRight
                                      : (battery ? static_cast<nxui::Widget*>(battery)
                                                 : static_cast<nxui::Widget*>(orient))));
            orient->setCustomNavigation(nxui::FocusDirection::RIGHT, orientRight);
            if (!clock && !flip && firstRight)
                firstRight->setCustomNavigation(nxui::FocusDirection::LEFT, orient);
        }

        if (clock) {
            clock->setCustomNavigation(nxui::FocusDirection::LEFT,
                orient ? static_cast<nxui::Widget*>(orient)
                       : (lastLeft ? lastLeft : static_cast<nxui::Widget*>(lock)));
            nxui::Widget* clockRight = flip
                ? static_cast<nxui::Widget*>(flip)
                : (firstRight ? firstRight
                              : (battery ? static_cast<nxui::Widget*>(battery)
                                         : static_cast<nxui::Widget*>(clock)));
            clock->setCustomNavigation(nxui::FocusDirection::RIGHT, clockRight);
        }

        if (flip) {
            flip->setCustomNavigation(nxui::FocusDirection::LEFT,
                clock ? static_cast<nxui::Widget*>(clock)
                      : (orient ? static_cast<nxui::Widget*>(orient)
                                : (lastLeft ? lastLeft : static_cast<nxui::Widget*>(lock))));
            nxui::Widget* flipRight = firstRight
                ? firstRight
                : (battery ? static_cast<nxui::Widget*>(battery)
                           : static_cast<nxui::Widget*>(flip));
            flip->setCustomNavigation(nxui::FocusDirection::RIGHT, flipRight);
            if (firstRight)
                firstRight->setCustomNavigation(nxui::FocusDirection::LEFT, flip);
        }

        if (battery) {
            nxui::Widget* batteryLeft = lastRight
                ? lastRight
                : (flip ? static_cast<nxui::Widget*>(flip)
                        : (clock ? static_cast<nxui::Widget*>(clock)
                                 : (orient ? static_cast<nxui::Widget*>(orient)
                                           : static_cast<nxui::Widget*>(lock))));
            battery->setCustomNavigation(nxui::FocusDirection::LEFT, batteryLeft);
            if (lastRight)
                lastRight->setCustomNavigation(nxui::FocusDirection::RIGHT, battery);
            battery->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
                focusHomeGridFallback();
            });
        }

        lock->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
            focusHomeGridFallback();
        });
        if (m_grid)
            m_grid->setDynamicLineUpTarget(chromeUp);
        m_sidebar.setDynamicLineUpTarget(nullptr);
    } else {
        // Grid chrome: [profile] ↔ [orient?] ↔ [clock] ↔ [flip] ↔ [battery]
        // DOWN from profile → left column; DOWN from battery → right column.
        m_sidebar.setDynamicLineProfileTarget(nullptr);
        lock->setCustomNavigation(nxui::FocusDirection::RIGHT,
                                  orient ? static_cast<nxui::Widget*>(orient)
                                         : (clock ? static_cast<nxui::Widget*>(clock)
                                                  : (flip ? static_cast<nxui::Widget*>(flip)
                                                          : (battery ? static_cast<nxui::Widget*>(battery)
                                                                     : nullptr))));
        if (orient) {
            orient->setCustomNavigation(nxui::FocusDirection::LEFT,
                                        static_cast<nxui::Widget*>(lock));
            orient->setCustomNavigation(nxui::FocusDirection::RIGHT,
                clock ? static_cast<nxui::Widget*>(clock)
                      : (flip ? static_cast<nxui::Widget*>(flip)
                              : (battery ? static_cast<nxui::Widget*>(battery)
                                         : static_cast<nxui::Widget*>(orient))));
        }
        if (clock) {
            clock->setCustomNavigation(nxui::FocusDirection::LEFT,
                orient ? static_cast<nxui::Widget*>(orient)
                       : static_cast<nxui::Widget*>(lock));
            clock->setCustomNavigation(nxui::FocusDirection::RIGHT,
                flip ? static_cast<nxui::Widget*>(flip)
                     : (battery ? static_cast<nxui::Widget*>(battery)
                                : static_cast<nxui::Widget*>(clock)));
        }
        if (flip) {
            flip->setCustomNavigation(nxui::FocusDirection::LEFT,
                clock ? static_cast<nxui::Widget*>(clock)
                      : (orient ? static_cast<nxui::Widget*>(orient)
                                : static_cast<nxui::Widget*>(lock)));
            flip->setCustomNavigation(nxui::FocusDirection::RIGHT,
                battery ? static_cast<nxui::Widget*>(battery)
                        : static_cast<nxui::Widget*>(flip));
        }
        if (battery) {
            battery->setCustomNavigation(nxui::FocusDirection::LEFT,
                                         flip ? static_cast<nxui::Widget*>(flip)
                                              : (clock ? static_cast<nxui::Widget*>(clock)
                                                       : (orient ? static_cast<nxui::Widget*>(orient)
                                                                 : static_cast<nxui::Widget*>(lock))));
            if (portraitSingleRowRailNav()) {
                // Full-width portrait strip: land on the rail button under
                // the battery pill.
                battery->setCustomNavigation(nxui::FocusDirection::DOWN, nullptr);
                battery->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
                    focusPortraitSingleRowRailBelow(m_battery.get());
                });
            } else if (firstRight) {
                battery->setCustomNavigation(nxui::FocusDirection::DOWN, firstRight);
                firstRight->setCustomNavigation(nxui::FocusDirection::UP, battery);
            } else {
                battery->setCustomNavigation(nxui::FocusDirection::DOWN, nullptr);
                battery->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
                    focusHomeGridFallback();
                });
            }
        }
        if (firstLeft) {
            lock->setCustomNavigation(nxui::FocusDirection::DOWN, firstLeft);
            firstLeft->setCustomNavigation(nxui::FocusDirection::UP, lock);
        }
        if (portraitSingleRowRailNav())
            wirePortraitSingleRowRailUp();
        if (m_grid)
            m_grid->setDynamicLineUpTarget(chromeUp);
    }
}

void WiiUMenuApp::loadNextProfile() {
    if (m_pendingProfileIndex >= m_pendingProfileUids.size())
        return;

    const AccountUid uid = m_pendingProfileUids[m_pendingProfileIndex++];
    AccountProfile profile{};
    if (R_SUCCEEDED(accountGetProfile(&profile, uid))) {
        HomeProfile entry;
        entry.uid = uid;

        AccountProfileBase base{};
        AccountUserData userData{};
        if (R_SUCCEEDED(accountProfileGet(&profile, &userData, &base)))
            entry.nickname = base.nickname;

        u32 imgSize = 0;
        if (R_SUCCEEDED(accountProfileGetImageSize(&profile, &imgSize)) && imgSize > 0) {
            std::vector<uint8_t> imgBuf(imgSize);
            u32 realSize = 0;
            if (R_SUCCEEDED(accountProfileLoadImage(&profile, imgBuf.data(), imgSize, &realSize))
                    && realSize > 0) {
                auto avatar = std::make_shared<nxui::Texture>();
                if (avatar->loadFromMemory(app().gpu(), app().renderer(),
                                           imgBuf.data(), realSize, 256))
                    entry.avatar = std::move(avatar);
            }
        }

        accountProfileClose(&profile);
        m_profiles.push_back(std::move(entry));
        refreshProfileLockButton();
    }

    if (m_pendingProfileIndex >= m_pendingProfileUids.size())
        finishProfileLoading();
}

WiiUMenuApp::GridLayoutMetrics WiiUMenuApp::computeGridLayoutMetrics() const {
    return computeGridLayoutMetrics(activeGridColumns(), activeGridRows());
}

WiiUMenuApp::GridLayoutMetrics WiiUMenuApp::computeGridLayoutMetrics(int cols,
                                                                      int rows) const {
    cols = std::clamp(cols, 1, 8);
    // Portrait folder/HOME grids can be taller than landscape rows (transpose).
    rows = std::clamp(rows, 1, 8);

    const float baseGridW = cols * kGridBaseCellW + (cols - 1) * kGridBasePadX;
    const float baseGridH = rows * kGridBaseCellH + (rows - 1) * kGridBasePadY;

    float safeW;
    float safeH;
    if (!m_homeLayout.isPortrait()) {
        safeW = std::max(1.f, kGridRectW - (kGridSafeSideMargin * 2.f));
        safeH = std::max(1.f, kGridRectH - (kGridSafeTopBottomMargin * 2.f));
    } else {
        const nxui::Rect band = homeGridRect();
        const float side = m_homeLayout.gridSafeSideMargin();
        safeW = std::max(1.f, band.width - (side * 2.f));
        safeH = std::max(1.f, band.height - (kGridSafeTopBottomMargin * 2.f));
    }

    const float scaleW = safeW / baseGridW;
    const float scaleH = safeH / baseGridH;
    const float scale = std::min(1.f, std::min(scaleW, scaleH));

    GridLayoutMetrics m;
    // Portrait folders / grids need smaller floors so 3×N fits in ~520px width.
    const float minCell = m_homeLayout.isPortrait() ? 72.f : 88.f;
    const float minPad = m_homeLayout.isPortrait() ? 6.f : 8.f;
    m.cellW = std::max(minCell, kGridBaseCellW * scale);
    m.cellH = std::max(minCell, kGridBaseCellH * scale);
    m.padX = std::max(minPad, kGridBasePadX * scale);
    m.padY = std::max(minPad, kGridBasePadY * scale);
    return m;
}

std::pair<int, int> WiiUMenuApp::folderGridDimensions(std::uint32_t folderId) const {
    const auto* folder = m_folderStore.find(folderId);
    if (!folder) {
        return {switchu::folders::kDefaultFolderGridColumns,
                switchu::folders::kDefaultFolderGridRows};
    }
    return {switchu::folders::clampFolderGridColumns(folder->gridColumns),
            switchu::folders::clampFolderGridRows(folder->gridRows)};
}

std::pair<int, int> WiiUMenuApp::folderViewDimensions(std::uint32_t folderId) const {
    const auto stored = folderGridDimensions(folderId);
    if (!m_homeLayout.isPortrait())
        return stored;
    // Same transpose as HOME: swap when landscape is wider than tall so the
    // page keeps the same slot count across Flip-Grip.
    if (stored.first > stored.second)
        return {stored.second, stored.first};
    return stored;
}

bool WiiUMenuApp::applyFolderGridLayout(std::uint32_t folderId, int columns, int rows) {
    const auto* before = m_folderStore.find(folderId);
    if (!before)
        return false;
    columns = switchu::folders::clampFolderGridColumns(columns);
    rows = switchu::folders::clampFolderGridRows(rows);
    if (before->gridColumns == columns && before->gridRows == rows)
        return true;
    if (!m_folderStore.setGridLayout(folderId, columns, rows)) {
        auto& i18n = nxui::I18n::instance();
        m_dialog->show(i18n.tr("folder.error_title", "Folder error"),
                       i18n.tr("folder.grid_too_small",
                               "That grid would need more than 8 pages for this folder's titles."),
                       {{i18n.tr("button.ok", "OK"), {}, true}});
        focusManager().setFocus(m_dialog.get());
        return false;
    }
    if (!saveFoldersOrReport("folder_grid"))
        return false;
    if (m_openFolderId == folderId && m_grid) {
        std::uint64_t focused = 0;
        if (auto* current = m_grid->focusManager().current();
            current && current->tag() == "glossy_icon")
            focused = static_cast<GlossyIcon*>(current)->titleId();
        reflowHomeShell();
        applyDisplayModel(buildOpenFolderModel(folderId), focused, false, {}, true);
        refreshOpenFolderChrome();
        configureDynamicLineNavigation();
        syncPageIndicator();
        if (focused != 0)
            focusTitle(focused);
    }
    return true;
}

void WiiUMenuApp::reflowHomeGrid() {
    if (!m_grid)
        return;

    // Folder-aware models include synthetic entries which must never be sent
    // to the icon loader as application title IDs. Rebuild them through the
    // same composition path used at startup when grid dimensions change.
    if (!m_allApps.empty() && m_openFolderId == 0) {
        std::uint64_t focused = 0;
        if (auto* current = m_grid->focusManager().current();
            current && current->tag() == "glossy_icon")
            focused = static_cast<GlossyIcon*>(current)->titleId();
        applyDisplayModel(buildRootFolderModel(), focused, false);
        if (m_layoutDirty) saveMenuLayout();
        return;
    }

    const int oldFocusedIndex = m_grid->focusedGlobalIndex();
    const int oldPage = m_grid->currentPage();
    uint64_t focusedTitleId = 0;
    if (oldFocusedIndex >= 0 && oldFocusedIndex < m_model.count())
        focusedTitleId = m_model.at(oldFocusedIndex).titleId;

    std::unordered_map<uint64_t, AppEntry> byId;
    std::vector<uint64_t> appOrder;
    byId.reserve((size_t)std::max(0, m_model.count()));
    appOrder.reserve((size_t)std::max(0, m_model.count()));
    for (const auto& entry : m_model.entries()) {
        if (entry.titleId == 0 || byId.count(entry.titleId))
            continue;
        appOrder.push_back(entry.titleId);
        byId.emplace(entry.titleId, entry);
    }

    if (portraitLayoutDerived())
        refreshDerivedPortraitLayout();
    const bool linkedPortraitGrid = portraitLayoutDerived();
    std::vector<uint64_t> slots = viewLayoutSlots();
    if (slots.empty())
        slots = appOrder;

    std::unordered_set<uint64_t> placed;
    placed.reserve(byId.size());
    for (auto& slotTid : slots) {
        if (slotTid == 0)
            continue;
        if (!byId.count(slotTid) || placed.count(slotTid)) {
            slotTid = 0;
            continue;
        }
        placed.insert(slotTid);
    }

    for (uint64_t tid : appOrder) {
        if (placed.count(tid))
            continue;

        auto emptyIt = std::find(slots.begin(), slots.end(), 0);
        if (emptyIt != slots.end())
            *emptyIt = tid;
        else
            slots.push_back(tid);
        placed.insert(tid);
    }

    const int cols = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, cols * rows);
    int minSlots = std::max(perPage * kMinHomePages, (int)slots.size());
    int roundedSlots = ((minSlots + perPage - 1) / perPage) * perPage;
    if ((int)slots.size() < roundedSlots)
        slots.resize(roundedSlots, 0);

    if (linkedPortraitGrid) {
        if (slots != m_derivedPortraitSlots) {
            m_derivedPortraitSlots = std::move(slots);
            m_linkedPortraitLayoutDirty = true;
            m_layoutDirty = true;
        }
    } else if (m_homeLayout.isPortrait() && m_config.separatePortraitLayout) {
        if (slots != m_portraitLayoutSlots) {
            m_portraitLayoutSlots = std::move(slots);
            slots = m_portraitLayoutSlots;
            m_layoutDirty = true;
        }
    } else if (slots != m_layoutSlots) {
        m_layoutSlots = slots;
        m_layoutDirty = true;
    }

    GridModel rebuiltModel;
    for (uint64_t tid : slots) {
        if (tid == 0) {
            rebuiltModel.addEntry(AppEntry{});
            continue;
        }

        auto it = byId.find(tid);
        if (it != byId.end())
            rebuiltModel.addEntry(it->second);
        else
            rebuiltModel.addEntry(AppEntry{});
    }

    std::vector<std::shared_ptr<GlossyIcon>> icons;
    icons.reserve((size_t)std::max(0, rebuiltModel.count()));
    const auto& oldIcons = m_grid->allIcons();
    for (int i = 0; i < rebuiltModel.count(); ++i) {
        if (i < (int)oldIcons.size() && oldIcons[i] &&
            i < m_model.count() &&
            m_model.at(i).titleId == rebuiltModel.at(i).titleId) {
            icons.push_back(oldIcons[i]);
            if (rebuiltModel.at(i).isFolder()) {
                const auto& entry = rebuiltModel.at(i);
                oldIcons[i]->setFolderPreviewCount(entry.folderPreviewCount);
                oldIcons[i]->setFolderColorIndex(entry.folderColorIndex);
                oldIcons[i]->setFolderCoverTitleId(entry.folderCoverTitleId);
                oldIcons[i]->setFolderStyleIndex(m_config.folderStyle);
                oldIcons[i]->setFolderShowCover(m_config.folderShowCover);
                oldIcons[i]->setGridSpan(entry.widgetColumns, entry.widgetRows);
                const bool tallPosterTile = switchu::widgets::isTallPosterGameTile(
                    entry.widgetColumns, entry.widgetRows);
                const bool landscapeTile = switchu::widgets::isLandscapeWideGameTile(
                    entry.widgetColumns, entry.widgetRows);
                const std::uint64_t artId = cartridgeHomeArtworkTitleId(entry.titleId);
                const bool faceArt = artId != 0 && steamgriddb::slots::hasFaceArt(
                    artId, entry.widgetColumns, entry.widgetRows);
                oldIcons[i]->setPosterFrame(
                    tallPosterTile ? faceArt
                    : (preferSingleRowPosters()
                       && SteamGridDbManager::hasPoster(artId)));
                if (m_appLayoutMode == AppLayoutMode::Grid
                    && (landscapeTile || tallPosterTile) && faceArt) {
                    ensureGameArtwork(artId);
                }
                oldIcons[i]->setWideGameTextures(nullptr, nullptr);
                oldIcons[i]->setTallGamePoster(nullptr);
            }
        } else {
            auto icon = makeIcon(rebuiltModel.at(i));
            icon->setBaseColor(m_theme.iconDefault);
            icons.push_back(std::move(icon));
        }
    }

    m_model = std::move(rebuiltModel);
    syncSingleRowPosterPresentation(false);
    std::vector<uint64_t> reflowedTitleIds;
    reflowedTitleIds.reserve((size_t)std::max(0, m_model.count()));
    for (int i = 0; i < m_model.count(); ++i)
        reflowedTitleIds.push_back(m_model.at(i).titleId);
    m_iconStreamer.reconcileTitleIds(reflowedTitleIds);

    // Pack + view share activeGrid* (portrait transpose / demote-to-fit).
    const int viewCols = activeGridColumns();
    const int viewRows = activeGridRows();
    GridLayoutMetrics gridMetrics = computeGridLayoutMetrics(viewCols, viewRows);
    m_grid->setSlideTransition(m_config.pageTransitionMode == 0);
    m_grid->setup(std::move(icons), viewCols, viewRows,
                  gridMetrics.cellW, gridMetrics.cellH,
                  gridMetrics.padX, gridMetrics.padY);

    int targetIndex = -1;
    if (focusedTitleId != 0)
        targetIndex = findTitleIndex(focusedTitleId);
    if (targetIndex < 0 && oldFocusedIndex >= 0 && m_model.count() > 0)
        targetIndex = std::clamp(oldFocusedIndex, 0, m_model.count() - 1);

    if (targetIndex >= 0)
        m_grid->focusGlobalIndex(targetIndex);
    else
        m_grid->setPage(oldPage);

    for (auto* icon : m_grid->pageIcons()) {
        if (icon)
            icon->forceVisible();
    }

    streamerOnPageChanged(m_grid->currentPage(), m_grid->iconsPerPage(),
                                 app().gpu(), app().renderer(),
                                 m_grid->allIcons());

    const bool overlayActive =
        (m_dialog && m_dialog->isActive()) ||
        (m_themeShop && m_themeShop->isActive()) ||
        (m_settings && m_settings->isActive()) ||
        (m_userSelect && m_userSelect->isActive());
    if (!overlayActive) {
        if (auto* cur = m_grid->focusManager().current())
            focusManager().setFocus(cur);
        updateCursor();
    }

    DebugLog::log("[grid] reflowed layout cols=%d rows=%d apps=%d page=%d",
                  cols, rows, m_model.count(), m_grid->currentPage());
}

void WiiUMenuApp::loadMenuLayout() {
    m_layoutSlots.clear();
    m_portraitLayoutSlots.clear();
    m_derivedPortraitSlots.clear();
    m_linkedPortraitLayoutDirty = false;
    m_gameSizes.clear();

    std::ifstream f(kLayoutPath);
    if (!f.is_open())
        return;

    nlohmann::json j;
    try {
        f >> j;
    } catch (...) {
        return;
    }

    if (const auto sizes = j.find("gameSizes");
        sizes != j.end() && sizes->is_array()) {
        for (const auto& item : *sizes) {
            if (!item.is_object()) continue;
            std::uint64_t titleId = 0;
            const std::string encoded = item.value("titleId", std::string());
            if (!hexToTitleId(encoded, titleId) || titleId == 0) continue;
            const int columns = item.value("columns", 1);
            const int rows = item.value("rows", 1);
            if (steamgriddb::slots::isKnownGameTileSize(columns, rows))
                m_gameSizes[titleId] = {columns, rows};
        }
    }

    auto readSlots = [&](const char* key, std::vector<std::uint64_t>& out) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_array())
            return;
        for (const auto& v : *it) {
            uint64_t tid = 0;
            if (v.is_string()) {
                std::string s = v.get<std::string>();
                if (!hexToTitleId(s, tid))
                    tid = 0;
            } else if (v.is_number_unsigned()) {
                tid = v.get<uint64_t>();
            } else if (v.is_number_integer()) {
                auto raw = v.get<int64_t>();
                tid = raw > 0 ? (uint64_t)raw : 0;
            }
            out.push_back(tid);
        }
    };
    readSlots("slots", m_layoutSlots);
    readSlots("portraitSlots", m_portraitLayoutSlots);

    m_sideRail = switchu::siderail::makeDefaultState();
    auto readRail = [&](const char* key, switchu::siderail::Side& side) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_array())
            return;
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            if (i >= static_cast<int>(it->size()))
                break;
            const auto& v = (*it)[static_cast<std::size_t>(i)];
            if (v.is_string())
                side[static_cast<std::size_t>(i)] =
                    switchu::siderail::slotFromToken(v.get<std::string>());
            else
                side[static_cast<std::size_t>(i)] = switchu::siderail::Slot::makeEmpty();
        }
    };
    if (j.contains("sideRailLeft") || j.contains("sideRailRight")) {
        readRail("sideRailLeft", m_sideRail.left);
        readRail("sideRailRight", m_sideRail.right);
    }
    if (const auto it = j.find("sideRailUsePackTint"); it != j.end() && it->is_boolean())
        m_sideRail.usePackTint = it->get<bool>();
    if (const auto tinted = j.find("sideRailTitlePackTint");
        tinted != j.end() && tinted->is_array()) {
        m_sideRail.titlePackTint.clear();
        for (const auto& v : *tinted) {
            if (!v.is_string())
                continue;
            std::uint64_t tid = 0;
            if (hexToTitleId(v.get<std::string>(), tid) && tid != 0)
                m_sideRail.titlePackTint.insert(tid);
        }
    }
}

void WiiUMenuApp::saveMenuLayout() {
    if (portraitLayoutDerived() && !m_derivedPortraitSlots.empty())
        projectLinkedPortraitLayout(true);
    else
        projectLinkedPortraitLayout();
    std::error_code ec;
    std::filesystem::create_directory("sdmc:/config", ec);
    ec.clear();
    std::filesystem::create_directory("sdmc:/config/SwitchU", ec);

    auto writeSlots = [&](const char* key, const std::vector<std::uint64_t>& slots,
                          nlohmann::json& j) {
        j[key] = nlohmann::json::array();
        for (uint64_t tid : slots) {
            if (tid == 0)
                j[key].push_back("0");
            else
                j[key].push_back(titleIdToHex(tid));
        }
    };

    nlohmann::json j;
    j["version"] = 1;
    writeSlots("slots", m_layoutSlots, j);
    writeSlots("portraitSlots", m_portraitLayoutSlots, j);
    j["gameSizes"] = nlohmann::json::array();
    for (const auto& [titleId, size] : m_gameSizes) {
        if (size == switchu::widgets::WidgetSize{1, 1}) continue;
        j["gameSizes"].push_back({
            {"titleId", titleIdToHex(titleId)},
            {"columns", size.columns},
            {"rows", size.rows},
        });
    }
    {
        j["sideRailLeft"] = nlohmann::json::array();
        j["sideRailRight"] = nlohmann::json::array();
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            j["sideRailLeft"].push_back(
                switchu::siderail::slotToToken(m_sideRail.left[static_cast<std::size_t>(i)]));
            j["sideRailRight"].push_back(
                switchu::siderail::slotToToken(m_sideRail.right[static_cast<std::size_t>(i)]));
        }
        j["sideRailUsePackTint"] = m_sideRail.usePackTint;
        j["sideRailTitlePackTint"] = nlohmann::json::array();
        for (std::uint64_t tid : m_sideRail.titlePackTint)
            j["sideRailTitlePackTint"].push_back(titleIdToHex(tid));
    }

    std::ofstream f(kLayoutPath, std::ios::trunc);
    if (!f.is_open())
        return;
    f << j.dump(2);
    m_layoutDirty = false;
}

void WiiUMenuApp::remountSidebarButtons() {
    if (m_leftSidebar) {
        m_leftSidebar->clearChildren();
        for (auto& btn : m_sidebar.leftButtons())
            m_leftSidebar->addChild(btn);
    }
    if (m_rightSidebar) {
        m_rightSidebar->clearChildren();
        for (auto& btn : m_sidebar.rightButtons())
            m_rightSidebar->addChild(btn);
    }
#ifdef SWITCHU_MENU
    // Plus on every rail button (not only Album) → Properties chord.
    auto wirePlus = [this](const std::shared_ptr<AppletButton>& btn) {
        if (!btn) return;
        btn->removeAction(static_cast<uint64_t>(nxui::Button::Plus));
        btn->addAction(static_cast<uint64_t>(nxui::Button::Plus), [this]() {
            if (handleAccessibilityToggleCombo())
                return;
            armHomeChordShortcut(HomeChordShortcut::Properties);
        });
    };
    for (auto& btn : m_sidebar.leftButtons())
        wirePlus(btn);
    for (auto& btn : m_sidebar.rightButtons())
        wirePlus(btn);
#endif
    configureDynamicLineNavigation(false);
    applySideRailVisibility();
}

void WiiUMenuApp::invalidateSideRailPackTintedFaces() {
    for (std::uint64_t tid : m_sideRail.titlePackTint) {
        m_sideRailTitleIcons.erase(tid);
        m_sideRailTitleContrastMasks.erase(tid);
        m_sideRailTitleIconKeys.erase(tid);
    }
    for (int i = 0; i < static_cast<int>(switchu::siderail::SystemId::Count); ++i) {
        const std::uint64_t tid = switchu::siderail::systemTitleId(
            static_cast<switchu::siderail::SystemId>(i));
        m_sideRailTitleIcons.erase(tid);
        m_sideRailTitleContrastMasks.erase(tid);
        m_sideRailTitleIconKeys.erase(tid);
    }
}

nxui::Texture* WiiUMenuApp::sideRailTintedTitleFace(std::uint64_t titleId) {
    if (titleId == 0 || !switchu::siderail::titlePackTintEffective(m_sideRail, titleId))
        return nullptr;
    // Ensure the bake exists (sync loads all pins; cheap if already cached).
    syncSideRailTitleIcons();
    auto it = m_sideRailTitleIcons.find(titleId);
    if (it == m_sideRailTitleIcons.end() || !it->second || !it->second->valid())
        return nullptr;
    return it->second.get();
}

IconStreamer::DecodedIcon WiiUMenuApp::decodeRailTitleFace(std::uint64_t titleId) const {
    IconStreamer::DecodedIcon decoded;
    if (titleId == 0)
        return decoded;

    const bool folderFace = isFolderTitleId(titleId);
    const switchu::folders::Folder* folder = nullptr;
    if (folderFace) {
        folder = m_folderStore.find(folderIdFromTitleId(titleId));
        if (!folder)
            return decoded;
    }
    const std::uint64_t artId = folderFace ? titleId : cartridgeHomeArtworkTitleId(titleId);
    if (!folderFace && artId == 0)
        return decoded;

    auto readFile = [](const std::string& path) {
        std::vector<std::uint8_t> bytes;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in.is_open())
            return bytes;
        const std::streamoff size = in.tellg();
        if (size <= 0 || size > (64ll << 20))
            return bytes;
        in.seekg(0);
        bytes.resize(static_cast<std::size_t>(size));
        if (!switchu::io::readChunked(in, bytes.data(), bytes.size()))
            bytes.clear();
        return bytes;
    };

    const bool system = switchu::siderail::isSystemTitleId(titleId);
    const std::string path = system ? std::string()
                                    : SteamGridDbManager::railFacePath(artId);
    const bool railCrop = !system && SteamGridDbManager::hasRailPresentation(artId);
    const bool inheritCrop = !system && !SteamGridDbManager::hasRail(artId)
        && SteamGridDbManager::hasSlotPresentation(
            artId, steamgriddb::slots::kSquareSmallCols,
            steamgriddb::slots::kSquareSmallRows);
    if (!path.empty() && (railCrop || inheritCrop)) {
        const auto p = railCrop
            ? SteamGridDbManager::railPresentation(artId)
            : SteamGridDbManager::slotPresentation(
                  artId, steamgriddb::slots::kSquareSmallCols,
                  steamgriddb::slots::kSquareSmallRows);
        auto image = steamgriddb::artwork::decode(
            path, 160, 160, p.fill, p.focusX, p.focusY, p.activeZoom(),
            /*writeCache=*/false);
        decoded.rgba = std::move(image.rgba);
        decoded.w = image.width;
        decoded.h = image.height;
        if (!decoded.rgba.empty())
            return decoded;
    }
    std::vector<std::uint8_t> compressed;
    if (!path.empty())
        compressed = readFile(path);
    if (compressed.empty() && !system && artId != titleId) {
        compressed = readFile(SteamGridDbManager::gridSquarePath(artId));
        if (compressed.empty())
            compressed = readFile(SteamGridDbManager::iconPath(artId));
    }
    if (compressed.empty())
        compressed = AppListLoader::loadIconData(artId, false);
    if (!compressed.empty())
        decoded = IconStreamer::decodeIconData(compressed);
    if (!folderFace || (!decoded.rgba.empty() && decoded.w > 0 && decoded.h > 0))
        return decoded;

    // Rail pins are always 1×1. A 2×3 single-row mosaic would fill the
    // 160×160 button with six tiny icons; match a 1×1 HOME folder instead.
    const std::uint64_t coverId = switchu::folders::firstCoverTitleId(*folder);
    if (coverId == 0)
        return decoded;
    compressed = AppListLoader::loadIconData(coverId, false);
    if (compressed.empty()) {
        const std::string iconPath = SteamGridDbManager::iconPath(coverId);
        if (!iconPath.empty())
            compressed = readFile(iconPath);
    }
    if (!compressed.empty())
        decoded = IconStreamer::decodeIconData(compressed);
    return decoded;
}

void WiiUMenuApp::syncSideRailTitleIcons() {
    // Custom / title faces reuse the pack's own HSL pivots. White and gray
    // pixels stay neutral so a plate does not pick up a fake hue.
    const switchu::icons::FollowPackTintRequest followTint =
        makeFollowPackTintRequest(m_config, resolvedIconPackId(), m_activeColors);

    auto tintKey = [&followTint](bool applyPackTint) -> std::string {
        const auto& hsl = followTint.pack;
        if (!applyPackTint || (!hsl.enabled && !hsl.flatten && !hsl.grayscale))
            return "raw";
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "follow:%.4f:%.4f:%.4f:%d:%d:%d:%.3f:%.3f:%.3f",
                      hsl.hue, hsl.sat, hsl.light,
                      hsl.flatten ? 1 : 0, hsl.grayscale ? 1 : 0,
                      followTint.matchTheme ? 1 : 0,
                      followTint.accentH, followTint.accentS, followTint.accentL);
        return buf;
    };

    auto loadRailFace = [this, &followTint, &tintKey](std::uint64_t tid,
                                                   bool applyPackTint) -> nxui::Texture* {
        std::string key = tintKey(applyPackTint);
        if (isCartridgeSlotTitleId(tid)) {
            key += ":cart:";
            key += std::to_string(cartridgeHomeArtworkTitleId(tid));
        }
        auto found = m_sideRailTitleIcons.find(tid);
        auto keyIt = m_sideRailTitleIconKeys.find(tid);
        if (found != m_sideRailTitleIcons.end()
            && found->second && found->second->valid()
            && keyIt != m_sideRailTitleIconKeys.end()
            && keyIt->second == key)
            return found->second.get();
        namespace snap = switchu::return_snapshot;
        IconStreamer::DecodedIcon decoded;
        std::string snapKey;
        std::uint64_t snapStamp = 0;
        if (!isFolderTitleId(tid) && !isCartridgeSlotTitleId(tid) && snap::active()) {
            const std::uint64_t artTid = cartridgeHomeArtworkTitleId(tid);
            const std::string iconPath = artTid == 0
                ? std::string()
                : SteamGridDbManager::iconPath(artTid);
            const std::string dir = iconPath.empty()
                ? std::string()
                : iconPath.substr(0, iconPath.rfind('/'));
            const std::uint64_t art = dir.empty() ? 0 : snap::dirStamp(dir);
            if (art != 0) {
                snapKey = dir + "/|rail";
                snapStamp = art ^ (snap::fileStamp(switchu::control_cache::iconPath(tid)) << 20);
                if (snapStamp == 0)
                    snapStamp = 1;
            }
        }
        snap::Blob missing;
        if (snapStamp != 0 && snap::get(snapKey + "|none", snapStamp, missing))
            return nullptr;
        snap::Rgba cached;
        if (snapStamp != 0 && snap::getRgba(snapKey, snapStamp, cached)) {
            decoded.rgba = std::move(cached.pixels);
            decoded.w = cached.w;
            decoded.h = cached.h;
        } else {
            decoded = decodeRailTitleFace(tid);
            if (snapStamp != 0) {
                if (decoded.rgba.empty() || decoded.w <= 0 || decoded.h <= 0) {
                    snap::put(snapKey + "|none", snapStamp, snap::Blob{1});
                } else {
                    cached.w = decoded.w;
                    cached.h = decoded.h;
                    cached.pixels = decoded.rgba;
                    snap::putRgba(snapKey, snapStamp, cached);
                }
            }
        }
        if (decoded.rgba.empty() || decoded.w <= 0 || decoded.h <= 0)
            return nullptr;
        // Contrast twin from pre-shift pixels (same as pack colour glyphs).
        std::vector<std::uint8_t> maskRgba = decoded.rgba;
        switchu::icons::buildColourContrastMaskInPlace(
            maskRgba.data(), decoded.w, decoded.h);
        if (applyPackTint)
            switchu::icons::applyFollowPackTintToRgba(
                decoded.rgba.data(), decoded.w, decoded.h, followTint);
        auto tex = std::make_unique<nxui::Texture>();
        if (!tex->loadFromPixels(app().gpu(), app().renderer(),
                                 decoded.rgba.data(), decoded.w, decoded.h))
            return nullptr;
        auto maskTex = std::make_unique<nxui::Texture>();
        if (maskTex->loadFromPixels(app().gpu(), app().renderer(),
                                    maskRgba.data(), decoded.w, decoded.h))
            m_sideRailTitleContrastMasks[tid] = std::move(maskTex);
        else
            m_sideRailTitleContrastMasks.erase(tid);
        nxui::Texture* raw = tex.get();
        m_sideRailTitleIcons[tid] = std::move(tex);
        m_sideRailTitleIconKeys[tid] = key;
        return raw;
    };

    auto titleContrast = [this](std::uint64_t tid) -> nxui::Texture* {
        auto it = m_sideRailTitleContrastMasks.find(tid);
        if (it == m_sideRailTitleContrastMasks.end() || !it->second
            || !it->second->valid())
            return nullptr;
        return it->second.get();
    };

    for (const switchu::siderail::Side* side : {&m_sideRail.left, &m_sideRail.right}) {
        for (const auto& slot : *side) {
            if (slot.isTitle() && slot.titleId != 0) {
                const std::uint64_t tid = slot.titleId;
                auto& i18n = nxui::I18n::instance();
                if (!isFolderTitleId(tid) && m_giftStore.isGifted(tid)) {
                    // Wrapped gifts: gift overlay + real face underneath for reveal.
                    m_sidebar.setTitleLabel(tid, i18n.tr("gift.title", "Gift"));
                    const bool tint =
                        switchu::siderail::titlePackTintEffective(m_sideRail, tid);
                    if (nxui::Texture* tex = loadRailFace(tid, tint))
                        m_sidebar.setTitleIcon(tid, tex, titleContrast(tid));
                    if (AppletButton* btn = m_sidebar.findButtonForTitle(tid)) {
                        btn->setGifted(true);
                        btn->setGiftTexture(m_giftTex.valid() ? &m_giftTex : nullptr);
                        btn->setAccessibilityLabel(i18n.tr("gift.title", "Gift"));
                        btn->setAccessibilityHint(i18n.tr(
                            "accessibility.hints.gift",
                            "A to unwrap. Plus for gift options."));
                        btn->setSuspended(false);
                    }
                    continue;
                }
                // Prefer the catalog/folder name so the caption never stays hex.
                if (isFolderTitleId(tid)) {
                    if (const auto* folder = m_folderStore.find(folderIdFromTitleId(tid)))
                        m_sidebar.setTitleLabel(tid, folder->name);
                } else {
                    for (const auto& app : m_allApps) {
                        if (app.titleId == tid && !app.title.empty()) {
                            m_sidebar.setTitleLabel(tid, app.title);
                            break;
                        }
                    }
                }
                if (AppletButton* btn = m_sidebar.findButtonForTitle(tid)) {
                    btn->setGifted(false);
                    btn->setGiftTexture(nullptr);
                }
                const bool tint = !isFolderTitleId(tid)
                    && switchu::siderail::titlePackTintEffective(m_sideRail, tid);
                if (nxui::Texture* tex = loadRailFace(tid, tint))
                    m_sidebar.setTitleIcon(tid, tex, titleContrast(tid));
                else if (isCartridgeSlotTitleId(tid)
                         && cartridgeHomeArtworkTitleId(tid) == 0)
                    m_sidebar.setTitleIcon(tid, nullptr, nullptr);
                continue;
            }
            if (!slot.isSystem() || slot.systemId >= switchu::siderail::SystemId::Count)
                continue;
            // Custom SGDB/local icon for system chrome (same cache as titles).
            // System chrome follows global side-rail pack tint.
            // Leave pack/WebP alone when there is no override.
            const std::uint64_t tid =
                switchu::siderail::systemTitleId(slot.systemId);
            if (nxui::Texture* tex = loadRailFace(tid, m_sideRail.usePackTint)) {
                m_sidebar.setSystemIcon(slot.systemId, tex);
                // Custom system faces also need Adaptive contrast (pack tint or not).
                if (AppletButton* btn = m_sidebar.findButtonForSystem(slot.systemId)) {
                    if (nxui::Texture* mask = titleContrast(tid)) {
                        btn->setIconContrastMask(mask);
                        btn->setColourContrastAdapt(
                            m_config.iconContrastAdapt
                            && presentationLayoutMode() == AppLayoutMode::DynamicLine
                            && m_steamGridDbBackdrop
                            && m_steamGridDbBackdrop->hasDisplayedHero());
                    }
                }
            }
        }
    }
    // Remount / icon sync rebuilds buttons — reapply suspended chrome.
    setSuspendedIconVisuals(m_launcher.suspendedTitleId());
}

bool WiiUMenuApp::pruneMissingSideRailTitles() {
    // A failed catalog read can compose an empty list. Do not treat that as
    // "every pin was uninstalled" and wipe the rails.
    if (m_allApps.empty())
        return false;

    std::unordered_set<std::uint64_t> live;
    live.reserve(m_allApps.size());
    for (const auto& app : m_allApps) {
        if (app.titleId != 0)
            live.insert(app.titleId);
    }
    for (const auto& folder : m_folderStore.all())
        live.insert(folderTitleId(folder.id));
    if (unifiedCartridgeEnabled())
        live.insert(kCartridgeSlotTitleId);


    std::vector<std::uint64_t> missing;
    for (const switchu::siderail::Side* side : {&m_sideRail.left, &m_sideRail.right}) {
        for (const auto& slot : *side) {
            if (slot.isTitle() && slot.titleId != 0
                && live.find(slot.titleId) == live.end())
                missing.push_back(slot.titleId);
        }
    }

    bool changed = false;
    for (const std::uint64_t titleId : missing) {
        if (!switchu::siderail::clearTitle(m_sideRail, titleId))
            continue;
        m_sideRailTitleIcons.erase(titleId);
        m_sideRailTitleContrastMasks.erase(titleId);
        m_sideRailTitleIconKeys.erase(titleId);
        changed = true;
        DebugLog::log("[siderail] dropped missing title %016llX",
                      static_cast<unsigned long long>(titleId));
    }
    if (changed)
        m_layoutDirty = true;
    return changed;
}

void WiiUMenuApp::refreshSideRailAfterCatalog() {
    const bool sidebarReady = !m_sidebar.leftButtons().empty()
        || !m_sidebar.rightButtons().empty();
    if (!sidebarReady) {
        m_sideRailNeedsRemount = false;
        return;
    }
    if (m_sideRailNeedsRemount) {
        m_sideRailNeedsRemount = false;
        applySideRailState(false);
        if (!isCurrentFocusableWidget(focusManager().current()))
            ensureHomeTitleFocus();
        return;
    }
    // Gift wrap / unwrap lives in the store; rail faces only restyle on sync.
    syncSideRailTitleIcons();
}

void WiiUMenuApp::applySideRailState(bool rebuildGrid) {
    // Do not compact here — holes keep stock seats free so Show can restore
    // Album/Mii/Settings (L) and Controllers/Themes/Sleep (R). Move still packs.
    m_sidebar.setState(m_sideRail);
    remountSidebarButtons();
    // Rebuild rebinds &m_icons / title faces. Skip pack reload unless cache was
    // explicitly invalidated (icon pack / theme change).
    if (!m_sidebar.assetsLoaded())
        reloadSidebarIcons();
    syncSideRailTitleIcons();
    if (rebuildGrid && m_openFolderId == 0)
        applyDisplayModel(buildRootFolderModel(), 0, false);
    applySideRailVisibility();
    m_layoutDirty = true;
}

bool WiiUMenuApp::sideRailsShown() const {
    return !m_config.hideSideRails && m_openFolderId == 0;
}

float WiiUMenuApp::portraitRailBottomY() const {
    if (!sideRailsShown())
        return m_homeLayout.sidebarBottomY();
    float bottom = 0.f;
    bool any = false;
    auto consider = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons) {
        for (const auto& btn : buttons) {
            if (!btn || !btn->isVisible())
                continue;
            const nxui::Rect r = btn->rect();
            if (r.height < 1.f)
                continue;
            bottom = std::max(bottom, r.y + r.height);
            any = true;
        }
    };
    consider(m_sidebar.leftButtons());
    consider(m_sidebar.rightButtons());
    return any ? bottom : m_homeLayout.sidebarBottomY();
}

std::string WiiUMenuApp::catalogTitleFor(std::uint64_t titleId) const {
    if (isCartridgeSlotTitleId(titleId)) {
        if (const AppEntry* cart = insertedGameCard())
            return cart->title;
        return nxui::I18n::instance().tr("game.cartridge_slot", "Game Card");
    }
    const auto it = m_catalogTitles.find(titleId);
    if (it != m_catalogTitles.end() && !it->second.empty())
        return it->second;
    for (const auto& app : m_allApps) {
        if (app.titleId == titleId && !app.title.empty())
            return app.title;
    }
    return {};
}

const AppEntry* WiiUMenuApp::insertedGameCard() const {
    for (const auto& app : m_allApps) {
        if (app.isGameCardInserted())
            return &app;
    }
    return nullptr;
}

bool WiiUMenuApp::hidesClassicGameCard(const AppEntry& app) const {
    return unifiedCartridgeEnabled() && app.isGameCard();
}

AppEntry WiiUMenuApp::makeCartridgeSlotEntry() const {
    AppEntry entry;
    entry.id = "cartridge-slot";
    entry.titleId = kCartridgeSlotTitleId;
    entry.kind = GridEntryKind::Application;
    if (const AppEntry* cart = insertedGameCard()) {
        entry.title = cart->title;
        entry.englishTitle = cart->englishTitle;
        entry.englishTitleResolved = cart->englishTitleResolved;
        entry.viewFlags = cart->viewFlags;
        entry.userRequired = cart->userRequired;
        entry.startupUserKnown = cart->startupUserKnown;
        entry.startupUserAccount = cart->startupUserAccount;
        entry.startupUserAccountOption = cart->startupUserAccountOption;
        entry.iconTexIndex = cart->iconTexIndex;
    } else {
        entry.title = nxui::I18n::instance().tr("game.cartridge_slot", "Game Card");
        entry.viewFlags = switchu::ns::AppViewFlag_IsGameCard;
    }
    const auto size = gameGridSize(entry.titleId, m_appLayoutMode);
    entry.widgetColumns = size.columns;
    entry.widgetRows = size.rows;
    return entry;
}

std::uint64_t WiiUMenuApp::cartridgeArtworkTitleId(std::uint64_t titleId) const {
    if (!unifiedCartridgeEnabled())
        return titleId;
    if (isCartridgeSlotTitleId(titleId)) {
        if (const AppEntry* cart = insertedGameCard())
            return cart->titleId;
        return titleId;
    }
    return titleId;
}

std::uint64_t WiiUMenuApp::cartridgeLaunchTitleId(std::uint64_t titleId) const {
    if (!isCartridgeSlotTitleId(titleId))
        return titleId;
    if (const AppEntry* cart = insertedGameCard())
        return cart->titleId;
    return titleId;
}

std::uint64_t WiiUMenuApp::cartridgeFocusTitleId(std::uint64_t titleId) const {
    if (!unifiedCartridgeEnabled() || titleId == 0)
        return titleId;
    for (const auto& app : m_allApps) {
        if (app.titleId == titleId && app.isGameCard())
            return kCartridgeSlotTitleId;
    }
    return titleId;
}

void WiiUMenuApp::ensureCartridgeSlotDefaultArtwork() {
    const std::string bundled = std::string(SD_ASSETS) + "/icons/cartridge-slot/";
    std::error_code ec;
    std::filesystem::create_directories(
        std::string(SteamGridDbManager::kCacheRoot) + "/F400000000000001", ec);
    auto copyBundledArt = [](const std::string& src, const std::string& dest) {
        std::ifstream input(src, std::ios::binary | std::ios::ate);
        if (!input.is_open())
            return false;
        const std::streamoff size = input.tellg();
        if (size <= 0 || size > (64ll << 20))
            return false;
        input.seekg(0);
        std::vector<char> bytes(static_cast<std::size_t>(size));
        if (!switchu::io::readChunked(input, bytes.data(), bytes.size()))
            return false;
        const std::string tmp = dest + ".tmp";
        {
            std::ofstream output(tmp, std::ios::binary | std::ios::trunc);
            if (!output.is_open()
                || !switchu::io::writeChunked(output, bytes.data(), bytes.size()))
                return false;
        }
        std::error_code copyEc;
        std::filesystem::remove(dest, copyEc);
        std::filesystem::rename(tmp, dest, copyEc);
        if (copyEc)
            return false;
        return std::filesystem::is_regular_file(dest, copyEc)
            && std::filesystem::file_size(dest, copyEc)
                == static_cast<std::uintmax_t>(size);
    };
    auto installIfMissing = [&](const char* bundledName, const std::string& dest) {
        if (std::filesystem::is_regular_file(dest, ec)
            && std::filesystem::file_size(dest, ec) > 0)
            return false;
        const std::string src = bundled + bundledName;
        if (!std::filesystem::is_regular_file(src, ec)
            || std::filesystem::file_size(src, ec) <= 0)
            return false;
        std::filesystem::create_directories(
            std::filesystem::path(dest).parent_path(), ec);
        return copyBundledArt(src, dest);
    };
    bool wrote = false;
    wrote |= installIfMissing("icon.png", SteamGridDbManager::gridSquarePath(kCartridgeSlotTitleId));
    wrote |= installIfMissing("icon.png", SteamGridDbManager::iconPath(kCartridgeSlotTitleId));
    wrote |= installIfMissing("poster.png", SteamGridDbManager::posterPath(kCartridgeSlotTitleId));
    wrote |= installIfMissing("wide.png", SteamGridDbManager::gridWidePath(kCartridgeSlotTitleId));
    // Hero stays empty by default, like Logo. Drop a leftover bundled hero once
    // per session so model rebuilds are not stuck reading both files.
    if (!m_cartridgeSlotHeroChecked) {
        m_cartridgeSlotHeroChecked = true;
        const std::string slotHero = SteamGridDbManager::heroPath(kCartridgeSlotTitleId);
        const std::string bundledHero = bundled + "hero.png";
        auto sameFile = [](const std::string& a, const std::string& b) {
            std::error_code sizeEc;
            if (!std::filesystem::is_regular_file(a, sizeEc)
                || !std::filesystem::is_regular_file(b, sizeEc))
                return false;
            const auto sizeA = std::filesystem::file_size(a, sizeEc);
            const auto sizeB = std::filesystem::file_size(b, sizeEc);
            if (sizeEc || sizeA != sizeB || sizeA == 0)
                return false;
            std::ifstream left(a, std::ios::binary);
            std::ifstream right(b, std::ios::binary);
            if (!left.is_open() || !right.is_open())
                return false;
            constexpr std::size_t kBuf = 16 * 1024;
            std::vector<char> bufA(kBuf);
            std::vector<char> bufB(kBuf);
            std::uintmax_t leftSize = sizeA;
            while (leftSize > 0) {
                const std::size_t n = static_cast<std::size_t>(
                    std::min<std::uintmax_t>(kBuf, leftSize));
                left.read(bufA.data(), static_cast<std::streamsize>(n));
                right.read(bufB.data(), static_cast<std::streamsize>(n));
                if (!left || !right
                    || !std::equal(bufA.begin(), bufA.begin() + static_cast<std::ptrdiff_t>(n),
                                   bufB.begin()))
                    return false;
                leftSize -= n;
            }
            return true;
        };
        if (sameFile(slotHero, bundledHero)
            && SteamGridDbManager::clearArtwork(kCartridgeSlotTitleId,
                                                SteamGridDbManager::ArtworkKind::Hero)) {
            wrote = true;
            DebugLog::log("[gamecard] cleared bundled empty-slot hero");
        }
    }
    if (wrote) {
        SteamGridDbManager::invalidateArtPresence();
        switchu::commitSdCard("cartridge slot defaults");
        DebugLog::log("[gamecard] installed default empty-slot artwork");
    }
}

std::uint64_t WiiUMenuApp::cartridgeHomeArtworkTitleId(std::uint64_t titleId) const {
    const std::uint64_t artId = cartridgeArtworkTitleId(titleId);
    if (isCartridgeSlotTitleId(artId) && !m_config.cartridgeEmptyArt)
        return 0;
    return artId;
}

void WiiUMenuApp::rememberCartridgeHomeArt() {
    if (!unifiedCartridgeEnabled()) {
        m_cartridgeHomeArtKnown = false;
        m_lastCartridgeHomeArtId = 0;
        return;
    }
    m_lastCartridgeHomeArtId = cartridgeHomeArtworkTitleId(kCartridgeSlotTitleId);
    m_cartridgeHomeArtKnown = true;
}

bool WiiUMenuApp::captureCartridgeSlotSwap(std::uint64_t previousArtId, bool inserting) {
    m_cartridgeSwapTexture.reset();
    m_cartridgeSwapPending = false;
    if (!unifiedCartridgeEnabled() || !m_grid)
        return false;

    GlossyIcon* slot = nullptr;
    for (const auto& icon : m_grid->allIcons()) {
        if (icon && isCartridgeSlotTitleId(icon->titleId())) {
            slot = icon.get();
            break;
        }
    }
    const bool onRail = switchu::siderail::holdsTitle(m_sideRail, kCartridgeSlotTitleId);
    if (!slot && !onRail)
        return false;

    m_cartridgeSwapInsert = inserting;
    if (previousArtId == 0)
        return true;
    if (!slot && m_cartridgeRailSwapTexture && m_cartridgeRailSwapTexture->valid())
        return true;

    const bool singleRow = m_openFolderId == 0
        && m_appLayoutMode == AppLayoutMode::DynamicLine;
    const auto size = (m_openFolderId != 0 || singleRow)
        ? switchu::widgets::WidgetSize{1, 1}
        : artworkFaceSize(kCartridgeSlotTitleId);
    // Match the face HOME is drawing. Square 1×1 / 2×2 tiles use GridSquare
    // or the catalog icon — never a leftover Poster, or eject lifts the wrong art.
    const bool tall = singleRow || switchu::widgets::isTallPosterGameTile(size);
    const bool wide = !tall && switchu::widgets::isLandscapeWideGameTile(size);
    std::vector<std::string> paths;
    if (tall)
        paths.push_back(SteamGridDbManager::posterPath(previousArtId));
    else if (wide)
        paths.push_back(SteamGridDbManager::gridWidePath(previousArtId));
    else {
        paths.push_back(SteamGridDbManager::gridSquarePath(previousArtId));
        paths.push_back(SteamGridDbManager::iconPath(previousArtId));
    }

    auto texture = std::make_unique<nxui::Texture>();
    bool uploaded = false;
    for (const auto& path : paths) {
        if (path.empty() || !std::filesystem::exists(path))
            continue;
        if (steamgriddb::artwork::uploadFileBc7(
                *texture, app().gpu(), app().renderer(), path, 512,
                "gamecard-swap", previousArtId)
            && texture->valid()) {
            uploaded = true;
            break;
        }
    }
    if (!uploaded && !wide) {
        const bool preferPoster = tall;
        const auto data = AppListLoader::loadIconData(
            previousArtId, preferPoster, size.columns, size.rows);
        if (!data.empty()) {
            const auto decoded = IconStreamer::decodeIconDataCached(
                previousArtId, data, preferPoster ? "poster" : "icon");
            uploaded = IconStreamer::uploadDecodedIcon(
                *texture, app().gpu(), app().renderer(), decoded)
                && texture->valid();
        }
    }
    if (!uploaded) {
        DebugLog::log("[gamecard] insert/eject face snapshot missed art=%016lX",
                      static_cast<unsigned long>(previousArtId));
        return true;
    }
    m_cartridgeSwapTexture = std::move(texture);
    return true;
}

void WiiUMenuApp::beginCartridgeSlotSwap() {
    if (!m_cartridgeSwapPending || !m_grid) {
        m_cartridgeSwapPending = false;
        rememberCartridgeHomeArt();
        return;
    }
    m_cartridgeSwapPending = false;
    bool started = false;
    for (const auto& icon : m_grid->allIcons()) {
        if (!icon || !isCartridgeSlotTitleId(icon->titleId()))
            continue;
        icon->startCartridgeFaceSwap(m_cartridgeSwapTexture.get(), m_cartridgeSwapInsert);
        started = true;
        DebugLog::log("[gamecard] %s face swap",
                      m_cartridgeSwapInsert ? "insert" : "eject");
        break;
    }
    if (AppletButton* btn = m_sidebar.findButtonForTitle(kCartridgeSlotTitleId)) {
        nxui::Texture* from = nullptr;
        if (m_cartridgeRailSwapTexture && m_cartridgeRailSwapTexture->valid())
            from = m_cartridgeRailSwapTexture.get();
        else if (m_cartridgeSwapTexture && m_cartridgeSwapTexture->valid())
            from = m_cartridgeSwapTexture.get();
        btn->startCartridgeFaceSwap(from, m_cartridgeSwapInsert);
        started = true;
        DebugLog::log("[gamecard] %s rail face swap",
                      m_cartridgeSwapInsert ? "insert" : "eject");
    }
    if (!started) {
        rememberCartridgeHomeArt();
        return;
    }
    if (!m_cartridgeSwapInsert)
        m_audio.playSfx(Sfx::Activate);
    else
        m_cartridgeInsertClickPending = true;
    rememberCartridgeHomeArt();
}

void WiiUMenuApp::releaseCartridgeSlotSwapIfIdle() {
    if (m_grid) {
        for (const auto& icon : m_grid->allIcons()) {
            if (icon && icon->cartridgeFaceSwapActive())
                return;
        }
    }
    if (AppletButton* btn = m_sidebar.findButtonForTitle(kCartridgeSlotTitleId)) {
        if (btn->cartridgeFaceSwapActive())
            return;
    }
    m_cartridgeSwapTexture.reset();
    m_cartridgeRailSwapTexture.reset();
    if (m_cartridgeInsertClickPending) {
        m_cartridgeInsertClickPending = false;
        m_audio.playSfx(Sfx::Activate);
    }
}

void WiiUMenuApp::invalidateCartridgeRailFace() {
    auto it = m_sideRailTitleIcons.find(kCartridgeSlotTitleId);
    if (it != m_sideRailTitleIcons.end() && it->second)
        m_cartridgeRailSwapTexture = std::move(it->second);
    else
        m_cartridgeRailSwapTexture.reset();
    m_sideRailTitleIcons.erase(kCartridgeSlotTitleId);
    m_sideRailTitleContrastMasks.erase(kCartridgeSlotTitleId);
    m_sideRailTitleIconKeys.erase(kCartridgeSlotTitleId);
}

void WiiUMenuApp::maybeFetchCartridgeArtwork() {
    if (!m_config.cartridgeAutoArtwork || !m_config.steamGridDbEnabled)
        return;
    if (m_config.steamGridDbApiKey.empty())
        return;
    const AppEntry* cart = insertedGameCard();
    if (!cart || cart->title.empty())
        return;
    // Same kinds as Settings → SteamGridDB → Missing art scan. Squares/icons
    // stay catalog faces; the bulk scan does not download those either.
    SteamGridDbManager::ScrapeKinds kinds;
    kinds.heroes = m_config.steamGridDbScanHeroes
        && m_config.steamGridDbHeroQuality != 0;
    kinds.logos = m_config.steamGridDbScanLogos;
    kinds.posters = m_config.steamGridDbScanPosters;
    kinds.gridWide = m_config.steamGridDbScanGridWide;
    if (!(kinds.heroes || kinds.logos || kinds.posters || kinds.gridWide))
        return;
    const bool missingPoster = kinds.posters
        && !SteamGridDbManager::hasPoster(cart->titleId);
    const bool missingWide = kinds.gridWide
        && !SteamGridDbManager::hasGridWide(cart->titleId);
    const bool missingHero = kinds.heroes
        && !SteamGridDbManager::hasHeroFile(cart->titleId);
    const bool missingLogo = kinds.logos
        && !SteamGridDbManager::hasLogoFile(cart->titleId);
    if (!missingPoster && !missingWide && !missingHero && !missingLogo)
        return;
    if (m_steamGridDb.running() || m_steamGridDbBrowseFuture.valid()
        || m_steamGridDbApplyFuture.valid())
        return;
    std::vector<AppEntry> scrapeApps{*cart};
    if (!m_steamGridDb.start(m_config.steamGridDbApiKey, scrapeApps, kinds)) {
        DebugLog::log("[gamecard] artwork scrape failed to start tid=%016lX",
                      static_cast<unsigned long>(cart->titleId));
        return;
    }
    m_steamGridDbWasRunning = true;
    DebugLog::log("[gamecard] fetching missing artwork for inserted cart 0x%016lX",
                  static_cast<unsigned long>(cart->titleId));
}

std::string WiiUMenuApp::displayTitleFor(std::uint64_t titleId,
                                         const std::string& catalogTitle) const {
    return m_titleNameStore.displayName(titleId, catalogTitle);
}

void WiiUMenuApp::applyTitleDisplayName(std::uint64_t titleId) {
    const std::string catalog = catalogTitleFor(titleId);
    const std::string shown = displayTitleFor(titleId, catalog);
    for (auto& app : m_allApps) {
        if (app.titleId == titleId) {
            app.title = shown;
            break;
        }
    }
    if (m_grid && !m_applyingDisplayModel) {
        if (m_openFolderId != 0)
            applyDisplayModel(buildOpenFolderModel(m_openFolderId), titleId, false, {}, true);
        else
            applyDisplayModel(buildRootFolderModel(), titleId, false, {}, true);
    }
    if (!m_giftStore.isGifted(titleId) && !shown.empty())
        m_sidebar.setTitleLabel(titleId, shown);
    if (m_titlePill) {
        auto* current = focusManager().current();
        if (current && current->tag() == "glossy_icon"
            && static_cast<GlossyIcon*>(current)->titleId() == titleId) {
            static_cast<GlossyIcon*>(current)->setTitle(shown);
            m_titlePill->setText(shown);
            m_titlePill->setVisible(true);
        } else if (isRailButton(current)) {
            if (AppletButton* btn = m_sidebar.findButtonForTitle(titleId)) {
                if (btn == current) {
                    m_titlePill->setText(shown);
                    m_titlePill->setVisible(true);
                }
            }
        }
    }
}

void WiiUMenuApp::applySideRailVisibility() {
    const bool show = sideRailsShown();
    if (m_leftSidebar)
        m_leftSidebar->setVisible(show);
    if (m_rightSidebar)
        m_rightSidebar->setVisible(show);
    auto applyButtons = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons,
                            const auto& metaAt) {
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            auto& btn = buttons[i];
            if (!btn)
                continue;
            if (!show) {
                btn->setVisible(false);
                btn->setFocusable(false);
                continue;
            }
            const auto* meta = metaAt(i);
            const bool empty = !meta || meta->kind == switchu::siderail::SlotKind::Empty;
            const bool hole = empty && m_sidebar.showEmptySlots();
            btn->setVisible(!empty || hole);
            btn->setFocusable(!empty || hole);
        }
    };
    applyButtons(m_sidebar.leftButtons(),
                 [this](std::size_t i) { return m_sidebar.leftButtonMeta(i); });
    applyButtons(m_sidebar.rightButtons(),
                 [this](std::size_t i) { return m_sidebar.rightButtonMeta(i); });
    wireProfileLockNavigation();
    configureDynamicLineNavigation(false);
}

void WiiUMenuApp::setHideSideRails(bool hidden) {
    if (m_config.hideSideRails == hidden)
        return;
    m_config.hideSideRails = hidden;
    m_config.save();
    if (m_themeShop)
        m_themeShop->setHideSideRailsState(hidden);
    if (hidden && m_editMode && m_editTargetRailSide >= 0) {
        m_editTargetRailSide = -1;
        m_editTargetRailSlot = -1;
        if (m_grid && m_editTargetIndex >= 0)
            m_grid->focusGlobalIndex(m_editTargetIndex, true);
    }
    applySideRailVisibility();
    if (hidden) {
        if (auto* focused = focusManager().current()) {
            for (const auto& btn : m_sidebar.leftButtons()) {
                if (btn && btn.get() == focused) {
                    focusHomeGridFallback();
                    break;
                }
            }
            for (const auto& btn : m_sidebar.rightButtons()) {
                if (btn && btn.get() == focused) {
                    focusHomeGridFallback();
                    break;
                }
            }
        }
    }
}

switchu::widgets::WidgetSize WiiUMenuApp::gameGridSize(
    std::uint64_t titleId, AppLayoutMode mode) const {
    if (mode == AppLayoutMode::DynamicLine) return {1, 1};
    if (unifiedCartridgeEnabled() && !isCartridgeSlotTitleId(titleId)) {
        if (const AppEntry* cart = insertedGameCard()) {
            if (titleId == cart->titleId)
                titleId = kCartridgeSlotTitleId;
        }
    }
    // Gifts are always 1×1 — no poster / wide spans while wrapped.
    if (m_giftStore.isGifted(titleId))
        return {1, 1};
    const auto found = m_gameSizes.find(titleId);
    if (found == m_gameSizes.end()) return {1, 1};
    const auto size = found->second;
    if (steamgriddb::slots::isKnownGameTileSize(size.columns, size.rows))
        return size;
    return {1, 1};
}

void WiiUMenuApp::applyMenuLayoutToPending(std::vector<PendingApp>& apps) {
    composeRootPending(apps);
}

void WiiUMenuApp::composeRootPending(std::vector<PendingApp>& apps) {
    const int cols = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, cols * rows);
    const int landCols = landscapeGridColumns();
    const int landRows = landscapeGridRows();
    const int landPerPage = std::max(1, landCols * landRows);
    const bool derivedPortrait = portraitLayoutDerived();

    // Uninstall can finish before the daemon republishes applist.bin. Keep
    // those titles filtered out so an early refresh cannot resurrect the tile.
    if (!m_pendingUninstalledIds.empty()) {
        std::unordered_set<std::uint64_t> stillReported;
        for (const auto& pending : apps) {
            if (pending.titleId != 0
                && m_pendingUninstalledIds.count(pending.titleId) > 0)
                stillReported.insert(pending.titleId);
        }
        for (auto it = m_pendingUninstalledIds.begin();
             it != m_pendingUninstalledIds.end();) {
            if (stillReported.count(*it) == 0)
                it = m_pendingUninstalledIds.erase(it);
            else
                ++it;
        }
        if (!m_pendingUninstalledIds.empty()) {
            apps.erase(std::remove_if(apps.begin(), apps.end(),
                [this](const PendingApp& pending) {
                    return pending.titleId != 0
                        && m_pendingUninstalledIds.count(pending.titleId) > 0;
                }),
                apps.end());
        }
    }

    // Gift wrap: seed / mark brand-new title IDs before sizes are applied.
    {
        std::vector<std::uint64_t> catalogIds;
        std::vector<std::uint64_t> giftIds;
        catalogIds.reserve(apps.size());
        giftIds.reserve(apps.size());
        for (const auto& pending : apps) {
            if (pending.titleId == 0)
                continue;
            catalogIds.push_back(pending.titleId);
            // 3DS gift wrap was for new installs, not physical game cards.
            if (!switchu::ns::viewHasFlag(pending.viewFlags,
                                          switchu::ns::AppViewFlag_IsGameCard))
                giftIds.push_back(pending.titleId);
        }
        syncGiftWrapFromCatalog(giftIds);
        if (m_titleNameStore.pruneMissing(catalogIds) && !m_titleNameStore.save())
            DebugLog::log("[title-names] prune save failed");
    }

    m_allApps.clear();
    m_allApps.reserve(apps.size());
    for (const auto& pending : apps) {
        if (pending.titleId == 0)
            continue;
        AppEntry entry;
        entry.id = pending.id;
        if (!pending.title.empty())
            m_catalogTitles[pending.titleId] = pending.title;
        else if (m_catalogTitles[pending.titleId].empty() && !pending.englishTitle.empty())
            m_catalogTitles[pending.titleId] = pending.englishTitle;
        entry.title = displayTitleFor(pending.titleId,
                                      pending.title.empty()
                                          ? m_catalogTitles[pending.titleId]
                                          : pending.title);
        entry.englishTitle = pending.englishTitle;
        entry.titleId = pending.titleId;
        entry.viewFlags = pending.viewFlags;
        entry.userRequired = pending.userRequired;
        entry.startupUserKnown = pending.startupUserKnown;
        entry.startupUserAccount = pending.startupUserAccount;
        entry.startupUserAccountOption = pending.startupUserAccountOption;
        entry.kind = GridEntryKind::Application;
        // Preferred sizes live on AppEntry; view demotion happens below.
        const auto gameSize = gameGridSize(entry.titleId, m_appLayoutMode);
        entry.widgetColumns = gameSize.columns;
        entry.widgetRows = gameSize.rows;
        m_allApps.push_back(std::move(entry));
    }
    // Catalog compose runs on the UI thread. Drop leftover rail pins now so
    // boot and refresh cannot keep a ghost of an uninstalled title.
    if (pruneMissingSideRailTitles())
        m_sideRailNeedsRemount = true;
    normalizeWidgetPlacements();
    ensureAllTitlesHaveMembership();

    std::unordered_map<uint64_t, PendingApp> byId;
    byId.reserve(apps.size() + m_folderStore.all().size() + m_widgetStore.all().size());
    std::vector<uint64_t> itemOrder;
    itemOrder.reserve(apps.size() + m_folderStore.all().size() + m_widgetStore.all().size());
    std::unordered_set<uint64_t> landAllowed;
    landAllowed.reserve(apps.size() + m_folderStore.all().size() + m_widgetStore.all().size());
    std::vector<uint64_t> landItemOrder;
    landItemOrder.reserve(apps.size() + m_folderStore.all().size() + m_widgetStore.all().size());
    for (auto& app : apps) {
        if (app.titleId == 0)
            continue;
        if (unifiedCartridgeEnabled()
            && switchu::ns::viewHasFlag(app.viewFlags, switchu::ns::AppViewFlag_IsGameCard))
            continue;
        // Rail pins stay On HOME but are exclusive of the grid. Catalog compose
        // used to treat them as missing tiles, grow a page, then the root model
        // stripped them — HOME return always came back with a blank extra page.
        const bool onRail = switchu::siderail::holdsTitle(m_sideRail, app.titleId);
        if (isTitleOnLandscapeHome(app.titleId) && !onRail) {
            landAllowed.insert(app.titleId);
            landItemOrder.push_back(app.titleId);
        }
        if (isTitleOnActiveHome(app.titleId) && !onRail) {
            const auto gameSize = switchu::widgets::demoteGameTileToFit(
                gameGridSize(app.titleId, m_appLayoutMode), cols, rows);
            app.widgetColumns = gameSize.columns;
            app.widgetRows = gameSize.rows;
            itemOrder.push_back(app.titleId);
            byId.emplace(app.titleId, std::move(app));
        }
    }
    if (unifiedCartridgeEnabled()) {
        AppEntry slotEntry = makeCartridgeSlotEntry();
        PendingApp slot;
        slot.id = slotEntry.id;
        slot.title = slotEntry.title;
        slot.englishTitle = slotEntry.englishTitle;
        slot.titleId = slotEntry.titleId;
        slot.viewFlags = slotEntry.viewFlags;
        slot.userRequired = slotEntry.userRequired;
        slot.startupUserKnown = slotEntry.startupUserKnown;
        slot.startupUserAccount = slotEntry.startupUserAccount;
        slot.startupUserAccountOption = slotEntry.startupUserAccountOption;
        slot.kind = GridEntryKind::Application;
        const bool onRail = switchu::siderail::holdsTitle(m_sideRail, slot.titleId);
        if (isTitleOnLandscapeHome(slot.titleId) && !onRail) {
            landAllowed.insert(slot.titleId);
            landItemOrder.push_back(slot.titleId);
        }
        if (isTitleOnActiveHome(slot.titleId) && !onRail) {
            const auto gameSize = switchu::widgets::demoteGameTileToFit(
                gameGridSize(slot.titleId, m_appLayoutMode), cols, rows);
            slot.widgetColumns = gameSize.columns;
            slot.widgetRows = gameSize.rows;
            itemOrder.push_back(slot.titleId);
            byId.emplace(slot.titleId, std::move(slot));
        }
    }
    for (const auto& folder : m_folderStore.all()) {
        PendingApp item;
        item.id = "folder:" + std::to_string(folder.id);
        item.title = folder.name;
        item.titleId = folderTitleId(folder.id);
        item.kind = GridEntryKind::Folder;
        item.folderId = folder.id;
        item.folderPreviewCount = static_cast<int>(folder.titleCount());
        item.folderColorIndex = folder.colorIndex;
        item.folderCoverTitleId = resolveFolderCoverTitleId(
            folder, preferSingleRowPosters());
        {
            const auto folderSize = switchu::widgets::demoteGameTileToFit(
                gameGridSize(item.titleId, m_appLayoutMode), cols, rows);
            item.widgetColumns = folderSize.columns;
            item.widgetRows = folderSize.rows;
        }
        if (switchu::siderail::holdsTitle(m_sideRail, item.titleId))
            continue;
        landAllowed.insert(item.titleId);
        landItemOrder.push_back(item.titleId);
        itemOrder.push_back(item.titleId);
        byId.emplace(item.titleId, std::move(item));
    }
    for (const auto& widget : m_widgetStore.all()) {
        const auto supported = switchu::widgets::supportedSizes(
            widget.type, m_appLayoutMode);
        if (supported.empty())
            continue;
        PendingApp item;
        item.id = "widget:" + std::to_string(widget.id);
        item.title = widgetTypeLabel(widget.type);
        item.titleId = switchu::widgets::widgetTitleId(widget.id);
        item.kind = GridEntryKind::Widget;
        item.widgetId = widget.id;
        item.widgetType = widget.type;
        const auto effectiveSize = switchu::widgets::demoteWidgetTileToFit(
            widget.type, widget.size, m_appLayoutMode, cols, rows);
        item.widgetColumns = effectiveSize.columns;
        item.widgetRows = effectiveSize.rows;
        item.widgetAssetRef = widget.assetRef;
        landAllowed.insert(item.titleId);
        landItemOrder.push_back(item.titleId);
        itemOrder.push_back(item.titleId);
        byId.emplace(item.titleId, std::move(item));
    }

    // Keep canonical landscape slots complete (Interface dims). Portrait view
    // either dense-packs from that or uses a separate portrait slot list.
    {
        std::vector<uint64_t>& land = m_layoutSlots;
        if (land.empty())
            land = landItemOrder;
        std::unordered_set<uint64_t> landPlaced;
        landPlaced.reserve(landAllowed.size());
        for (auto& slotTid : land) {
            if (slotTid == 0) continue;
            if (!landAllowed.count(slotTid) || landPlaced.count(slotTid)) {
                slotTid = 0;
                continue;
            }
            landPlaced.insert(slotTid);
        }
        for (uint64_t itemId : landItemOrder) {
            if (itemId == 0 || landPlaced.count(itemId)) continue;
            const std::size_t free = firstFreeSlot(
                land, landCols, landPerPage, m_appLayoutMode == AppLayoutMode::Grid,
                [&](std::uint64_t id) {
                    // Landscape pack uses preferred (pre-demote) footprint.
                    if (const auto* widget = m_widgetStore.find(
                            switchu::widgets::widgetIdFromTitleId(id))) {
                        const auto size = switchu::widgets::validatedSize(
                            widget->type, widget->size, m_appLayoutMode);
                        return std::pair<int, int>{std::max(1, size.columns),
                                                   std::max(1, size.rows)};
                    }
                    const auto size = gameGridSize(id, m_appLayoutMode);
                    return std::pair<int, int>{std::max(1, size.columns),
                                               std::max(1, size.rows)};
                });
            if (free < land.size()) land[free] = itemId;
            else land.push_back(itemId);
            landPlaced.insert(itemId);
            m_layoutDirty = true;
        }
        const int landMin = std::max(landPerPage * kMinHomePages, (int)land.size());
        const int landRounded = ((landMin + landPerPage - 1) / landPerPage) * landPerPage;
        if ((int)land.size() < landRounded) {
            land.resize(landRounded, 0);
            m_layoutDirty = true;
        }
    }

    if (derivedPortrait)
        refreshDerivedPortraitLayout();
    else if (m_homeLayout.isPortrait() && m_config.separatePortraitLayout
             && m_portraitLayoutSlots.empty()) {
        refreshDerivedPortraitLayout();
        m_portraitLayoutSlots = m_derivedPortraitSlots;
        m_layoutDirty = true;
    }

    const bool linkedPortraitGrid = derivedPortrait;
    std::vector<uint64_t> slots = viewLayoutSlots();
    if (slots.empty())
        slots = itemOrder;

    std::unordered_set<uint64_t> placed;
    placed.reserve(byId.size());
    std::unordered_set<std::uint64_t> hiddenWidgetIds;
    for (const auto& widget : m_widgetStore.all()) {
        if (switchu::widgets::supportedSizes(widget.type, m_appLayoutMode).empty())
            hiddenWidgetIds.insert(switchu::widgets::widgetTitleId(widget.id));
    }
    for (auto& slotTid : slots) {
        if (slotTid == 0)
            continue;
        if (hiddenWidgetIds.count(slotTid)) {
            placed.insert(slotTid);
            continue;
        }
        auto it = byId.find(slotTid);
        if (it == byId.end() || placed.count(slotTid)) {
            slotTid = 0;
            continue;
        }
        placed.insert(slotTid);
    }

    for (uint64_t itemId : itemOrder) {
        if (itemId == 0 || placed.count(itemId))
            continue;

        const std::size_t free = firstFreeSlot(
            slots, cols, perPage, m_appLayoutMode == AppLayoutMode::Grid,
            [&](std::uint64_t id) {
                auto it = byId.find(id);
                return it == byId.end()
                    ? std::pair<int, int>{1, 1}
                    : std::pair<int, int>{std::max(1, it->second.widgetColumns),
                                          std::max(1, it->second.widgetRows)};
            });
        if (free < slots.size())
            slots[free] = itemId;
        else
            slots.push_back(itemId);

        placed.insert(itemId);
    }

    int minSlots = std::max(perPage * kMinHomePages, (int)slots.size());
    int roundedSlots = ((minSlots + perPage - 1) / perPage) * perPage;
    if ((int)slots.size() < roundedSlots)
        slots.resize(roundedSlots, 0);

    std::vector<int> coveredBy(slots.size(), -1);
    if (m_appLayoutMode == AppLayoutMode::Grid) {
        for (int index = 0; index < static_cast<int>(slots.size()); ++index) {
            auto found = byId.find(slots[static_cast<std::size_t>(index)]);
            if (found == byId.end() ||
                (found->second.kind != GridEntryKind::Widget &&
                 found->second.kind != GridEntryKind::Application &&
                 found->second.kind != GridEntryKind::Folder))
                continue;
            auto& item = found->second;
            const switchu::widgets::WidgetSize preferred{
                std::max(1, item.widgetColumns), std::max(1, item.widgetRows)};
            if (preferred.columns == 1 && preferred.rows == 1) {
                coveredBy[static_cast<std::size_t>(index)] = index;
                continue;
            }

            auto cellFree = [&](int spanColumns, int spanRows) {
                const int pageOffset = index % perPage;
                const int column = pageOffset % cols;
                const int row = pageOffset / cols;
                if (column + spanColumns > cols || row + spanRows > rows)
                    return false;
                for (int dy = 0; dy < spanRows; ++dy) {
                    for (int dx = 0; dx < spanColumns; ++dx) {
                        const int cell = index + dy * cols + dx;
                        if (cell >= static_cast<int>(slots.size()) ||
                            (cell != index &&
                             slots[static_cast<std::size_t>(cell)] != 0) ||
                            coveredBy[static_cast<std::size_t>(cell)] >= 0)
                            return false;
                    }
                }
                return true;
            };

            switchu::widgets::WidgetSize span = preferred;
            bool placed = false;
            // Prefer gradual demotion over a blunt 1×1 when the anchor can't
            // host the preferred footprint (session-only; m_gameSizes untouched).
            const auto chain = (item.kind == GridEntryKind::Widget)
                ? std::vector<switchu::widgets::WidgetSize>{preferred,
                      switchu::widgets::demoteWidgetTileToFit(
                          item.widgetType, preferred, m_appLayoutMode, cols, rows),
                      {1, 1}}
                : switchu::widgets::gameTileDemotionChain(preferred);
            for (const auto candidate : chain) {
                if (!cellFree(candidate.columns, candidate.rows))
                    continue;
                span = candidate;
                placed = true;
                break;
            }
            if (!placed)
                span = {1, 1};
            item.widgetColumns = span.columns;
            item.widgetRows = span.rows;
            for (int dy = 0; dy < span.rows; ++dy)
                for (int dx = 0; dx < span.columns; ++dx)
                    coveredBy[static_cast<std::size_t>(index + dy * cols + dx)] =
                        index;
        }
    }

    std::vector<PendingApp> ordered;
    ordered.reserve(slots.size());
    for (int index = 0; index < static_cast<int>(slots.size()); ++index) {
        if (coveredBy[static_cast<std::size_t>(index)] >= 0 &&
            coveredBy[static_cast<std::size_t>(index)] != index) {
            PendingApp continuation;
            continuation.kind = GridEntryKind::WidgetContinuation;
            ordered.push_back(std::move(continuation));
            continue;
        }
        const std::uint64_t tid = slots[static_cast<std::size_t>(index)];
        if (hiddenWidgetIds.count(tid))
            continue;
        if (tid == 0) {
            PendingApp empty;
            empty.kind = GridEntryKind::Empty;
            ordered.push_back(std::move(empty));
            continue;
        }
        auto it = byId.find(tid);
        if (it != byId.end()) {
            ordered.push_back(std::move(it->second));
        } else {
            PendingApp empty;
            empty.kind = GridEntryKind::Empty;
            ordered.push_back(std::move(empty));
        }
    }

    if (linkedPortraitGrid) {
        if (slots != m_derivedPortraitSlots) {
            m_derivedPortraitSlots = std::move(slots);
            m_linkedPortraitLayoutDirty = true;
            m_layoutDirty = true;
        }
    } else if (m_homeLayout.isPortrait() && m_config.separatePortraitLayout) {
        if (slots != m_portraitLayoutSlots) {
            m_portraitLayoutSlots = std::move(slots);
            m_layoutDirty = true;
        }
    } else if (slots != m_layoutSlots) {
        m_layoutSlots = std::move(slots);
        m_layoutDirty = true;
    }

    apps = std::move(ordered);
}

GridModel WiiUMenuApp::buildRootFolderModel() {
    ensureCartridgeSlotDefaultArtwork();
    normalizeWidgetPlacements();
    GridModel model;
    const int columns = activeGridColumns();
    const int rows = activeGridRows();
    const int landCols = landscapeGridColumns();
    const int landRows = landscapeGridRows();
    const int landPerPage = std::max(1, landCols * landRows);
    const bool derivedPortrait = portraitLayoutDerived();
    std::unordered_map<std::uint64_t, AppEntry> entries;
    std::unordered_set<std::uint64_t> landAllowed;
    std::vector<std::uint64_t> landOrder;
    for (const auto& app : m_allApps) {
        if (app.titleId == 0)
            continue;
        if (hidesClassicGameCard(app))
            continue;
        // Rail pins stay On HOME but are exclusive of the grid/page model.
        const bool onRail = switchu::siderail::holdsTitle(m_sideRail, app.titleId);
        if (isTitleOnLandscapeHome(app.titleId) && !onRail) {
            landAllowed.insert(app.titleId);
            landOrder.push_back(app.titleId);
        }
        if (isTitleOnActiveHome(app.titleId) && !onRail) {
            AppEntry effective = app;
            const auto size = switchu::widgets::demoteGameTileToFit(
                gameGridSize(app.titleId, m_appLayoutMode), columns, rows);
            effective.widgetColumns = size.columns;
            effective.widgetRows = size.rows;
            entries.emplace(effective.titleId, std::move(effective));
        }
    }
    if (unifiedCartridgeEnabled()) {
        AppEntry slot = makeCartridgeSlotEntry();
        const bool onRail = switchu::siderail::holdsTitle(m_sideRail, slot.titleId);
        if (isTitleOnLandscapeHome(slot.titleId) && !onRail) {
            landAllowed.insert(slot.titleId);
            landOrder.push_back(slot.titleId);
        }
        if (isTitleOnActiveHome(slot.titleId) && !onRail) {
            const auto size = switchu::widgets::demoteGameTileToFit(
                gameGridSize(slot.titleId, m_appLayoutMode), columns, rows);
            slot.widgetColumns = size.columns;
            slot.widgetRows = size.rows;
            entries.emplace(slot.titleId, std::move(slot));
        }
    }
    for (const auto& folder : m_folderStore.all()) {
        AppEntry entry;
        entry.id = "folder:" + std::to_string(folder.id);
        entry.title = folder.name;
        entry.titleId = folderTitleId(folder.id);
        entry.kind = GridEntryKind::Folder;
        entry.folderId = folder.id;
        entry.folderPreviewCount = static_cast<int>(folder.titleCount());
        entry.folderColorIndex = folder.colorIndex;
        entry.folderCoverTitleId = resolveFolderCoverTitleId(
            folder, preferSingleRowPosters());
        {
            const auto size = switchu::widgets::demoteGameTileToFit(
                gameGridSize(entry.titleId, m_appLayoutMode), columns, rows);
            entry.widgetColumns = size.columns;
            entry.widgetRows = size.rows;
        }
        if (switchu::siderail::holdsTitle(m_sideRail, entry.titleId))
            continue;
        landAllowed.insert(entry.titleId);
        landOrder.push_back(entry.titleId);
        entries.emplace(entry.titleId, std::move(entry));
    }
    for (const auto& widget : m_widgetStore.all()) {
        if (switchu::widgets::supportedSizes(widget.type, m_appLayoutMode).empty())
            continue;
        AppEntry entry;
        entry.id = "widget:" + std::to_string(widget.id);
        entry.title = widgetTypeLabel(widget.type);
        entry.titleId = switchu::widgets::widgetTitleId(widget.id);
        entry.kind = GridEntryKind::Widget;
        entry.widgetId = widget.id;
        entry.widgetType = widget.type;
        const auto size = switchu::widgets::demoteWidgetTileToFit(
            widget.type, widget.size, m_appLayoutMode, columns, rows);
        entry.widgetColumns = size.columns;
        entry.widgetRows = size.rows;
        entry.widgetAssetRef = widget.assetRef;
        landAllowed.insert(entry.titleId);
        landOrder.push_back(entry.titleId);
        entries.emplace(entry.titleId, std::move(entry));
    }

    const int perPage = std::max(1, columns * rows);
    // Maintain canonical landscape slots against Interface dims only.
    if (m_layoutSlots.empty()) {
        m_layoutSlots = landOrder;
    }
    {
        std::unordered_set<std::uint64_t> landSeen;
        for (auto& slotTid : m_layoutSlots) {
            if (slotTid == 0) continue;
            if (!landAllowed.count(slotTid) || landSeen.count(slotTid)) {
                slotTid = 0;
                m_layoutDirty = true;
                continue;
            }
            landSeen.insert(slotTid);
        }
    }
    for (const std::uint64_t itemId : landOrder) {
        if (std::find(m_layoutSlots.begin(), m_layoutSlots.end(), itemId) == m_layoutSlots.end()) {
            const std::size_t free = firstFreeSlot(
                m_layoutSlots, landCols, landPerPage,
                m_appLayoutMode == AppLayoutMode::Grid,
                [&](std::uint64_t id) {
                    // Preferred footprint for landscape storage.
                    if (const auto* widget = m_widgetStore.find(
                            switchu::widgets::widgetIdFromTitleId(id))) {
                        const auto size = switchu::widgets::validatedSize(
                            widget->type, widget->size, m_appLayoutMode);
                        return std::pair<int, int>{std::max(1, size.columns),
                                                   std::max(1, size.rows)};
                    }
                    const auto size = gameGridSize(id, m_appLayoutMode);
                    return std::pair<int, int>{std::max(1, size.columns),
                                               std::max(1, size.rows)};
                });
            if (free >= m_layoutSlots.size()) m_layoutSlots.push_back(itemId);
            else m_layoutSlots[free] = itemId;
            m_layoutDirty = true;
        }
    }
    {
        const int landMin = landPerPage * kMinHomePages;
        const int landRounded =
            ((std::max(landMin, static_cast<int>(m_layoutSlots.size())) + landPerPage - 1)
             / landPerPage) * landPerPage;
        if (static_cast<int>(m_layoutSlots.size()) < landRounded) {
            m_layoutSlots.resize(landRounded, 0);
            m_layoutDirty = true;
        }
    }

    if (derivedPortrait) {
        refreshDerivedPortraitLayout();
    } else if (m_homeLayout.isPortrait() && m_config.separatePortraitLayout) {
        if (m_portraitLayoutSlots.empty()) {
            refreshDerivedPortraitLayout();
            m_portraitLayoutSlots = m_derivedPortraitSlots;
            m_layoutDirty = true;
        }
        // Remove titles unchecked from Portrait Home & dedupe.
        {
            std::unordered_set<std::uint64_t> portSeen;
            for (auto& slotTid : m_portraitLayoutSlots) {
                if (slotTid == 0) continue;
                if (!entries.count(slotTid) || portSeen.count(slotTid)) {
                    slotTid = 0;
                    m_layoutDirty = true;
                    continue;
                }
                portSeen.insert(slotTid);
            }
        }
        // Keep separate portrait slots aware of newly installed / checked titles.
        for (const auto& pair : entries) {
            if (std::find(m_portraitLayoutSlots.begin(), m_portraitLayoutSlots.end(),
                          pair.first) != m_portraitLayoutSlots.end())
                continue;
            const std::size_t free = firstFreeSlot(
                m_portraitLayoutSlots, columns, perPage,
                m_appLayoutMode == AppLayoutMode::Grid,
                [&](std::uint64_t id) {
                    auto it = entries.find(id);
                    return it == entries.end()
                        ? std::pair<int, int>{1, 1}
                        : std::pair<int, int>{std::max(1, it->second.widgetColumns),
                                              std::max(1, it->second.widgetRows)};
                });
            if (free >= m_portraitLayoutSlots.size())
                m_portraitLayoutSlots.push_back(pair.first);
            else
                m_portraitLayoutSlots[free] = pair.first;
            m_layoutDirty = true;
        }
        const int minimum = perPage * kMinHomePages;
        const int rounded =
            ((std::max(minimum, static_cast<int>(m_portraitLayoutSlots.size())) + perPage - 1)
             / perPage) * perPage;
        if (static_cast<int>(m_portraitLayoutSlots.size()) < rounded) {
            m_portraitLayoutSlots.resize(rounded, 0);
            m_layoutDirty = true;
        }
    }

    const std::vector<std::uint64_t>& layoutForView = viewLayoutSlots();

    // Automatic views are only a projection of the personal layout. Folders
    // and widgets remain anchored (including every cell of a wide tile), while
    // applications fill the remaining cells in the requested order.
    std::vector<std::uint64_t> projected;
    if (m_config.sortMode != 0 && m_appLayoutMode == AppLayoutMode::Grid) {
        // With sortLargeTiles, applications that use a bigger tile also join
        // the order instead of staying anchored where they were placed.
        const bool sortLarge = m_config.sortLargeTiles;
        projected.assign(layoutForView.size(), 0);
        std::vector<bool> reserved(layoutForView.size(), false);

        for (std::size_t index = 0; index < layoutForView.size(); ++index) {
            const auto stored = layoutForView[index];
            const auto found = entries.find(stored);
            const bool movableApplication = found != entries.end() &&
                found->second.isApplication() &&
                (sortLarge || (found->second.widgetColumns == 1 &&
                               found->second.widgetRows == 1));
            if (stored == 0 || found == entries.end() || movableApplication)
                continue;
            projected[index] = stored;
            const int spanColumns = std::max(1, found->second.widgetColumns);
            const int spanRows = std::max(1, found->second.widgetRows);
            for (int dy = 0; dy < spanRows; ++dy) {
                for (int dx = 0; dx < spanColumns; ++dx) {
                    const std::size_t cell = index +
                        static_cast<std::size_t>(dy * columns + dx);
                    if (cell < reserved.size()) reserved[cell] = true;
                }
            }
        }

        std::unordered_map<std::uint64_t, int> personalRank;
        int rank = 0;
        for (const auto stored : layoutForView) {
            if (stored != 0 && !personalRank.count(stored))
                personalRank.emplace(stored, rank++);
        }
        std::vector<std::uint64_t> applications;
        applications.reserve(entries.size());
        for (const auto& pair : entries) {
            if (pair.second.isApplication() &&
                (sortLarge || (pair.second.widgetColumns == 1 &&
                               pair.second.widgetRows == 1)))
                applications.push_back(pair.first);
        }
        std::sort(applications.begin(), applications.end(),
                  [&](const auto left, const auto right) {
            const auto leftIt = personalRank.find(left);
            const auto rightIt = personalRank.find(right);
            const int leftRank = leftIt == personalRank.end()
                ? std::numeric_limits<int>::max() : leftIt->second;
            const int rightRank = rightIt == personalRank.end()
                ? std::numeric_limits<int>::max() : rightIt->second;
            return leftRank != rightRank ? leftRank < rightRank : left < right;
        });

        const int mode = m_config.sortMode;
        std::stable_sort(applications.begin(), applications.end(),
                         [&](const auto left, const auto right) {
            if (mode == 2) {
                const auto leftOpened = m_config.lastOpenedAt(left);
                const auto rightOpened = m_config.lastOpenedAt(right);
                return leftOpened != rightOpened && leftOpened > rightOpened;
            }
            const auto& leftTitle = entries.at(left).title;
            const auto& rightTitle = entries.at(right).title;
            const std::size_t shared = std::min(leftTitle.size(), rightTitle.size());
            for (std::size_t i = 0; i < shared; ++i) {
                const auto leftChar = static_cast<unsigned char>(
                    std::tolower(static_cast<unsigned char>(leftTitle[i])));
                const auto rightChar = static_cast<unsigned char>(
                    std::tolower(static_cast<unsigned char>(rightTitle[i])));
                if (leftChar != rightChar) return leftChar < rightChar;
            }
            return leftTitle.size() < rightTitle.size();
        });

        if (sortLarge) {
            // First fit: each application takes the first spot where its whole
            // tile fits inside one page; new pages are appended when needed.
            auto fitsAt = [&](std::size_t index, int spanColumns, int spanRows) {
                const int local = static_cast<int>(index % static_cast<std::size_t>(perPage));
                if (local % columns + spanColumns > columns ||
                    local / columns + spanRows > rows)
                    return false;
                for (int dy = 0; dy < spanRows; ++dy) {
                    for (int dx = 0; dx < spanColumns; ++dx) {
                        const std::size_t cell = index +
                            static_cast<std::size_t>(dy * columns + dx);
                        if (cell >= reserved.size() || reserved[cell]) return false;
                    }
                }
                return true;
            };
            for (const auto id : applications) {
                const auto& entry = entries.at(id);
                const int spanColumns = std::clamp(entry.widgetColumns, 1, columns);
                const int spanRows = std::clamp(entry.widgetRows, 1, rows);
                for (std::size_t index = 0;; ++index) {
                    if (index >= projected.size()) {
                        projected.resize(projected.size() + static_cast<std::size_t>(perPage), 0);
                        reserved.resize(projected.size(), false);
                    }
                    if (!fitsAt(index, spanColumns, spanRows)) continue;
                    projected[index] = id;
                    for (int dy = 0; dy < spanRows; ++dy)
                        for (int dx = 0; dx < spanColumns; ++dx)
                            reserved[index + static_cast<std::size_t>(dy * columns + dx)] = true;
                    break;
                }
            }
        } else {
            std::size_t next = 0;
            for (std::size_t index = 0;
                 index < projected.size() && next < applications.size(); ++index) {
                if (!reserved[index]) projected[index] = applications[next++];
            }
            while (next < applications.size()) projected.push_back(applications[next++]);
        }
    }
    m_lastProjectedSlots = projected;
    const auto& displaySlots = projected.empty() ? layoutForView : projected;

    std::vector<int> coveredBy(displaySlots.size(), -1);
    if (m_appLayoutMode == AppLayoutMode::Grid) {
        for (int index = 0; index < static_cast<int>(displaySlots.size()); ++index) {
            auto found = entries.find(displaySlots[static_cast<std::size_t>(index)]);
            // Folders can span HOME tiles the same way as apps/widgets.
            if (found == entries.end() ||
                (!found->second.isWidget() && !found->second.isApplication()
                 && !found->second.isFolder()))
                continue;
            auto& entry = found->second;
            const switchu::widgets::WidgetSize preferred{
                std::max(1, entry.widgetColumns), std::max(1, entry.widgetRows)};
            if (preferred.columns == 1 && preferred.rows == 1) {
                coveredBy[static_cast<std::size_t>(index)] = index;
                continue;
            }

            auto cellFree = [&](int spanColumns, int spanRows) {
                const int local = index % perPage;
                const int column = local % columns;
                const int row = local / columns;
                if (column + spanColumns > columns || row + spanRows > rows)
                    return false;
                for (int dy = 0; dy < spanRows; ++dy) {
                    for (int dx = 0; dx < spanColumns; ++dx) {
                        const int cell = index + dy * columns + dx;
                        if (cell >= static_cast<int>(displaySlots.size()) ||
                            (cell != index &&
                             displaySlots[static_cast<std::size_t>(cell)] != 0) ||
                            coveredBy[static_cast<std::size_t>(cell)] >= 0)
                            return false;
                    }
                }
                return true;
            };

            switchu::widgets::WidgetSize span = preferred;
            bool placed = false;
            const auto chain = entry.isWidget()
                ? std::vector<switchu::widgets::WidgetSize>{preferred,
                      switchu::widgets::demoteWidgetTileToFit(
                          entry.widgetType, preferred, m_appLayoutMode,
                          columns, rows),
                      {1, 1}}
                : switchu::widgets::gameTileDemotionChain(preferred);
            for (const auto candidate : chain) {
                if (!cellFree(candidate.columns, candidate.rows))
                    continue;
                span = candidate;
                placed = true;
                break;
            }
            if (!placed)
                span = {1, 1};
            entry.widgetColumns = span.columns;
            entry.widgetRows = span.rows;
            for (int dy = 0; dy < span.rows; ++dy)
                for (int dx = 0; dx < span.columns; ++dx)
                    coveredBy[static_cast<std::size_t>(
                        index + dy * columns + dx)] = index;
        }
    }

    for (int index = 0; index < static_cast<int>(displaySlots.size()); ++index) {
        const auto storedTitleId = displaySlots[static_cast<std::size_t>(index)];
        if (switchu::widgets::isWidgetTitleId(storedTitleId)) {
            const auto* widget = m_widgetStore.find(
                switchu::widgets::widgetIdFromTitleId(storedTitleId));
            if (widget && switchu::widgets::supportedSizes(
                    widget->type, m_appLayoutMode).empty())
                continue;
        }
        if (coveredBy[static_cast<std::size_t>(index)] >= 0 &&
            coveredBy[static_cast<std::size_t>(index)] != index) {
            AppEntry continuation;
            continuation.kind = GridEntryKind::WidgetContinuation;
            model.addEntry(std::move(continuation));
            continue;
        }
        const auto titleId = displaySlots[static_cast<std::size_t>(index)];
        auto found = entries.find(titleId);
        if (found != entries.end()) {
            model.addEntry(found->second);
        } else {
            model.addEntry({});
        }
    }
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return compactDynamicLineEntries(model);
    return model;
}

GridModel WiiUMenuApp::buildOpenFolderModel(std::uint32_t folderId) const {
    GridModel model;
    const auto* folder = m_folderStore.find(folderId);
    if (!folder)
        return model;
    const auto [folderCols, folderRows] = folderGridDimensions(folderId);
    const int perPage = std::max(1, folderCols * folderRows);
    const int occupied = (static_cast<int>(folder->titleIds.size()) + perPage - 1) /
                         perPage;
    const int pages = std::clamp(std::max(folder->pageCount, occupied),
                                 1, switchu::folders::kMaxFolderPages);
    std::vector<std::uint64_t> slots = folder->titleIds;
    slots.resize(static_cast<std::size_t>(pages * perPage), 0);
    // Folder members are always 1x1; saved Tile Size only applies on HOME.
    for (const std::uint64_t titleId : slots) {
        if (titleId == 0) {
            model.addEntry({});
            continue;
        }
        if (unifiedCartridgeEnabled() && isCartridgeSlotTitleId(titleId)) {
            AppEntry entry = makeCartridgeSlotEntry();
            entry.widgetColumns = 1;
            entry.widgetRows = 1;
            model.addEntry(std::move(entry));
            continue;
        }
        auto found = std::find_if(m_allApps.begin(), m_allApps.end(),
            [titleId](const AppEntry& app) { return app.titleId == titleId; });
        if (found == m_allApps.end() || hidesClassicGameCard(*found)) {
            if (found == m_allApps.end()) {
                DebugLog::log("[folders] missing title ignored folder=%u tid=%016lX",
                              folderId, static_cast<unsigned long>(titleId));
            }
            model.addEntry({});
            continue;
        }
        AppEntry entry = *found;
        entry.widgetColumns = 1;
        entry.widgetRows = 1;
        model.addEntry(std::move(entry));
    }
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return compactDynamicLineEntries(model);
    return model;
}

void WiiUMenuApp::prepareRetainedImagePins(const GridModel& newModel) {
    if (!m_grid)
        return;
    const auto isImageAssetWidget = [](switchu::widgets::WidgetType type) {
        return type == switchu::widgets::WidgetType::ImagePin ||
               type == switchu::widgets::WidgetType::RandomScreenshot;
    };
    // Image widgets own GPU textures, sometimes several animation frames.
    // Preserve their icon object across a reflow/move: destroying it directly
    // after the previous frame was submitted can release image memory still in
    // use by Deko3D and crash the menu.
    const auto previousIcons = m_grid->allIcons();
    for (int i = 0; i < m_model.count() && i < static_cast<int>(previousIcons.size()); ++i) {
        const auto& entry = m_model.at(i);
        if (entry.isWidget() && isImageAssetWidget(entry.widgetType) &&
            entry.titleId != 0 && previousIcons[static_cast<std::size_t>(i)])
            m_retainedImagePins[entry.titleId] = {
                entry.widgetAssetRef,
                previousIcons[static_cast<std::size_t>(i)]->widgetImageAssetPath(),
                previousIcons[static_cast<std::size_t>(i)]};
    }
    // Retention only bridges a reflow/move of the current model. Keeping pins
    // from a closed folder or another page tree would keep every GIF frame
    // alive indefinitely.
    for (auto it = m_retainedImagePins.begin(); it != m_retainedImagePins.end();) {
        bool stillPresent = false;
        for (int i = 0; i < newModel.count(); ++i) {
            const auto& entry = newModel.at(i);
            if (entry.titleId == it->first && entry.isWidget() &&
                isImageAssetWidget(entry.widgetType)) {
                stillPresent = true;
                break;
            }
        }
        if (!stillPresent)
            it = m_retainedImagePins.erase(it);
        else
            ++it;
    }
}

std::shared_ptr<GlossyIcon> WiiUMenuApp::makeDisplayIcon(const AppEntry& entry) {
    const auto isImageAssetWidget = [](switchu::widgets::WidgetType type) {
        return type == switchu::widgets::WidgetType::ImagePin ||
               type == switchu::widgets::WidgetType::RandomScreenshot;
    };
    std::shared_ptr<GlossyIcon> icon;
    if (entry.isWidget() && isImageAssetWidget(entry.widgetType)) {
        const auto found = m_retainedImagePins.find(entry.titleId);
        const std::string resolvedPath =
            entry.widgetType == switchu::widgets::WidgetType::RandomScreenshot
                ? randomScreenshotPath(entry.widgetId)
                : resolveWidgetAssetRef(entry.widgetAssetRef);
        if (found != m_retainedImagePins.end() &&
            found->second.assetRef == entry.widgetAssetRef &&
            found->second.assetPath == resolvedPath) {
            icon = found->second.icon;
            if (icon)
                icon->setGridSpan(entry.widgetColumns, entry.widgetRows);
        }
    }
    if (!icon && m_openFolderId == 0 && !entry.isWidget()) {
        const auto parked = m_parkedHomeIcons.find(entry.titleId);
        const bool reusable = parked != m_parkedHomeIcons.end() && parked->second
            && parked->second->title() == entry.title
            && (entry.isFolder()
                || (!parked->second->isGifted() && !m_giftStore.isGifted(entry.titleId)
                    && parked->second->isNotLaunchable() == !entry.isLaunchable()));
        if (reusable) {
            icon = parked->second;
            // Borrowed faces may have been freed while the folder was open.
            // The streamer, folder-cover fill and artwork lookup below rebind
            // live ones, exactly as they do for a freshly built icon.
            icon->setTexture(nullptr);
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
            if (entry.isFolder()) {
                icon->clearFolderPeeks();
                icon->setFolderCoverTexture(nullptr);
                icon->setFolderCoverIsPoster(false);
                icon->setFolderPeekComposite(false);
                icon->setFolderCoverTitleId(entry.folderCoverTitleId);
                icon->setFolderShowCover(m_config.folderShowCover);
                icon->setFolderStyleIndex(m_config.folderStyle);
                icon->setFolderColorIndex(entry.folderColorIndex);
                icon->setFolderPreviewCount(entry.folderPreviewCount);
            }
            icon->setGridSpan(entry.widgetColumns, entry.widgetRows);
            const bool landscapeTile = switchu::widgets::isLandscapeWideGameTile(
                entry.widgetColumns, entry.widgetRows);
            const bool tallTile = switchu::widgets::isTallPosterGameTile(
                entry.widgetColumns, entry.widgetRows);
            if (!entry.isFolder() && m_appLayoutMode == AppLayoutMode::Grid
                && (landscapeTile || tallTile)) {
                const std::uint64_t artId = cartridgeHomeArtworkTitleId(entry.titleId);
                const auto artwork = m_gameArtwork.find(artId);
                if (artwork != m_gameArtwork.end()) {
                    if (landscapeTile)
                        icon->setWideGameTextures(artwork->second.hero.get(),
                                                  artwork->second.logo.get());
                    if (tallTile)
                        icon->setTallGamePoster(artwork->second.poster.get());
                    if ((landscapeTile && !artwork->second.decodedWide)
                        || (tallTile && !artwork->second.decodedTall))
                        ensureGameArtwork(artId);
                } else {
                    ensureGameArtwork(artId);
                }
            }
            icon->setCartridgeSlot(isCartridgeSlotTitleId(entry.titleId));
            icon->setCartridgeEmpty(isCartridgeSlotTitleId(entry.titleId)
                                    && !entry.isGameCardInserted());
        }
    }
    if (!icon)
        icon = makeIcon(entry);
    icon->setBaseColor(m_theme.iconDefault);
    icon->setBorderColor(m_theme.panelBorder);
    icon->setHighlightColor(m_theme.panelHighlight);
    icon->setCornerRadius(m_theme.iconCornerRadius);
    icon->setLoadingColor(m_theme.cursorNormal);
    return icon;
}

void WiiUMenuApp::completeDisplayModelApply(
    std::vector<std::shared_ptr<GlossyIcon>> icons,
    std::vector<std::uint64_t> titleIds,
    std::uint64_t focusId, bool animate,
    const IconAppearOptions& appear, bool instantFocus, bool morphLayout) {
    if (!m_grid)
        return;

    const bool preferPoster = preferSingleRowPosters();
    m_iconStreamer.setIconDataLoader([this](uint64_t titleId) {
        const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
        if (artId == 0)
            return std::vector<uint8_t>{};
        return AppListLoader::loadIconData(artId, preferPosterIconData(artId));
    });
    m_grid->setLinePosterAspect(preferPoster);

    // Flip art kind before reconcile so parked HOME faces restore against the
    // destination layout (folder close restores HOME view first).
    const bool artKindChanged = m_iconStreamer.setPreferPosterArt(preferPoster);
    m_iconStreamer.reconcileTitleIds(titleIds);
    // If poster vs icon preference flipped, mark art stale so tiles keep showing
    // the old kind during the morph and swap in the correct kind as it loads.
    if (artKindChanged) {
        // Covers can be poster vs icon; peeks are always square icons — keep
        // them so grid↔line does not re-decode every folder stack.
        // Do not drop m_folderPeekBorrowed here: those ids still alias live
        // streamer textures until promoteBorrowedFolderPeeks owns them.
        // A flip inside a folder leaves HOME's covers alone: folder members
        // draw none, and closing would otherwise reload every cover.
        const bool homeCovers = m_openFolderId != 0
            || (!m_parkedHomeIcons.empty() && !m_folderCoverCache.empty()
                && m_folderCoverCache.begin()->second.preferPoster == preferPoster);
        if (!homeCovers)
            m_folderCoverCache.clear();
    }
    int columns = activeGridColumns();
    int rows = activeGridRows();
    if (m_openFolderId != 0)
        std::tie(columns, rows) = folderViewDimensions(m_openFolderId);
    auto metrics = computeGridLayoutMetrics(columns, rows);
    if (m_openFolderId != 0) {
        // Reserve a real title band above and a title-pill band below. Scaling
        // the cells, rather than merely shrinking the grid rect, prevents the
        // centered first/last rows from escaping those bands.
        metrics.cellW *= 0.92f;
        metrics.cellH *= 0.92f;
        metrics.padX *= 0.92f;
        metrics.padY *= 0.92f;
    }
    // Inside a folder there is no sidebar to the left or right of the grid, so
    // the edge columns are free to flip the page instead. Single-row never
    // pages — leave edge actions off or Grid→line morph keeps stale DRight.
    const bool inFolder = (m_openFolderId != 0);
    m_grid->setEdgePaging(inFolder && m_appLayoutMode == AppLayoutMode::Grid);
    m_grid->setSlideTransition(m_config.pageTransitionMode == 0);
    m_grid->setLineWrap(m_config.infiniteScrollDynamicLine);
    m_grid->setLayoutMode(m_appLayoutMode, morphLayout);
    m_grid->setRect(homeGridRect());
    m_grid->setup(std::move(icons), columns, rows, metrics.cellW, metrics.cellH,
                  metrics.padX, metrics.padY);
    // setup() rebuilds line/page geometry but does not touch morph state —
    // if we snapped layout on boot, keep it snapped after the icon rebuild.
    if (!morphLayout)
        m_grid->setLayoutMode(m_appLayoutMode, false);
    wireFocusCallback();
    m_grid->onEdgePage([this](int dir) { flipPageFromEdge(dir); });
    m_grid->onPageSwitched([this]() {
        // Single-row has no grid pages. Remapping with page * iconsPerPage
        // collapses the carried slot toward the front of the row.
        if (m_editMode && m_editTargetIndex >= 0
            && m_appLayoutMode != AppLayoutMode::DynamicLine) {
            const int perPage = std::max(1, m_grid->iconsPerPage());
            const int local = m_editTargetIndex % perPage;
            m_editTargetIndex = m_grid->currentPage() * perPage + local;
            if (m_editTargetIndex >= m_model.count())
                m_editTargetIndex = std::max(0, m_model.count() - 1);
            if (m_editGhostIcon)
                m_editGhostTargetRect = m_grid->gridSpanRect(
                    m_editTargetIndex,
                    m_editGhostIcon->gridSpanColumns(),
                    m_editGhostIcon->gridSpanRows());
        }
        int page = 0, pageSize = 1;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        } else {
            page = m_grid->currentPage();
            pageSize = std::max(1, m_grid->iconsPerPage());
        }
        m_iconStreamer.setPageWrap(infiniteScrollActive());
        m_iconStreamer.setRetainedPage(
            m_grid->isTransitioning() ? m_grid->slideSourcePage() : -1);
        if (m_appLayoutMode != AppLayoutMode::DynamicLine)
            m_iconStreamer.startBurst(0.5f);
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
        // Rebind tall/wide faces for the page that just landed. Waiting for the
        // next asset pump left 1×2 showing the streamer face for a frame.
        syncWidgetPageAssets();
        // A view toggle started from Change View keeps the ring on that button;
        // handing focus to a tile here is what made the cursor tour the grid
        // before snapping back.
        if (!keepLayoutFlipFocus()) {
            if (auto* target = m_grid->focusManager().current())
                focusManager().setFocus(target);
        }
        updateCursor();
    });
    if (!keepLayoutFlipFocus()) {
        if (!focusTitle(focusId, instantFocus)) {
            if (auto* first = m_grid->focusManager().current()) {
                // A rebuilt model can leave the single-row carousel at the offset
                // of the previous tree; snapping avoids scrolling the whole row.
                if (instantFocus && m_appLayoutMode == AppLayoutMode::DynamicLine)
                    m_grid->focusGlobalIndex(m_grid->focusedGlobalIndex(), true);
                focusManager().setFocus(first);
            }
        }
    }
    {
        // Last-resort parking. An empty folder (or an empty model) has no
        // focusable tile, which used to leave HOME focused on the icon the swap
        // had just destroyed: dispatchActions() then had no chain, so B could
        // not close the folder and the D-pad was dead. Park the focus on the
        // live grid so input keeps bubbling to the root actions.
        auto* cur = focusManager().current();
        if (!isCurrentFocusableWidget(cur)) {
            if (cur != m_grid.get()) {
                DebugLog::log("[focus] grid fallback: no focusable tile (entries=%d folder=%u)",
                              m_model.count(), m_openFolderId);
            }
            focusManager().setFocus(m_grid.get());
            if (m_cursor) m_cursor->setVisible(false);
        }
    }
    // Compact line ↔ padded grid remaps indices; setLayoutMode ran on the old
    // list and could pin morphPage to the wrong grid page (cursor flies right).
    if (morphLayout)
        m_grid->rebindLayoutMorphAnchor();
    if (artKindChanged)
        m_iconStreamer.startBurst(0.85f);
    {
        int page = 0, pageSize = 1;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        } else {
            page = m_grid->currentPage();
            pageSize = std::max(1, m_grid->iconsPerPage());
        }
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }
    m_widgetAssetPage = -1;
    if (animate) m_grid->startAppearAnimation(appear);
    else for (auto& icon : m_grid->allIcons()) icon->forceVisible();
    if (m_openFolderId != 0) {
        const nxui::Rect panel = folderPanelRect();
        if (m_folderZoom) m_folderZoom->retarget(panel);
        placeFolderHeader(panel);
    }
    // Safety net for any rebuild while moving: never leave an out-of-range
    // placement index (that pins the ghost at the origin).
    if (m_editMode && (m_editTargetIndex < 0 || m_editTargetIndex >= m_model.count()))
        syncEditPlacementAfterModelChange(m_openFolderId != 0);
    syncEditJiggle();
    // Rebuilt icons start with no folder face. Fill-done marks from the
    // previous icons would treat those blanks as already painted, and the
    // single-row poster refill would skip them (grid page-warm unparks
    // blanks; the single-row warm does not).
    m_folderCoverFillDone.clear();
    m_lastFolderPeekWarmFocus = -1;
    m_lastFolderCoverWarmPage = -1;
    syncSingleRowPosterPresentation(false);
    // Navigation wiring waits until sidebars/profile exist (buildGrid calls
    // configureDynamicLineNavigation after those are ready).
    updateCursor();
}

void WiiUMenuApp::applyDisplayModel(GridModel model, std::uint64_t focusId, bool animate,
                                    const IconAppearOptions& appear, bool instantFocus,
                                    bool morphLayout) {
    if (!m_grid)
        return;
    const bool nested = m_applyingDisplayModel;
    m_applyingDisplayModel = true;
    // Persist any in-flight gift unwrap before icons are replaced.
    for (auto& icon : m_grid->allIcons()) {
        if (icon && icon->isGiftUnwrapping())
            icon->completeGiftUnwrapNow();
    }
    for (auto& btn : m_sidebar.leftButtons()) {
        if (btn && btn->isGiftUnwrapping())
            btn->completeGiftUnwrapNow();
    }
    for (auto& btn : m_sidebar.rightButtons()) {
        if (btn && btn->isGiftUnwrapping())
            btn->completeGiftUnwrapNow();
    }
    prepareRetainedImagePins(model);
    m_model = std::move(model);
    std::vector<std::shared_ptr<GlossyIcon>> icons;
    std::vector<std::uint64_t> titleIds;
    icons.reserve(static_cast<std::size_t>(m_model.count()));
    titleIds.reserve(static_cast<std::size_t>(m_model.count()));
    for (int i = 0; i < m_model.count(); ++i) {
        const auto& entry = m_model.at(i);
        icons.push_back(makeDisplayIcon(entry));
        titleIds.push_back(entry.isApplication()
            ? cartridgeHomeArtworkTitleId(entry.titleId) : 0);
    }
    completeDisplayModelApply(std::move(icons), std::move(titleIds), focusId,
                              animate, appear, instantFocus, morphLayout);
    if (!nested)
        m_applyingDisplayModel = false;
    if (!m_cartridgeSwapPending && !m_asyncRefreshPending)
        rememberCartridgeHomeArt();
}

void WiiUMenuApp::createTextEntry() {
    if (m_textEntry) return;
    m_textEntry = std::make_shared<TextEntryScreen>();
    m_textEntry->setFont(&m_fontNormal);
    m_textEntry->setSmallFont(&m_fontSmall);
    m_textEntry->setIconFont(&m_fontMaterial);
    m_textEntry->setTheme(&m_theme);
    m_textEntry->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_textEntry->onKeySfx([this]() { m_audio.playSfx(Sfx::Activate); });
    m_textEntry->onNavigateSfx([this]() { m_audio.playSfx(Sfx::Navigate); });
    m_textEntry->onCloseSfx([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::ModalHide);
    });
    m_textEntry->onAccessibilityAnnouncement([this](const std::string& text) {
        m_accessibility.announce(text);
    });
    if (m_overlayLayer) m_overlayLayer->addChild(m_textEntry);
}

void WiiUMenuApp::requestTextEntry(
    const std::string& title, const std::string& guide,
    const std::string& initial, int maxLength, bool password,
    std::function<void(const std::string&)> onAccept) {
    createTextEntry();
    if (!m_textEntry || m_textEntry->isActive()) return;
    if (m_overlayLayer) {
        m_overlayLayer->removeChild(m_textEntry.get());
        m_overlayLayer->addChild(m_textEntry);
    }
    nxui::Widget* returnFocus = focusManager().current();
    auto restoreFocus = [this, returnFocus]() {
        nxui::Widget* target = isCurrentFocusableWidget(returnFocus)
            ? returnFocus : (m_grid ? m_grid->focusManager().current() : nullptr);
        if (target) {
            m_suppressNextNavigateSfx = true;
            focusManager().setFocus(target);
            if (m_cursor) m_cursor->moveTo(target->focusRect().expanded(4.f), 0.f);
        }
        // Keyboard leave dumps focus back onto the shelf — same soft-land as
        // folder / SGDB close so poster + hero I/O do not stack.
        paceShelfAfterOverlayClose();
    };
    m_textEntry->onAccept([restoreFocus, onAccept = std::move(onAccept)](
                              const std::string& value) {
        restoreFocus();
        if (onAccept) onAccept(value);
    });
    m_textEntry->onCancel(restoreFocus);
    m_audio.playSfx(Sfx::ModalShow);
    m_textEntry->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_textEntry->show({title, guide, initial, std::max(1, maxLength), password});
    focusManager().setFocus(m_textEntry.get());
    if (m_cursor) m_cursor->setVisible(false);
}

bool WiiUMenuApp::saveFoldersOrReport(const char* operation) {
    if (m_folderStore.save())
        return true;
    DebugLog::log("[folders] operation failed op=%s", operation ? operation : "unknown");
    m_folderStore.load();
    auto& i18n = nxui::I18n::instance();
    m_dialog->show(i18n.tr("folder.error_title", "Folder error"),
                   i18n.tr("folder.save_error", "The folder change could not be saved."),
                   {{i18n.tr("button.ok", "OK"), {}, true}});
    focusManager().setFocus(m_dialog.get());
    return false;
}

void WiiUMenuApp::createFolder(int targetSlot) {
    auto& i18n = nxui::I18n::instance();
    requestTextEntry(i18n.tr("folder.create", "Create folder"),
        i18n.tr("folder.name_guide", "Enter a folder name"), "", 48, false,
        [this, targetSlot](const std::string& typed) {
            if (typed.empty()) return;
            DebugLog::log("[folders] create requested slot=%d name=%s",
                          targetSlot, typed.c_str());
            const std::uint32_t id = m_folderStore.create(typed);
            if (id == 0 || !saveFoldersOrReport("create")) return;
            auto& slots = mutableLayoutSlots();
            if (targetSlot >= 0 && targetSlot < static_cast<int>(slots.size()) &&
                slots[static_cast<std::size_t>(targetSlot)] == 0) {
                slots[static_cast<std::size_t>(targetSlot)] = folderTitleId(id);
                m_layoutDirty = true;
                saveMenuLayout();
            }
            m_audio.playSfx(Sfx::ConfirmPositive);
            applyDisplayModel(buildRootFolderModel(), folderTitleId(id), true);
        });
}

std::string WiiUMenuApp::widgetTypeLabel(switchu::widgets::WidgetType type) const {
    auto& i18n = nxui::I18n::instance();
    switch (type) {
        case switchu::widgets::WidgetType::Clock:
            return i18n.tr("widget.clock", "Clock");
        case switchu::widgets::WidgetType::RecentlyPlayed:
            return i18n.tr("widget.recently_played", "Recently played");
        case switchu::widgets::WidgetType::RecentPlaytime:
            return i18n.tr("widget.recent_playtime", "Recent playtime");
        case switchu::widgets::WidgetType::RandomScreenshot:
            return i18n.tr("widget.random_screenshot", "Random screenshot");
        case switchu::widgets::WidgetType::ImagePin:
            return i18n.tr("widget.image_pin", "Image pin");
        case switchu::widgets::WidgetType::Batteries:
            return i18n.tr("widget.batteries", "Batteries");
    }
    return i18n.tr("widget.title", "Widget");
}

std::string WiiUMenuApp::widgetDurationLabel(std::uint64_t seconds) const {
    auto& i18n = nxui::I18n::instance();
    if (seconds == 0)
        return i18n.tr("widget.no_playtime", "No recent playtime");
    const std::uint64_t hours = seconds / 3600;
    const std::uint64_t minutes = (seconds % 3600) / 60;
    if (hours > 0)
        return std::to_string(hours) + " h " + std::to_string(minutes) + " min";
    return std::to_string(std::max<std::uint64_t>(1, minutes)) + " min";
}

void WiiUMenuApp::refreshRecentActivityDuration() {
    m_widgetStore.updateRecentDuration(
        static_cast<std::int64_t>(std::time(nullptr)));
#ifdef SWITCHU_MENU
    if (const auto total = queryApplicationPlaytimeSeconds(
            m_widgetStore.recentActivity().titleId))
        m_widgetStore.setTotalSeconds(*total);
#endif
}

namespace {

std::size_t artworkUploadBytes(const steamgriddb::artwork::DecodedImage& image,
                               const steamgriddb::artwork::CompressedImage& compressed) {
    if (!compressed.blocks.empty())
        return compressed.blocks.size();
    return image.rgba.size();
}

void compressArtworkFace(steamgriddb::artwork::DecodedImage& image,
                         steamgriddb::artwork::CompressedImage& compressed,
                         std::uint64_t titleId, const char* kind) {
    if (image.rgba.empty() || !compressed.blocks.empty())
        return;
    compressed = steamgriddb::artwork::compressRgba(
        image.rgba.data(), image.width, image.height);
    if (compressed.blocks.empty())
        return;
    DebugLog::log("[face-bc] title=0x%016lX kind=%s format=%s %dx%d gpu=%dx%d rgba=%zu bc=%zu alpha=%d",
                  static_cast<unsigned long>(titleId),
                  kind ? kind : "face",
                  compressed.format == steamgriddb::artwork::BlockFormat::Bc1 ? "bc1" : "bc7",
                  image.width, image.height,
                  compressed.gpuWidth, compressed.gpuHeight,
                  image.rgba.size(), compressed.blocks.size(),
                  steamgriddb::artwork::rgbaHasTransparency(
                      image.rgba.data(), image.width, image.height) ? 1 : 0);
}

void fillDecodedFace(steamgriddb::artwork::DecodedImage& image,
                     steamgriddb::artwork::CompressedImage& compressed,
                     const std::string& path, int width, int height, bool fill,
                     float focusX, float focusY, float zoom,
                     std::uint64_t titleId, const char* kind) {
    compressed = steamgriddb::artwork::loadCompressed(
        path, width, height, fill, focusX, focusY, zoom);
    if (!compressed.blocks.empty()) {
        image.width = compressed.width;
        image.height = compressed.height;
        return;
    }
    image = steamgriddb::artwork::decode(path, width, height, fill, focusX, focusY, zoom,
                                         /*writeCache=*/false);
    compressArtworkFace(image, compressed, titleId, kind);
    if (!compressed.blocks.empty()) {
        steamgriddb::artwork::persistCompressed(
            path, width, height, fill, focusX, focusY, zoom, compressed);
    }
}

void fillFitFace(steamgriddb::artwork::DecodedImage& image,
                 steamgriddb::artwork::CompressedImage& compressed,
                 const std::string& path, int maxWidth, int maxHeight,
                 std::uint64_t titleId, const char* kind) {
    compressed = steamgriddb::artwork::loadCompressedFit(path, maxWidth, maxHeight);
    if (!compressed.blocks.empty()) {
        image.width = compressed.width;
        image.height = compressed.height;
        return;
    }
    image = steamgriddb::artwork::decodeFit(path, maxWidth, maxHeight, /*writeCache=*/false);
    compressArtworkFace(image, compressed, titleId, kind);
    if (!compressed.blocks.empty())
        steamgriddb::artwork::persistCompressedFit(path, maxWidth, maxHeight, compressed);
}

bool uploadArtworkFace(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                       const steamgriddb::artwork::DecodedImage& image,
                       const steamgriddb::artwork::CompressedImage& compressed) {
    if (!compressed.blocks.empty()) {
        const auto format = compressed.format == steamgriddb::artwork::BlockFormat::Bc1
            ? nxui::Texture::BlockFormat::Bc1
            : nxui::Texture::BlockFormat::Bc7;
        if (texture.loadFromCompressed(gpu, ren, compressed.blocks.data(),
                                       compressed.blocks.size(),
                                       compressed.gpuWidth, compressed.gpuHeight,
                                       format))
            return true;
        DebugLog::log("[face-bc] compressed upload failed; falling back to RGBA");
    }
    if (image.rgba.empty())
        return false;
    return texture.loadFromPixels(gpu, ren, image.rgba.data(),
                                  image.width, image.height);
}

} // namespace

void WiiUMenuApp::ensureRecentWidgetAssets(std::uint64_t titleId) {
    if (titleId == 0 || m_recentWidgetAssetTitleId == titleId) return;
    if (m_recentWidgetAssetDecode)
        m_recentWidgetAssetDecode->cancelled.store(true);
    m_recentWidgetAssetTitleId = titleId;
    const std::string heroPath = SteamGridDbManager::heroPath(titleId);
    const std::string logoPath = SteamGridDbManager::logoPath(titleId);
    m_recentWidgetAssetReady.reset();
    m_recentWidgetAssetUploadStage = 0;

    auto state = std::make_shared<RecentWidgetAssetDecodeState>();
    state->titleId = titleId;
    m_recentWidgetAssetDecode = state;
    m_recentWidgetAssetFuture = m_threadPool.submit(
        [state, heroPath, logoPath, titleId]() {
            const auto started = std::chrono::steady_clock::now();
            std::error_code error;
            if (std::filesystem::is_regular_file(heroPath, error) &&
                !state->cancelled.load()) {
                fillDecodedFace(state->hero, state->heroCompressed, heroPath,
                                640, 360, true, 0.5f, 0.5f, 1.f, titleId, "hero");
            }
            error.clear();
            if (std::filesystem::is_regular_file(logoPath, error) &&
                !state->cancelled.load()) {
                fillDecodedFace(state->logo, state->logoCompressed, logoPath,
                                384, 192, false, 0.5f, 0.5f, 1.f, titleId, "logo");
            }
            if (!state->cancelled.load()) {
                const auto iconData = AppListLoader::loadIconData(titleId);
                if (!state->cancelled.load()) {
                    state->icon = IconStreamer::decodeIconDataCached(
                        titleId, iconData, "icon");
                }
            }
            state->elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count();
        });
    DebugLog::log("[widget-recent-assets] queued title=0x%016lX",
                  static_cast<unsigned long>(titleId));
}

void WiiUMenuApp::syncRecentWidgetTextures() {
    if (!m_grid) return;
    const bool matches = m_recentWidgetLoadedTitleId != 0 &&
                         m_recentWidgetLoadedTitleId == m_recentWidgetAssetTitleId;
    for (const auto& icon : m_grid->allIcons()) {
        if (!icon || icon->entryKind() != GridEntryKind::Widget)
            continue;
        if (icon->widgetType() != switchu::widgets::WidgetType::RecentlyPlayed &&
            icon->widgetType() != switchu::widgets::WidgetType::RecentPlaytime)
            continue;
        if (icon->widgetGameTitleId() != m_recentWidgetAssetTitleId)
            continue;
        icon->setWidgetGameTextures(
            m_recentWidgetAssetTitleId,
            matches ? m_recentWidgetHero.get() : nullptr,
            matches ? m_recentWidgetLogo.get() : nullptr,
            matches ? m_recentWidgetIcon.get() : nullptr);
    }
}

void WiiUMenuApp::pollRecentWidgetAssets() {
    if (!m_recentWidgetAssetReady && m_recentWidgetAssetFuture.valid() &&
        m_recentWidgetAssetFuture.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready) {
        try {
            m_recentWidgetAssetFuture.get();
            auto decoded = std::move(m_recentWidgetAssetDecode);
            if (decoded && !decoded->cancelled.load() &&
                decoded->titleId == m_recentWidgetAssetTitleId) {
                DebugLog::log(
                    "[widget-recent-assets] decoded title=0x%016lX hero=%zu logo=%zu icon=%zu in %ldms",
                    static_cast<unsigned long>(decoded->titleId),
                    decoded->hero.rgba.size(), decoded->logo.rgba.size(),
                    decoded->icon.rgba.size(), static_cast<long>(decoded->elapsedMs));
                m_recentWidgetAssetReady = std::move(decoded);
                m_recentWidgetAssetUploadStage = 0;
            }
        } catch (const std::exception& ex) {
            DebugLog::log("[widget-recent-assets] decode failed: %s", ex.what());
            m_recentWidgetAssetDecode.reset();
        } catch (...) {
            DebugLog::log("[widget-recent-assets] decode failed: unknown exception");
            m_recentWidgetAssetDecode.reset();
        }
    }

    if (!m_recentWidgetAssetReady)
        return;

    auto& decoded = *m_recentWidgetAssetReady;
    if (m_recentWidgetAssetUploadStage == 0) {
        auto texture = std::make_unique<nxui::Texture>();
        if (artworkUploadBytes(decoded.hero, decoded.heroCompressed) > 0 &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.hero, decoded.heroCompressed))
            m_recentWidgetHero = std::move(texture);
        else
            m_recentWidgetHero.reset();
        decoded.hero.rgba.clear();
        decoded.heroCompressed.blocks.clear();
    } else if (m_recentWidgetAssetUploadStage == 1) {
        auto texture = std::make_unique<nxui::Texture>();
        if (artworkUploadBytes(decoded.logo, decoded.logoCompressed) > 0 &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.logo, decoded.logoCompressed))
            m_recentWidgetLogo = std::move(texture);
        else
            m_recentWidgetLogo.reset();
        decoded.logo.rgba.clear();
        decoded.logoCompressed.blocks.clear();
    } else if (m_recentWidgetAssetUploadStage == 2) {
        auto texture = std::make_unique<nxui::Texture>();
        if (!decoded.icon.empty() &&
            IconStreamer::uploadDecodedIcon(*texture, app().gpu(), app().renderer(),
                                            decoded.icon))
            m_recentWidgetIcon = std::move(texture);
        else
            m_recentWidgetIcon.reset();
        decoded.icon.rgba.clear();
        decoded.icon.blocks.clear();
    }

    m_recentWidgetLoadedTitleId = decoded.titleId;
    ++m_recentWidgetAssetUploadStage;
    syncRecentWidgetTextures();
    if (m_recentWidgetAssetUploadStage >= 3) {
        DebugLog::log("[widget-recent-assets] upload complete title=0x%016lX",
                      static_cast<unsigned long>(decoded.titleId));
        m_recentWidgetAssetReady.reset();
        m_recentWidgetAssetUploadStage = 0;
    }
}

void WiiUMenuApp::ensureGameArtwork(std::uint64_t titleId, bool forceReload) {
    if (titleId == 0) return;
    titleId = cartridgeHomeArtworkTitleId(titleId);
    if (titleId == 0) return;
    const auto size = artworkFaceSize(titleId);
    const bool wantWide = switchu::widgets::isLandscapeWideGameTile(size);
    const bool wantTall = switchu::widgets::isTallPosterGameTile(size);
    if (!forceReload && !wantWide && !wantTall)
        return;
    const bool decoding = m_gameArtworkDecode && m_gameArtworkDecode->titleId == titleId;
    const bool ready = m_gameArtworkReady && m_gameArtworkReady->titleId == titleId;
    const bool queued =
        std::find(m_gameArtworkDecodeQueue.begin(), m_gameArtworkDecodeQueue.end(),
                  titleId) != m_gameArtworkDecodeQueue.end();
    if (!forceReload) {
        const auto found = m_gameArtwork.find(titleId);
        if (found != m_gameArtwork.end()) {
            if ((wantWide && found->second.decodedWide)
                || (wantTall && found->second.decodedTall))
                return;
        }
        if (decoding
            && m_gameArtworkDecode->wantWide == wantWide
            && m_gameArtworkDecode->wantTall == wantTall)
            return;
        if (ready
            && m_gameArtworkReady->wantWide == wantWide
            && m_gameArtworkReady->wantTall == wantTall)
            return;
        if (queued && !(decoding || ready))
            return;
        if ((decoding
             && (m_gameArtworkDecode->wantWide != wantWide
                 || m_gameArtworkDecode->wantTall != wantTall))
            || (ready
                && (m_gameArtworkReady->wantWide != wantWide
                    || m_gameArtworkReady->wantTall != wantTall)))
            forceReload = true;
        else if (decoding || ready || queued)
            return;
    }
    if (forceReload) {
        // A clear or apply can land while the previous face is still decoding.
        // Drop that result so the old file cannot upload after the SD change.
        m_gameArtworkDecodeQueue.erase(
            std::remove(m_gameArtworkDecodeQueue.begin(), m_gameArtworkDecodeQueue.end(),
                        titleId),
            m_gameArtworkDecodeQueue.end());
        if (decoding)
            m_gameArtworkDecode->cancelled.store(true);
        if (ready) {
            m_gameArtworkReady.reset();
            m_gameArtworkUploadTextures = {};
            m_gameArtworkUploadStage = 0;
        }
    }
    m_gameArtworkDecodeQueue.push_back(titleId);
    startNextGameArtworkDecode();
}

void WiiUMenuApp::startNextGameArtworkDecode() {
    if (m_gameArtworkFuture.valid() || m_gameArtworkDecode || m_gameArtworkReady ||
        m_gameArtworkDecodeQueue.empty())
        return;
    // Visible-page faces jump the neighbour warm queue so a page turn after
    // HOME is not stuck behind off-screen posters.
    std::size_t pick = 0;
    if (m_grid && m_appLayoutMode == AppLayoutMode::Grid) {
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int page = m_grid->currentPage();
        const int begin = page * perPage;
        const int end = std::min(m_model.count(), begin + perPage);
        for (std::size_t q = 0; q < m_gameArtworkDecodeQueue.size(); ++q) {
            const std::uint64_t queued = m_gameArtworkDecodeQueue[q];
            bool visible = false;
            for (int i = begin; i < end; ++i) {
                if (cartridgeArtworkTitleId(m_model.at(i).titleId) == queued) {
                    visible = true;
                    break;
                }
            }
            if (visible) {
                pick = q;
                break;
            }
        }
    }
    const std::uint64_t titleId = m_gameArtworkDecodeQueue[pick];
    m_gameArtworkDecodeQueue.erase(m_gameArtworkDecodeQueue.begin()
                                   + static_cast<std::ptrdiff_t>(pick));
    auto state = std::make_shared<GameArtworkDecodeState>();
    state->titleId = titleId;
    const auto size = artworkFaceSize(titleId);
    state->wantWide = switchu::widgets::isLandscapeWideGameTile(size);
    state->wantTall = switchu::widgets::isTallPosterGameTile(size);
    m_gameArtworkDecode = state;
    const std::string logoPath = SteamGridDbManager::logoPath(titleId);
    const bool wantWide = state->wantWide;
    const bool wantTall = state->wantTall;
    m_gameArtworkFuture = m_threadPool.submit(
        [state, titleId, size, logoPath, wantWide, wantTall]() {
        const auto started = std::chrono::steady_clock::now();
        std::error_code error;
        if (wantWide || wantTall) {
            // Slot override or family parent, cropped by this tile size's presentation.
            const auto face = steamgriddb::slots::resolveSlotFace(
                titleId, size.columns, size.rows);
            if (!face.path.empty() && !state->cancelled.load()) {
                const auto& p = face.presentation;
                if (wantWide) {
                    fillDecodedFace(state->hero, state->heroCompressed, face.path,
                                    face.width, face.height, p.fill, p.focusX,
                                    p.focusY, p.activeZoom(), titleId, "hero");
                } else {
                    fillDecodedFace(state->poster, state->posterCompressed, face.path,
                                    face.width, face.height, p.fill, p.focusX,
                                    p.focusY, p.activeZoom(), titleId, "poster");
                }
            }
            // Grid-wide / override art is a complete card face — skip logo overlay.
            if (wantWide && !face.complete
                && (!state->hero.rgba.empty() || !state->heroCompressed.blocks.empty()) &&
                std::filesystem::is_regular_file(logoPath, error) &&
                !state->cancelled.load()) {
                fillDecodedFace(state->logo, state->logoCompressed, logoPath,
                                384, 192, false, 0.5f, 0.5f, 1.f, titleId, "logo");
            }
        }
        state->elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
    });
    DebugLog::log("[game-artwork] queued title=0x%016lX wide=%d tall=%d remaining=%zu",
                  static_cast<unsigned long>(titleId),
                  wantWide ? 1 : 0, wantTall ? 1 : 0,
                  m_gameArtworkDecodeQueue.size());
}

void WiiUMenuApp::syncGameArtworkTextures(std::uint64_t titleId) {
    if (!m_grid) return;
    // Wide / tall faces are grid-only; single-row uses poster/icon via streamer.
    if (m_appLayoutMode != AppLayoutMode::Grid) return;
    titleId = cartridgeHomeArtworkTitleId(titleId);
    if (titleId == 0) {
        for (const auto& icon : m_grid->allIcons()) {
            if (!icon || !isCartridgeSlotTitleId(icon->titleId()))
                continue;
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
        }
        return;
    }
    const auto artwork = m_gameArtwork.find(titleId);
    if (artwork == m_gameArtwork.end()) return;
    for (const auto& icon : m_grid->allIcons()) {
        if (!icon || cartridgeArtworkTitleId(icon->titleId()) != titleId)
            continue;
        if (icon->entryKind() != GridEntryKind::Application
            && icon->entryKind() != GridEntryKind::Folder)
            continue;
        const int cols = icon->gridSpanColumns();
        const int rows = icon->gridSpanRows();
        const bool wide = switchu::widgets::isLandscapeWideGameTile(cols, rows);
        const bool tall = switchu::widgets::isTallPosterGameTile(cols, rows);
        if (icon->entryKind() == GridEntryKind::Folder) {
            const bool tileLikeNone =
                icon->folderStyleIndex() == switchu::folders::kFolderStyleNone;
            // Other styles keep chrome — attach as inset cover, not a bare
            // game tile. Peeks win until custom art is present.
            if (!tileLikeNone && icon->folderPeekCount() > 0)
                continue;
            nxui::Texture* face = nullptr;
            if (tall && artwork->second.poster && artwork->second.poster->valid())
                face = artwork->second.poster.get();
            else if (wide && artwork->second.hero && artwork->second.hero->valid())
                face = artwork->second.hero.get();
            if (tileLikeNone) {
                if (wide)
                    icon->setWideGameTextures(artwork->second.hero.get(),
                                              artwork->second.logo.get());
                else
                    icon->setWideGameTextures(nullptr, nullptr);
                if (tall)
                    icon->setTallGamePoster(artwork->second.poster.get());
                else
                    icon->setTallGamePoster(nullptr);
            } else {
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
            }
            if (face) {
                icon->setFolderCoverTexture(face);
                icon->setFolderCoverIsPoster(true);
                if (tall)
                    icon->setPosterFrame(true);
            }
            continue;
        }
        if (wide)
            icon->setWideGameTextures(artwork->second.hero.get(),
                                      artwork->second.logo.get());
        if (tall)
            icon->setTallGamePoster(artwork->second.poster.get());
    }
}

void WiiUMenuApp::pollGameArtworkAssets() {
    if (!m_gameArtworkReady && m_gameArtworkFuture.valid() &&
        m_gameArtworkFuture.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready) {
        try {
            m_gameArtworkFuture.get();
            auto decoded = std::move(m_gameArtworkDecode);
            if (decoded && !decoded->cancelled.load()) {
                DebugLog::log(
                    "[game-artwork] decoded title=0x%016lX hero=%zu logo=%zu poster=%zu in %ldms",
                    static_cast<unsigned long>(decoded->titleId),
                    artworkUploadBytes(decoded->hero, decoded->heroCompressed),
                    artworkUploadBytes(decoded->logo, decoded->logoCompressed),
                    artworkUploadBytes(decoded->poster, decoded->posterCompressed),
                    static_cast<long>(decoded->elapsedMs));
                m_gameArtworkReady = std::move(decoded);
                m_gameArtworkUploadTextures = {};
                m_gameArtworkUploadStage = 0;
            }
        } catch (const std::exception& ex) {
            DebugLog::log("[game-artwork] decode failed: %s", ex.what());
            m_gameArtworkDecode.reset();
        } catch (...) {
            DebugLog::log("[game-artwork] decode failed: unknown exception");
            m_gameArtworkDecode.reset();
        }
    }

    // Let recent-widget artwork finish first. This keeps the combined handoff
    // capped to one large texture upload on these frames.
    if (!m_gameArtworkReady) {
        startNextGameArtworkDecode();
        return;
    }
    if (m_recentWidgetAssetReady)
        return;
    // Decode can finish on a worker while the user is moving; keep the GPU
    // upload off those frames so D-pad repeats stay on vsync. Layout morph /
    // post-toggle settle still uploads: holding there left grid cards empty
    // after every return from single-row.
    const bool readyOnVisiblePage = [&]() {
        if (!m_grid || !m_gameArtworkReady
            || m_appLayoutMode != AppLayoutMode::Grid)
            return false;
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int page = m_grid->currentPage();
        const int begin = page * perPage;
        const int end = std::min(m_model.count(), begin + perPage);
        for (int i = begin; i < end; ++i) {
            if (cartridgeArtworkTitleId(m_model.at(i).titleId)
                == m_gameArtworkReady->titleId)
                return true;
        }
        return false;
    }();
    bool visibleFacePending = readyOnVisiblePage;
    if (!visibleFacePending && m_grid && m_appLayoutMode == AppLayoutMode::Grid) {
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int page = m_grid->currentPage();
        const int begin = page * perPage;
        const int end = std::min(m_model.count(), begin + perPage);
        auto titleVisible = [&](std::uint64_t titleId) {
            if (titleId == 0)
                return false;
            for (int i = begin; i < end; ++i) {
                if (cartridgeArtworkTitleId(m_model.at(i).titleId) == titleId)
                    return true;
            }
            return false;
        };
        visibleFacePending =
            (m_gameArtworkDecode && titleVisible(m_gameArtworkDecode->titleId))
            || (m_gameArtworkReady && titleVisible(m_gameArtworkReady->titleId));
        if (!visibleFacePending) {
            for (const std::uint64_t queued : m_gameArtworkDecodeQueue) {
                if (titleVisible(queued)) {
                    visibleFacePending = true;
                    break;
                }
            }
        }
    }
    // Hold still keeps neighbour uploads off D-pad frames. A visible card
    // waiting on art must not sit empty until the browse hold expires.
    if (holdHomeBrowseHeavyWork()
        && !visibleFacePending
        && m_layoutTransition.kind == LayoutTransitionKind::Idle
        && !m_pendingNeighborArtBurst
        && !(m_grid && m_grid->isLayoutMorphing()))
        return;

    auto& decoded = *m_gameArtworkReady;
    constexpr std::uint64_t kTextImageReserve = 4u * 1024u * 1024u;
    // Tall faces have no hero/logo. Uploading the poster on the first stage
    // avoids two empty frames where a 1×2 / 1×3 card stayed blank.
    if (decoded.wantTall && !decoded.wantWide && m_gameArtworkUploadStage == 0) {
        auto texture = std::make_unique<nxui::Texture>();
        const std::size_t posterBytes =
            artworkUploadBytes(decoded.poster, decoded.posterCompressed);
        if (posterBytes > 0 &&
            app().gpu().imageMemoryAvailable() >
                kTextImageReserve + posterBytes &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.poster, decoded.posterCompressed))
            m_gameArtworkUploadTextures.poster = std::move(texture);
        decoded.poster.rgba.clear();
        decoded.posterCompressed.blocks.clear();
        decoded.hero.rgba.clear();
        decoded.heroCompressed.blocks.clear();
        decoded.logo.rgba.clear();
        decoded.logoCompressed.blocks.clear();
        m_gameArtworkUploadStage = 2;
    } else if (m_gameArtworkUploadStage == 0) {
        auto texture = std::make_unique<nxui::Texture>();
        const std::size_t heroBytes =
            artworkUploadBytes(decoded.hero, decoded.heroCompressed);
        if (heroBytes > 0 &&
            app().gpu().imageMemoryAvailable() >
                kTextImageReserve + heroBytes &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.hero, decoded.heroCompressed))
            m_gameArtworkUploadTextures.hero = std::move(texture);
        decoded.hero.rgba.clear();
        decoded.heroCompressed.blocks.clear();
    } else if (m_gameArtworkUploadStage == 1) {
        auto texture = std::make_unique<nxui::Texture>();
        const std::size_t logoBytes =
            artworkUploadBytes(decoded.logo, decoded.logoCompressed);
        if (logoBytes > 0 &&
            app().gpu().imageMemoryAvailable() >
                kTextImageReserve + logoBytes &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.logo, decoded.logoCompressed))
            m_gameArtworkUploadTextures.logo = std::move(texture);
        decoded.logo.rgba.clear();
        decoded.logoCompressed.blocks.clear();
    } else {
        auto texture = std::make_unique<nxui::Texture>();
        const std::size_t posterBytes =
            artworkUploadBytes(decoded.poster, decoded.posterCompressed);
        if (posterBytes > 0 &&
            app().gpu().imageMemoryAvailable() >
                kTextImageReserve + posterBytes &&
            uploadArtworkFace(*texture, app().gpu(), app().renderer(),
                              decoded.poster, decoded.posterCompressed))
            m_gameArtworkUploadTextures.poster = std::move(texture);
        decoded.poster.rgba.clear();
        decoded.posterCompressed.blocks.clear();
    }
    ++m_gameArtworkUploadStage;
    if (m_gameArtworkUploadStage >= 3) {
        const std::uint64_t titleId = decoded.titleId;
        m_gameArtworkUploadTextures.decodedWide = decoded.wantWide;
        m_gameArtworkUploadTextures.decodedTall = decoded.wantTall;
        m_gameArtwork[titleId] = std::move(m_gameArtworkUploadTextures);
        m_gameArtworkReady.reset();
        m_gameArtworkUploadStage = 0;
        syncGameArtworkTextures(titleId);
        DebugLog::log("[game-artwork] upload complete title=0x%016lX",
                      static_cast<unsigned long>(titleId));
        startNextGameArtworkDecode();
    }
}

bool WiiUMenuApp::saveWidgetsOrReport(const char* operation) {
    if (m_widgetStore.save()) return true;
    DebugLog::log("[widgets] operation failed op=%s",
                  operation ? operation : "unknown");
    m_widgetStore.load();
    auto& i18n = nxui::I18n::instance();
    m_dialogReturnFocus = m_contextMenuReturnFocus;
    m_dialog->show(i18n.tr("widget.error_title", "Widget error"),
                   i18n.tr("widget.save_error", "The widget change could not be saved."),
                   {{i18n.tr("button.ok", "OK"), {}, true}});
    focusManager().setFocus(m_dialog.get());
    return false;
}

bool WiiUMenuApp::canPlaceWidget(int targetSlot,
                                 switchu::widgets::WidgetSize size,
                                 std::uint32_t ignoringWidgetId) const {
    return canPlaceGridItem(targetSlot, size,
        ignoringWidgetId == 0 ? 0 :
            switchu::widgets::widgetTitleId(ignoringWidgetId));
}

switchu::widgets::WidgetSize WiiUMenuApp::layoutStorageSpan(
    std::uint64_t titleId) const {
    if (titleId == 0)
        return {1, 1};
    const std::uint32_t widgetId = switchu::widgets::widgetIdFromTitleId(titleId);
    if (const auto* widget = widgetId != 0 ? m_widgetStore.find(widgetId) : nullptr)
        return switchu::widgets::validatedSize(
            widget->type, widget->size, AppLayoutMode::Grid);
    return gameGridSize(titleId, AppLayoutMode::Grid);
}

switchu::widgets::WidgetSize WiiUMenuApp::layoutSlotSpan(
    std::uint64_t titleId) const {
    if (titleId == 0)
        return {1, 1};
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return {1, 1};
    const int cols = activeGridColumns();
    const int rows = activeGridRows();
    const std::uint32_t widgetId = switchu::widgets::widgetIdFromTitleId(titleId);
    if (const auto* widget = widgetId != 0 ? m_widgetStore.find(widgetId) : nullptr)
        return switchu::widgets::demoteWidgetTileToFit(
            widget->type, widget->size, AppLayoutMode::Grid, cols, rows);
    return switchu::widgets::demoteGameTileToFit(
        gameGridSize(titleId, AppLayoutMode::Grid), cols, rows);
}

switchu::widgets::WidgetSize WiiUMenuApp::artworkFaceSize(std::uint64_t titleId) const {
    if (titleId == 0 || m_appLayoutMode != AppLayoutMode::Grid)
        return {1, 1};
    if (unifiedCartridgeEnabled()) {
        if (isCartridgeSlotTitleId(titleId))
            return layoutSlotSpan(kCartridgeSlotTitleId);
        if (const AppEntry* cart = insertedGameCard()) {
            if (titleId == cart->titleId)
                return layoutSlotSpan(kCartridgeSlotTitleId);
        }
    }
    // layoutSlotSpan already demotes the saved 2×2 / 2×3 preference to the
    // live grid, and it updates as soon as Columns/Rows or Tile Size change.
    return layoutSlotSpan(titleId);
}

int WiiUMenuApp::layoutSpanAnchorFor(int cell) const {
    return layoutSpanAnchorFor(viewLayoutSlots(), cell);
}

int WiiUMenuApp::layoutSpanAnchorFor(const std::vector<std::uint64_t>& slots,
                                     int cell) const {
    if (cell < 0 || cell >= static_cast<int>(slots.size()))
        return -1;
    const int columns = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, columns * rows);
    const int pageStart = (cell / perPage) * perPage;
    for (int anchor = pageStart; anchor <= cell; ++anchor) {
        const std::uint64_t value = slots[static_cast<std::size_t>(anchor)];
        if (value == 0)
            continue;
        const auto span = layoutSlotSpan(value);
        const int anchorLocal = anchor % perPage;
        if (anchorLocal % columns + span.columns > columns ||
            anchorLocal / columns + span.rows > rows)
            continue;
        for (int dy = 0; dy < span.rows; ++dy)
            for (int dx = 0; dx < span.columns; ++dx)
                if (anchor + dy * columns + dx == cell)
                    return anchor;
    }
    return -1;
}

bool WiiUMenuApp::layoutFitsAt(const std::vector<std::uint64_t>& slots,
                               int anchor,
                               switchu::widgets::WidgetSize size) const {
    if (anchor < 0 || anchor >= static_cast<int>(slots.size()))
        return false;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return true;
    const int columns = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, columns * rows);
    const int local = anchor % perPage;
    size.columns = std::max(1, size.columns);
    size.rows = std::max(1, size.rows);
    if (local % columns + size.columns > columns ||
        local / columns + size.rows > rows)
        return false;

    // Ids live only on the anchor cell — resolve the real owner of each cell
    // (no heap alloc; layoutFitsAt is called in tight edit-mode loops).
    for (int dy = 0; dy < size.rows; ++dy) {
        for (int dx = 0; dx < size.columns; ++dx) {
            const int cell = anchor + dy * columns + dx;
            if (cell >= static_cast<int>(slots.size()))
                return false;
            if (layoutSpanAnchorFor(slots, cell) >= 0)
                return false;
        }
    }
    return true;
}

int WiiUMenuApp::layoutDropAnchorFor(const std::vector<std::uint64_t>& slots,
                                     int dropCell,
                                     switchu::widgets::WidgetSize size) const {
    if (dropCell < 0 || dropCell >= static_cast<int>(slots.size()))
        return -1;
    size.columns = std::max(1, size.columns);
    size.rows = std::max(1, size.rows);
    if (layoutFitsAt(slots, dropCell, size))
        return dropCell;

    const int columns = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, columns * rows);
    const int pageStart = (dropCell / perPage) * perPage;
    const int dropLocal = dropCell % perPage;
    const int dropCol = dropLocal % columns;
    const int dropRow = dropLocal / columns;

    int best = -1;
    int bestScore = std::numeric_limits<int>::max();
    // Only top-lefts whose footprint covers dropCell. A previous "nearest
    // empty 4x2 anywhere" fallback snapped a held 4x2 back onto its old
    // hole when dropping onto a 2x1 — swap looked broken one direction.
    for (int dy = 0; dy < size.rows; ++dy) {
        for (int dx = 0; dx < size.columns; ++dx) {
            const int anchorCol = dropCol - dx;
            const int anchorRow = dropRow - dy;
            if (anchorCol < 0 || anchorRow < 0)
                continue;
            if (anchorCol + size.columns > columns ||
                anchorRow + size.rows > rows)
                continue;
            const int anchor = pageStart + anchorRow * columns + anchorCol;
            if (!layoutFitsAt(slots, anchor, size))
                continue;
            const int score = std::abs(dx) + std::abs(dy) * 8
                + std::abs(anchor - dropCell);
            if (score < bestScore) {
                bestScore = score;
                best = anchor;
            }
        }
    }
    return best;
}

bool WiiUMenuApp::canPlaceGridItem(int targetSlot,
                                   switchu::widgets::WidgetSize size,
                                   std::uint64_t ignoringTitleId,
                                   std::uint64_t alsoIgnoringTitleId) const {
    const auto& slots = viewLayoutSlots();
    if (targetSlot < 0 || targetSlot >= static_cast<int>(slots.size()))
        return false;
    size = m_appLayoutMode == AppLayoutMode::DynamicLine
        ? switchu::widgets::WidgetSize{1, 1} : size;
    const int columns = activeGridColumns();
    const int rows = activeGridRows();
    // Placement / resize requests may still be the preferred size; demote to
    // the active grid so portrait (or a tight Interface grid) can accept them.
    if (m_appLayoutMode == AppLayoutMode::Grid)
        size = switchu::widgets::demoteGameTileToFit(size, columns, rows);
    const int perPage = columns * rows;
    const int local = targetSlot % perPage;
    const int targetColumn = local % columns;
    const int targetRow = local / columns;
    if (targetColumn + size.columns > columns || targetRow + size.rows > rows)
        return false;

    std::vector<bool> occupied(slots.size(), false);
    for (int index = 0; index < static_cast<int>(slots.size()); ++index) {
        const std::uint64_t value = slots[static_cast<std::size_t>(index)];
        if (value == 0) continue;
        if (value == ignoringTitleId || value == alsoIgnoringTitleId) continue;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            occupied[static_cast<std::size_t>(index)] = true;
            continue;
        }
        const auto widgetSize = layoutSlotSpan(value);
        const int widgetLocal = index % perPage;
        const int widgetColumn = widgetLocal % columns;
        const int widgetRow = widgetLocal / columns;
        if (widgetColumn + widgetSize.columns > columns ||
            widgetRow + widgetSize.rows > rows) {
            occupied[static_cast<std::size_t>(index)] = true;
            continue;
        }
        for (int dy = 0; dy < widgetSize.rows; ++dy) {
            for (int dx = 0; dx < widgetSize.columns; ++dx) {
                const int cell = index + dy * columns + dx;
                if (cell < static_cast<int>(occupied.size()))
                    occupied[static_cast<std::size_t>(cell)] = true;
            }
        }
    }

    for (int dy = 0; dy < size.rows; ++dy) {
        for (int dx = 0; dx < size.columns; ++dx) {
            const int cell = targetSlot + dy * columns + dx;
            if (cell >= static_cast<int>(occupied.size()) ||
                occupied[static_cast<std::size_t>(cell)])
                return false;
        }
    }
    return true;
}

void WiiUMenuApp::normalizeWidgetPlacements() {
    // Derived portrait is a view projection — never relocate landscape slots.
    if (portraitLayoutDerived())
        return;

    std::vector<std::uint64_t>& slots =
        (m_homeLayout.isPortrait() && m_config.separatePortraitLayout)
            ? m_portraitLayoutSlots
            : m_layoutSlots;
    if (slots.empty())
        return;

    // Landscape canonical layout always normalizes against Interface dims so a
    // portrait session cannot rewrite it. Separate portrait uses active dims.
    const int columns = m_homeLayout.isPortrait()
        ? activeGridColumns() : landscapeGridColumns();
    const int rows = m_homeLayout.isPortrait()
        ? activeGridRows() : landscapeGridRows();
    const int perPage = std::max(1, columns * rows);

    auto knownLayoutTitle = [&](std::uint64_t titleId) {
        if (titleId == 0)
            return false;
        if (switchu::widgets::widgetIdFromTitleId(titleId) != 0) {
            const auto* widget = m_widgetStore.find(
                switchu::widgets::widgetIdFromTitleId(titleId));
            return widget && !switchu::widgets::supportedSizes(
                widget->type, AppLayoutMode::Grid).empty();
        }
        if (isFolderTitleId(titleId))
            return true;
        return std::any_of(m_allApps.begin(), m_allApps.end(),
            [titleId](const AppEntry& app) { return app.titleId == titleId; });
    };

    auto demotionChain = [&](std::uint64_t titleId) {
        const auto preferred = layoutStorageSpan(titleId);
        if (const auto* widget = m_widgetStore.find(
                switchu::widgets::widgetIdFromTitleId(titleId))) {
            std::vector<switchu::widgets::WidgetSize> chain{preferred};
            if (preferred.columns > columns || preferred.rows > rows) {
                const auto demoted = switchu::widgets::demoteWidgetTileToFit(
                    widget->type, widget->size, AppLayoutMode::Grid, columns, rows);
                if (!(chain.back() == demoted))
                    chain.push_back(demoted);
            }
            return chain;
        }
        return switchu::widgets::gameTileDemotionChain(preferred);
    };

    auto footprintFits = [&](int anchor, switchu::widgets::WidgetSize size,
                             std::uint64_t owner,
                             const std::vector<std::uint64_t>& view) {
        if (anchor < 0 || anchor >= static_cast<int>(view.size()))
            return false;
        size.columns = std::max(1, size.columns);
        size.rows = std::max(1, size.rows);
        const int local = anchor % perPage;
        const int column = local % columns;
        const int row = local / columns;
        if (column + size.columns > columns || row + size.rows > rows)
            return false;
        for (int dy = 0; dy < size.rows; ++dy) {
            for (int dx = 0; dx < size.columns; ++dx) {
                const int cell = anchor + dy * columns + dx;
                if (cell >= static_cast<int>(view.size()))
                    return false;
                const std::uint64_t occupant = view[static_cast<std::size_t>(cell)];
                if (occupant != 0 && occupant != owner)
                    return false;
            }
        }
        return true;
    };

    auto pickPlacementAt = [&](int anchor, std::uint64_t titleId,
                               const std::vector<std::uint64_t>& view,
                               switchu::widgets::WidgetSize& outSize) {
        for (const auto candidate : demotionChain(titleId)) {
            if (candidate.columns > columns || candidate.rows > rows)
                continue;
            if (footprintFits(anchor, candidate, titleId, view)) {
                outSize = candidate;
                return anchor;
            }
        }
        return -1;
    };

    std::unordered_set<std::uint64_t> seen;
    struct MultiAnchor {
        int slot = -1;
        std::uint64_t titleId = 0;
    };
    std::vector<MultiAnchor> multi;
    seen.reserve(slots.size());
    for (int index = 0; index < static_cast<int>(slots.size()); ++index) {
        const std::uint64_t titleId = slots[static_cast<std::size_t>(index)];
        if (titleId == 0 || seen.count(titleId) || !knownLayoutTitle(titleId))
            continue;
        seen.insert(titleId);
        const auto preferred = layoutStorageSpan(titleId);
        if (preferred.columns <= 1 && preferred.rows <= 1)
            continue;
        multi.push_back({index, titleId});
    }
    if (multi.empty())
        return;

    struct Relocate {
        int slot = -1;
        std::uint64_t titleId = 0;
    };
    std::vector<Relocate> relocate;
    for (const auto& entry : multi) {
        switchu::widgets::WidgetSize placed{};
        if (pickPlacementAt(entry.slot, entry.titleId, slots, placed) >= 0)
            continue;
        relocate.push_back({entry.slot, entry.titleId});
    }
    if (relocate.empty())
        return;

    for (const auto& entry : relocate) {
        for (auto& slotTid : slots) {
            if (slotTid == entry.titleId)
                slotTid = 0;
        }
    }

    for (const auto& entry : relocate) {
        switchu::widgets::WidgetSize placed{};
        int target = pickPlacementAt(entry.slot, entry.titleId, slots, placed);
        if (target < 0) {
            for (int candidate = entry.slot;
                 candidate < static_cast<int>(slots.size()) && target < 0; ++candidate) {
                target = pickPlacementAt(candidate, entry.titleId, slots, placed);
            }
        }
        while (target < 0) {
            const std::size_t oldSize = slots.size();
            slots.resize(oldSize + static_cast<std::size_t>(perPage), 0);
            target = pickPlacementAt(static_cast<int>(oldSize), entry.titleId, slots, placed);
        }
        slots[static_cast<std::size_t>(target)] = entry.titleId;
        if (target != entry.slot)
            m_layoutDirty = true;
        DebugLog::log("[layout] relocated multi-cell title %016llX slot %d -> %d",
                      static_cast<unsigned long long>(entry.titleId), entry.slot,
                      target);
    }
}

std::string WiiUMenuApp::resolveWidgetAssetRef(const std::string& assetRef) const {
    if (assetRef.empty() || assetRef.find("..") != std::string::npos ||
        assetRef.find('\\') != std::string::npos)
        return {};
    if (assetRef.rfind("widget:", 0) == 0) {
        const std::string relative = assetRef.substr(7);
        return relative.empty() ? std::string()
            : std::string(switchu::widgets::WidgetStore::kAssetRoot) + "/" + relative;
    }
    if (assetRef.rfind("theme:", 0) == 0) {
        const std::string relative = assetRef.substr(6);
        if (relative.empty() || m_effectivePreset.installPath.empty()) return {};
        return m_effectivePreset.installPath + "/" + relative;
    }
    return {};
}

void WiiUMenuApp::syncWidgetPageAssets() {
    if (!m_grid || m_grid->allIcons().empty()) return;

    const auto& icons = m_grid->allIcons();
    m_widgetAssetCurrentScratch.assign(icons.size(), 0);
    m_widgetAssetKeepScratch.assign(icons.size(), 0);
    auto& current = m_widgetAssetCurrentScratch;
    auto& keep = m_widgetAssetKeepScratch;
    // PrefetchThenMorph flips m_appLayoutMode immediately while the CURRENT
    // grid (wide/tall faces) stays on-screen until commit. Drive residency off
    // visualMode so we do not clear those faces into a blank wait (~150–220ms).
    const bool morphing =
        m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph;
    const bool dynamicLine = morphing
        ? (m_layoutTransition.visualMode == AppLayoutMode::DynamicLine)
        : (m_appLayoutMode == AppLayoutMode::DynamicLine);
    const int page = dynamicLine
        ? std::max(0, m_grid->focusedGlobalIndex())
        : m_grid->currentPage();
    const bool pageChanged = page != m_widgetAssetPage;
    const bool sliding = m_grid->isTransitioning();
    const bool transitionEnded = m_widgetAssetsWereSliding && !sliding;
    m_widgetAssetPage = page;
    m_widgetAssetsWereSliding = sliding;

    if (dynamicLine) {
        // ~5-up shelf (±2); one extra each side for decode headroom.
        const int begin = std::max(0, page - 3);
        const int end = std::min(static_cast<int>(icons.size()), page + 4);
        for (int i = begin; i < end; ++i) {
            keep[static_cast<std::size_t>(i)] = true;
            current[static_cast<std::size_t>(i)] = true;
        }
    } else {
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int totalPages = std::max(1, m_grid->totalPages());
        const auto markPage = [&](int wantedPage, bool visibleNow) {
            if (wantedPage < 0 || wantedPage >= totalPages) return;
            const int begin = wantedPage * perPage;
            const int end = std::min(begin + perPage,
                                     static_cast<int>(icons.size()));
            for (int i = begin; i < end; ++i) {
                keep[static_cast<std::size_t>(i)] = true;
                if (visibleNow)
                    current[static_cast<std::size_t>(i)] = true;
            }
        };
        markPage(page, true);
        // Adjacent pages are warmed progressively while idle. Normal page
        // changes therefore never decode a GIF in the middle of the slide.
        markPage(page - 1, false);
        markPage(page + 1, false);
        // Hold ZL/ZR can jump to the first or last page. That source page is
        // still on screen during the slide, so keep its faces bound.
        if (sliding)
            markPage(m_grid->slideSourcePage(), true);
        // Infinite scroll: last↔first is also adjacent — without this, wrap
        // releases wide/tall faces and the tile flashes streamer Poster/icon
        // for ~40–100ms while they re-decode.
        if (infiniteScrollActive() && totalPages > 1) {
            if (page == 0)
                markPage(totalPages - 1, false);
            if (page == totalPages - 1)
                markPage(0, false);
        }
        // Hold jump lands on the first or last page. Keep those faces warm
        // even when that page is more than one step away.
        if (totalPages > 2) {
            markPage(0, page == 0);
            markPage(totalPages - 1, page == totalPages - 1);
        }
    }

    // Each wide card owns a hero (+ logo); each tall face owns a poster.
    // Keep the rendered page and the neighboring pages resident, matching
    // the square-icon streamer. Dropping a 1×2 / 3×1 face as soon as the
    // slide ended made the next visit decode it again and the card popped
    // in empty. 1×1 / 2×2 never hit this path.
    std::unordered_set<std::uint64_t> currentGameArtwork;
    std::unordered_set<std::uint64_t> retainedGameArtwork;
    for (std::size_t i = 0; i < icons.size(); ++i) {
        const auto* icon = icons[i].get();
        if (!icon
            || (icon->entryKind() != GridEntryKind::Application
                && icon->entryKind() != GridEntryKind::Folder))
            continue;
        const int cols = icon->gridSpanColumns();
        const int rows = icon->gridSpanRows();
        // Prefer layout size over the icon's live span so a one-frame 1×1
        // during Tile Size / reflow does not drop resident wide/tall faces.
        const auto layoutSize = m_openFolderId != 0
            ? switchu::widgets::WidgetSize{1, 1}
            : gameGridSize(icon->titleId(), AppLayoutMode::Grid);
        const bool wantsFace =
            switchu::widgets::isLandscapeWideGameTile(cols, rows)
            || switchu::widgets::isTallPosterGameTile(cols, rows)
            || switchu::widgets::isLandscapeWideGameTile(layoutSize)
            || switchu::widgets::isTallPosterGameTile(layoutSize);
        if (!wantsFace)
            continue;
        const std::uint64_t artId = cartridgeArtworkTitleId(icon->titleId());
        if (current[i]) {
            currentGameArtwork.insert(artId);
            retainedGameArtwork.insert(artId);
        } else if (keep[i]) {
            // Neighbor pages stay warm while idle so a page turn can bind
            // the face on the first slide frame. Wrap pages are already in keep.
            retainedGameArtwork.insert(artId);
        }
        if (icon == m_editSourceIcon)
            retainedGameArtwork.insert(artId);
    }
    // Folder open swaps the grid onto folder members, but HOME tall/wide faces
    // stay parked for close. Dropping them here blanked the root grid until
    // each poster/hero decoded again.
    for (const auto& parked : m_parkedHomeIcons) {
        if (parked.second)
            retainedGameArtwork.insert(cartridgeArtworkTitleId(parked.first));
    }
    // Single-row spans are 1x1, so the loop above would drop every tall/wide
    // face. setAppLayoutMode also flips m_appLayoutMode to Grid *before* the
    // morph rebuilds spans — during PrefetchThenMorph icons are still 1x1 and
    // dynamicLine is already false, which used to release the face and cancel
    // its decode so grid briefly painted the single-row Poster crop. Pin the
    // focused title as both retained and "current" across that window.
    std::uint64_t focusTid = 0;
    if (m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph
        && m_layoutTransition.focusId != 0) {
        focusTid = cartridgeArtworkTitleId(m_layoutTransition.focusId);
        // Hold every already-resident face through the morph so neighbours
        // do not release→redecode and flash streamer art mid-transition.
        for (const auto& entry : m_gameArtwork)
            retainedGameArtwork.insert(entry.first);
    } else if (dynamicLine) {
        if (auto* cur = m_grid->focusManager().current();
            cur && cur->tag() == "glossy_icon")
            focusTid = cartridgeArtworkTitleId(
                static_cast<GlossyIcon*>(cur)->titleId());
        // Single-row unbinds tall/wide faces, but the GPU textures can stay.
        // Releasing them here made every return to grid re-decode the same
        // cards; the browse hold then delayed those uploads so tiles stayed
        // empty across revisits. Icons already drop the pointers below.
        for (const auto& entry : m_gameArtwork)
            retainedGameArtwork.insert(entry.first);
    }
    if (focusTid != 0 && m_openFolderId == 0) {
        const auto size = artworkFaceSize(focusTid);
        if (switchu::widgets::isLandscapeWideGameTile(size)
            || switchu::widgets::isTallPosterGameTile(size)) {
            retainedGameArtwork.insert(focusTid);
            currentGameArtwork.insert(focusTid);
        }
    }

    // Neighbor pages are retained and warmed. Cancelling anything that is not
    // on the current page dropped those decodes every frame, then the warm
    // pass queued them again — an SD read loop that could stall the UI.
    m_gameArtworkDecodeQueue.erase(
        std::remove_if(m_gameArtworkDecodeQueue.begin(), m_gameArtworkDecodeQueue.end(),
            [&retainedGameArtwork](std::uint64_t titleId) {
                return !retainedGameArtwork.count(titleId);
            }),
        m_gameArtworkDecodeQueue.end());
    if (m_gameArtworkDecode &&
        !retainedGameArtwork.count(m_gameArtworkDecode->titleId))
        m_gameArtworkDecode->cancelled.store(true);
    if (m_gameArtworkReady &&
        !retainedGameArtwork.count(m_gameArtworkReady->titleId)) {
        m_gameArtworkReady.reset();
        m_gameArtworkUploadTextures = {};
        m_gameArtworkUploadStage = 0;
    }

    std::vector<std::uint64_t> releaseGameArtwork;
    for (const auto& entry : m_gameArtwork) {
        if (!retainedGameArtwork.count(entry.first))
            releaseGameArtwork.push_back(entry.first);
    }
    if (!releaseGameArtwork.empty()) {
        for (const auto& icon : icons) {
            if (icon && std::find(releaseGameArtwork.begin(),
                                  releaseGameArtwork.end(),
                                  cartridgeArtworkTitleId(icon->titleId())) !=
                            releaseGameArtwork.end()) {
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
            }
        }
        for (auto& parked : m_parkedHomeIcons) {
            if (parked.second && std::find(releaseGameArtwork.begin(),
                                           releaseGameArtwork.end(),
                                           cartridgeArtworkTitleId(parked.first)) !=
                                    releaseGameArtwork.end()) {
                parked.second->setWideGameTextures(nullptr, nullptr);
                parked.second->setTallGamePoster(nullptr);
            }
        }
        app().gpu().waitIdle();
        for (const std::uint64_t titleId : releaseGameArtwork)
            m_gameArtwork.erase(titleId);
#ifdef NXUI_BACKEND_DEKO3D
        app().renderer().reclaimReleasedTextureSlotsAfterIdle();
#endif
        DebugLog::log("[game-artwork] released=%zu page=%d gpu=%llu/%llu",
                      releaseGameArtwork.size(), page,
                      static_cast<unsigned long long>(app().gpu().imageMemoryUsed()),
                      static_cast<unsigned long long>(app().gpu().imageMemoryBudget()));
    }
    // Bind/clear faces from the *visual* layout (see dynamicLine above), not
    // the already-flipped destination mode during PrefetchThenMorph.
    if (!dynamicLine) {
        for (std::size_t i = 0; i < icons.size(); ++i) {
            auto* icon = icons[i].get();
            if (!icon || !current[i]
                || (icon->entryKind() != GridEntryKind::Application
                    && icon->entryKind() != GridEntryKind::Folder))
                continue;
            const int cols = icon->gridSpanColumns();
            const int rows = icon->gridSpanRows();
            const bool wide = switchu::widgets::isLandscapeWideGameTile(cols, rows);
            const bool tall = switchu::widgets::isTallPosterGameTile(cols, rows);
            if (!wide && !tall)
                continue;
            // Folder peeks own the face until custom poster / poster-wide is set.
            if (icon->entryKind() == GridEntryKind::Folder
                && icon->folderPeekCount() > 0)
                continue;
            const auto artwork = m_gameArtwork.find(
                cartridgeHomeArtworkTitleId(icon->titleId()));
            if (artwork != m_gameArtwork.end()) {
                if ((wide && !artwork->second.decodedWide)
                    || (tall && !artwork->second.decodedTall))
                    ensureGameArtwork(icon->titleId());
                if (icon->entryKind() == GridEntryKind::Folder) {
                    const bool tileLikeNone =
                        icon->folderStyleIndex() == switchu::folders::kFolderStyleNone;
                    nxui::Texture* face = nullptr;
                    if (tall && artwork->second.poster
                        && artwork->second.poster->valid())
                        face = artwork->second.poster.get();
                    else if (wide && artwork->second.hero
                             && artwork->second.hero->valid())
                        face = artwork->second.hero.get();
                    if (tileLikeNone) {
                        if (wide)
                            icon->setWideGameTextures(artwork->second.hero.get(),
                                                      artwork->second.logo.get());
                        else
                            icon->setWideGameTextures(nullptr, nullptr);
                        if (tall)
                            icon->setTallGamePoster(artwork->second.poster.get());
                        else
                            icon->setTallGamePoster(nullptr);
                    } else {
                        icon->setWideGameTextures(nullptr, nullptr);
                        icon->setTallGamePoster(nullptr);
                    }
                    if (face) {
                        icon->setFolderCoverTexture(face);
                        icon->setFolderCoverIsPoster(true);
                        if (tall)
                            icon->setPosterFrame(true);
                    }
                } else {
                    if (wide)
                        icon->setWideGameTextures(artwork->second.hero.get(),
                                                  artwork->second.logo.get());
                    else
                        icon->setWideGameTextures(nullptr, nullptr);
                    if (tall)
                        icon->setTallGamePoster(artwork->second.poster.get());
                    else
                        icon->setTallGamePoster(nullptr);
                }
            } else {
                // Face was erased (size demoted) or not yet decoded — drop
                // stale pointers so we never draw freed textures.
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
                ensureGameArtwork(icon->titleId());
            }
        }
        // Warm neighbor pages after the visible page is queued, so the next
        // turn already has its tall/wide faces. Bind any face that finished
        // while that page was off-screen.
        if (!sliding) {
            for (std::size_t i = 0; i < icons.size(); ++i) {
                auto* icon = icons[i].get();
                if (!icon || !keep[i] || current[i]
                    || (icon->entryKind() != GridEntryKind::Application
                        && icon->entryKind() != GridEntryKind::Folder))
                    continue;
                const int cols = icon->gridSpanColumns();
                const int rows = icon->gridSpanRows();
                const bool wide = switchu::widgets::isLandscapeWideGameTile(cols, rows);
                const bool tall = switchu::widgets::isTallPosterGameTile(cols, rows);
                if (!wide && !tall)
                    continue;
                if (icon->entryKind() == GridEntryKind::Folder
                    && icon->folderPeekCount() > 0)
                    continue;
                const auto artwork = m_gameArtwork.find(
                    cartridgeHomeArtworkTitleId(icon->titleId()));
                if (artwork == m_gameArtwork.end()) {
                    ensureGameArtwork(icon->titleId());
                    continue;
                }
                if ((wide && !artwork->second.decodedWide)
                    || (tall && !artwork->second.decodedTall))
                    ensureGameArtwork(icon->titleId());
                if (icon->entryKind() == GridEntryKind::Folder) {
                    const bool tileLikeNone =
                        icon->folderStyleIndex() == switchu::folders::kFolderStyleNone;
                    nxui::Texture* face = nullptr;
                    if (tall && artwork->second.poster
                        && artwork->second.poster->valid())
                        face = artwork->second.poster.get();
                    else if (wide && artwork->second.hero
                             && artwork->second.hero->valid())
                        face = artwork->second.hero.get();
                    if (tileLikeNone) {
                        if (wide)
                            icon->setWideGameTextures(artwork->second.hero.get(),
                                                      artwork->second.logo.get());
                        if (tall)
                            icon->setTallGamePoster(artwork->second.poster.get());
                    }
                    if (face) {
                        icon->setFolderCoverTexture(face);
                        icon->setFolderCoverIsPoster(true);
                        if (tall)
                            icon->setPosterFrame(true);
                    }
                    continue;
                }
                if (wide)
                    icon->setWideGameTextures(artwork->second.hero.get(),
                                              artwork->second.logo.get());
                else
                    icon->setWideGameTextures(nullptr, nullptr);
                if (tall)
                    icon->setTallGamePoster(artwork->second.poster.get());
                else
                    icon->setTallGamePoster(nullptr);
            }
        }
    } else if (!morphing) {
        // Destination single-row is live — drop grid faces. Skip while still
        // morphing FROM grid so commit can swap art atomically.
        for (std::size_t i = 0; i < icons.size(); ++i) {
            auto* icon = icons[i].get();
            if (icon
                && (icon->entryKind() == GridEntryKind::Application
                    || icon->entryKind() == GridEntryKind::Folder)) {
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
            }
        }
    }

    if (pageChanged || transitionEnded) {
        for (std::size_t i = 0; i < icons.size(); ++i) {
            if (current[i] && icons[i])
                icons[i]->allowWidgetImageAssetRetry();
        }
    }

    // Decoding is performed by the worker pool. Keep the Deko side deliberately
    // small: at most two finished frames are uploaded per UI frame.
    int animationUploads = 0;
    for (const auto& icon : icons) {
        if (!icon || !icon->isWidgetImageAssetLoading()) continue;
        if (animationUploads >= 2) break;
        if (icon->pollWidgetImageAssetLoad(app().gpu(), app().renderer()))
            ++animationUploads;
    }

    bool currentNeedsMemory = false;
    for (std::size_t i = 0; i < icons.size(); ++i) {
        const auto* icon = icons[i].get();
        if (current[i] && icon && icon->hasWidgetImageAsset() &&
            !icon->isWidgetImageAssetLoaded() &&
            !icon->widgetImageAssetLoadAttempted()) {
            currentNeedsMemory = true;
            break;
        }
    }

    // Do not release the outgoing page until its last transition frame has
    // completed. Destruction of Deko image memory also requires the queue to
    // be idle because the preceding frame may still reference it.
    std::vector<GlossyIcon*> release;
    constexpr std::uint64_t kCurrentPageReserve = 12u * 1024u * 1024u;
    const bool reclaimPrefetchForCurrent = !sliding && currentNeedsMemory &&
        app().gpu().imageMemoryAvailable() < kCurrentPageReserve;
    if (!sliding) {
        for (std::size_t i = 0; i < icons.size(); ++i) {
            auto* icon = icons[i].get();
            const bool retainedForSmoothPaging = keep[i] &&
                !(reclaimPrefetchForCurrent && !current[i]);
            if (!icon || retainedForSmoothPaging || icon == m_editSourceIcon ||
                !icon->hasWidgetImageAsset() ||
                (!icon->isWidgetImageAssetLoaded() &&
                 !icon->isWidgetImageAssetLoading()))
                continue;
            release.push_back(icon);
        }
    }
    if (!release.empty()) {
        const bool releasesGpuMemory = std::any_of(
            release.begin(), release.end(),
            [](const GlossyIcon* icon) {
                return icon && icon->isWidgetImageAssetLoaded();
            });
        if (releasesGpuMemory)
            app().gpu().waitIdle();
        bool released = false;
        for (auto* icon : release)
            released = icon->unloadWidgetImageAsset() || released;
#ifdef NXUI_BACKEND_DEKO3D
        if (released)
            app().renderer().reclaimReleasedTextureSlotsAfterIdle();
#endif
        DebugLog::log("[widget-assets] released=%zu page=%d gpu=%llu/%llu",
                      release.size(), page,
                      static_cast<unsigned long long>(app().gpu().imageMemoryUsed()),
                      static_cast<unsigned long long>(app().gpu().imageMemoryBudget()));
    }

    // Visible assets have priority and are all attempted before rendering.
    // A failure is remembered until the page changes, preventing an expensive
    // GIF decode loop when the fixed GPU budget is genuinely exhausted.
    for (std::size_t i = 0; i < icons.size(); ++i) {
        auto* icon = icons[i].get();
        if (!current[i] || !icon || !icon->hasWidgetImageAsset() ||
            icon->isWidgetImageAssetLoaded() ||
            icon->widgetImageAssetLoadAttempted())
            continue;
        icon->startWidgetImageAssetLoad(
            m_threadPool, app().gpu(), app().renderer());
    }

    if (sliding) return;

    // Decode at most one off-screen asset per frame. Keep enough space for
    // text and for a reasonably-sized current-page animation; prefetching is
    // opportunistic and must never starve the UI itself.
    constexpr std::uint64_t kPrefetchReserve = 8u * 1024u * 1024u;
    if (app().gpu().imageMemoryAvailable() <= kPrefetchReserve) return;
    for (std::size_t i = 0; i < icons.size(); ++i) {
        auto* icon = icons[i].get();
        if (!keep[i] || current[i] || !icon ||
            !icon->hasWidgetImageAsset() || icon->isWidgetImageAssetLoaded() ||
            icon->widgetImageAssetLoadAttempted())
            continue;
        icon->startWidgetImageAssetLoad(
            m_threadPool, app().gpu(), app().renderer());
        break;
    }
}

std::vector<std::pair<std::string, std::string>>
WiiUMenuApp::listWidgetAssets(bool screenshotsOnly) const {
    std::vector<std::pair<std::string, std::string>> result;
    std::unordered_set<std::string> seen;
    auto supported = [](std::string extension) {
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return extension == ".png" || extension == ".jpg" || extension == ".jpeg"
            || extension == ".webp" || extension == ".gif";
    };
    auto scan = [&](const std::string& root, const std::string& referencePrefix,
                    const std::string& relativeBase) {
        std::error_code ec;
        if (root.empty() || !std::filesystem::is_directory(root, ec)) return;
        std::filesystem::recursive_directory_iterator iterator(
            root, std::filesystem::directory_options::skip_permission_denied, ec);
        const std::filesystem::recursive_directory_iterator end;
        for (; !ec && iterator != end && result.size() < 64; iterator.increment(ec)) {
            if (!iterator->is_regular_file(ec) || !supported(iterator->path().extension().string()))
                continue;
            std::string relative = iterator->path().string().substr(root.size());
            while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());
            if (relative.empty()) continue;
            std::string stored = referencePrefix + relativeBase + relative;
            if (!seen.insert(stored).second) continue;
            result.emplace_back(iterator->path().filename().string(), std::move(stored));
        }
    };

    const std::string widgetRoot = switchu::widgets::WidgetStore::kAssetRoot;
    if (screenshotsOnly) {
        scan(widgetRoot + "/screenshots", "widget:", "screenshots/");
    } else {
        scan(widgetRoot, "widget:", "");
    }
    if (!m_effectivePreset.installPath.empty()) {
        const std::string& themeRoot = m_effectivePreset.installPath;
        if (screenshotsOnly) {
            scan(themeRoot + "/widgets/screenshots", "theme:", "widgets/screenshots/");
            scan(themeRoot + "/screenshots", "theme:", "screenshots/");
        } else {
            scan(themeRoot + "/widgets", "theme:", "widgets/");
            scan(themeRoot + "/assets/widgets", "theme:", "assets/widgets/");
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    return result;
}

std::string WiiUMenuApp::randomScreenshotPath(std::uint32_t widgetId) const {
    const auto assets = listWidgetAssets(true);
    if (assets.empty()) return {};
    const std::uint64_t bucket = static_cast<std::uint64_t>(std::time(nullptr)) / 60u;
    const std::size_t index = static_cast<std::size_t>(
        (bucket * 11400714819323198485ull + widgetId) % assets.size());
    return resolveWidgetAssetRef(assets[index].second);
}

void WiiUMenuApp::showAddContextMenu(int targetSlot, const nxui::Rect& anchor) {
    if (!m_contextMenu || m_openFolderId != 0) return;
    auto& i18n = nxui::I18n::instance();
    if (!m_contextMenu->isActive())
        m_contextMenuReturnFocus = focusManager().current();
    m_contextMenu->show(anchor, i18n.tr("add.title", "Add"), {
        {i18n.tr("folder.create", "Create new folder"),
         [this, targetSlot]() {
             m_contextMenu->hide();
             createFolder(targetSlot);
         }},
        {i18n.tr("widget.create", "Create new widget"),
         [this, targetSlot, anchor]() { showWidgetTypeMenu(targetSlot, anchor); }},
    });
    m_audio.playSfx(Sfx::ModalShow);
    focusManager().setFocus(m_contextMenu.get());
}

void WiiUMenuApp::showWidgetTypeMenu(int targetSlot, const nxui::Rect& anchor) {
    auto& i18n = nxui::I18n::instance();
    std::vector<ContextMenu::Item> items;
    for (auto type : {switchu::widgets::WidgetType::Clock,
                      switchu::widgets::WidgetType::RecentlyPlayed,
                      switchu::widgets::WidgetType::RecentPlaytime,
                      switchu::widgets::WidgetType::ImagePin,
                      switchu::widgets::WidgetType::Batteries}) {
        if (switchu::widgets::supportedSizes(type, m_appLayoutMode).empty())
            continue;
        items.push_back({widgetTypeLabel(type),
            [this, targetSlot, anchor, type]() {
                showWidgetSizeMenu(targetSlot, anchor, type);
            }});
    }
    m_contextMenu->show(anchor, i18n.tr("widget.choose_type", "Choose widget"),
                        std::move(items), 0,
                        [this, targetSlot, anchor]() {
                            showAddContextMenu(targetSlot, anchor);
                        });
    focusManager().setFocus(m_contextMenu.get());
}

void WiiUMenuApp::showWidgetSizeMenu(int targetSlot, const nxui::Rect& anchor,
                                     switchu::widgets::WidgetType type) {
    auto& i18n = nxui::I18n::instance();
    std::vector<ContextMenu::Item> items;
    for (const auto size : switchu::widgets::supportedSizes(type, m_appLayoutMode)) {
        const bool available = canPlaceWidget(targetSlot, size);
        // ASCII "x" — UTF-8 × was mojibaked in source and showed as ├ù.
        const std::string label = std::to_string(size.columns) + "x"
            + std::to_string(size.rows)
            + (available ? std::string()
                         : " - " + i18n.tr("widget.no_space", "No space"));
        items.push_back({label, [this, targetSlot, anchor, type, size]() {
            if (type == switchu::widgets::WidgetType::ImagePin)
                showWidgetAssetMenu(targetSlot, anchor, type, size);
            else
                createWidget(targetSlot, type, size);
        }, available});
    }
    m_contextMenu->show(anchor, i18n.tr("widget.choose_size", "Choose size"),
                        std::move(items), 0,
                        [this, targetSlot, anchor]() {
                            showWidgetTypeMenu(targetSlot, anchor);
                        });
    focusManager().setFocus(m_contextMenu.get());
}

void WiiUMenuApp::showWidgetAssetMenu(int targetSlot, const nxui::Rect& anchor,
                                      switchu::widgets::WidgetType type,
                                      switchu::widgets::WidgetSize size) {
    auto assets = listWidgetAssets(false);
    auto& i18n = nxui::I18n::instance();
    if (assets.empty()) {
        nxui::Widget* returnFocus = m_contextMenuReturnFocus;
        m_contextMenu->hide();
        m_dialogReturnFocus = returnFocus;
        m_dialog->show(i18n.tr("widget.no_assets_title", "No widget images"),
            i18n.tr("widget.no_assets_desc",
                "Add PNG, JPG, WebP or GIF files to sdmc:/config/SwitchU/widgets/assets/ or to the active theme's widgets folder."),
            {{i18n.tr("button.ok", "OK"), {}, true}});
        focusManager().setFocus(m_dialog.get());
        return;
    }
    std::vector<ContextMenu::Item> items;
    items.reserve(assets.size());
    for (auto& [label, reference] : assets) {
        items.push_back({label, [this, targetSlot, type, size, reference]() {
            createWidget(targetSlot, type, size, reference);
        }});
    }
    m_contextMenu->show(anchor, i18n.tr("widget.choose_image", "Choose image"),
                        std::move(items), 0,
                        [this, targetSlot, anchor, type]() {
                            showWidgetSizeMenu(targetSlot, anchor, type);
                        });
    focusManager().setFocus(m_contextMenu.get());
}

void WiiUMenuApp::createWidget(int targetSlot, switchu::widgets::WidgetType type,
                               switchu::widgets::WidgetSize size,
                               const std::string& assetRef) {
    size = switchu::widgets::validatedSize(type, size, m_appLayoutMode);
    if (size.columns <= 0 || size.rows <= 0) return;
    if (!canPlaceWidget(targetSlot, size)) return;
    const std::uint32_t id = m_widgetStore.create(type, size, assetRef);
    if (id == 0 || !saveWidgetsOrReport("create")) return;
    m_layoutSlots[static_cast<std::size_t>(targetSlot)] =
        switchu::widgets::widgetTitleId(id);
    m_layoutDirty = true;
    saveMenuLayout();
    if (m_contextMenu) m_contextMenu->hide();
    m_audio.playSfx(Sfx::ConfirmPositive);
    applyDisplayModel(buildRootFolderModel(), switchu::widgets::widgetTitleId(id), true);
}

void WiiUMenuApp::showWidgetOptionsMenu(std::uint32_t widgetId, int slot,
                                        const nxui::Rect& anchor) {
    const auto* widget = m_widgetStore.find(widgetId);
    if (!widget || !m_contextMenu) return;
    m_contextMenuReturnFocus = focusManager().current();
    auto& i18n = nxui::I18n::instance();
    std::vector<ContextMenu::Item> items;
    for (const auto size : switchu::widgets::supportedSizes(widget->type, m_appLayoutMode)) {
        const bool available = canPlaceWidget(slot, size, widgetId);
        const std::string label = i18n.tr("widget.resize", "Resize") + " "
            + std::to_string(size.columns) + "x" + std::to_string(size.rows);
        items.push_back({label, [this, widgetId, size]() {
            if (!m_widgetStore.setSize(widgetId, size)) {
                m_contextMenu->hide();
                return;
            }
            if (!saveWidgetsOrReport("resize")) return;
            m_contextMenu->hide();
            applyDisplayModel(buildRootFolderModel(),
                              switchu::widgets::widgetTitleId(widgetId), false);
        }, available});
    }
    items.push_back({i18n.tr("widget.delete", "Delete widget"),
        [this, widgetId]() {
            if (!m_widgetStore.remove(widgetId) || !saveWidgetsOrReport("delete")) return;
            const auto pseudoId = switchu::widgets::widgetTitleId(widgetId);
            m_retainedImagePins.erase(pseudoId);
            std::replace(m_layoutSlots.begin(), m_layoutSlots.end(), pseudoId,
                         std::uint64_t{0});
            m_layoutDirty = true;
            saveMenuLayout();
            m_contextMenu->hide();
            applyDisplayModel(buildRootFolderModel(), 0, false);
            m_audio.playSfx(Sfx::ConfirmPositive);
        }});
    m_contextMenu->show(anchor, widgetTypeLabel(widget->type), std::move(items));
    m_audio.playSfx(Sfx::ModalShow);
    focusManager().setFocus(m_contextMenu.get());
}

void WiiUMenuApp::renameFolder(std::uint32_t folderId) {
    const auto* folder = m_folderStore.find(folderId);
    if (!folder) return;
    const std::string oldName = folder->name;
    auto& i18n = nxui::I18n::instance();
    requestTextEntry(i18n.tr("folder.rename", "Rename"),
        i18n.tr("folder.rename_guide", "Rename folder"), oldName, 48, false,
        [this, folderId, oldName](const std::string& name) {
            if (name.empty() || name == oldName) return;
            m_folderStore.rename(folderId, name);
            if (!saveFoldersOrReport("rename")) return;
            if (m_openFolderId == folderId && m_folderHeaderLabel)
                m_folderHeaderLabel->setText(name);
            else {
                applyDisplayModel(buildRootFolderModel(), folderTitleId(folderId), false);
                if (switchu::siderail::holdsTitle(m_sideRail, folderTitleId(folderId))) {
                    m_sidebar.setTitleLabel(folderTitleId(folderId), name);
                    focusSideRailTitle(folderTitleId(folderId));
                }
            }
            if (m_folderOptions && m_folderOptions->isActive()
                && m_folderOptionsId == folderId)
                m_folderOptions->setFolderName(name);
        });
}

void WiiUMenuApp::renameTitle(std::uint64_t titleId) {
    if (titleId == 0)
        return;
    const std::string catalog = catalogTitleFor(titleId);
    const std::string current = displayTitleFor(titleId, catalog);
    auto& i18n = nxui::I18n::instance();
    requestTextEntry(i18n.tr("game.rename", "Rename"),
        i18n.tr("game.rename_guide", "Rename software"), current, 64, false,
        [this, titleId, catalog](const std::string& name) {
            if (!m_titleNameStore.set(titleId, name, catalog))
                return;
            if (!m_titleNameStore.save()) {
                m_titleNameStore.load();
                DebugLog::log("[title-names] rename save failed");
                return;
            }
            applyTitleDisplayName(titleId);
            if (m_gameOptions && m_gameOptions->isActive()
                && m_gameOptionsTitleId == titleId) {
                const std::string shown = displayTitleFor(titleId, catalog);
                m_gameOptions->setDisplayName(shown);
            }
            if (m_folderOptions && m_folderOptions->isActive()) {
                const std::string shown = displayTitleFor(titleId, catalog);
                for (auto& entry : m_folderOptions->softwareEntries()) {
                    if (entry.titleId == titleId)
                        entry.name = shown;
                }
                m_folderOptions->refreshSoftwareView();
            }
            m_audio.playSfx(Sfx::ConfirmPositive);
        });
}

void WiiUMenuApp::requestOpenFolder(std::uint32_t folderId, std::uint64_t focusTitleId) {
    if (!m_folderStore.find(folderId) || m_folderCaptureRequested) return;
    // Folder open reuses the HOME grid and forces page 0. Closing a grid
    // folder refocuses its tile; a rail pin has no HOME tile, so remember
    // the page the user was actually on.
    if (m_openFolderId == 0 && m_grid)
        m_homePageBeforeFolder = m_grid->currentPage();
    m_requestedFolderId = folderId;
    m_folderOpenFocusTitleId = focusTitleId;
    m_folderCaptureRequested = true;
    m_folderCaptureReady = false;
    m_folderZoomOriginRect = folderTileRect(folderId);
    if (m_cursor) m_cursor->setVisible(false);
}

void WiiUMenuApp::flipPageFromEdge(int dir) {
    if (!m_grid || m_grid->isTransitioning())
        return;
    // Single-row scrolls by focus index; grid edge-paging must not run.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return;
    const int total = m_grid->totalPages();
    int target = m_grid->currentPage() + dir;
    if (target < 0 || target >= total) {
        if (infiniteScrollActive() && total > 1)
            target = (dir < 0) ? total - 1 : 0;
        else {
            m_grid->bumpEdge(dir);
            return;
        }
    }

    const int cols = std::max(1, m_grid->columns());
    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int global = m_grid->focusedGlobalIndex();
    const int row = global >= 0 ? (global % perPage) / cols : 0;

    m_grid->startPageTransition(target, dir);
    kickPageArrow(dir);

    // Carry on along the same row, entering from the opposite edge.
    const int col = (dir > 0) ? 0 : cols - 1;
    if (m_grid->focusGlobalIndex(target * perPage + row * cols + col)) {
        if (auto* focused = m_grid->focusManager().current())
            focusManager().setFocus(focused);
    }
    m_audio.playSfx(Sfx::PageChange);
}

void WiiUMenuApp::beginForcedCursorTeleport() {
    if (!m_cursor)
        return;
    if (!m_forceCursorTeleport)
        m_savedCursorInstantMotion = m_cursor->instantMotion();
    m_forceCursorTeleport = true;
    m_cursor->setInstantMotion(true);
}

void WiiUMenuApp::endForcedCursorTeleport() {
    if (!m_forceCursorTeleport)
        return;
    m_forceCursorTeleport = false;
    if (m_cursor)
        m_cursor->setInstantMotion(m_savedCursorInstantMotion
            || m_config.cursorMotionMode == 1);
}

void WiiUMenuApp::snapCursorToFocus() {
    // Instant place (Theme Shop m_snapGridFocus pattern). updateCursor used to
    // follow with 0.2s ease and reintroduce the blue jump on folder close /
    // leave-restore.
    m_snapHomeFocus = true;
    updateCursor();
}

bool WiiUMenuApp::touchPointerActive() {
    const auto& input = app().input();
    return input.touchDown() || input.isTouching() || input.touchUp();
}

void WiiUMenuApp::syncCursorMotionForInput() {
    // Touch can jump focus anywhere on the panel. Slide looks right for
    // D-pad/stick steps; teleport keeps the ring from flying across HOME
    // or a settings list after a tap.
    const bool instant = touchPointerActive()
        || m_forceCursorTeleport
        || m_config.cursorMotionMode == 1;
    if (m_cursor)
        m_cursor->setInstantMotion(instant);
    if (m_dialog)
        m_dialog->cursor().setInstantMotion(instant);
    if (m_userSelect)
        m_userSelect->cursor().setInstantMotion(instant);
    if (m_settings)
        m_settings->setInstantCursorMotion(instant);
    if (m_themeShop)
        m_themeShop->setInstantCursorMotion(instant);
    if (m_gameOptions)
        m_gameOptions->setInstantCursorMotion(instant);
    if (m_folderOptions)
        m_folderOptions->setInstantCursorMotion(instant);
    if (m_quickSettings)
        m_quickSettings->setInstantCursorMotion(instant);
    if (m_autoThemeScreen)
        m_autoThemeScreen->setInstantCursorMotion(instant);
}

nxui::Rect WiiUMenuApp::folderTileRect(std::uint32_t folderId) const {
    if (!m_grid)
        return {};
    const std::uint64_t tid = folderTitleId(folderId);
    const auto& icons = m_grid->allIcons();
    // Single-row mode keeps every icon as a child regardless of the page index,
    // so the page window below would miss a folder outside the first page and
    // the open animation would be skipped. Scan the whole row there.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        for (const auto& icon : icons) {
            if (icon && icon->titleId() == tid)
                return icon->focusRect();
        }
        return {};
    }
    const int perPage = m_grid->iconsPerPage();
    const int start   = m_grid->currentPage() * perPage;
    const int end     = std::min(start + perPage,
                                 static_cast<int>(icons.size()));
    for (int i = start; i < end; ++i) {
        const auto& icon = icons[static_cast<std::size_t>(i)];
        if (icon && icon->titleId() == tid)
            return icon->focusRect();
    }
    return {};
}

void WiiUMenuApp::syncPageIndicator() {
    if (!m_pageIndicator || !m_grid)
        return;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine || settingsLikeWindowActive()) {
        m_pageIndicator->setVisible(false);
        return;
    }
    const int total = m_grid->totalPages();
    m_pageIndicator->setVisible(total > 1); // a lone page would draw an empty pill
    m_pageIndicator->setPageCount(total);
    m_pageIndicator->setCurrentPage(m_grid->currentPage());
}

void WiiUMenuApp::toggleAppLayoutMode() {
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return;
    // Empty-page Minus hold opens the delete dialog; a further Minus press
    // must not flip layout under that modal (selector ends up orphaned).
    if (m_lockViewActive
        || (m_dialog && m_dialog->isActive())
        || (m_contextMenu && m_contextMenu->isActive())
        || (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        || (m_quickSettings && m_quickSettings->isActive())
        || (m_textEntry && m_textEntry->isActive())
        || (m_settings && m_settings->isActive())
        || (m_themeShop && m_themeShop->isActive())
        || (m_gameOptions && m_gameOptions->isActive())
        || (m_folderOptions && m_folderOptions->isActive())
        || (m_controllerTest && m_controllerTest->isActive())
        || (m_profileCarousel && m_profileCarousel->isActive())
        || (m_userSelect && m_userSelect->isActive()))
        return;
    // Two-way flip only: grid ↔ single-row. Poster vs square tiles is a
    // Settings preference (steamGridDbShowPosterInDynamicLine), not a third
    // Change View state. Minus still works inside folders (session-only).
    setAppLayoutMode(m_appLayoutMode == AppLayoutMode::Grid
                         ? AppLayoutMode::DynamicLine
                         : AppLayoutMode::Grid);
}

void WiiUMenuApp::syncLayoutFlipState() {
    if (!m_layoutFlip)
        return;
    m_layoutFlip->setSingleRowActive(m_appLayoutMode == AppLayoutMode::DynamicLine);
}

std::string WiiUMenuApp::sortModeLabel() const {
    auto& i18n = nxui::I18n::instance();
    switch (m_config.sortMode) {
        case 1: return i18n.tr("hint.sort_alpha", "A-Z");
        case 2: return i18n.tr("hint.sort_recent", "Recent");
        default: return i18n.tr("hint.sort_custom", "My order");
    }
}

void WiiUMenuApp::cycleSortMode() {
    if (m_editMode || m_openFolderId != 0 ||
        m_appLayoutMode == AppLayoutMode::DynamicLine)
        return;
    m_config.sortMode = (m_config.sortMode + 1) % 3;
    m_config.save();
    m_audio.playSfx(Sfx::Navigate);
    reflowHomeGrid();
}

void WiiUMenuApp::configureDynamicLineNavigation(bool animateSidebar) {
    const bool dynamicLine = m_appLayoutMode == AppLayoutMode::DynamicLine;
    const bool inFolder = (m_openFolderId != 0);
    placeLayoutFlipButton();
    if (dynamicLine && !inFolder && m_topHud) {
        constexpr float kGap = 10.f;
        auto* lock = m_profileLock.get();
        auto* orient = (m_orientationBtn && m_orientationBtn->isVisible())
            ? m_orientationBtn.get() : nullptr;
        auto* clock = m_clock.get();
        auto* flip = (m_layoutFlip && m_layoutFlip->isVisible())
            ? m_layoutFlip.get() : nullptr;
        auto* battery = m_battery.get();
        const float leftMin = lock ? lock->rect().right() + kGap : kGap;
        float leftMax = m_homeLayout.logicalW() * 0.45f;
        if (orient)
            leftMax = orient->rect().x - kGap;
        else if (clock)
            leftMax = clock->rect().x - kGap;
        const float rightMin = flip ? flip->rect().right() + kGap
            : (clock ? clock->rect().right() + kGap : m_homeLayout.logicalW() * 0.55f);
        float rightMax = m_homeLayout.logicalW() - kGap;
        if (battery)
            rightMax = battery->rect().x - kGap;
        m_sidebar.setDynamicLineGutters(leftMin, leftMax, rightMin, rightMax);
    } else {
        m_sidebar.setDynamicLineGutters(-1.f, -1.f, -1.f, -1.f);
    }
    m_sidebar.setDynamicLineLayout(dynamicLine, animateSidebar);

    if (m_grid) {
        // Sidebars stay hidden in folders — never wire titles into them.
        std::vector<nxui::Widget*> leftTargets;
        std::vector<nxui::Widget*> rightTargets;
        if (!inFolder) {
            leftTargets.reserve(m_sidebar.leftButtons().size());
            rightTargets.reserve(m_sidebar.rightButtons().size());
            for (const auto& button : m_sidebar.leftButtons())
                leftTargets.push_back(button.get());
            for (const auto& button : m_sidebar.rightButtons())
                rightTargets.push_back(button.get());
        }
        m_grid->setGridSideTargets(std::move(leftTargets), std::move(rightTargets));
        // Titles UP → clock (layout menu), then Change View / profile.
        nxui::Widget* chromeUp = nullptr;
        if (m_clock && m_clock->isVisible())
            chromeUp = m_clock.get();
        else if (m_layoutFlip && m_layoutFlip->isVisible())
            chromeUp = m_layoutFlip.get();
        else if (!inFolder && m_profileLock)
            chromeUp = m_profileLock.get();
        m_grid->setDynamicLineUpTarget(chromeUp);
        m_grid->setDynamicLineDownTarget(nullptr);
        m_grid->setLineWrap(m_config.infiniteScrollDynamicLine);
    }
    m_iconStreamer.setPageWrap(infiniteScrollActive());

    if (inFolder) {
        // Compact top chrome: clock + Change View (+ profile/battery). No
        // applet sidebars — DOWN from chrome always returns to folder titles.
        m_sidebar.setDynamicLineDownAction({});
        auto* flip = (m_layoutFlip && m_layoutFlip->isVisible())
            ? m_layoutFlip.get() : nullptr;
        auto* orient = (m_orientationBtn && m_orientationBtn->isVisible())
            ? m_orientationBtn.get() : nullptr;
        auto* lock = (m_profileLock && m_profileLock->isVisible())
            ? m_profileLock.get() : nullptr;
        auto* clock = (m_clock && m_clock->isVisible())
            ? m_clock.get() : nullptr;
        auto* battery = (m_battery && m_battery->isVisible())
            ? m_battery.get() : nullptr;
        if (clock)
            wireClockNavigation();
        if (flip) {
            wireLayoutFlipNavigation();
            flip->setCustomNavigation(nxui::FocusDirection::LEFT,
                                      clock ? static_cast<nxui::Widget*>(clock)
                                            : (lock ? static_cast<nxui::Widget*>(lock)
                                                    : static_cast<nxui::Widget*>(flip)));
            flip->setCustomNavigation(nxui::FocusDirection::RIGHT,
                                      battery ? static_cast<nxui::Widget*>(battery)
                                              : static_cast<nxui::Widget*>(flip));
        }
        if (clock) {
            clock->setCustomNavigation(nxui::FocusDirection::LEFT,
                lock ? static_cast<nxui::Widget*>(lock)
                     : (orient ? static_cast<nxui::Widget*>(orient)
                               : static_cast<nxui::Widget*>(clock)));
            clock->setCustomNavigation(nxui::FocusDirection::RIGHT,
                flip ? static_cast<nxui::Widget*>(flip)
                     : (battery ? static_cast<nxui::Widget*>(battery)
                                : static_cast<nxui::Widget*>(clock)));
        }
        if (orient) {
            wireOrientationButtonNavigation();
            orient->setCustomNavigation(nxui::FocusDirection::LEFT,
                lock ? static_cast<nxui::Widget*>(lock)
                     : static_cast<nxui::Widget*>(orient));
            orient->setCustomNavigation(nxui::FocusDirection::RIGHT,
                clock ? static_cast<nxui::Widget*>(clock)
                      : (flip ? static_cast<nxui::Widget*>(flip)
                              : (battery ? static_cast<nxui::Widget*>(battery)
                                         : static_cast<nxui::Widget*>(orient))));
        }
        if (lock) {
            lock->setCustomNavigation(nxui::FocusDirection::LEFT, lock);
            lock->setCustomNavigation(nxui::FocusDirection::UP, lock);
            lock->setCustomNavigation(nxui::FocusDirection::RIGHT,
                                      clock ? static_cast<nxui::Widget*>(clock)
                                            : (flip ? static_cast<nxui::Widget*>(flip)
                                                    : (orient ? static_cast<nxui::Widget*>(orient)
                                                              : (battery ? static_cast<nxui::Widget*>(battery)
                                                                         : static_cast<nxui::Widget*>(lock)))));
            lock->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
            lock->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
            lock->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
            lock->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
                focusHomeGridFallback();
            });
        }
        if (battery) {
            battery->setCustomNavigation(nxui::FocusDirection::UP, battery);
            battery->setCustomNavigation(nxui::FocusDirection::RIGHT, battery);
            battery->setCustomNavigation(nxui::FocusDirection::LEFT,
                                         flip ? static_cast<nxui::Widget*>(flip)
                                              : (clock ? static_cast<nxui::Widget*>(clock)
                                                       : (orient ? static_cast<nxui::Widget*>(orient)
                                                                 : (lock ? static_cast<nxui::Widget*>(lock)
                                                                         : static_cast<nxui::Widget*>(battery)))));
            battery->removeAction(static_cast<uint64_t>(nxui::Button::DDown));
            battery->removeAction(static_cast<uint64_t>(nxui::Button::LStickD));
            battery->removeAction(static_cast<uint64_t>(nxui::Button::RStickD));
            battery->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
                focusHomeGridFallback();
            });
        }
        return;
    }

    if (!dynamicLine) {
        m_sidebar.setDynamicLineDownAction({});
        wireProfileLockNavigation();
        return;
    }

    wireProfileLockNavigation();

    // Resolve the app when DOWN is pressed. A persistent raw pointer here can
    // outlive icons rebuilt by a move or catalogue refresh.
    m_sidebar.setDynamicLineDownAction([this]() {
        if (!m_grid || m_appLayoutMode != AppLayoutMode::DynamicLine ||
            m_navigator.route() != switchu::navigation::Route::Home)
            return;
        auto* target = m_grid->focusManager().current();
        if (target && isCurrentFocusableWidget(target))
            focusManager().setFocus(target);
    });
}

bool WiiUMenuApp::preferPosterForMode(AppLayoutMode mode) const {
    // Battery Saver / Frame Tap memory request: icons only — posters are the
    // big single-row GPU bite.
    if (frameTapArtSuppressed())
        return false;
    return mode == AppLayoutMode::DynamicLine
        && m_config.steamGridDbEnabled
        && m_config.steamGridDbShowPosterInDynamicLine;
}

bool WiiUMenuApp::prepareFrameTapHeadroom(std::uint32_t needMb) {
    if (needMb == 0)
        needMb = 42u;
    switchu::menu::tryShrinkHeapForFrameTapAggressive(needMb);
    return frameTapHeadroomCoveredWithoutReclaim(needMb);
}

bool WiiUMenuApp::frameTapHeadroomCoveredWithoutReclaim(std::uint32_t needMb) const {
    // FT asks on every HOME return, viewer or not. When free memory already
    // covers the request, dropping every card and the hero only blanked HOME
    // for ~2.5 s (108 MB free vs 42 MB asked): keep them and let the heap
    // shrink + ACK serve FT. A streaming viewer gets a wider margin, and the
    // kFtViewerReclaimFlag file brings its unconditional reclaim back.
    const bool viewer = m_frameTapStatus.viewerConnected();
    if (viewer && m_ftViewerReclaimForced)
        return false;
    std::uint64_t freeBytes = 0;
#ifdef NXUI_BACKEND_DEKO3D
    u64 total = 0, used = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total > used) {
        freeBytes = total - used;
    }
#endif
    const std::uint64_t marginBytes = (viewer ? 48ull : 32ull) * 1024ull * 1024ull;
    const std::uint64_t needBytes = static_cast<std::uint64_t>(needMb ? needMb : 42u)
                                  * 1024ull * 1024ull;
    if (freeBytes < needBytes + marginBytes)
        return false;
    DebugLog::log("[ft-light] NeedHeadroom %uMB covered by %lluKB free (viewer=%d): "
                  "keeping cards and art", needMb,
                  static_cast<unsigned long long>(freeBytes / 1024ull), viewer ? 1 : 0);
    return true;
}

bool WiiUMenuApp::frameTapArtSuppressed() const {
    // Battery Saver keeps the icon-only lite look on purpose.
    if (m_config.batterySaver)
        return true;
    // Frame Tap is mapping its capture memory after a hard reclaim: keep art
    // down until the browse radius comes back (remount grace or hold expiry).
    // A request served from free memory keeps the art (restored is set then).
    if (m_ftHeadroomHoldActive && !m_ftRemountBrowseRestored)
        return true;
    // Launch/resume reclaim holds focus-only until browse is restored.
    if (m_frameTapLightActive && m_iconStreamer.pageCacheRadiusCap() == 0)
        return true;
    return false;
}

void WiiUMenuApp::layoutPrefetchWindow(int& page, int& pageSize) const {
    page = 0;
    pageSize = 1;
    if (!m_grid)
        return;

    if (m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph) {
        // Still displaying the previous arrangement: prefetch the tiles that
        // will be visible after the morph lands.
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            // Going to single-row while still showing the grid page.
            pageSize = std::max(1, m_grid->iconsPerPage());
            page = m_grid->currentPage();
        } else {
            int cols = activeGridColumns();
            int rows = activeGridRows();
            if (m_openFolderId != 0)
                std::tie(cols, rows) = folderViewDimensions(m_openFolderId);
            pageSize = std::max(1, cols * rows);
            const int focus = std::max(0, m_grid->focusedGlobalIndex());
            page = focus / pageSize;
        }
        return;
    }

    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        pageSize = 1;
        page = std::max(0, m_grid->focusedGlobalIndex());
    } else {
        pageSize = std::max(1, m_grid->iconsPerPage());
        page = m_grid->currentPage();
    }
}

void WiiUMenuApp::beginLayoutArtPrefetch() {
    if (!m_grid)
        return;

    // Only the focused title must be ready before the morph — neighbours can
    // lazy-load afterward. That keeps the wait to a single decode/upload.
    std::uint64_t focusId = m_layoutTransition.focusId;
    if (focusId == 0) {
        const int focus = m_grid->focusedGlobalIndex();
        const auto& icons = m_grid->allIcons();
        if (focus >= 0 && focus < static_cast<int>(icons.size())
            && icons[static_cast<std::size_t>(focus)])
            focusId = icons[static_cast<std::size_t>(focus)]->titleId();
        m_layoutTransition.focusId = focusId;
    }
    const std::uint64_t artFocusId = cartridgeHomeArtworkTitleId(focusId);

    // Destination art kind (mode already flipped). preferSingleRowPosters()
    // stays on visualMode during this wait so on-screen folders do not flip.
    const bool preferPoster = preferPosterForMode(m_appLayoutMode);
    const bool hasPoster = artFocusId != 0 && SteamGridDbManager::hasPoster(artFocusId);
    const bool hasPosterCrop = artFocusId != 0
        && SteamGridDbManager::hasPosterPresentation(artFocusId);
    std::error_code fitEc;
    // Streamer single-row posters are fit to 320x490. Older caches used 320x480.
    std::string fitCache;
    bool hasFitCache = false;
    if (artFocusId != 0) {
        const std::string poster = SteamGridDbManager::posterPath(artFocusId);
        const std::string fit490 = poster + ".fit320x490.rgba-cache";
        const std::string fit490Bc7 = poster + ".fit320x490.bc7-cache";
        // Streamer posters are 320x490. A leftover 320x480 sidecar is not ready.
        if (std::filesystem::is_regular_file(fit490Bc7, fitEc)) {
            fitCache = fit490Bc7;
            hasFitCache = true;
        } else {
            fitEc.clear();
            fitCache = fit490;
            hasFitCache = std::filesystem::is_regular_file(fit490, fitEc);
        }
    }
    auto morphSoon = [this]() { m_layoutTransition.commitNextFrame = true; };

    DebugLog::log("[layout-prefetch] begin focus=%016lX preferPoster=%d hasPoster=%d "
                  "fitCache=%d posterCrop=%d path=%s",
                  static_cast<unsigned long>(artFocusId), preferPoster ? 1 : 0,
                  hasPoster ? 1 : 0, hasFitCache ? 1 : 0, hasPosterCrop ? 1 : 0,
                  fitCache.empty() ? "(none)" : fitCache.c_str());

    // No poster on disk for this title: nothing to wait for — morph now.
    if (preferPoster && artFocusId != 0 && !hasPoster) {
        DebugLog::log("[layout-prefetch] branch=morphSoon (no poster file)");
        morphSoon();
        return;
    }
    if (focusId == 0) {
        DebugLog::log("[layout-prefetch] branch=morphSoon (no focus)");
        morphSoon();
        return;
    }

    // Warm tall/wide game faces while waiting so grid never shows the
    // single-row poster texture as an interim card face.
    if (!preferPoster && artFocusId != 0 && m_openFolderId == 0) {
        const auto size = artworkFaceSize(artFocusId);
        const bool wantWide = switchu::widgets::isLandscapeWideGameTile(size);
        const bool wantTall = switchu::widgets::isTallPosterGameTile(size);
        if (wantWide || wantTall) {
            ensureGameArtwork(artFocusId);
            const auto art = m_gameArtwork.find(artFocusId);
            const bool warm = art != m_gameArtwork.end()
                && ((wantTall && art->second.poster && art->second.poster->valid())
                    || (wantWide && art->second.hero && art->second.hero->valid()));
            // Face already GPU-resident — skip jpeg shadow wait; commit binds it.
            if (warm) {
                DebugLog::log("[layout-prefetch] branch=morphSoon (grid face warm)");
                morphSoon();
                return;
            }
        }
    }

    // Grid→line on a warm tall/wide face: keep that crop through the morph.
    // Waiting on the single-row Poster shadow (150–350ms) only hitching the
    // toggle; commit installs the Poster when ready (wide/tall continuity
    // covers the morph frames).
    if (preferPoster && artFocusId != 0) {
        const auto size = gameGridSize(focusId, AppLayoutMode::Grid);
        const auto art = m_gameArtwork.find(artFocusId);
        if (art != m_gameArtwork.end()) {
            if (switchu::widgets::isTallPosterGameTile(size)
                && art->second.poster && art->second.poster->valid()) {
                DebugLog::log("[layout-prefetch] branch=morphSoon (tall continuity)");
                morphSoon();
                return;
            }
            if (switchu::widgets::isLandscapeWideGameTile(size)
                && art->second.hero && art->second.hero->valid()) {
                DebugLog::log("[layout-prefetch] branch=morphSoon (wide continuity)");
                // Still kick the Poster shadow so commit often has it ready.
                m_iconStreamer.startShadowPrefetch(
                    preferPoster, {artFocusId},
                    [this](uint64_t titleId) {
                        const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
                        if (artId == 0)
                            return std::vector<uint8_t>{};
                        return AppListLoader::loadIconData(
                            artId, preferPosterIconData(artId));
                    });
                morphSoon();
                return;
            }
        }
    }

    // Legacy fit cache must NOT short-circuit when a Poster crop exists —
    // otherwise the morph flashes the uncropped fit while shadow catches up.
    if (preferPoster && hasFitCache && !hasPosterCrop) {
        DebugLog::log("[layout-prefetch] branch=morphSoon (fit cache hit) + shadow warm");
        m_iconStreamer.startShadowPrefetch(
            preferPoster, {artFocusId},
            [this](uint64_t titleId) {
                const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
                if (artId == 0)
                    return std::vector<uint8_t>{};
                return AppListLoader::loadIconData(artId,
                                                    preferPosterIconData(artId));
            });
        morphSoon();
        return;
    }

    DebugLog::log("[layout-prefetch] branch=waitShadow (decode/upload before morph)");
    m_iconStreamer.startShadowPrefetch(
        preferPoster, {artFocusId},
        [this](uint64_t titleId) {
            const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
            if (artId == 0)
                return std::vector<uint8_t>{};
            return AppListLoader::loadIconData(artId,
                                                preferPosterIconData(artId));
        });
}

void WiiUMenuApp::beginVisibleArtWait() {
    if (!m_grid)
        return;
    m_layoutTransition = {};
    m_layoutTransition.kind = LayoutTransitionKind::WaitForVisibleArt;
    m_layoutTransition.visualMode = m_grid->layoutMode();
    m_layoutTransition.focusId = 0;
    m_layoutTransition.editing = false;
    m_layoutTransition.elapsed = 0.f;
    m_iconStreamer.startBurst(kLayoutArtPrefetchTimeout);
    int page = 0, pageSize = 1;
    layoutPrefetchWindow(page, pageSize);
    streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                 m_grid->allIcons());
}

bool WiiUMenuApp::tryCommitInPlaceLayoutMorph(std::uint64_t focused) {
    if (!m_grid || m_editMode)
        return false;
    // Entering single-row: drop empties/continuations and morph. Returning to
    // grid needs those slots recreated — fall through to a full rebuild.
    if (m_appLayoutMode != AppLayoutMode::DynamicLine)
        return false;

    const auto morphStepStarted = std::chrono::steady_clock::now();
    const auto morphStepMs = [&morphStepStarted]() {
        return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - morphStepStarted).count());
    };

    // Compact the live grid model — avoid buildRootFolderModel / open-folder
    // rebuild (normalizeWidgetPlacements, covers, etc.) on the morph frame.
    GridModel model = compactDynamicLineEntries(m_model);

    const auto& prev = m_grid->allIcons();
    std::vector<std::shared_ptr<GlossyIcon>> icons;
    std::vector<std::uint64_t> titleIds;
    icons.reserve(static_cast<std::size_t>(model.count()));
    titleIds.reserve(static_cast<std::size_t>(model.count()));

    std::size_t pi = 0;
    for (int i = 0; i < model.count(); ++i) {
        const auto& entry = model.at(i);
        std::shared_ptr<GlossyIcon> match;
        while (pi < prev.size()) {
            const auto& cand = prev[pi++];
            if (!cand)
                continue;
            const auto kind = cand->entryKind();
            if (kind == GridEntryKind::Empty
                || kind == GridEntryKind::WidgetContinuation)
                continue;
            if (kind != entry.kind)
                return false;
            if ((entry.kind == GridEntryKind::Application
                 || entry.kind == GridEntryKind::Folder
                 || entry.kind == GridEntryKind::Widget)
                && cand->titleId() != entry.titleId)
                return false;
            match = cand;
            break;
        }
        if (!match)
            return false;
        icons.push_back(std::move(match));
        titleIds.push_back(entry.isApplication()
            ? cartridgeHomeArtworkTitleId(entry.titleId) : 0);
    }
    while (pi < prev.size()) {
        const auto& leftover = prev[pi++];
        if (leftover
            && leftover->entryKind() != GridEntryKind::Empty
            && leftover->entryKind() != GridEntryKind::WidgetContinuation)
            return false;
    }

    // Cover morph (~0.4s) + settle so hero/logo neighbour prefetch stays off
    // the first interactive beat after the transition.
    m_deferBackdropPreloadSec = 0.90f;

    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
        showFocusedSteamGridDbArtwork(false);
    }
    const long backdropMs = morphStepMs();

    m_model = std::move(model);

    const bool preferPoster = preferSingleRowPosters();
    m_iconStreamer.setIconDataLoader([this](uint64_t titleId) {
        const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
        if (artId == 0)
            return std::vector<uint8_t>{};
        return AppListLoader::loadIconData(artId, preferPosterIconData(artId));
    });
    m_iconStreamer.reconcileTitleIds(titleIds);
    // Soft art-kind flip; focused poster lands via installShadowPrefetch.
    // Do NOT startBurst / onPageChanged here — neighbours wait for morph end.
    m_iconStreamer.setPreferPosterArt(preferPoster);
    const long streamerMs = morphStepMs();

    // Install destination art BEFORE clearing tall/wide faces — otherwise the
    // base IconStreamer texture (often the square title icon) flashes as
    // "original" for a frame before the prefetched poster binds.
    m_iconStreamer.installShadowPrefetch(icons);

    m_grid->setLinePosterAspect(preferPoster);
    for (const auto& icon : icons) {
        if (!icon)
            continue;
        // Keep the grid face on m_tex through the morph when shadow Poster is
        // not installed yet (tall crop or wide hero). Avoids a blank gap.
        nxui::Texture* faceContinuity = nullptr;
        if (preferPoster && icon->entryKind() == GridEntryKind::Application
            && icon->titleId() != 0) {
            const auto art = m_gameArtwork.find(
                cartridgeHomeArtworkTitleId(icon->titleId()));
            if (art != m_gameArtwork.end()) {
                if (art->second.poster && art->second.poster->valid())
                    faceContinuity = art->second.poster.get();
                else if (art->second.hero && art->second.hero->valid())
                    faceContinuity = art->second.hero.get();
            }
        }
        // In-place morph reuses grid tiles — drop wide/tall spans / dedicated
        // faces so single-row shows poster (or icon), never grid card art.
        if (icon->entryKind() == GridEntryKind::Application
            || icon->entryKind() == GridEntryKind::Widget) {
            icon->setGridSpan(1, 1);
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
        }
        if (faceContinuity) {
            icon->setTexture(faceContinuity);
            m_iconStreamer.invalidateTitleArt(
                cartridgeArtworkTitleId(icon->titleId()));
        }
        bool posterTile = false;
        if (preferPoster && icon->titleId() != 0) {
            if (icon->entryKind() == GridEntryKind::Folder
                || icon->entryKind() == GridEntryKind::Widget)
                posterTile = true;
            else if (icon->entryKind() == GridEntryKind::Application)
                posterTile = SteamGridDbManager::hasPoster(
                    cartridgeHomeArtworkTitleId(icon->titleId()));
        }
        icon->setPosterFrame(posterTile);
    }
    const long posterLoopMs = morphStepMs();

    int columns = activeGridColumns();
    int rows = activeGridRows();
    if (m_openFolderId != 0)
        std::tie(columns, rows) = folderViewDimensions(m_openFolderId);
    auto metrics = computeGridLayoutMetrics(columns, rows);
    if (m_openFolderId != 0) {
        metrics.cellW *= 0.92f;
        metrics.cellH *= 0.92f;
        metrics.padX *= 0.92f;
        metrics.padY *= 0.92f;
    }

    m_grid->setEdgePaging(false);
    m_grid->setLayoutMode(AppLayoutMode::DynamicLine, true);
    const long layoutModeMs = morphStepMs();
    m_grid->setRect(homeGridRect());
    m_grid->setup(std::move(icons), columns, rows, metrics.cellW, metrics.cellH,
                  metrics.padX, metrics.padY);
    const long setupMs = morphStepMs();
    DebugLog::log("[layout-prefetch] build detail streamer=%ldms posterLoop=%ldms "
                  "layoutMode=%ldms gridSetup=%ldms",
                  streamerMs - backdropMs, posterLoopMs - streamerMs,
                  layoutModeMs - posterLoopMs, setupMs - layoutModeMs);

    // Focus first so nearby folder covers match the visible carousel window.
    // While the Change View button holds focus, stay on it instead.
    if (!keepLayoutFlipFocus()) {
        if (focused != 0) {
            focusTitle(focused, m_openFolderId != 0);
        } else if (auto* first = m_grid->focusManager().current()) {
            focusManager().setFocus(first);
        }
    }

    // Nearby folder peeks/covers on the morph frame (full 2×3, not a single
    // cover placeholder). Far folders catch up after morph. Prefer GPU-resident
    // member icons (borrowed); promote to owned peeks during the morph.
    // Cold art is deliberately not loaded here: a neighbourhood sweep meant up
    // to nine folder reads/decodes/uploads inside the commit frame (150-300 ms
    // freezes at the start of the morph in the field logs). The post-morph
    // outward fill attaches them one folder per frame instead.
    constexpr int kFolderCoverWarmRadius = 4;
    // The art kind flips on this path, so every tile is up for re-evaluation.
    m_folderCoverFillDone.clear();
    applyFolderCoversToIcons(m_grid->focusedGlobalIndex(), kFolderCoverWarmRadius,
                             /*allowColdLoad=*/false);
    m_pendingFolderCoverFill = true;
    m_pendingFolderCoverNext = 0;
    m_pendingFolderCoverSkipRadius = 0;
    const long coversMs = morphStepMs();
    DebugLog::log("[layout-prefetch] folder peeks borrowed=%u owned=%u composites=%u queued=%u",
                  static_cast<unsigned>(m_folderPeekBorrowed.size()),
                  static_cast<unsigned>(m_folderPeekCache.size()),
                  static_cast<unsigned>(m_folderPeekCompositeCache.size()),
                  static_cast<unsigned>(m_folderPeekCompositeBakeQueued.size()));

    // Shadow already installed before tall/wide clear above.
    m_pendingNeighborArtBurst = true;
    const long shadowMs = morphStepMs();

    // In-place morph skips completeDisplayModelApply, which normally retargets
    // the folder glass + title to the single-row band. Without this the large
    // multi-row plate from grid mode sticks around.
    if (m_openFolderId != 0) {
        const nxui::Rect panel = folderPanelRect();
        if (m_folderZoom) m_folderZoom->retarget(panel);
        placeFolderHeader(panel);
    }

    syncSteamGridDbLogoArea();
    configureDynamicLineNavigation();
    syncPageIndicator();
    updateCursor();
    updateHeroAwareChrome(true);
    // Step timings so a remaining stall on this frame is attributable instead
    // of guessed at.
    DebugLog::log("[layout-prefetch] morph steps backdrop=%ldms build=%ldms "
                  "covers=%ldms art=%ldms chrome=%ldms",
                  backdropMs, setupMs - backdropMs, coversMs - setupMs,
                  shadowMs - coversMs, morphStepMs() - shadowMs);
    return true;
}

void WiiUMenuApp::commitPendingLayoutVisuals() {
    if (!m_grid)
        return;

    const std::uint64_t focused = m_layoutTransition.focusId;
    const bool editing = m_layoutTransition.editing;
    const float waitedSec = m_layoutTransition.elapsed;
    const bool armed = m_layoutTransition.commitNextFrame;
    const bool shadowReady = m_iconStreamer.shadowPrefetchReady();
    m_layoutTransition = {};

    DebugLog::log("[layout-prefetch] commit start focus=%016lX waited=%.0fms "
                  "armed=%d shadowReady=%d",
                  static_cast<unsigned long>(focused), waitedSec * 1000.f,
                  armed ? 1 : 0, shadowReady ? 1 : 0);

    const auto commitStarted = std::chrono::steady_clock::now();

    if (!editing && tryCommitInPlaceLayoutMorph(focused)) {
        const auto commitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - commitStarted).count();
        DebugLog::log("[layout-prefetch] commit done inplace=%ldms",
                      static_cast<long>(commitMs));
        // Focus restore waits until morph settles (see update loop).
        return;
    }

    // Brighten hero/logo before the rebuild hitch so the first post-freeze
    // frame already has single-row backdrop (reuse cached GPU art — no reload).
    m_deferBackdropPreloadSec = 0.90f;
    const auto preStarted = std::chrono::steady_clock::now();
    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
        showFocusedSteamGridDbArtwork(false);
    }
    const auto backdropMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - preStarted).count();

    if (editing)
        detachEditSourceIcon();
    const auto rebuildStarted = std::chrono::steady_clock::now();
    const auto preRebuildMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        rebuildStarted - commitStarted).count();
    if (m_openFolderId == 0) {
        applyDisplayModel(buildRootFolderModel(), focused, false, {}, false, true);
    } else {
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), focused,
                          false, {}, true, true);
    }
    const auto rebuildMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - rebuildStarted).count();
    // Entering grid: bind tall/wide faces *before* the jpeg/icon shadow so the
    // first morph frame never cover-fits the single-row Poster into a 2x3 cell.
    if (m_appLayoutMode == AppLayoutMode::Grid) {
        for (const auto& icon : m_grid->allIcons()) {
            if (icon && icon->titleId() != 0)
                syncGameArtworkTextures(icon->titleId());
        }
    }
    // Attach the focused title's prefetched art; everything else streams in.
    m_iconStreamer.installShadowPrefetch(m_grid->allIcons());
    // Re-bind after shadow in case install stole the icon's m_tex pointer —
    // tall/wide draw paths still prefer the dedicated face.
    if (m_appLayoutMode == AppLayoutMode::Grid) {
        for (const auto& icon : m_grid->allIcons()) {
            if (icon && icon->titleId() != 0)
                syncGameArtworkTextures(icon->titleId());
        }
    }
    // Entering single-row: keep the tall 2x3 crop on the card through the morph
    // (Poster presentation is a separate crop — swapping now flashes).
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        for (const auto& icon : m_grid->allIcons()) {
            if (!icon || icon->entryKind() != GridEntryKind::Application
                || icon->titleId() == 0)
                continue;
            const auto art = m_gameArtwork.find(
                cartridgeHomeArtworkTitleId(icon->titleId()));
            if (art == m_gameArtwork.end() || !art->second.poster
                || !art->second.poster->valid())
                continue;
            icon->setTexture(art->second.poster.get());
            m_iconStreamer.invalidateTitleArt(
                cartridgeArtworkTitleId(icon->titleId()));
        }
    }
    // Entering single-row: keep neighbour poster decodes so ±2 can land with
    // the morph instead of popping blanks. Grid still cancels extras.
    if (m_appLayoutMode != AppLayoutMode::DynamicLine)
        m_iconStreamer.cancelPendingExcept(focused);
    if (editing)
        reattachEditSourceIcon();

    // Neighbours stream in after the morph finishes so the focused tile is
    // the only art swap that lands with the transition.
    m_pendingNeighborArtBurst = true;
    // Single-row: burst the visible ±2 window immediately to cut poster pop-in.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        m_iconStreamer.startBurst(0.85f);

    syncSteamGridDbLogoArea();
    configureDynamicLineNavigation();
    syncPageIndicator();
    updateCursor();

    const auto commitMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - commitStarted).count();
    DebugLog::log("[layout-prefetch] commit done rebuild=%ldms pre=%ldms(backdrop=%ldms) total=%ldms",
                  static_cast<long>(rebuildMs), static_cast<long>(preRebuildMs),
                  static_cast<long>(backdropMs), static_cast<long>(commitMs));
    // Rebuild morph still in flight — restore after it settles.
}

void WiiUMenuApp::updateLayoutTransition(float dt) {
    if (m_layoutTransition.kind == LayoutTransitionKind::Idle)
        return;
    if (!m_grid) {
        m_iconStreamer.cancelShadowPrefetch();
        m_layoutTransition = {};
        return;
    }

    m_layoutTransition.elapsed += dt;

    if (m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph) {
        // Prefetch GPU work runs in onAfterPresent so HOME can paint first.
        const bool armed = m_layoutTransition.commitNextFrame;
        const bool shadowReady = m_iconStreamer.shadowPrefetchReady();
        // Entering grid: also wait for the focused tall/wide face when we can,
        // so the morph does not paint single-row Poster into a 2x3 cell.
        bool gameArtReady = true;
        if (m_appLayoutMode == AppLayoutMode::Grid
            && m_openFolderId == 0
            && m_layoutTransition.focusId != 0) {
            const std::uint64_t artFocusId =
                cartridgeHomeArtworkTitleId(m_layoutTransition.focusId);
            const auto size = artworkFaceSize(artFocusId);
            const bool wantWide = switchu::widgets::isLandscapeWideGameTile(size);
            const bool wantTall = switchu::widgets::isTallPosterGameTile(size);
            if (wantWide || wantTall) {
                const auto art = m_gameArtwork.find(artFocusId);
                gameArtReady = art != m_gameArtwork.end()
                    && ((wantTall && art->second.poster
                         && art->second.poster->valid())
                        || (wantWide && art->second.hero
                            && art->second.hero->valid()));
                if (!gameArtReady)
                    ensureGameArtwork(artFocusId);
            }
        }
        const bool ready = (armed || shadowReady) && gameArtReady;
        const bool timedOut = m_layoutTransition.elapsed >= kLayoutArtPrefetchTimeout;
        if (!ready && !timedOut)
            return;

        DebugLog::log("[layout-prefetch] releasing wait=%.0fms reason=%s "
                      "armed=%d shadowReady=%d",
                      m_layoutTransition.elapsed * 1000.f,
                      timedOut && !ready ? "timeout"
                          : (armed ? "armed" : "shadowReady"),
                      armed ? 1 : 0, shadowReady ? 1 : 0);

        commitPendingLayoutVisuals();
        return;
    }

    int page = 0, pageSize = 1;
    layoutPrefetchWindow(page, pageSize);
    streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                 m_grid->allIcons());
    const bool ready = !m_iconStreamer.needsVisibleLoads(page, pageSize);
    const bool timedOut = m_layoutTransition.elapsed >= kLayoutArtPrefetchTimeout;
    if (!ready && !timedOut)
        return;
    m_layoutTransition = {};
}

void WiiUMenuApp::setAppLayoutMode(AppLayoutMode mode) {
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return;
    if (m_appLayoutMode == mode && m_grid && m_grid->layoutMode() == mode)
        return;

    const bool artWillChange = preferPosterForMode(mode) != m_iconStreamer.preferPosterArt();
    std::uint64_t focused = 0;
    if (m_grid) {
        if (auto* current = m_grid->focusManager().current();
            current && current->tag() == "glossy_icon")
            focused = static_cast<GlossyIcon*>(current)->titleId();
    }
    const bool editing = m_editMode;

    DebugLog::log("[layout-prefetch] toggle from=%d to=%d artWillChange=%d "
                  "streamerPoster=%d destPoster=%d focus=%016lX",
                  static_cast<int>(m_appLayoutMode), static_cast<int>(mode),
                  artWillChange ? 1 : 0,
                  m_iconStreamer.preferPosterArt() ? 1 : 0,
                  preferPosterForMode(mode) ? 1 : 0,
                  static_cast<unsigned long>(focused));

    m_appLayoutMode = mode;
    syncLayoutFlipState();
    m_iconStreamer.setCarouselWarmFloor(mode == AppLayoutMode::DynamicLine);
    // Inside a folder, layout flips are session-only — HOME stays locked to
    // whatever view was active when the folder opened (config.appLayoutMode).
    if (m_openFolderId == 0) {
        m_config.appLayoutMode = mode;
        // Never stall the layout morph on a prior config write. Reclaim a finished
        // future, then either save now or note a deferred save when one is in flight.
        if (m_configSaveFuture.valid()
            && m_configSaveFuture.wait_for(std::chrono::seconds(0))
                == std::future_status::ready) {
            try { m_configSaveFuture.get(); } catch (...) {}
        }
        if (!m_configSaveFuture.valid()) {
            m_configSaveFuture = m_threadPool.submit([config = m_config]() {
                config.save();
            });
        } else {
            m_configSaveDeferred = true;
        }
    }

    m_audio.playSfx(Sfx::ThemeToggle);
    auto& i18n = nxui::I18n::instance();
    const std::string announcement = (m_appLayoutMode == AppLayoutMode::DynamicLine)
        ? i18n.tr("accessibility.layout.dynamic_line", "Dynamic line mode")
        : i18n.tr("accessibility.layout.grid", "Grid mode");
    m_accessibility.announce(announcement, true, true);

    // Prefetch destination art while the CURRENT grid (and its hero) stay
    // on-screen. Backdrop/hero flip happens in commit; enter-single-row tries
    // an in-place morph (reuse icons) before falling back to a rebuild.
    if (m_grid && artWillChange) {
        DebugLog::log("[layout-prefetch] path=PrefetchThenMorph");
        m_layoutTransition.kind = LayoutTransitionKind::PrefetchThenMorph;
        m_layoutTransition.visualMode = m_grid->layoutMode();
        m_layoutTransition.focusId = focused;
        m_layoutTransition.editing = editing;
        m_layoutTransition.elapsed = 0.f;
        m_layoutTransition.commitNextFrame = false;
        beginLayoutArtPrefetch();
        return;
    }

    DebugLog::log("[layout-prefetch] path=immediate (no art-kind change)");
    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
        showFocusedSteamGridDbArtwork(true);
    }

    if (m_grid) {
        if (editing)
            detachEditSourceIcon();
        if (m_openFolderId == 0) {
            applyDisplayModel(buildRootFolderModel(), focused, false, {}, false, true);
        } else {
            applyDisplayModel(buildOpenFolderModel(m_openFolderId), focused,
                              false, {}, true, true);
        }
        if (editing)
            reattachEditSourceIcon();
        syncSteamGridDbLogoArea();
    }
    configureDynamicLineNavigation();
    syncPageIndicator();
    updateCursor();
    restoreLayoutFlipFocusIfNeeded();
}

bool WiiUMenuApp::preferSingleRowPosters() const {
    // PrefetchThenMorph flips m_appLayoutMode immediately while the old grid
    // is still painted. Keep poster-vs-icon decisions on the visual layout so
    // 1×1 folders do not swap to 2×3 peeks (and hitch) during the wait.
    if (m_layoutTransition.kind == LayoutTransitionKind::PrefetchThenMorph)
        return preferPosterForMode(m_layoutTransition.visualMode);
    return preferPosterForMode(m_appLayoutMode);
}

bool WiiUMenuApp::preferPosterIconData(std::uint64_t titleId) const {
    if (titleId == 0)
        return false;
    // Streamer/shadow loads follow the *destination* layout (m_appLayoutMode),
    // not preferSingleRowPosters() which freezes on visualMode during morph.
    // Grid tall/wide tiles use dedicated game-artwork faces — never the
    // single-row Poster interim (cover-fits badly into wide cells).
    if (m_appLayoutMode == AppLayoutMode::Grid) {
        const auto size = artworkFaceSize(titleId);
        if (switchu::widgets::isTallPosterGameTile(size)
            || switchu::widgets::isLandscapeWideGameTile(size))
            return false;
    }
    return preferPosterForMode(m_appLayoutMode);
}

std::uint64_t WiiUMenuApp::resolveFolderCoverTitleId(
    const switchu::folders::Folder& folder, bool preferPoster) const {
    const std::uint64_t pseudo = folderTitleId(folder.id);
    if (preferPoster && SteamGridDbManager::hasPoster(pseudo))
        return pseudo;
    if (SteamGridDbManager::hasGridSquare(pseudo)
        || SteamGridDbManager::hasIcon(pseudo))
        return pseudo;
    return switchu::folders::firstCoverTitleId(folder);
}

void WiiUMenuApp::syncSingleRowPosterPresentation(bool forceReloadIcons) {
    const bool preferPoster = preferSingleRowPosters();
    // Poster ↔ squares follows Settings; Change View is grid ↔ single-row only.
    syncLayoutFlipState();

    m_iconStreamer.setIconDataLoader([this](uint64_t titleId) {
        const std::uint64_t artId = cartridgeHomeArtworkTitleId(titleId);
        if (artId == 0)
            return std::vector<uint8_t>{};
        return AppListLoader::loadIconData(artId, preferPosterIconData(artId));
    });
    // Soft art-kind flip: keep current textures on screen and swap in the
    // correct kind as decodes finish (no blank flash).
    const bool artKindChanged = m_iconStreamer.setPreferPosterArt(preferPoster);

    if (!m_grid)
        return;

    const bool wasPoster = m_grid->linePosterAspect();
    m_grid->setLinePosterAspect(preferPoster);

    // Apps: tall only when they have poster art. Folders + widgets: always
    // tall in poster mode so they match neighbouring title posters.
    for (const auto& icon : m_grid->allIcons()) {
        if (!icon) continue;
        bool posterTile = false;
        if (preferPoster && icon->titleId() != 0) {
            if (icon->entryKind() == GridEntryKind::Folder
                || icon->entryKind() == GridEntryKind::Widget)
                posterTile = true;
            else if (icon->entryKind() == GridEntryKind::Application)
                posterTile = SteamGridDbManager::hasPoster(
                    cartridgeHomeArtworkTitleId(icon->titleId()));
        }
        icon->setPosterFrame(posterTile);
    }
    m_grid->invalidateLineLayout();

    if (artKindChanged || preferPoster != wasPoster) {
        if (m_openFolderId == 0)
            m_folderCoverCache.clear();
        // Keep borrow tracking until owned peeks replace the streamer aliases.
        m_folderPeekCompositeCache.clear();
        for (auto& pending : m_pendingFolderPeekComposites) {
            if (pending.state)
                pending.state->cancelled.store(true);
        }
        m_pendingFolderPeekComposites.clear();
        m_folderPeekCompositeBakeQueued.clear();
        m_folderCoverFillDone.clear();
        m_lastFolderPeekWarmFocus = -1;
        // Drop tile aliases before cache free — leftover square covers were
        // stretched as a single "giant peek" in single-row until refilled.
        for (const auto& icon : m_grid->allIcons()) {
            if (!icon || icon->entryKind() != GridEntryKind::Folder)
                continue;
            icon->clearFolderPeeks();
            icon->setFolderPeekComposite(false);
            icon->setFolderCoverTexture(nullptr);
            icon->setFolderCoverIsPoster(false);
        }
    }
    // Single-row: same soft-landing as slim morph — warm nearby folder peeks,
    // spread the rest across frames. Full sync here was the HOME-return hitch
    // (~1s+ decoding every folder stack before input).
    if (preferPoster && m_appLayoutMode == AppLayoutMode::DynamicLine) {
        // Only defer while leave-splash still covers HOME. Sticky
        // m_fastReturnRequested alone used to skip warm after closing a
        // folder mid-session → blank folder albums until focus moved.
        if (m_fastReturnRequested && leaveSplashActive()) {
            // Applet return / cold boot: zero sync peeks on the critical path.
            // Splash keeps covering HOME; fill starts at handoff / on focus.
            m_pendingFolderCoverFill = false;
            m_armFolderCoverFillAfterSplash = true;
            m_pendingFolderCoverSkipRadius = -1;
            m_folderCoverFillDone.clear();
            m_lastFolderPeekWarmFocus = -1;
        } else {
            // Cached art only: anything else would put folder reads/decodes in
            // the view-toggle frame (the same hitch the morph path avoids).
            // Uncached tiles stay queued for the one-folder-per-frame fill.
            constexpr int kFolderCoverWarmRadius = 4;
            applyFolderCoversToIcons(m_grid->focusedGlobalIndex(),
                                     kFolderCoverWarmRadius,
                                     /*allowColdLoad=*/false);
            m_pendingFolderCoverFill = true;
            m_pendingFolderCoverNext = 0;
            m_pendingFolderCoverSkipRadius = 0;
        }
    } else {
        // Grid / non-poster: cold-load every folder on the current page so
        // multi-cell peeks are not blank until focus. Off-page drips in.
        warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
        m_pendingFolderCoverFill = true;
        m_pendingFolderCoverNext = 0;
        m_pendingFolderCoverSkipRadius = -1;
    }

    if (m_openFolderId != 0 && (artKindChanged || preferPoster != wasPoster)) {
        const nxui::Rect panel = folderPanelRect();
        if (m_folderZoom) m_folderZoom->retarget(panel);
        placeFolderHeader(panel);
    }

    // Applet return: skip the poster burst here — it was the remaining HOME
    // hitch (same pattern as the old morph). Deferred uploads + post-splash
    // fill warm the focused tile and neighbours gently.
    if ((artKindChanged || forceReloadIcons) && !m_fastReturnRequested) {
        int page = 0, pageSize = 1;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        } else {
            page = m_grid->currentPage();
            pageSize = std::max(1, m_grid->iconsPerPage());
        }
        if (artKindChanged) {
            m_iconStreamer.startBurst(0.85f);
            streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                         m_grid->allIcons());
        } else {
            streamerForceReload(page, pageSize, app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
    }
}

void WiiUMenuApp::applyFolderDefaultViewOnOpen() {
    // 0 = Auto (keep current HOME layout), 1 = Grid, 2 = Single-row.
    AppLayoutMode desired = m_appLayoutMode;
    switch (std::clamp(m_config.folderDefaultView, 0, 2)) {
        case 1: desired = AppLayoutMode::Grid; break;
        case 2: desired = AppLayoutMode::DynamicLine; break;
        default: return;
    }
    if (desired == m_appLayoutMode)
        return;
    // Temporary for this folder session — HOME stays in config.appLayoutMode.
    m_appLayoutMode = desired;
    syncLayoutFlipState();
    if (m_steamGridDbBackdrop)
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
}

void WiiUMenuApp::restoreHomeLayoutAfterFolder() {
    // Always return to the view that was active when the folder opened
    // (locked in config while in-folder flips stay local).
    if (m_appLayoutMode == m_config.appLayoutMode)
        return;
    m_appLayoutMode = m_config.appLayoutMode;
    syncLayoutFlipState();
    if (m_steamGridDbBackdrop)
        m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
}

void WiiUMenuApp::openCapturedFolder() {
    const auto* folder = m_folderStore.find(m_requestedFolderId);
    if (!folder) return;
    const bool fromHome = m_openFolderId == 0;
    m_openFolderId = m_requestedFolderId;
    m_requestedFolderId = 0;
    m_folderCaptureReady = false;
    const bool refocus = (m_folderOpenFocusTitleId != 0);
    // Keep clock + Change View (and the rest of the top HUD) so view can be
    // flipped by touch/controller inside folders. Applet sidebars stay hidden.
    if (m_topHud) m_topHud->setVisible(true);
    placeLayoutFlipButton();
    if (m_leftSidebar) m_leftSidebar->setVisible(false);
    if (m_rightSidebar) m_rightSidebar->setVisible(false);
    if (m_pageIndicator)
        m_pageIndicator->setActiveColor(switchu::folders::colorForIndex(folder->colorIndex));
    if (m_folderHeaderLabel) {
        m_folderHeaderLabel->setText(folder->name);
        m_folderHeaderLabel->setTextColor(m_homeChrome.textPrimary);
    }
    applyFolderDefaultViewOnOpen();
    syncHeroBackdropPresentation();
    m_grid->setRect(homeGridRect());
    // Don't inherit the root page number into the folder grid. Resume the page
    // the user was last on in this folder (leave-splash title refocus wins).
    const bool resumeFolderPage = !refocus
        && m_folderResumePageId == m_openFolderId
        && m_folderResumePage > 0
        && m_appLayoutMode == AppLayoutMode::Grid;
    m_grid->setPage(0);
    const bool zoom = !refocus && m_folderZoom && m_folderZoomOriginRect.width > 0.f;
    // A folder opened mid-move may reflow the root grid underneath it, so the
    // tile it grew from is no longer a safe target to fly back into.
    m_folderOriginStale = m_editMode;
    if (m_folderBackdrop)
        m_folderBackdrop->show(refocus, m_folderZoomOriginRect, FolderZoom::kOpenDur);
    IconAppearOptions appear;
    if (zoom) {
        appear.baseDelay = kFolderZoomCascadeDelay;
        appear.stagger   = kFolderZoomCascadeStagger;
        appear.fromTile  = true;
        appear.origin    = m_folderZoomOriginRect;
    }
    // FocusManager::setGrid preserves the previous row/col, so opening a folder
    // without an explicit title would land on whatever cell matched the folder
    // tile's home placement. Default to the first title (top-left reading order).
    std::uint64_t openFocus = m_folderOpenFocusTitleId;
    if (openFocus == 0) {
        for (std::uint64_t titleId : folder->titleIds) {
            if (titleId != 0) {
                openFocus = titleId;
                break;
            }
        }
    }
    if (fromHome) {
        m_parkedHomeIcons.clear();
        if (m_grid) {
            for (const auto& icon : m_grid->allIcons()) {
                if (icon && icon->titleId() != 0)
                    m_parkedHomeIcons[icon->titleId()] = icon;
            }
        }
        m_iconStreamer.parkBoundTextures();
    }
    // Startup only warms HOME tiles. Probe folder members off the UI thread so
    // a later focus move or view flip does not stat the SD card mid-frame.
    if (m_config.steamGridDbEnabled) {
        std::vector<std::uint64_t> ids;
        ids.reserve(folder->titleIds.size());
        for (const std::uint64_t id : folder->titleIds) {
            if (id != 0)
                ids.push_back(id);
        }
        if (!ids.empty()) {
            (void)m_threadPool.submit([ids = std::move(ids)]() {
                SteamGridDbManager::warmPosterPresence(ids);
            });
        }
    }
    applyDisplayModel(buildOpenFolderModel(m_openFolderId), openFocus,
                      zoom, appear, true);
    m_folderOpenFocusTitleId = 0;
    // Wire titles UP to Change View; sidebars stay unwired while open.
    configureDynamicLineNavigation();
    // Single-row mode scrolls by index instead of paging, so a freshly opened
    // folder must be pinned to its first item explicitly — otherwise the
    // carousel keeps the offset it had on the root grid.
    if (!refocus && m_appLayoutMode == AppLayoutMode::DynamicLine && m_grid) {
        const auto& icons = m_grid->allIcons();
        for (int i = 0; i < static_cast<int>(icons.size()); ++i) {
            if (icons[static_cast<std::size_t>(i)]
                && icons[static_cast<std::size_t>(i)]->isFocusable()) {
                m_grid->focusGlobalIndex(i, true);
                break;
            }
        }
        if (auto* cur = m_grid->focusManager().current())
            focusManager().setFocus(cur);
        updateCursor();
    }
    // The panel is sized from the laid-out folder grid, so place it afterwards.
    if (m_folderZoom) {
        const nxui::Color tint = switchu::folders::colorForIndex(folder->colorIndex);
        if (zoom) {
            m_folderZoom->open(m_folderZoomOriginRect, folderPanelRect(), tint,
                               [this]() { snapCursorToFocus(); });
            if (m_cursor) m_cursor->setVisible(false);
        } else {
            m_folderZoom->showStatic(folderPanelRect(), tint);
            // Leave-restore / refocus: Teleport onto the title (never Translate
            // from the HOME folder tile under the splash).
            beginForcedCursorTeleport();
            snapCursorToFocus();
        }
    }
    // Folder leave-restore can finish after enterLockView. Keep the open-folder
    // tile as unlock return, but put focus back on Lock so the blue ring is not
    // parked on a title that shows through a settled (no-hero) Lock plane.
    if (m_lockViewActive && m_lockScreen && !m_lockScreen->isUnlocking()) {
        if (auto* cur = focusManager().current();
            cur && cur->tag() == "glossy_icon") {
            m_lockReturnFocus = cur;
            m_lockReturnTitleId = static_cast<GlossyIcon*>(cur)->titleId();
        }
        focusManager().setFocus(m_lockScreen.get());
        if (m_cursor)
            m_cursor->setVisible(false);
        endForcedCursorTeleport();
    }
    // The title lands just after the panel has reached its top edge.
    // Portrait single-row hides the folder title (placeFolderHeader no-ops it).
    placeFolderHeader(folderPanelRect());
    const bool hideFolderTitle = m_appLayoutMode == AppLayoutMode::DynamicLine
        && m_homeLayout.isPortrait();
    if (hideFolderTitle) {
        m_folderHeaderAnim.setImmediate(0.f);
    } else if (zoom) {
        m_folderHeaderAnim.setImmediate(0.f);
        m_folderHeaderAnim.set(1.f, 0.30f, nxui::Easing::outCubic, 0.16f);
    } else {
        m_folderHeaderAnim.setImmediate(1.f);
    }
    syncFolderHeader();
    // applyDisplayModel may have focused a page-0 title; put the user back on
    // the page they left, then make that page's tiles visible (appear ran on 0).
    if (resumeFolderPage && m_grid) {
        m_grid->setPage(m_folderResumePage);
        for (GlossyIcon* icon : m_grid->pageIcons()) {
            if (icon)
                icon->forceVisible();
        }
        if (!m_editMode) {
            const int perPage = std::max(1, m_grid->iconsPerPage());
            const int pageStart = m_grid->currentPage() * perPage;
            const int pageEnd = std::min(pageStart + perPage,
                                        static_cast<int>(m_grid->allIcons().size()));
            for (int i = pageStart; i < pageEnd; ++i) {
                auto& icon = m_grid->allIcons()[static_cast<std::size_t>(i)];
                if (icon && icon->isFocusable() && m_grid->focusGlobalIndex(i, true)) {
                    if (auto* cur = m_grid->focusManager().current())
                        focusManager().setFocus(cur);
                    break;
                }
            }
            updateCursor();
        }
    }
    syncPageIndicator();
    if (m_editMode) {
        // Prefer empty on the resumed/current page only — never jump to a
        // later blank page just because the visible page is full.
        syncEditPlacementAfterModelChange(true);
        reattachEditSourceIcon();
    }
    if (!refocus)
        m_audio.playSfx(Sfx::ModalShow);
}

void WiiUMenuApp::refreshOpenFolderChrome() {
    if (m_openFolderId == 0)
        return;
    // Never retarget FolderZoom mid-close: showStatic() drops the close
    // onDone callback, which leaves m_folderClosing stuck (empty folder +
    // soft-lock until a non-animated Home close). Leave-splash handoff can
    // call here right as the user presses B.
    if (m_folderClosing) {
        DebugLog::log("[folders] chrome refresh skipped — close in progress id=%u",
                      m_openFolderId);
        return;
    }
    const auto* folder = m_folderStore.find(m_openFolderId);
    if (!folder)
        return;

    // Leave-restore can open the folder before the grid has its final content
    // rect. Re-anchor the glass panel + title pill once HOME is interactive so
    // the folder name does not stay missing / off-screen.
    const nxui::Rect panel = folderPanelRect();
    if (m_folderZoom) {
        const nxui::Color tint = switchu::folders::colorForIndex(folder->colorIndex);
        m_folderZoom->showStatic(panel, tint);
    }
    if (m_folderHeaderLabel) {
        m_folderHeaderLabel->setText(folder->name);
        m_folderHeaderLabel->setTextColor(m_homeChrome.textPrimary);
    }
    placeFolderHeader(panel);
    if (!(m_appLayoutMode == AppLayoutMode::DynamicLine && m_homeLayout.isPortrait()))
        m_folderHeaderAnim.setImmediate(1.f);
    syncFolderHeader();
    DebugLog::log("[folders] chrome refreshed id=%u name=%s headerY=%.0f",
                  m_openFolderId, folder->name.c_str(), m_folderHeaderRest.y);
}

nxui::Rect WiiUMenuApp::folderPanelRect() const {
    if (!m_grid)
        return kFolderGridRect;

    // Single-row mode has no page-sized grid to wrap: contentRect() would be
    // the whole screen band (huge). Hug the carousel instead, using the same
    // geometry as IconGrid::dynamicIconRect so the plate tracks the row.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        // Tiles: hug live focused height so the plate lines up with the row.
        // Posters: keep the shorter 150×1.36 plate — tall covers rise outside
        // it so more hero shows through the frosted glass.
        const nxui::Rect grid = m_grid->rect();
        const float centerY = m_grid->lineShelfCenterY();
        constexpr float padY = 16.f;
        const float focusH = preferSingleRowPosters()
            ? (150.f * 1.36f)
            : m_grid->lineFocusedTileHeight();
        const float top = centerY - focusH * 0.5f - padY;
        const float bottom = centerY + focusH * 0.5f + padY;
        const float x = grid.x + 48.f;
        const float w = std::max(1.f, grid.width - 96.f);
        return {x, top, w, bottom - top};
    }

    const nxui::Rect content = m_grid->contentRect();
    // Tighten the vertical margin (evenly) when the tallest folder grid would
    // push the panel into the title pill.
    const float padY = std::clamp(kFolderPanelMaxBottom - content.bottom(),
                                  4.f, kFolderPanelPadY);
    return {content.x - kFolderPanelPadX, content.y - padY,
            content.width + kFolderPanelPadX * 2.f, content.height + padY * 2.f};
}

void WiiUMenuApp::placeFolderHeader(const nxui::Rect& panel) {
    // Single-row + posters: hide the title so it cannot sit on tall covers.
    // Portrait single-row: also hide — it fights the carousel / logo band.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine
        && (m_homeLayout.isPortrait() || preferSingleRowPosters())) {
        m_folderHeaderAnim.setImmediate(0.f);
        syncFolderHeader();
        syncSteamGridDbLogoArea();
        return;
    }

    // Anchored to the panel rather than the screen, so the largest folder
    // grid pushes the title up instead of sliding the panel under it.
    // Keep below the top HUD clock band when chrome is visible.
    const float minY = (m_topHud && m_topHud->isVisible()) ? 88.f : kFolderHeaderMinY;
    // Landscape single-row: left so it does not cover clock / Change View /
    // a Poster. Grid: centred.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        m_folderHeaderRest.x = panel.x + 12.f;
        m_folderHeaderRest.width = 300.f;
    } else {
        const float canvasW = m_homeLayout.logicalW();
        m_folderHeaderRest.width = std::min(460.f, canvasW - 48.f);
        m_folderHeaderRest.x = (canvasW - m_folderHeaderRest.width) * 0.5f;
    }
    m_folderHeaderRest.y = std::max(
        minY, panel.y - kFolderHeaderGap - m_folderHeaderRest.height);
    syncFolderHeader();
    syncSteamGridDbLogoArea();
}

void WiiUMenuApp::syncSteamGridDbLogoArea() {
    if (!m_steamGridDbBackdrop)
        return;
    const bool logosOn = m_config.steamGridDbEnabled
        && m_config.steamGridDbShowLogoInDynamicLine;
    m_steamGridDbBackdrop->setShowLogo(logosOn);
    // Single-row (HOME + folders): center tiles when logos are off.
    if (m_grid)
        m_grid->setLineVerticallyCentered(!logosOn);
    const nxui::Rect kCenteredLogo{370.f, 149.f, 540.f, 150.f};

    // Portrait single-row: top-centred logo under the applet strip (~2× the
    // landscape 150px band). With posters, clamp into the gap between the
    // strip and the focused tile so the logo isn't covered.
    if (m_homeLayout.isPortrait()
        && presentationLayoutMode() == AppLayoutMode::DynamicLine) {
        const float canvasW = m_homeLayout.logicalW();
        constexpr float kEdge = 28.f;
        constexpr float kGap = 12.f;
        constexpr float kLogoH2x = 300.f; // 2× the 150 landscape band
        const float logoW = std::max(80.f, canvasW - kEdge * 2.f);
        const float logoY = m_homeLayout.portraitSingleRowStripBottomY() + kGap;
        float logoH = kLogoH2x;
        if (m_grid) {
            const int focusIdx = m_grid->focusedGlobalIndex();
            const auto& icons = m_grid->allIcons();
            const bool posterFocus = focusIdx >= 0
                && focusIdx < static_cast<int>(icons.size())
                && icons[static_cast<std::size_t>(focusIdx)]
                && icons[static_cast<std::size_t>(focusIdx)]->usesPosterFrame();
            if (posterFocus) {
                nxui::Rect focus = m_grid->focusedDisplayRect();
                if (focus.height >= 8.f) {
                    const float maxH = focus.y - kGap - logoY;
                    logoH = std::max(48.f, std::min(kLogoH2x, maxH));
                }
            }
        }
        m_steamGridDbBackdrop->setLogoArea(
            {(canvasW - logoW) * 0.5f, logoY, logoW, logoH});
        return;
    }

    // Landscape single-row + posters: top-left gutter. Do not clamp to the
    // focused cover's top — that tile rises toward the HUD, which collapsed
    // the box to ~48px. Size against side tiles (still on the shelf) instead,
    // slightly under the old 220px band so wordmarks miss the covers.
    if (presentationLayoutMode() == AppLayoutMode::DynamicLine && m_grid) {
        const int focusIdx = m_grid->focusedGlobalIndex();
        const auto& icons = m_grid->allIcons();
        const bool posterFocus = focusIdx >= 0
            && focusIdx < static_cast<int>(icons.size())
            && icons[static_cast<std::size_t>(focusIdx)]
            && icons[static_cast<std::size_t>(focusIdx)]->usesPosterFrame();
        if (posterFocus) {
            nxui::Rect focus = m_grid->focusedDisplayRect();
            if (focus.width < 8.f || focus.height < 8.f)
                focus = {520.f, 216.f, 240.f, 360.f};
            constexpr float kGap = 20.f;
            constexpr float kEdge = 28.f;
            constexpr float kHudTop = 88.f;
            constexpr float kMaxH = 200.f;
            constexpr float kMinH = 160.f;
            const float logoY = kHudTop;
            const float logoW = std::max(80.f, focus.x - kGap - kEdge);
            const float logoRight = kEdge + logoW;
            float sideTop = 1.0e6f;
            for (int i = 0; i < static_cast<int>(icons.size()); ++i) {
                if (i == focusIdx)
                    continue;
                const nxui::Rect r = m_grid->displayRectForIndex(i);
                if (r.width < 8.f || r.height < 8.f)
                    continue;
                if (r.x < logoRight && r.x + r.width > kEdge)
                    sideTop = std::min(sideTop, r.y);
            }
            float logoH = kMaxH;
            if (sideTop < 1.0e5f)
                logoH = std::min(kMaxH, sideTop - kGap - logoY);
            logoH = std::max(kMinH, logoH);
            m_steamGridDbBackdrop->setLogoArea({kEdge, logoY, logoW, logoH});
            return;
        }
    }
    m_steamGridDbBackdrop->setLogoArea(kCenteredLogo);
}

void WiiUMenuApp::syncFolderHeader() {
    if (!m_folderHeader || !m_folderHeaderLabel)
        return;
    const float t = std::clamp(m_folderHeaderAnim.value(), 0.f, 1.f);
    const bool shown = t > 0.005f || m_folderHeaderAnim.target() > 0.f;
    m_folderHeader->setVisible(shown);
    if (!shown)
        return;

    // Rises out of the panel's top edge while fading and growing in.
    const nxui::Rect& rest = m_folderHeaderRest;
    const float s = 0.92f + 0.08f * t;
    const float w = rest.width * s, h = rest.height * s;
    const nxui::Rect r{rest.x + (rest.width - w) * 0.5f,
                       rest.y + (rest.height - h) * 0.5f + (1.f - t) * kFolderHeaderSlide,
                       w, h};
    m_folderHeader->setRect(r);
    m_folderHeader->setOpacity(t);
    m_folderHeaderLabel->setRect({r.x + 18.f * s, r.y + 6.f * s,
                                  r.width - 36.f * s, r.height - 12.f * s});
    m_folderHeaderLabel->setOpacity(t);
}

void WiiUMenuApp::closeFolder(bool preserveEditMode, bool animated) {
    if (m_openFolderId == 0) return;
    // Outside-tap / B dismiss must not leave a pending Activate from the same
    // gesture (root A was historically armed via FocusManager on empty taps).
    cancelHomeChordShortcuts();
    const std::uint32_t oldId = m_openFolderId;
    const auto* old = m_folderStore.find(oldId);
    const nxui::Color tint = switchu::folders::colorForIndex(old ? old->colorIndex : 0);

    if (m_folderClosing) {
        // A second B/tap waits for the running close; anything else needs the
        // root grid back right now.
        if (animated) return;
        m_folderClosing = false;
        if (m_folderZoom) m_folderZoom->hide();
        m_folderHeaderAnim.setImmediate(0.f);
        finishCloseFolder(oldId, false);
        snapCursorToFocus();
        return;
    }

    DebugLog::log("[folders] close id=%u animated=%d", oldId, animated ? 1 : 0);

    // Clear in-folder SGDB art as soon as close begins so a quick open of
    // another folder never inherits the previous title's hero.
    if (m_steamGridDbBackdrop)
        m_steamGridDbBackdrop->showTitle(0, true);

    if (m_folderBackdrop) m_folderBackdrop->hide(FolderZoom::kCloseDur);

    // Mirror of the open: the folder's icons fly back into its tile while the
    // panel shrinks into it, and only then is the root grid rebuilt. Skip the
    // fly-away in single-row — disappearing tall posters leaves HOME blank
    // while root art streams back in.
    if (animated && !preserveEditMode && !m_folderOriginStale && m_grid &&
        m_folderZoom && m_folderZoomOriginRect.width > 0.f &&
        m_appLayoutMode == AppLayoutMode::Grid) {
        m_folderClosing = true;
        m_folderHeaderAnim.set(0.f, 0.16f, nxui::Easing::inCubic);
        if (m_cursor) m_cursor->setVisible(false);
        IconAppearOptions back;
        back.stagger = kFolderCloseStagger;
        back.origin  = m_folderZoomOriginRect;
        m_grid->startDisappearAnimation(back, FolderZoom::kCloseDur - kFolderCloseStagger);
        m_folderZoom->close(m_folderZoomOriginRect, tint, [this, oldId]() {
            m_folderClosing = false;
            finishCloseFolder(oldId, false);
            snapCursorToFocus();
        });
        m_audio.playSfx(Sfx::ModalHide);
        return;
    }

    finishCloseFolder(oldId, preserveEditMode);
    if (m_folderZoom) {
        const nxui::Rect tile = folderTileRect(oldId);
        if (tile.width > 0.f) {
            m_folderZoomOriginRect = tile;
            if (m_cursor) m_cursor->setVisible(false);
            m_folderZoom->close(tile, tint, [this]() { snapCursorToFocus(); });
        } else {
            m_folderZoom->hide();
        }
    }
    m_audio.playSfx(Sfx::ModalHide);
}

bool WiiUMenuApp::holdHomeBrowseHeavyWork() {
    if (leaveSplashActive() || m_deferredInitialAssetFrames > 0)
        return false;
    const bool recentBrowse = m_streamerIdleSec < 0.45f
        || app().input().hasUserActivity();
    const bool returnPace = m_returnPreloadPaceSec > 0.f
        || m_deferBackdropPreloadSec > 0.f
        || m_iconStreamer.softLandingActive();
    // D-pad hold only raises hasUserActivity on the down edge, so also treat
    // a quiet streamer window as "still browsing". After HOME return, keep
    // the first interactive second cheap even if the user waits a beat.
    if (returnPace)
        return recentBrowse || m_streamerIdleSec < 1.0f;
    return recentBrowse;
}

void WiiUMenuApp::paceShelfAfterOverlayClose() {
    const bool homeReturn = m_fastReturnRequested || m_heavyAppExitReturn;
    if (!preferSingleRowPosters() && !homeReturn)
        return;
    // Same hitch class as HOME return: folder / keyboard / SGDB leave dump
    // focus onto the poster shelf and used to schedule streamer + hero
    // neighbour I/O together. Tight radius + deferred/paced preload first.
    // Heavy app-exit return: longer hold — title teardown still thrashing SD.
    const float deferSec = heavyReturnPace() ? 3.5f : 2.0f;
    const float paceSec = heavyReturnPace() ? 6.0f : 4.0f;
    m_deferBackdropPreloadSec = std::max(m_deferBackdropPreloadSec, deferSec);
    m_returnPreloadPaceSec = std::max(m_returnPreloadPaceSec, paceSec);
    m_frameTapStatus.probe(0.f, 0.f);
    // Grid already streams ±1 page. Soft-land is for the poster shelf / FT cap.
    if (preferSingleRowPosters() || heavyReturnPace()
        || m_frameTapStatus.viewerConnected()) {
        if (m_frameTapStatus.viewerConnected()) {
            m_iconStreamer.startSoftLanding(2.0f, 2, 0.f, kFrameTapLightBrowseRadius);
        } else if (heavyReturnPace()) {
            m_iconStreamer.startSoftLanding(4.0f, 1, 3.0f, 2);
            DebugLog::log("[leave] heavy return soft-land 4.0+3.0 lowMem=%d",
                          m_lowMemoryHomeReturn ? 1 : 0);
        } else {
            m_iconStreamer.startSoftLanding(2.0f, 2, 1.75f, 3);
        }
    } else {
        DebugLog::log("[leave] grid return pace=%.2f defer=%.2f", paceSec, deferSec);
    }
    if (m_steamGridDbBackdrop)
        m_steamGridDbBackdrop->setPreloadMinInterval(heavyReturnPace() ? 0.70f : 0.45f);
}

void WiiUMenuApp::finishCloseFolder(std::uint32_t oldId, bool preserveEditMode) {
    // Remember which page they were on so reopen (incl. mid-move) lands there
    // instead of always page 0 — or worse, prefer-empty yanking to a blank page.
    if (m_grid && oldId != 0) {
        m_folderResumePageId = oldId;
        m_folderResumePage = m_grid->currentPage();
    }
    if (preserveEditMode) {
        detachEditSourceIcon();
        unbindEditActions();
    }
    m_openFolderId = 0;
    restoreHomeLayoutAfterFolder();
    syncHeroBackdropPresentation();
    // Sink back into the panel as it shrinks away.
    if (m_folderHeaderAnim.target() > 0.f)
        m_folderHeaderAnim.set(0.f, 0.16f, nxui::Easing::inCubic);
    if (m_topHud) m_topHud->setVisible(true);
    placeLayoutFlipButton();
    wireLayoutFlipNavigation();
    applySideRailVisibility();
    if (m_pageIndicator)
        m_pageIndicator->clearActiveColor();
    m_grid->setRect(homeGridRect());
    const std::uint64_t closedFolderTid = folderTitleId(oldId);
    const bool closedFolderOnRail =
        switchu::siderail::holdsTitle(m_sideRail, closedFolderTid);
    applyDisplayModel(buildRootFolderModel(),
                      closedFolderOnRail ? 0 : closedFolderTid, false, {}, true);
    if (closedFolderOnRail) {
        if (m_grid && m_appLayoutMode == AppLayoutMode::Grid) {
            const int last = std::max(0, m_grid->totalPages() - 1);
            m_grid->setPage(std::clamp(m_homePageBeforeFolder, 0, last));
            for (GlossyIcon* icon : m_grid->pageIcons()) {
                if (icon)
                    icon->forceVisible();
            }
        }
        focusSideRailTitle(closedFolderTid);
    }
    m_parkedHomeIcons.clear();
    if (m_iconStreamer.hasParkedTextures()) {
        app().gpu().waitIdle();
        m_iconStreamer.clearParkedTextures();
    }
    configureDynamicLineNavigation();
    syncPageIndicator();
    // Re-warm nearby folder faces after close. Grid peeks/covers can be
    // drip-evicted while a folder is open; without this pass fill-done stays
    // sticky and a rotating set of tiles go blank. Keep the same focus-radius
    // budget as single-row — never a full-library sweep here.
    if (m_grid && !leaveSplashActive()) {
        if (m_appLayoutMode == AppLayoutMode::Grid && !preferSingleRowPosters()) {
            // In-view folders should paint immediately (not wait on focus fill).
            warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
            m_pendingFolderCoverSkipRadius = -1;
        } else {
            constexpr int kFolderCoverWarmRadius = 4;
            applyFolderCoversToIcons(m_grid->focusedGlobalIndex(),
                                    kFolderCoverWarmRadius);
            m_pendingFolderCoverSkipRadius = kFolderCoverWarmRadius;
        }
        m_pendingFolderCoverFill = true;
        m_pendingFolderCoverNext = 0;
        m_armFolderCoverFillAfterSplash = false;
    }
    // The folder title is gone again: put the single-row logo back in its
    // default band.
    syncSteamGridDbLogoArea();
    // Drop in-folder hero art immediately so the next folder open does not
    // briefly (or permanently) show the previous title's artwork.
    if (m_steamGridDbBackdrop)
        m_steamGridDbBackdrop->showTitle(0, true);
    // Soft-reload: showTitle(0) already cleared; force would thrash caches.
    showFocusedSteamGridDbArtwork(false);
    paceShelfAfterOverlayClose();
    // Leaving a folder into single-row often has an empty texture pool for the
    // HOME row — hold the geometric loader until the focused neighbourhood is
    // streamed instead of flashing a blank carousel.
    if (m_grid) {
        int page = 0, pageSize = 1;
        layoutPrefetchWindow(page, pageSize);
        if (m_iconStreamer.needsVisibleLoads(page, pageSize))
            beginVisibleArtWait();
    }
    if (preserveEditMode) {
        // Focus is on the folder we just left; use that as the root placement target.
        m_editTargetIndex = findTitleIndex(folderTitleId(oldId));
        syncEditPlacementAfterModelChange(false);
        reattachEditSourceIcon();
        // Rails were hidden inside the folder. Show the move holes now so the
        // carried title can be placed on a rail from HOME.
        setEditRailSlotsVisible(true);
        m_titlePill->setText(nxui::I18n::instance().tr("game.move_prefix", "Move: ") + m_editHeldTitle);
        m_titlePill->setVisible(true);
    }
}

#ifdef SWITCHU_MENU
void WiiUMenuApp::resumeSuspendedApplication(std::uint64_t titleId,
                                             const std::string& launchTitle) {
    if (titleId == 0 || !m_launchAnim)
        return;

    auto finishResume = [this, titleId, launchTitle]() {
        reclaimForFrameTapLaunch("resume");
        m_audio.playSfx(Sfx::LaunchGame);
        m_launchAnim->startResume([this, titleId, launchTitle]() {
            m_config.noteOpened(titleId);
            m_config.save();
            m_widgetStore.recordLaunch(titleId, launchTitle,
                static_cast<std::int64_t>(std::time(nullptr)));
            m_widgetStore.save();
            m_launcher.resumeApplication();
        });
    };

    // Default: reuse the launch splash. Recapture when the resume title no
    // longer matches the cached leave focus (e.g. Min splash stuck while
    // Sphaira is suspended), or when HOME chrome / tile arrangement changed
    // while suspended (view / orientation / rearrange / sort).
    LeaveFrameSession cached{};
    const bool haveCached = LeaveFrameCache::loadSessionOnly(cached);
    const std::uint64_t liveFingerprint = leaveLayoutFingerprint();
    const bool titleChanged = !haveCached || cached.focusTitleId != titleId;
    const bool chromeChanged = !haveCached
        || cached.appLayoutMode != static_cast<std::uint32_t>(m_appLayoutMode)
        || cached.homeOrientation
            != static_cast<std::uint32_t>(m_config.homeOrientation)
        || cached.layoutFingerprint != liveFingerprint;
    if (titleChanged || chromeChanged) {
        DebugLog::log(
            "[leave] recapture on resume tid=%016lX cachedFocus=%016lX "
            "titleChanged=%d chromeChanged=%d layout=%u→%u orient=%u→%u "
            "fp=%016llX→%016llX",
            static_cast<unsigned long>(titleId),
            static_cast<unsigned long>(haveCached ? cached.focusTitleId : 0ull),
            titleChanged ? 1 : 0,
            chromeChanged ? 1 : 0,
            haveCached ? cached.appLayoutMode : 0u,
            static_cast<unsigned>(m_appLayoutMode),
            haveCached ? cached.homeOrientation : 0u,
            static_cast<unsigned>(m_config.homeOrientation),
            static_cast<unsigned long long>(
                haveCached ? cached.layoutFingerprint : 0ull),
            static_cast<unsigned long long>(liveFingerprint));
        scheduleLeaveCapture(std::move(finishResume), titleId);
        return;
    }

    DebugLog::log("[leave] skip capture on resume tid=%016lX",
                  static_cast<unsigned long>(titleId));
    finishResume();
}

void WiiUMenuApp::activateApplication(GlossyIcon* source, AppEntry* entry,
                                      std::uint64_t titleId,
                                      const std::string& launchTitle,
                                      bool skipCloseConfirm) {
    titleId = cartridgeLaunchTitleId(titleId);
    if (!source || titleId == 0) return;
    if (isCartridgeSlotTitleId(titleId)) {
        m_audio.playSfx(Sfx::ModalShow);
        auto& i18n = nxui::I18n::instance();
        m_dialogReturnFocus = source;
        m_dialog->show(i18n.tr("error.title", "Cannot Launch"),
                       i18n.tr("error.gamecard_not_inserted",
                               "Game card is not inserted."),
                       {{i18n.tr("button.ok", "OK"), [this]() {}, true}}, 0, {});
        focusManager().setFocus(m_dialog.get());
        return;
    }

    // Gift wrap: A unwraps in place — never launch / resume while wrapped.
    if (source && source->isGiftUnwrapping())
        return;
    if (m_giftStore.isGifted(titleId) || (source && source->isGifted())) {
        unwrapGift(titleId, source);
        return;
    }

#ifdef SWITCHU_MENU
    // PlayGuard / stock pctl: block launch/resume until PIN (HOME itself stays usable).
    if (switchu::pctl_honor::shouldBlockApplicationStart()) {
        m_parentalLockActive = true;
        const bool resumeSame = m_launcher.isAppSuspended(titleId);
        DebugLog::log("[pctl] launch/resume blocked tid=%016lX — PIN required (resumeSame=%d)",
                      static_cast<unsigned long>(titleId), resumeSame ? 1 : 0);
        m_audio.playSfx(Sfx::ModalShow);
        m_dialogReturnFocus = source;
        auto& i18n = nxui::I18n::instance();
        // Capture the title the user actually tapped (PlayGuard ≠ suspended Mina).
        const std::uint64_t pendingTid = titleId;
        AccountUid pendingUid{};
        if (entry && entry->startupUserAccount != 0) {
            // Best-effort: selected profile when known; launch path re-resolves if needed.
        }
        m_dialog->show(
            i18n.tr("parental.play_time_up", "Play time is up"),
            i18n.tr("parental.enter_pin_to_play",
                    "Enter the Parental Controls PIN to keep playing."),
            {{i18n.tr("parental.enter_pin", "Enter PIN"),
              [this, resumeSame, pendingTid, pendingUid]() {
                  if (resumeSame) {
                      requestParentalUnlock(switchu::smi::ParentalAuthMode::Resume);
                  } else {
                      requestParentalUnlock(switchu::smi::ParentalAuthMode::Launch,
                                            pendingTid, pendingUid);
                  }
              }, true},
             {i18n.tr("button.cancel", "Cancel"), []() {}, false}},
            0, {});
        focusManager().setFocus(m_dialog.get());
        return;
    }
#endif

    if (m_launcher.isAppSuspended(titleId)) {
        resumeSuspendedApplication(titleId, launchTitle);
        return;
    }

    if (entry && !entry->isLaunchable()) {
        m_audio.playSfx(Sfx::ModalShow);
        m_dialogReturnFocus = source;
        std::string reason;
        auto& i18n = nxui::I18n::instance();
        if (entry->isGameCardNotInserted())
            reason = i18n.tr("error.gamecard_not_inserted", "Game card is not inserted.");
        else if (entry->needsVerify())
            reason = i18n.tr("error.needs_verify", "Game data needs verification.");
        else if (entry->needsUpdate())
            reason = i18n.tr("error.needs_update", "A required update is available.");
        else if (!entry->hasContents())
            reason = i18n.tr("error.no_contents", "Game data is missing.");
        else
            reason = i18n.tr("error.cannot_launch", "This game cannot be launched.");
        m_dialog->show(i18n.tr("error.title", "Cannot Launch"), reason,
                       {{i18n.tr("button.ok", "OK"), [this]() {}, true}}, 0, {});
        focusManager().setFocus(m_dialog.get());
        return;
    }

#ifdef SWITCHU_MENU
    const std::uint64_t suspended = m_launcher.suspendedTitleId();
    if (!skipCloseConfirm && suspended != 0 && suspended != titleId && m_dialog) {
        std::string suspendedName = "Software";
        for (const auto& app : m_allApps) {
            if (app.titleId == suspended && !app.title.empty()) {
                suspendedName = app.title;
                break;
            }
        }
        auto& i18n = nxui::I18n::instance();
        const std::string targetName = launchTitle.empty()
            ? i18n.tr("game.software", "this software")
            : launchTitle;
        m_dialogReturnFocus = source;
        m_audio.playSfx(Sfx::ModalShow);
        m_dialog->show(
            i18n.tr("game.switch_title", "Close running software?"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + suspendedName
                + i18n.tr("game.switch_to_mid", " to open ") + targetName
                + i18n.tr("game.close_suffix", "?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                {i18n.tr("album.fullram.close_open", "Close & Open"),
                 [this, source, entry, titleId, launchTitle]() {
                     activateApplication(source, entry, titleId, launchTitle, true);
                 }, true},
            },
            1,
            {}
        );
        focusManager().setFocus(m_dialog.get());
        return;
    }
#endif

    // Launch zoom must match the on-grid tile: 1x1 → icon, 2x3/1x2/1x3 → the
    // live tall crop, 2x1/4x2 → landscape wide art. Only single-row posters
    // remap to 2:3. Grid 1x2 and 1x3 are skinnier than 2:3; forcing that frame
    // recrops the art and no longer matches the tile.
    const nxui::Rect frame = source->focusRect();
    const float radius = source->cornerRadius();
    const nxui::Color base = m_theme.panelBase;
    const nxui::Color border = m_theme.panelBorder;
    const auto gridSize = m_openFolderId != 0
        ? switchu::widgets::WidgetSize{1, 1}
        : gameGridSize(source && isCartridgeSlotTitleId(source->titleId())
                           ? kCartridgeSlotTitleId
                           : titleId,
                       AppLayoutMode::Grid);
    const bool landscapeTile = m_appLayoutMode == AppLayoutMode::Grid
        && switchu::widgets::isLandscapeWideGameTile(gridSize);
    const bool tallGridTile = m_appLayoutMode == AppLayoutMode::Grid
        && switchu::widgets::isTallPosterGameTile(gridSize);
    const bool posterTile = source->usesPosterFrame() || tallGridTile;
    // Grid tall tiles set posterFrame when they have face art. That flag must
    // not remap 1x2 / 1x3 / 2x3 launches to a 2:3 single-row poster.
    const bool preservePosterAspect =
        preferSingleRowPosters() && source->usesPosterFrame();
    const float tileScale = std::max(0.5f, source->scale());
    const bool largeTile = source->gridSpanColumns() > 1
        || source->gridSpanRows() > 1;
    const float artInset = largeTile
        ? std::max(8.f, 10.f * tileScale)
        : (8.f * tileScale);
    const nxui::Texture* texture = source->texture();
    if (landscapeTile) {
        if (auto* wide = source->wideGameHero(); wide && wide->valid()) {
            texture = wide;
        } else if (const auto face = steamgriddb::slots::resolveSlotFace(
                       titleId, gridSize.columns, gridSize.rows);
                   !face.path.empty()) {
            steamgriddb::artwork::DecodedImage decoded;
            steamgriddb::artwork::CompressedImage compressed;
            const auto& p = face.presentation;
            fillDecodedFace(decoded, compressed, face.path,
                            face.width, face.height, p.fill, p.focusX,
                            p.focusY, p.activeZoom(), titleId, "launch");
            if (uploadArtworkFace(m_launchPosterTex, app().gpu(), app().renderer(),
                                  decoded, compressed))
                texture = &m_launchPosterTex;
        }
    } else if (posterTile) {
        if (auto* tall = source->tallGamePoster(); tall && tall->valid()) {
            texture = tall;
        } else if (!(texture && texture->valid())
            && (tallGridTile
                ? steamgriddb::slots::hasFaceArt(
                      titleId, gridSize.columns, gridSize.rows)
                : SteamGridDbManager::hasPoster(titleId))) {
            // Match grid tall-face game-artwork budget (not the 320x480 streamer fit).
            auto face = steamgriddb::slots::resolveSlotFace(
                titleId, gridSize.columns, gridSize.rows);
            if (face.path.empty() && SteamGridDbManager::hasPoster(titleId)) {
                face.path = SteamGridDbManager::posterPath(titleId);
                face.width = 400;
                face.height = 600;
            }
            steamgriddb::artwork::DecodedImage decoded;
            steamgriddb::artwork::CompressedImage compressed;
            const auto& p = face.presentation;
            fillDecodedFace(decoded, compressed, face.path,
                            face.width, face.height, p.fill, p.focusX,
                            p.focusY, p.activeZoom(), titleId, "launch");
            if (uploadArtworkFace(m_launchPosterTex, app().gpu(), app().renderer(),
                                  decoded, compressed))
                texture = &m_launchPosterTex;
        }
    }
    const bool expandLaunch = m_config.launchAnimationStyle == 1;
    const nxui::Texture* parentTex = nullptr;
    if (expandLaunch) {
        std::string path;
        // Stay on the art HOME is already showing. A 2x2 square face must not
        // jump to poster/wide just because those files also exist.
        if (preferSingleRowPosters() && SteamGridDbManager::hasPoster(titleId))
            path = SteamGridDbManager::posterPath(titleId);
        else
            path = SteamGridDbManager::slotSourcePath(
                titleId, gridSize.columns, gridSize.rows);
        if (!path.empty()) {
            if (consumeLaunchExpandPrefetch(titleId, path)) {
                parentTex = &m_launchExpandTex;
            } else {
                steamgriddb::artwork::DecodedImage decoded;
                steamgriddb::artwork::CompressedImage compressed;
                fillFitFace(decoded, compressed, path, 720, 720, titleId, "launch-expand");
                if (uploadArtworkFace(m_launchExpandTex, app().gpu(), app().renderer(),
                                      decoded, compressed))
                    parentTex = &m_launchExpandTex;
            }
        }
    }
    auto startLaunch = [this, frame, texture, radius, base, border,
                        preservePosterAspect, artInset, expandLaunch, parentTex,
                        titleId, launchTitle](AccountUid uid) {
        scheduleLeaveCapture([this, frame, texture, radius, base, border,
                              preservePosterAspect, artInset, expandLaunch, parentTex,
                              titleId, launchTitle, uid]() {
            reclaimForFrameTapLaunch("launch");
            m_audio.playSfx(Sfx::LaunchGame);
            m_launchAnim->setStyle(expandLaunch ? 1 : 0);
            m_launchAnim->start(frame, texture, radius, base, border, titleId, uid,
                [this, launchTitle](std::uint64_t id, AccountUid selectedUid) {
                    m_config.noteOpened(id);
                    m_config.save();
                    m_widgetStore.recordLaunch(id, launchTitle,
                        static_cast<std::int64_t>(std::time(nullptr)));
                    m_widgetStore.save();
                    m_launcher.launchApplication(id, selectedUid);
                }, {}, preservePosterAspect, artInset, parentTex);
        }, titleId);
    };

    if (entry) {
        if (!entry->startupUserKnown) {
            entry->startupUserAccount = 1;
            entry->startupUserAccountOption = 0;
            entry->userRequired = true;
        }
        DebugLog::log("[launcher] user decision tid=%016lX startup_user=%u option=%u interactive_user=%d",
                      titleId, (unsigned)entry->startupUserAccount,
                      (unsigned)entry->startupUserAccountOption,
                      entry->userRequired ? 1 : 0);

        if (entry->startupUserAccount == 0) {
            AccountUid emptyUid{};
            startLaunch(emptyUid);
            return;
        }
        // StartupUserAccount=2 specifically requires a Nintendo Account.
        // libnx only validates that condition through the network-aware silent
        // selector, so do not blindly inject a configured local default UID.
        if (m_config.defaultProfileEnabled && entry->startupUserAccount != 2) {
            AccountUid defaultUid{};
            if (hexToAccountUid(m_config.defaultProfileUid, defaultUid)) {
                startLaunch(defaultUid);
                return;
            }
        }

        AccountUid silentUid{};
        const bool networkRequired = entry->startupUserAccount == 2;
        const Result silentResult = accountTrySelectUserWithoutInteraction(
            &silentUid, networkRequired);
        if (R_SUCCEEDED(silentResult) && accountUidIsValid(&silentUid)) {
            startLaunch(silentUid);
            return;
        }
        if (!entry->userRequired) {
            AccountUid emptyUid{};
            startLaunch(emptyUid);
            return;
        }
    }

    if (m_userSelect) {
        const bool usersLoaded = m_userSelect->loadUsers(app().gpu(), app().renderer());
        if (usersLoaded) m_audio.playSfx(Sfx::ModalShow);
        m_userSelect->showUserSelect(
            [startLaunch](AccountUid uid) { startLaunch(uid); });
        focusManager().setFocus(m_userSelect.get());
    }
}
#endif

nxui::Texture* WiiUMenuApp::folderCoverTexture(std::uint64_t titleId,
                                               bool preferPoster,
                                               bool allowColdLoad) {
    if (frameTapArtSuppressed())
        return nullptr;
    if (titleId == 0)
        return nullptr;
    auto it = m_folderCoverCache.find(titleId);
    if (it != m_folderCoverCache.end()
        && it->second.preferPoster == preferPoster) {
        if (it->second.missing)
            return nullptr;
        if (it->second.texture)
            return it->second.texture.get();
    }
    // Layout toggles ask for covers on the morph frame. A miss there would mean
    // an icon-data read plus decode and upload inside that one frame; the
    // caller arms the incremental fill for it instead.
    if (!allowColdLoad)
        return nullptr;

    // A worker may already have decoded this cover (see
    // prefetchFolderCoverDecodes): only the GPU upload is left for this frame.
    {
        const auto pf = m_folderCoverPrefetch.find(titleId);
        if (pf != m_folderCoverPrefetch.end()
            && pf->second->poster == preferPoster
            && pf->second->done.load(std::memory_order_acquire)) {
            const auto state = pf->second;
            m_folderCoverPrefetch.erase(pf);
            if ((state->pixels || !state->compressed.blocks.empty())
                && state->w > 0 && state->h > 0) {
                auto upTex = std::make_unique<nxui::Texture>();
                const bool uploadedOk = steamgriddb::artwork::uploadFacePreferCompressed(
                    *upTex, app().gpu(), app().renderer(),
                    state->pixels, state->w, state->h, state->compressed,
                    "folder", titleId);
                if (uploadedOk && upTex->valid()) {
                    nxui::Texture* uploaded = upTex.get();
                    m_folderCoverCache[titleId] =
                        FolderCoverCacheEntry{std::move(upTex), preferPoster, false};
                    return uploaded;
                }
            }
            // Empty or failed decode: fall through to the synchronous path,
            // which reports the failure the way it always did.
        }
    }

    auto tex = std::make_unique<nxui::Texture>();
    steamgriddb::artwork::CompressedImage cached;
    int cachedW = 0, cachedH = 0;
    if (loadFolderCoverCompressed(titleId, preferPoster, cached, cachedW, cachedH)
        && steamgriddb::artwork::uploadCompressedFace(
               *tex, app().gpu(), app().renderer(), cached)
        && tex->valid()) {
        nxui::Texture* raw = tex.get();
        m_folderCoverCache[titleId] =
            FolderCoverCacheEntry{std::move(tex), preferPoster, false};
        m_folderCoverPrefetch.erase(titleId);
        return raw;
    }
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    if (!decodeFolderCoverPixels(titleId, preferPoster, rgba, w, h)) {
        m_folderCoverCache[titleId] =
            FolderCoverCacheEntry{nullptr, preferPoster, true};
        return nullptr;
    }
    auto compressed = steamgriddb::artwork::compressRgba(rgba.data(), w, h);
    persistFolderCoverBc7(titleId, preferPoster, compressed);
    if (!steamgriddb::artwork::uploadFacePreferCompressed(
            *tex, app().gpu(), app().renderer(), rgba.data(), w, h, compressed,
            "folder", titleId) ||
        !tex->valid()) {
        // Remember the miss so the outward fill does not re-stat/decode the
        // same title every frame on slow SD (#251). App-list refresh clears
        // m_folderCoverCache and can try again.
        m_folderCoverCache[titleId] =
            FolderCoverCacheEntry{nullptr, preferPoster, true};
        return nullptr;
    }
    nxui::Texture* raw = tex.get();
    m_folderCoverCache[titleId] =
        FolderCoverCacheEntry{std::move(tex), preferPoster, false};
    // A prefetch still in flight for this id is now redundant; drop our handle
    // (the worker's reference frees the pixels when it finishes).
    m_folderCoverPrefetch.erase(titleId);
    return raw;
}

void WiiUMenuApp::refreshFolderOptionsHeaderIcon() {
    if (!m_folderOptions)
        return;

    // Own the header face. Borrowing m_folderCoverCache left the preview
    // pointing at a texture that cache clears/replaces could free.
    app().gpu().waitIdle();
#ifdef NXUI_BACKEND_DEKO3D
    app().renderer().reclaimReleasedTextureSlotsAfterIdle();
#endif
    m_folderOptions->setCoverTexture(nullptr);
    m_folderOptionsHeaderIcon.reset();
    if (m_folderOptionsCoverTitleId == 0)
        return;

    auto texture = std::make_unique<nxui::Texture>();
    steamgriddb::artwork::CompressedImage cached;
    int cachedW = 0, cachedH = 0;
    if (loadFolderCoverCompressed(m_folderOptionsCoverTitleId,
                                  preferSingleRowPosters(), cached, cachedW, cachedH)
        && steamgriddb::artwork::uploadCompressedFace(
               *texture, app().gpu(), app().renderer(), cached)
        && texture->valid()) {
        m_folderOptionsHeaderIcon = std::move(texture);
        m_folderOptions->setCoverTexture(m_folderOptionsHeaderIcon.get());
        return;
    }

    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    if (!decodeFolderCoverPixels(m_folderOptionsCoverTitleId,
                                 preferSingleRowPosters(), rgba, w, h)
        || rgba.empty() || w <= 0 || h <= 0)
        return;

    auto compressed = steamgriddb::artwork::compressRgba(rgba.data(), w, h);
    persistFolderCoverBc7(m_folderOptionsCoverTitleId, preferSingleRowPosters(), compressed);
    if (!steamgriddb::artwork::uploadFacePreferCompressed(
            *texture, app().gpu(), app().renderer(), rgba.data(), w, h, compressed,
            "folder-options", m_folderOptionsCoverTitleId)
        || !texture->valid())
        return;
    m_folderOptionsHeaderIcon = std::move(texture);
    m_folderOptions->setCoverTexture(m_folderOptionsHeaderIcon.get());
}

void WiiUMenuApp::prefetchFolderCoverDecodes(int focus, int maxInFlight) {
    if (frameTapArtSuppressed() || !m_grid)
        return;
    // Bound work and memory: a few decoded posters at most, whether or not the
    // fill has consumed them yet.
    if (static_cast<int>(m_folderCoverPrefetch.size()) >= maxInFlight + 2)
        return;
    int inFlight = 0;
    for (const auto& entry : m_folderCoverPrefetch) {
        if (!entry.second->done.load(std::memory_order_relaxed))
            ++inFlight;
    }
    if (inFlight >= maxInFlight)
        return;

    const int total = m_model.count();
    const int anchor = (focus >= 0 && focus < total) ? focus : 0;
    // Near-focus only — a full-library hasFaceArt walk every fill frame was a
    // multi-hundred-ms tax with large folder counts (Beruchan #251).
    const int scanRadius = std::max(8, m_grid->iconsPerPage());
    const int scanBegin = std::max(0, anchor - scanRadius);
    const int scanEnd = std::min(total, anchor + scanRadius + 1);
    struct Candidate { int dist; std::uint64_t titleId; bool poster; };
    std::vector<Candidate> candidates;
    const bool singleRowPosters = preferSingleRowPosters();
    const bool styleAllowsCover = switchu::folders::folderShouldShowCover(
        m_config.folderStyle, m_config.folderShowCover);
    const bool tileLikeNone =
        m_config.folderStyle == switchu::folders::kFolderStyleNone;
    const auto& icons = m_grid->allIcons();
    for (int i = scanBegin; i < scanEnd && i < static_cast<int>(icons.size()); ++i) {
        if (!folderTileNeedsArt(i))
            continue;
        const std::uint64_t pseudo = m_model.at(i).titleId;
        if (pseudo == 0)
            continue;
        // Mirror the branch applyFolderCoversToIcons will take for this tile,
        // so only art that will really be asked for is decoded ahead.
        bool poster = false;
        std::uint64_t key = 0;  // titleId the cover texture is cached under
        if (singleRowPosters) {
            if (SteamGridDbManager::hasPoster(pseudo)) {
                poster = true;
            } else if (tileLikeNone && m_model.at(i).folderCoverTitleId != 0) {
                key = m_model.at(i).folderCoverTitleId;
                poster = true;
            } else {
                continue;  // composite path: already baked asynchronously
            }
        } else {
            const auto& icon = icons[static_cast<std::size_t>(i)];
            if (!icon)
                continue;
            const int cols = std::max(1, icon->gridSpanColumns());
            const int rows = std::max(1, icon->gridSpanRows());
            const bool customFolderFace =
                (switchu::widgets::isTallPosterGameTile(cols, rows)
                    || switchu::widgets::isLandscapeWideGameTile(cols, rows))
                && steamgriddb::slots::hasFaceArt(pseudo, cols, rows);
            const bool squareTile = (cols == 1 && rows == 1) || (cols == 2 && rows == 2);
            const bool loadSquareFace = squareTile
                && (styleAllowsCover
                    || m_config.folderStyle == switchu::folders::kFolderStyleClassic
                    || tileLikeNone);
            if (customFolderFace)
                continue;  // rare custom-art faces keep the synchronous path
            if (loadSquareFace
                && (SteamGridDbManager::hasGridSquare(pseudo)
                    || SteamGridDbManager::hasIcon(pseudo))) {
                key = pseudo;  // custom square cover / replacement icon
            } else if (tileLikeNone && m_model.at(i).folderCoverTitleId != 0) {
                key = m_model.at(i).folderCoverTitleId;  // first member as the title face
            } else if (m_appLayoutMode == AppLayoutMode::Grid && cols * rows > 1) {
                continue;  // multi-cell peeks, not a single cover texture
            } else if (styleAllowsCover && m_model.at(i).folderCoverTitleId != 0) {
                key = m_model.at(i).folderCoverTitleId;  // the cover game's icon
            } else {
                continue;
            }
        }
        if (key == 0)
            key = pseudo;
        const auto cached = m_folderCoverCache.find(key);
        if (cached != m_folderCoverCache.end()
            && cached->second.preferPoster == poster
            && (cached->second.missing || cached->second.texture))
            continue;
        if (m_folderCoverPrefetch.count(key))
            continue;
        candidates.push_back({std::abs(i - anchor), key, poster});
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.dist < b.dist; });

    for (const auto& candidate : candidates) {
        if (inFlight >= maxInFlight)
            break;
        const std::uint64_t titleId = candidate.titleId;
        const bool poster = candidate.poster;
        auto state = std::make_shared<FolderCoverPrefetch>();
        state->poster = poster;
        m_folderCoverPrefetch[titleId] = state;
        ++inFlight;
        m_threadPool.submit([state, titleId, poster]() {
            steamgriddb::artwork::CompressedImage cached;
            int cachedW = 0, cachedH = 0;
            if (loadFolderCoverCompressed(titleId, poster, cached, cachedW, cachedH)) {
                state->compressed = std::move(cached);
                state->w = cachedW;
                state->h = cachedH;
                state->done.store(true, std::memory_order_release);
                return;
            }
            std::vector<std::uint8_t> rgba;
            int w = 0, h = 0;
            if (decodeFolderCoverPixels(titleId, poster, rgba, w, h) && !rgba.empty()) {
                const std::size_t bytes = rgba.size();
                auto* pixels = static_cast<std::uint8_t*>(std::malloc(bytes));
                if (pixels) {
                    std::memcpy(pixels, rgba.data(), bytes);
                    state->pixels = pixels;
                    state->w = w;
                    state->h = h;
                    state->compressed = steamgriddb::artwork::compressRgba(
                        pixels, w, h);
                    persistFolderCoverBc7(titleId, poster, state->compressed);
                    if (!state->compressed.blocks.empty()) {
                        DebugLog::log(
                            "[face-bc] title=0x%016lX kind=folder format=%s %dx%d gpu=%dx%d rgba=%zu bc=%zu alpha=%d",
                            static_cast<unsigned long>(titleId),
                            state->compressed.format
                                    == steamgriddb::artwork::BlockFormat::Bc1
                                ? "bc1" : "bc7",
                            w, h, state->compressed.gpuWidth, state->compressed.gpuHeight,
                            bytes, state->compressed.blocks.size(),
                            steamgriddb::artwork::rgbaHasTransparency(pixels, w, h) ? 1 : 0);
                    }
                }
            }
            state->done.store(true, std::memory_order_release);
        });
    }
}

nxui::Texture* WiiUMenuApp::findResidentAppTexture(std::uint64_t titleId) const {
    if (!m_grid || titleId == 0)
        return nullptr;
    for (const auto& icon : m_grid->allIcons()) {
        if (!icon || icon->entryKind() != GridEntryKind::Application)
            continue;
        if (icon->titleId() != titleId)
            continue;
        if (auto* tex = icon->texture(); tex && tex->valid())
            return tex;
    }
    return nullptr;
}

nxui::Texture* WiiUMenuApp::folderPeekTexture(std::uint64_t titleId,
                                              bool allowBorrow,
                                              bool allowColdLoad) {
    if (frameTapArtSuppressed())
        return nullptr;
    if (titleId == 0)
        return nullptr;
    auto it = m_folderPeekCache.find(titleId);
    if (it != m_folderPeekCache.end() && it->second && it->second->valid()) {
        m_folderPeekBorrowed.erase(titleId);
        return it->second.get();
    }

    // Morph commit: reuse a tile already on the GPU instead of SD decode +
    // upload. Caller must promoteBorrowedFolderPeeks before streamer swaps
    // those slots to poster art.
    if (allowBorrow) {
        if (auto* resident = findResidentAppTexture(titleId)) {
            m_folderPeekBorrowed.insert(titleId);
            return resident;
        }
    }

    if (!allowColdLoad)
        return nullptr;

    auto tex = std::make_unique<nxui::Texture>();
    // Icons only — keep peeks cheap so multi-title stacks stay snappy.
    const std::string peekPath = folderCoverFilePath(titleId, false);
    bool loaded = false;
    if (!peekPath.empty()) {
        auto cached = steamgriddb::artwork::loadCompressedFit(peekPath, 128, 128);
        if (!cached.blocks.empty()) {
            loaded = steamgriddb::artwork::uploadCompressedFace(
                         *tex, app().gpu(), app().renderer(), cached)
                && tex->valid();
        }
        if (!loaded) {
            auto img = steamgriddb::artwork::decodeFit(peekPath, 128, 128, /*writeCache=*/false);
            if (!img.rgba.empty()) {
                auto compressed = steamgriddb::artwork::compressRgba(
                    img.rgba.data(), img.width, img.height);
                if (!compressed.blocks.empty())
                    steamgriddb::artwork::persistCompressedFit(
                        peekPath, 128, 128, compressed);
                loaded = steamgriddb::artwork::uploadFacePreferCompressed(
                             *tex, app().gpu(), app().renderer(),
                             img.rgba.data(), img.width, img.height,
                             compressed, "peek", titleId)
                    && tex->valid();
            }
        }
    }
    if (!loaded) {
        const auto data = AppListLoader::loadIconData(titleId, false);
        if (!data.empty()) {
            auto compressed = loadCatalogFaceBc7(titleId, data, 128);
            if (!compressed.blocks.empty()) {
                loaded = steamgriddb::artwork::uploadCompressedFace(
                             *tex, app().gpu(), app().renderer(), compressed)
                    && tex->valid();
            }
            if (!loaded) {
                int w = 0, h = 0;
                if (std::uint8_t* pixels = nxui::image::decodeMemory(
                        data.data(), data.size(), 128, w, h)) {
                    compressed = steamgriddb::artwork::compressRgba(pixels, w, h);
                    persistCatalogFaceBc7(titleId, data, 128, compressed);
                    loaded = steamgriddb::artwork::uploadFacePreferCompressed(
                                 *tex, app().gpu(), app().renderer(), pixels, w, h,
                                 compressed, "peek", titleId)
                        && tex->valid();
                    std::free(pixels);
                }
            }
        }
    }
    if (!loaded)
        return nullptr;
    nxui::Texture* raw = tex.get();
    m_folderPeekCache[titleId] = std::move(tex);
    m_folderPeekBorrowed.erase(titleId);
    return raw;
}

int WiiUMenuApp::promoteBorrowedFolderPeeks(int maxPromotions) {
    if (maxPromotions <= 0 || m_folderPeekBorrowed.empty())
        return 0;
    int promoted = 0;
    auto it = m_folderPeekBorrowed.begin();
    while (it != m_folderPeekBorrowed.end() && promoted < maxPromotions) {
        const std::uint64_t titleId = *it;
        ++it;
        // Force an owned decode into m_folderPeekCache (no resident borrow).
        // Keep the id tracked if decode fails so streamer recycle stays gated.
        if (folderPeekTexture(titleId, false))
            ++promoted;
    }
    return promoted;
}

bool WiiUMenuApp::streamerMayRecycleTextures() {
    if (m_folderPeekBorrowed.empty())
        return true;
    promoteBorrowedFolderPeeks(8);
    return m_folderPeekBorrowed.empty();
}

void WiiUMenuApp::streamerOnPageChanged(
    int currentPage, int iconsPerPage, nxui::GpuDevice& gpu, nxui::Renderer& ren,
    const std::vector<std::shared_ptr<GlossyIcon>>& allIcons) {
    if (!streamerMayRecycleTextures())
        return;
    m_iconStreamer.onPageChanged(currentPage, iconsPerPage, gpu, ren, allIcons);
}

void WiiUMenuApp::streamerForceReload(
    int currentPage, int iconsPerPage, nxui::GpuDevice& gpu, nxui::Renderer& ren,
    const std::vector<std::shared_ptr<GlossyIcon>>& allIcons) {
    if (!streamerMayRecycleTextures())
        return;
    m_iconStreamer.forceReload(currentPage, iconsPerPage, gpu, ren, allIcons);
}

void WiiUMenuApp::streamerReloadTitle(
    std::uint64_t titleId, int currentPage, int iconsPerPage,
    nxui::GpuDevice& gpu, nxui::Renderer& ren,
    const std::vector<std::shared_ptr<GlossyIcon>>& allIcons) {
    if (!streamerMayRecycleTextures())
        return;
    m_iconStreamer.reloadTitle(cartridgeHomeArtworkTitleId(titleId), currentPage,
                               iconsPerPage, gpu, ren, allIcons);
}

void WiiUMenuApp::ensureFolderCoverFillDoneSize() {
    const int total = m_model.count();
    if (static_cast<int>(m_folderCoverFillDone.size()) != total)
        m_folderCoverFillDone.assign(static_cast<std::size_t>(std::max(0, total)), 0);
}

void WiiUMenuApp::markFolderCoverFilled(int index) {
    ensureFolderCoverFillDoneSize();
    if (index < 0 || index >= static_cast<int>(m_folderCoverFillDone.size()))
        return;
    m_folderCoverFillDone[static_cast<std::size_t>(index)] = 1;
}

bool WiiUMenuApp::folderTileNeedsArt(int index) const {
    if (!m_grid || index < 0 || index >= m_model.count())
        return false;
    if (!m_model.at(index).isFolder())
        return false;
    const auto& icons = m_grid->allIcons();
    if (index >= static_cast<int>(icons.size()) || !icons[static_cast<std::size_t>(index)])
        return false;
    const auto& icon = icons[static_cast<std::size_t>(index)];
    const std::uint64_t pseudo = m_model.at(index).titleId;
    const std::uint32_t folderId = m_model.at(index).folderId;

    // Layout art-kind flips reuse the same GlossyIcon: grid peeks / square
    // covers must not look "done" when single-row wants a 2×3 composite
    // (and the reverse). A bare folderCoverTexture() early-out stretched the
    // grid face into a giant single peek (#251 converge regression).
    const bool preferPoster = preferSingleRowPosters();
    if (m_config.folderStyle == switchu::folders::kFolderStyleNone) {
        if (icon->folderPeekCount() > 0 || icon->folderPeekComposite())
            return true;
        if (icon->folderCoverTexture())
            return false;
        const bool fillDoneNone = index < static_cast<int>(m_folderCoverFillDone.size())
            && m_folderCoverFillDone[static_cast<std::size_t>(index)];
        if (fillDoneNone)
            return false;
        if (const auto* folder = m_folderStore.find(folderId)) {
            for (const std::uint64_t titleId : folder->titleIds) {
                if (titleId != 0)
                    return true;
            }
        }
        return SteamGridDbManager::hasPoster(pseudo)
            || SteamGridDbManager::hasGridSquare(pseudo)
            || SteamGridDbManager::hasIcon(pseudo);
    }
    if (preferPoster) {
        if (icon->folderPeekCount() > 0 && !icon->folderPeekComposite())
            return true;
        if (icon->folderPeekComposite() && icon->folderCoverTexture())
            return false;
        // Intentional custom folder poster (not a stretched gridsquare/icon).
        if (icon->folderCoverTexture() && icon->folderCoverIsPoster()
            && !icon->folderPeekComposite()
            && SteamGridDbManager::hasPoster(pseudo))
            return false;
        // Any other attached face is the wrong kind for single-row.
        if (icon->folderCoverTexture() && !icon->folderPeekComposite())
            return true;
    } else {
        if (icon->folderPeekComposite())
            return true;
        // Peek mosaic for this span changed (e.g. 4×1 now wants 3×2 / 6 peeks).
        if (icon->folderPeekCount() > 0) {
            int wantCols = 0, wantRows = 0;
            switchu::folders::folderPeekGridForSpan(
                std::max(1, icon->gridSpanColumns()),
                std::max(1, icon->gridSpanRows()),
                wantCols, wantRows);
            if (icon->folderPeekColumns() != wantCols
                || icon->folderPeekRows() != wantRows)
                return true;
        }
        if (icon->folderCoverTexture())
            return false;
    }

    const bool fillDone = index < static_cast<int>(m_folderCoverFillDone.size())
        && m_folderCoverFillDone[static_cast<std::size_t>(index)];

    if (icon->folderPeekCount() > 0) {
        // Partial stacks stay eligible until a cold fill marks them done —
        // otherwise the outward walker can stick on one folder forever.
        if (fillDone)
            return false;
        if (const auto* folder = m_folderStore.find(folderId)) {
            int members = 0;
            for (const std::uint64_t titleId : folder->titleIds) {
                if (titleId != 0)
                    ++members;
            }
            const int want = std::min(members,
                icon->folderPeekColumns() * icon->folderPeekRows());
            if (icon->folderPeekCount() < want)
                return true;
        }
        return false;
    }

    // Bake already running — wait for pump; do not re-queue every frame.
    if (folderId != 0 && m_folderPeekCompositeBakeQueued.count(folderId))
        return false;
    if (const auto* folder = m_folderStore.find(folderId)) {
        bool anyMember = false;
        for (const std::uint64_t titleId : folder->titleIds) {
            if (titleId != 0) {
                anyMember = true;
                break;
            }
        }
        if (!anyMember)
            return false;  // Empty folder — colour bar is the face.
    }
    // Trust fill-done for blank faces. Far-trim parks tiles as filled so the
    // walker does not thrash reload/evict (#251); page warm unparks on approach.
    if (fillDone)
        return false;
    return true;
}

void WiiUMenuApp::attachFolderPeekComposite(GlossyIcon& icon, std::uint32_t /*folderId*/,
                                            nxui::Texture* composite) {
    icon.setFolderShowCover(m_config.folderShowCover);
    icon.clearFolderPeeks();
    icon.setFolderCoverIsPoster(false);
    icon.setFolderPeekComposite(true);
    icon.setFolderCoverTexture(composite);
}

void WiiUMenuApp::invalidateFolderPeekComposite(std::uint32_t folderId) {
    if (folderId == 0)
        return;
    m_folderPeekCompositeCache.erase(folderId);
    m_folderPeekCompositeBakeQueued.erase(folderId);
    for (auto& pending : m_pendingFolderPeekComposites) {
        if (pending.state && pending.state->folderId == folderId)
            pending.state->cancelled.store(true);
    }
    switchu::folders::peek_composite::remove(folderId);
}

void WiiUMenuApp::invalidateFolderPeekCompositesForTitle(std::uint64_t titleId) {
    if (titleId == 0)
        return;
    for (const auto& folder : m_folderStore.all()) {
        for (const std::uint64_t member : folder.titleIds) {
            if (member == titleId) {
                refreshFolderPeekComposite(folder.id);
                break;
            }
        }
    }
}

void WiiUMenuApp::refreshFolderPeekComposite(std::uint32_t folderId) {
    if (folderId == 0)
        return;
    invalidateFolderPeekComposite(folderId);
    if (!m_grid)
        return;
    for (int i = 0; i < m_model.count(); ++i) {
        if (!m_model.at(i).isFolder() || m_model.at(i).folderId != folderId)
            continue;
        if (i < static_cast<int>(m_folderCoverFillDone.size()))
            m_folderCoverFillDone[static_cast<std::size_t>(i)] = 0;
        applyFolderCoversToIcons(i, 0);
    }
    const std::uint64_t pseudo = folderTitleId(folderId);
    if (switchu::siderail::holdsTitle(m_sideRail, pseudo)) {
        m_sideRailTitleIcons.erase(pseudo);
        m_sideRailTitleContrastMasks.erase(pseudo);
        m_sideRailTitleIconKeys.erase(pseudo);
        syncSideRailTitleIcons();
    }
}

void WiiUMenuApp::requestFolderPeekCompositeBake(std::uint32_t folderId) {
    if (frameTapArtSuppressed())
        return;
    if (folderId == 0)
        return;
    if (m_folderPeekCompositeCache.count(folderId))
        return;
    if (m_folderPeekCompositeBakeQueued.count(folderId))
        return;
    const auto* folder = m_folderStore.find(folderId);
    if (!folder)
        return;

    auto state = std::make_shared<FolderPeekCompositeBakeState>();
    state->folderId = folderId;
    state->folderSnapshot = *folder;
    m_folderPeekCompositeBakeQueued.insert(folderId);
    PendingFolderPeekCompositeBake pending;
    pending.state = state;
    pending.future = m_threadPool.submit([state]() {
        if (state->cancelled.load())
            return;
        const auto started = std::chrono::steady_clock::now();
        // Prefer disk; bake only on miss.
        switchu::folders::peek_composite::BakedImage image;
        steamgriddb::artwork::CompressedImage cached;
        if (switchu::folders::peek_composite::loadCompressed(state->folderSnapshot, cached)) {
            state->compressed = std::move(cached);
            image.width = state->compressed.width;
            image.height = state->compressed.height;
        } else if (!switchu::folders::peek_composite::load(state->folderSnapshot, image)) {
            image = switchu::folders::peek_composite::bake(state->folderSnapshot);
            if (!state->cancelled.load() && !image.rgba.empty())
                switchu::folders::peek_composite::save(state->folderSnapshot, image);
        }
        if (state->compressed.blocks.empty() && !image.rgba.empty()) {
            state->compressed = steamgriddb::artwork::compressRgba(
                image.rgba.data(), image.width, image.height);
            if (!state->compressed.blocks.empty())
                switchu::folders::peek_composite::saveCompressed(
                    state->folderSnapshot, state->compressed);
        }
        state->elapsedMs = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count());
        if (state->cancelled.load()
            || (image.rgba.empty() && state->compressed.blocks.empty())) {
            state->failed = true;
            return;
        }
        state->image = std::move(image);
    });
    m_pendingFolderPeekComposites.push_back(std::move(pending));
}

nxui::Texture* WiiUMenuApp::folderPeekCompositeTexture(std::uint32_t folderId,
                                                       bool allowColdLoad) {
    if (folderId == 0)
        return nullptr;
    auto found = m_folderPeekCompositeCache.find(folderId);
    if (found != m_folderPeekCompositeCache.end() && found->second && found->second->valid())
        return found->second.get();

    const auto* folder = m_folderStore.find(folderId);
    if (!folder)
        return nullptr;

    if (!allowColdLoad) {
        // Morph frame: queue the bake and keep the colour bar this frame.
        requestFolderPeekCompositeBake(folderId);
        return nullptr;
    }

    // Fast path: sync disk load + one GPU upload (no per-icon decode).
    steamgriddb::artwork::CompressedImage cached;
    if (switchu::folders::peek_composite::loadCompressed(*folder, cached)) {
        auto tex = std::make_unique<nxui::Texture>();
        if (steamgriddb::artwork::uploadCompressedFace(
                *tex, app().gpu(), app().renderer(), cached)
            && tex->valid()) {
            nxui::Texture* raw = tex.get();
            m_folderPeekCompositeCache[folderId] = std::move(tex);
            DebugLog::log("[folder-peek] composite bc7 hit folder=%u %dx%d",
                          folderId, cached.width, cached.height);
            return raw;
        }
    }
    switchu::folders::peek_composite::BakedImage image;
    if (switchu::folders::peek_composite::load(*folder, image) && !image.rgba.empty()) {
        auto tex = std::make_unique<nxui::Texture>();
        auto compressed = steamgriddb::artwork::compressRgba(
            image.rgba.data(), image.width, image.height);
        if (!compressed.blocks.empty())
            switchu::folders::peek_composite::saveCompressed(*folder, compressed);
        if (steamgriddb::artwork::uploadFacePreferCompressed(
                *tex, app().gpu(), app().renderer(),
                image.rgba.data(), image.width, image.height,
                compressed, "peek-mosaic", folderId)
            && tex->valid()) {
            nxui::Texture* raw = tex.get();
            m_folderPeekCompositeCache[folderId] = std::move(tex);
            DebugLog::log("[folder-peek] composite disk hit folder=%u %dx%d",
                          folderId, image.width, image.height);
            return raw;
        }
    }

    requestFolderPeekCompositeBake(folderId);
    return nullptr;
}

void WiiUMenuApp::pumpFolderPeekComposites() {
    if (m_pendingFolderPeekComposites.empty())
        return;

    // One GPU upload per frame so a burst of finished bakes cannot hitch.
    constexpr int kUploadsPerFrame = 1;
    int uploads = 0;

    for (auto it = m_pendingFolderPeekComposites.begin();
         it != m_pendingFolderPeekComposites.end() && uploads < kUploadsPerFrame;) {
        if (it->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        try {
            it->future.get();
        } catch (...) {
        }
        auto state = it->state;
        const std::uint32_t folderId = state ? state->folderId : 0;
        m_folderPeekCompositeBakeQueued.erase(folderId);
        it = m_pendingFolderPeekComposites.erase(it);
        if (!state || state->cancelled.load() || state->failed
            || (state->image.rgba.empty() && state->compressed.blocks.empty()))
            continue;

        auto tex = std::make_unique<nxui::Texture>();
        const bool uploaded = !state->compressed.blocks.empty()
            ? steamgriddb::artwork::uploadCompressedFace(
                  *tex, app().gpu(), app().renderer(), state->compressed)
            : steamgriddb::artwork::uploadRgbaBc7(
                  *tex, app().gpu(), app().renderer(),
                  state->image.rgba.data(),
                  state->image.width, state->image.height, "peek-mosaic", folderId);
        if (!uploaded || !tex->valid())
            continue;
        nxui::Texture* raw = tex.get();
        m_folderPeekCompositeCache[folderId] = std::move(tex);
        ++uploads;
        DebugLog::log("[folder-peek] composite ready folder=%u in %ldms",
                      folderId, state->elapsedMs);

        if (!m_grid)
            continue;
        const auto& icons = m_grid->allIcons();
        const int total = std::min(m_model.count(), static_cast<int>(icons.size()));
        for (int i = 0; i < total; ++i) {
            if (!m_model.at(i).isFolder() || m_model.at(i).folderId != folderId)
                continue;
            if (!icons[static_cast<std::size_t>(i)])
                continue;
            // Don't clobber a custom SteamGridDB folder poster.
            if (SteamGridDbManager::hasPoster(m_model.at(i).titleId))
                continue;
            attachFolderPeekComposite(*icons[static_cast<std::size_t>(i)], folderId, raw);
            markFolderCoverFilled(i);
        }
    }
}

int WiiUMenuApp::nextFolderCoverFillIndex(int focus) const {
    const int total = m_model.count();
    if (total <= 0)
        return -1;
    const int anchor = (focus >= 0 && focus < total) ? focus : 0;
    // Match trim keep window (current ±1 pages). Index-radius fills thrashed
    // caches on dense pages without covering a whole page of folders (#251).
    const int perPage = m_grid ? std::max(1, m_grid->iconsPerPage()) : 1;
    const int anchorPage = anchor / perPage;
    int best = -1;
    int bestDist = 3;
    for (int i = 0; i < total; ++i) {
        if (!folderTileNeedsArt(i))
            continue;
        const int pageDist = std::abs((i / perPage) - anchorPage);
        if (pageDist > 1)
            continue;
        if (pageDist < bestDist
            || (pageDist == bestDist
                && (best < 0 || std::abs(i - anchor) < std::abs(best - anchor)))) {
            bestDist = pageDist;
            best = i;
        }
    }
    return best;
}

void WiiUMenuApp::clearFolderCoversForFrameTapLight() {
    const bool hadArt = !m_folderPeekCache.empty()
        || !m_folderPeekCompositeCache.empty()
        || !m_folderCoverCache.empty()
        || !m_folderPeekBorrowed.empty();
    m_folderPeekCache.clear();
    m_folderPeekBorrowed.clear();
    m_folderPeekCompositeCache.clear();
    m_folderPeekCompositeBakeQueued.clear();
    m_folderCoverCache.clear();
    m_pendingFolderCoverFill = false;
    m_folderCoverFillDelayFrames = 0;
    m_pendingFolderCoverNext = 0;
    m_pendingFolderCoverSkipRadius = -1;
    for (auto& pending : m_pendingFolderPeekComposites) {
        if (pending.state)
            pending.state->cancelled.store(true);
    }
    m_pendingFolderPeekComposites.clear();
    if (!m_grid) {
        if (hadArt)
            DebugLog::log("[ft-light] folder covers suppressed (peeks/composites/covers)");
        return;
    }
    bool hadTiles = false;
    for (auto& icon : m_grid->allIcons()) {
        if (!icon)
            continue;
        if (icon->folderPeekCount() > 0 || icon->folderCoverTexture())
            hadTiles = true;
        icon->clearFolderPeeks();
        icon->setFolderPeekComposite(false);
        icon->setFolderCoverTexture(nullptr);
        icon->setFolderCoverIsPoster(false);
    }
    if (hadArt || hadTiles)
        DebugLog::log("[ft-light] folder covers suppressed (peeks/composites/covers)");
}

void WiiUMenuApp::warmFolderPeeksAroundFocus(int radius) {
    if (!m_grid || !preferSingleRowPosters())
        return;
    if (frameTapArtSuppressed())
        return;
    if (m_grid->isLayoutMorphing() || leaveSplashActive())
        return;
    const int focus = m_grid->focusedGlobalIndex();
    if (focus < 0 || focus >= m_model.count() || !m_model.at(focus).isFolder())
        return;

    // Composites are disk hit or async bake — safe during soft-land.
    if (folderTileNeedsArt(focus))
        applyFolderCoversToIcons(focus, 0);

    if (radius <= 0)
        return;
    for (int distance = 1; distance <= radius; ++distance) {
        for (const int index : {focus - distance, focus + distance}) {
            if (folderTileNeedsArt(index))
                applyFolderCoversToIcons(index, 0);
        }
    }
}

void WiiUMenuApp::warmFolderCoversOnCurrentPage(bool allowColdLoad) {
    if (!m_grid || frameTapArtSuppressed())
        return;
    if (m_grid->isLayoutMorphing())
        return;

    if (preferSingleRowPosters() && m_appLayoutMode == AppLayoutMode::DynamicLine) {
        // Orientation / model rebuild leaves blank folder tiles marked filled.
        // Unpark nearby blanks so the poster composite can reattach.
        ensureFolderCoverFillDoneSize();
        const int focus = m_grid->focusedGlobalIndex();
        const int total = m_model.count();
        const auto& icons = m_grid->allIcons();
        const int begin = std::max(0, focus - 4);
        const int end = std::min(total, focus + 5);
        for (int i = begin; i < end; ++i) {
            if (!m_model.at(i).isFolder())
                continue;
            if (i >= static_cast<int>(icons.size()) || !icons[static_cast<std::size_t>(i)])
                continue;
            if (i >= static_cast<int>(m_folderCoverFillDone.size()))
                continue;
            const auto& icon = icons[static_cast<std::size_t>(i)];
            const bool blank = !icon->folderCoverTexture() && icon->folderPeekCount() <= 0;
            if (blank)
                m_folderCoverFillDone[static_cast<std::size_t>(i)] = 0;
        }
        applyFolderCoversToIcons(focus, 4, allowColdLoad);
        m_lastFolderCoverWarmPage = -1;
        return;
    }

    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int page = m_grid->currentPage();
    const int start = std::max(0, page * perPage);
    const int end = std::min(m_model.count(), start + perPage);
    ensureFolderCoverFillDoneSize();
    const auto& icons = m_grid->allIcons();
    for (int i = start; i < end; ++i) {
        if (!m_model.at(i).isFolder())
            continue;
        // Far-trim parks blank tiles as fill-done; unpark when the page is
        // visible again so faces reload on approach without a library-wide walk.
        if (i < static_cast<int>(icons.size()) && icons[static_cast<std::size_t>(i)]
            && i < static_cast<int>(m_folderCoverFillDone.size())) {
            const auto& icon = icons[static_cast<std::size_t>(i)];
            const bool blank = !icon->folderCoverTexture()
                && icon->folderPeekCount() <= 0;
            if (blank)
                m_folderCoverFillDone[static_cast<std::size_t>(i)] = 0;
        }
        // Skip tiles already painted — apply clears peeks before reattach.
        if (!folderTileNeedsArt(i))
            continue;
        applyFolderCoversToIcons(i, 0, allowColdLoad);
    }
    m_lastFolderCoverWarmPage = page;
}

void WiiUMenuApp::warmFolderCompositesEarly() {
    if (!m_grid || !preferSingleRowPosters())
        return;
    if (frameTapArtSuppressed())
        return;
    ensureFolderCoverFillDoneSize();
    const int focus = m_grid->focusedGlobalIndex();
    const int total = m_model.count();
    int diskAttached = 0;
    int bakeQueued = 0;
    for (int i = 0; i < total; ++i) {
        if (!m_model.at(i).isFolder())
            continue;
        if (SteamGridDbManager::hasPoster(m_model.at(i).titleId))
            continue;
        const std::uint32_t folderId = m_model.at(i).folderId;
        const int dist = (focus >= 0) ? std::abs(i - focus) : i;
        // Nearby only — far folders bake on approach (MEMORY_OPTIMIZATION_PLAN
        // peek LRU). Library-wide handoff bake was unbounded GPU growth.
        if (dist > 4)
            continue;
        applyFolderCoversToIcons(i, 0);
        if (m_folderPeekCompositeCache.count(folderId))
            ++diskAttached;
        else
            ++bakeQueued;
    }
    m_pendingFolderCoverFill = true;
    DebugLog::log("[folder-peek] early warm focus=%d disk=%d queued=%d",
                  focus, diskAttached, bakeQueued);
}

void WiiUMenuApp::trimFolderArtCachesDrip() {
    if (frameTapArtSuppressed() || leaveSplashActive())
        return;
    if (m_grid && m_grid->isLayoutMorphing())
        return;
    // 4×2 folders hold 10 peeks each — keep headroom for a few on-screen albums.
    // Covers/composites: enough for a dense page + neighbours (Beruchan ~29).
    constexpr std::size_t kMaxPeeks = 80;
    constexpr std::size_t kMaxComposites = 36;
    constexpr std::size_t kMaxCovers = 36;
    // missing-only entries are tiny; count textures that hold GPU memory.
    std::size_t coverTextures = 0;
    for (const auto& entry : m_folderCoverCache) {
        if (entry.second.texture)
            ++coverTextures;
    }
    if (m_folderPeekCache.size() <= kMaxPeeks
        && m_folderPeekCompositeCache.size() <= kMaxComposites
        && coverTextures <= kMaxCovers)
        return;

    // Evict by page distance, not cell distance — a dense 8×5 page can span
    // 40 indices, and index>6 used to blank tiles still on the current page
    // (Beruchan #251: icons vanish leaving a page / fail to return).
    const int perPage = m_grid ? std::max(1, m_grid->iconsPerPage()) : 1;
    const int curPage = m_grid ? m_grid->currentPage() : 0;
    auto farFromFocus = [&](int index) {
        if (index < 0 || !m_grid)
            return true;
        const int page = index / perPage;
        return std::abs(page - curPage) > 1;
    };

    // Dropping a cache entry without clearing tile aliases leaves dangling
    // pointers. Far tiles stay fill-done (parked) so the walker does not
    // immediately reload them; page warm unparks blanks on approach (#251).
    auto detachTextureFromFolderTiles = [&](nxui::Texture* doomed, bool parkFilled) {
        if (!doomed || !m_grid)
            return;
        const auto& icons = m_grid->allIcons();
        const int total = std::min(m_model.count(), static_cast<int>(icons.size()));
        for (int i = 0; i < total; ++i) {
            if (!m_model.at(i).isFolder() || !icons[static_cast<std::size_t>(i)])
                continue;
            auto& icon = icons[static_cast<std::size_t>(i)];
            bool hit = false;
            if (icon->folderCoverTexture() == doomed) {
                icon->setFolderCoverTexture(nullptr);
                icon->setFolderCoverIsPoster(false);
                icon->setFolderPeekComposite(false);
                hit = true;
            }
            if (hit && i < static_cast<int>(m_folderCoverFillDone.size())) {
                m_folderCoverFillDone[static_cast<std::size_t>(i)] =
                    parkFilled ? 1 : 0;
            }
        }
    };

    auto detachPeekTitleFromFolderTiles = [&](std::uint64_t titleId, nxui::Texture* doomed) {
        if (!m_grid || titleId == 0)
            return;
        const auto& icons = m_grid->allIcons();
        const int total = std::min(m_model.count(), static_cast<int>(icons.size()));
        for (int i = 0; i < total; ++i) {
            if (!m_model.at(i).isFolder() || !icons[static_cast<std::size_t>(i)])
                continue;
            const std::uint32_t folderId = m_model.at(i).folderId;
            const auto* folder = m_folderStore.find(folderId);
            if (!folder)
                continue;
            bool member = false;
            for (const std::uint64_t id : folder->titleIds) {
                if (id == titleId) {
                    member = true;
                    break;
                }
            }
            if (!member && icons[static_cast<std::size_t>(i)]->folderCoverTexture() != doomed)
                continue;
            auto& icon = icons[static_cast<std::size_t>(i)];
            if (icon->folderPeekCount() > 0 || icon->folderCoverTexture() == doomed) {
                icon->clearFolderPeeks();
                if (icon->folderCoverTexture() == doomed) {
                    icon->setFolderCoverTexture(nullptr);
                    icon->setFolderCoverIsPoster(false);
                    icon->setFolderPeekComposite(false);
                }
                if (i < static_cast<int>(m_folderCoverFillDone.size())) {
                    // Park far folders; near ones stay eligible for refill.
                    m_folderCoverFillDone[static_cast<std::size_t>(i)] =
                        farFromFocus(i) ? 1 : 0;
                }
            }
        }
    };

    auto titleUsedOnNearPage = [&](std::uint64_t titleId) {
        if (!m_grid || titleId == 0)
            return false;
        const int total = m_model.count();
        for (int i = 0; i < total; ++i) {
            if (!m_model.at(i).isFolder() || farFromFocus(i))
                continue;
            const auto* folder = m_folderStore.find(m_model.at(i).folderId);
            if (!folder)
                continue;
            for (const std::uint64_t id : folder->titleIds) {
                if (id == titleId)
                    return true;
            }
        }
        return false;
    };

    // Drop at most one of each kind per tick (Texture retire waitIdle).
    if (m_folderPeekCache.size() > kMaxPeeks) {
        for (auto it = m_folderPeekCache.begin(); it != m_folderPeekCache.end(); ++it) {
            // Prefer evicting peeks not shown on current ±1 pages (folder
            // membership), not whether the title also sits on HOME as an app.
            if (titleUsedOnNearPage(it->first)
                && m_folderPeekCache.size() <= kMaxPeeks + 8)
                continue;
            // Skip if still borrowed by a visible folder peek stack.
            if (m_folderPeekBorrowed.count(it->first))
                continue;
            nxui::Texture* doomed = it->second ? it->second.get() : nullptr;
            const std::uint64_t titleId = it->first;
            detachPeekTitleFromFolderTiles(titleId, doomed);
            m_folderPeekCache.erase(it);
            m_pendingFolderCoverFill = true;
            break;
        }
    }
    if (m_folderPeekCompositeCache.size() > kMaxComposites) {
        for (auto it = m_folderPeekCompositeCache.begin();
             it != m_folderPeekCompositeCache.end(); ++it) {
            int idx = -1;
            for (int i = 0; i < m_model.count(); ++i) {
                if (m_model.at(i).isFolder() && m_model.at(i).folderId == it->first) {
                    idx = i;
                    break;
                }
            }
            if (!farFromFocus(idx) && m_folderPeekCompositeCache.size() <= kMaxComposites + 4)
                continue;
            nxui::Texture* doomed = it->second ? it->second.get() : nullptr;
            const bool park = farFromFocus(idx);
            detachTextureFromFolderTiles(doomed, park);
            if (idx >= 0 && idx < static_cast<int>(m_folderCoverFillDone.size()))
                m_folderCoverFillDone[static_cast<std::size_t>(idx)] = park ? 1 : 0;
            m_folderPeekCompositeCache.erase(it);
            if (!park)
                m_pendingFolderCoverFill = true;
            break;
        }
    }
    if (coverTextures > kMaxCovers) {
        for (auto it = m_folderCoverCache.begin(); it != m_folderCoverCache.end(); ++it) {
            if (!it->second.texture)
                continue;  // keep tiny negative-cache entries
            int idx = -1;
            for (int i = 0; i < m_model.count(); ++i) {
                if (m_model.at(i).folderCoverTitleId == it->first
                    || (m_model.at(i).isApplication() && m_model.at(i).titleId == it->first)
                    || (m_model.at(i).isFolder() && m_model.at(i).titleId == it->first)) {
                    idx = i;
                    break;
                }
            }
            if (!farFromFocus(idx) && coverTextures <= kMaxCovers + 4)
                continue;
            nxui::Texture* doomed = it->second.texture.get();
            const bool park = farFromFocus(idx);
            detachTextureFromFolderTiles(doomed, park);
            m_folderCoverCache.erase(it);
            if (!park)
                m_pendingFolderCoverFill = true;
            break;
        }
    }
}

void WiiUMenuApp::applyFolderCoversToIcons(int centerIndex, int radius,
                                           bool allowColdLoad) {
    if (frameTapArtSuppressed())
        return;
    if (!m_grid)
        return;
    ensureFolderCoverFillDoneSize();
    // A full sweep re-decides every tile, so previous "already painted" marks
    // must not hide a tile that now needs different art (poster vs cover).
    if (centerIndex < 0 || radius < 0)
        std::fill(m_folderCoverFillDone.begin(), m_folderCoverFillDone.end(), 0);
    const bool preferPoster = preferSingleRowPosters();
    const bool styleAllowsCover = switchu::folders::folderShouldShowCover(
        m_config.folderStyle, m_config.folderShowCover);
    const auto& icons = m_grid->allIcons();
    const int total = std::min(m_model.count(), static_cast<int>(icons.size()));
    const int begin = (centerIndex >= 0 && radius >= 0)
        ? std::max(0, centerIndex - radius) : 0;
    const int end = (centerIndex >= 0 && radius >= 0)
        ? std::min(total, centerIndex + radius + 1) : total;
    for (int i = begin; i < end; ++i) {
        if (!m_model.at(i).isFolder() || !icons[static_cast<std::size_t>(i)])
            continue;
        auto& icon = icons[static_cast<std::size_t>(i)];
        // Bounded warm/fill: do not clear peeks and re-stat face art for tiles
        // the outward walker already finished (page turns used to hitch here).
        if (centerIndex >= 0 && radius >= 0 && !folderTileNeedsArt(i)) {
            icon->setFolderShowCover(m_config.folderShowCover);
            continue;
        }
        icon->setFolderShowCover(m_config.folderShowCover);
        icon->clearFolderPeeks();
        icon->setFolderCoverIsPoster(false);

        const std::uint64_t coverId = m_model.at(i).folderCoverTitleId;
        const std::uint64_t pseudo = m_model.at(i).titleId;
        const std::uint32_t folderId = m_model.at(i).folderId;
        const int spanCols = std::max(1, icon->gridSpanColumns());
        const int spanRows = std::max(1, icon->gridSpanRows());
        const int spanCells = spanCols * spanRows;
        const bool landscapeTile =
            switchu::widgets::isLandscapeWideGameTile(spanCols, spanRows);
        const bool tallTile =
            switchu::widgets::isTallPosterGameTile(spanCols, spanRows);
        const bool customFolderFace =
            (tallTile || landscapeTile)
            && steamgriddb::slots::hasFaceArt(pseudo, spanCols, spanRows);
        const bool tileLikeNone =
            m_config.folderStyle == switchu::folders::kFolderStyleNone;

        // None: one title-like face per tile. Never peeks or a baked mosaic.
        if (tileLikeNone) {
            icon->setFolderPeekComposite(false);
            icon->clearFolderPeeks();
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);

            auto attachSquareFace = [&](std::uint64_t faceId, bool preferPosterFace) {
                nxui::Texture* face = faceId != 0
                    ? folderCoverTexture(faceId, preferPosterFace, allowColdLoad)
                    : nullptr;
                icon->setFolderCoverTexture(face);
                icon->setFolderCoverIsPoster(preferPosterFace && face != nullptr);
                icon->setPosterFrame(preferPosterFace && face != nullptr);
                if (face || allowColdLoad || faceId == 0)
                    markFolderCoverFilled(i);
            };

            if (preferPoster) {
                if (SteamGridDbManager::hasPoster(pseudo))
                    attachSquareFace(pseudo, true);
                else if (coverId != 0)
                    attachSquareFace(coverId, true);
                else
                    attachSquareFace(0, false);
                continue;
            }

            if (customFolderFace) {
                ensureGameArtwork(pseudo);
                nxui::Texture* face = nullptr;
                nxui::Texture* logo = nullptr;
                const auto artwork = m_gameArtwork.find(pseudo);
                if (artwork != m_gameArtwork.end()) {
                    if (tallTile && artwork->second.poster
                        && artwork->second.poster->valid())
                        face = artwork->second.poster.get();
                    else if (landscapeTile && artwork->second.hero
                             && artwork->second.hero->valid()) {
                        face = artwork->second.hero.get();
                        logo = artwork->second.logo.get();
                    }
                }
                if (!face && tallTile)
                    face = folderCoverTexture(pseudo, true, allowColdLoad);
                icon->setFolderCoverTexture(face);
                icon->setFolderCoverIsPoster(face != nullptr);
                if (tallTile) {
                    icon->setTallGamePoster(face);
                    icon->setPosterFrame(face != nullptr);
                } else if (landscapeTile) {
                    icon->setWideGameTextures(face, logo);
                }
                if (face)
                    markFolderCoverFilled(i);
                continue;
            }

            const bool squareTile = (spanCols == 1 && spanRows == 1)
                || (spanCols == 2 && spanRows == 2);
            if (squareTile
                && (SteamGridDbManager::hasGridSquare(pseudo)
                    || SteamGridDbManager::hasIcon(pseudo))) {
                attachSquareFace(pseudo, false);
                continue;
            }
            attachSquareFace(coverId, false);
            continue;
        }

        // Single-row: custom folder poster, else baked 2×3 composite (async).
        if (preferPoster) {
            if (SteamGridDbManager::hasPoster(pseudo)) {
                icon->setFolderPeekComposite(false);
                icon->clearFolderPeeks();
                nxui::Texture* poster = folderCoverTexture(pseudo, true, allowColdLoad);
                icon->setFolderCoverTexture(poster);
                icon->setFolderCoverIsPoster(poster != nullptr);
                // Deferred art stays queued; a failed cold load gives up so the
                // fill cannot repeat the same read on every frame.
                if (poster || allowColdLoad)
                    markFolderCoverFilled(i);
                continue;
            }
            if (SteamGridDbManager::hasGridSquare(pseudo)
                || SteamGridDbManager::hasIcon(pseudo)) {
                icon->setFolderPeekComposite(false);
                icon->clearFolderPeeks();
                nxui::Texture* face = folderCoverTexture(pseudo, false, allowColdLoad);
                icon->setFolderCoverTexture(face);
                icon->setFolderCoverIsPoster(false);
                if (face || allowColdLoad)
                    markFolderCoverFilled(i);
                continue;
            }
            if (auto* composite = folderPeekCompositeTexture(folderId, allowColdLoad)) {
                attachFolderPeekComposite(*icon, folderId, composite);
                markFolderCoverFilled(i);
                continue;
            }
            // Bake in flight (or empty folder): keep the colour bar until ready.
            icon->setFolderPeekComposite(false);
            icon->setFolderCoverIsPoster(false);
            icon->setFolderCoverTexture(nullptr);
            icon->clearFolderPeeks();
            // Only mark filled once a face exists, or when a bake is queued so
            // outward fill can move on (folderTileNeedsArt skips in-flight).
            // Marking blank+unqueued made morph/streamer misses sticky forever.
            if (folderId != 0 && m_folderPeekCompositeBakeQueued.count(folderId))
                markFolderCoverFilled(i);
            continue;
        }

        // 1×1 / 2×2: square cover (SGDB grids) then Replacement icon, inside
        // folder chrome. Tall poster / landscape poster-wide still win.
        const bool squareTile = (spanCols == 1 && spanRows == 1)
            || (spanCols == 2 && spanRows == 2);
        // Classic always allows a custom square face. Other styles follow the
        // covers toggle — Style None + covers off must not still decode (#251).
        const bool loadSquareFace = squareTile
            && (styleAllowsCover
                || m_config.folderStyle == switchu::folders::kFolderStyleClassic);
        const auto folderHasSquareCustom = [&](std::uint64_t faceId, int c, int r) -> bool {
            if (SteamGridDbManager::hasGridSquare(faceId)
                || SteamGridDbManager::hasIcon(faceId))
                return true;
            if (c == 2 && r == 2) {
                const auto slot =
                    SteamGridDbManager::slotInfo(faceId, 2, 2);
                return !slot.overridePath.empty();
            }
            return false;
        };
        if (!customFolderFace && loadSquareFace
            && folderHasSquareCustom(pseudo, spanCols, spanRows)) {
            icon->setFolderPeekComposite(false);
            icon->clearFolderPeeks();
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
            // 1×1 / 2×2 never use Poster — only Icon / gridsquare / 2×2 slot.
            nxui::Texture* face = folderCoverTexture(pseudo, false, allowColdLoad);
            icon->setFolderCoverTexture(face);
            icon->setFolderCoverIsPoster(false);
            if (face || allowColdLoad)
                markFolderCoverFilled(i);
            continue;
        }
        if (!tileLikeNone && !customFolderFace && tallTile && styleAllowsCover) {
            const bool hasPoster = SteamGridDbManager::hasPoster(pseudo);
            const bool hasSquare = SteamGridDbManager::hasGridSquare(pseudo)
                || SteamGridDbManager::hasIcon(pseudo);
            if (hasPoster || hasSquare) {
                icon->setFolderPeekComposite(false);
                icon->clearFolderPeeks();
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
                const bool posterFace = hasPoster;
                nxui::Texture* face = folderCoverTexture(pseudo, posterFace, allowColdLoad);
                icon->setFolderCoverTexture(face);
                icon->setFolderCoverIsPoster(posterFace && face != nullptr);
                if (face || allowColdLoad)
                    markFolderCoverFilled(i);
                continue;
            }
        }
        if (!customFolderFace && squareTile && !loadSquareFace) {
            // Covers off (non-Classic): settle as chrome/name only.
            icon->setFolderPeekComposite(false);
            icon->clearFolderPeeks();
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
            icon->setFolderCoverTexture(nullptr);
            icon->setFolderCoverIsPoster(false);
            markFolderCoverFilled(i);
            continue;
        }

        // Grid folders: live peeks when no custom square face (incl. 1×1 / 2×2).
        const bool usePeekGrid = m_appLayoutMode == AppLayoutMode::Grid
            && !customFolderFace && styleAllowsCover
            && (spanCells > 1
                || (squareTile
                    && !folderHasSquareCustom(pseudo, spanCols, spanRows)));
        if (usePeekGrid) {
            icon->setFolderPeekComposite(false);
            icon->setFolderCoverIsPoster(false);
            icon->setFolderCoverTexture(nullptr);
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);

            int peekCols = spanCols;
            int peekRows = spanRows;
            switchu::folders::folderPeekGridForSpan(spanCols, spanRows, peekCols, peekRows);
            const int want = std::min(peekCols * peekRows, switchu::folders::kFolderPeekMax);
            std::array<nxui::Texture*, switchu::folders::kFolderPeekMax> peeks{};
            int peekCount = 0;
            // Single-folder applies (page warm / outward fill index) complete the
            // stack so in-view covers aren't blank until focus. Radius warms keep
            // a small cold budget so morph/soft-land frames stay cheap (#251).
            const int maxColdPeeks = (radius == 0)
                ? switchu::folders::kFolderPeekMax : 2;
            int coldPeeks = 0;
            if (const auto* folder = m_folderStore.find(folderId)) {
                for (const std::uint64_t titleId : folder->titleIds) {
                    if (titleId == 0)
                        continue;
                    if (peekCount >= want)
                        break;
                    const bool owned = [&]() {
                        const auto it = m_folderPeekCache.find(titleId);
                        return it != m_folderPeekCache.end() && it->second
                            && it->second->valid();
                    }();
                    const bool canCold = allowColdLoad
                        && coldPeeks < maxColdPeeks;
                    if (!owned && allowColdLoad && !canCold)
                        break;
                    if (auto* tex = folderPeekTexture(titleId, true, canCold)) {
                        peeks[static_cast<std::size_t>(peekCount++)] = tex;
                        if (!owned && m_folderPeekCache.count(titleId)
                            && !m_folderPeekBorrowed.count(titleId))
                            ++coldPeeks;
                    } else if (!canCold) {
                        break;
                    }
                }
            }
            icon->setFolderPeekGrid(peekCols, peekRows);
            icon->setFolderPeekTextures(peeks, peekCount);
            const int memberCap = [&]() {
                if (const auto* folder = m_folderStore.find(folderId)) {
                    int n = 0;
                    for (const std::uint64_t titleId : folder->titleIds) {
                        if (titleId != 0)
                            ++n;
                    }
                    return std::min(n, want);
                }
                return 0;
            }();
            // Complete stacks are done. Incomplete stacks stay eligible so a
            // cache trim cannot park a blank face until open/close (#251).
            if (peekCount >= memberCap)
                markFolderCoverFilled(i);
            continue;
        }

        if (customFolderFace) {
            // Same as single-row: custom art sits inside folder style chrome.
            icon->setFolderPeekComposite(false);
            icon->clearFolderPeeks();
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
            ensureGameArtwork(pseudo);
            nxui::Texture* face = nullptr;
            const auto artwork = m_gameArtwork.find(pseudo);
            if (artwork != m_gameArtwork.end()) {
                if (tallTile && artwork->second.poster && artwork->second.poster->valid())
                    face = artwork->second.poster.get();
                else if (landscapeTile && artwork->second.hero
                         && artwork->second.hero->valid())
                    face = artwork->second.hero.get();
            }
            if (!face && tallTile)
                face = folderCoverTexture(pseudo, true, allowColdLoad);
            icon->setFolderCoverTexture(face);
            icon->setFolderCoverIsPoster(face != nullptr);
            if (tallTile)
                icon->setPosterFrame(face != nullptr);
            if (face)
                markFolderCoverFilled(i);
            continue;
        }

        nxui::Texture* coverTex = nullptr;
        if (styleAllowsCover && coverId != 0)
            coverTex = folderCoverTexture(coverId, false, allowColdLoad);
        icon->setFolderCoverTexture(coverTex);
        // Deferred art stays queued for the incremental fill; a cold load that
        // failed gives up instead of retrying the same read every frame.
        if (coverTex || allowColdLoad || !styleAllowsCover || coverId == 0)
            markFolderCoverFilled(i);
    }
}

std::shared_ptr<GlossyIcon> WiiUMenuApp::makeIcon(const AppEntry& entry) {
    auto icon = std::make_shared<GlossyIcon>();
    icon->setEntryKind(entry.kind);
    icon->setFolderPreviewCount(entry.folderPreviewCount);
    icon->setFolderVisualSeed(entry.folderId);
    icon->setFolderColorIndex(entry.folderColorIndex);
    icon->setFolderStyleIndex(m_config.folderStyle);
    icon->setThemeMode(m_theme.mode);
    if (entry.kind == GridEntryKind::WidgetContinuation) {
        icon->setTag("widget_continuation");
        icon->setFocusable(false);
        icon->setVisible(false);
        icon->forceVisible();
        return icon;
    }
    if (entry.kind == GridEntryKind::Empty) {
        icon->setTag("glossy_icon");
        icon->setTitle("");
        icon->setTitleId(0);
        icon->setFocusable(true);
        auto& i18n = nxui::I18n::instance();
        icon->setAccessibilityLabel(i18n.tr("accessibility.grid.empty_slot", "Empty slot"));
        icon->setAccessibilityRole(i18n.tr("accessibility.roles.slot", "slot"));
        icon->setAccessibilityHint(i18n.tr(
            "accessibility.hints.grid_empty",
            "Plus opens the add menu. A places software being moved out of a folder."));
        icon->setNotLaunchable(false);
        icon->setCornerRadius(m_theme.iconCornerRadius);
        icon->setPanelOpacity(0.96f);
        icon->setOnActivate([this]() {
            if (deletePageAvailable())
                showDeletePageDialog();
        });
        return icon;
    }

    if (entry.isWidget()) {
        auto& i18n = nxui::I18n::instance();
        const auto& recent = m_widgetStore.recentActivity();
        std::string primary;
        std::string secondary;
        switch (entry.widgetType) {
            case switchu::widgets::WidgetType::Clock:
                break;
            case switchu::widgets::WidgetType::RecentlyPlayed:
                primary = recent.title.empty()
                    ? i18n.tr("widget.no_recent_game", "No recent game") : recent.title;
                break;
            case switchu::widgets::WidgetType::RecentPlaytime:
                primary = recent.title.empty()
                    ? i18n.tr("widget.no_recent_game", "No recent game") : recent.title;
                secondary = widgetDurationLabel(
                    recent.totalSeconds > 0 ? recent.totalSeconds : recent.recentSeconds);
                break;
            case switchu::widgets::WidgetType::RandomScreenshot:
            case switchu::widgets::WidgetType::ImagePin:
            case switchu::widgets::WidgetType::Batteries:
                break;
        }
        std::string assetPath = entry.widgetType == switchu::widgets::WidgetType::RandomScreenshot
            ? randomScreenshotPath(entry.widgetId)
            : resolveWidgetAssetRef(entry.widgetAssetRef);
        icon->setTag("glossy_icon");
        icon->setFont(&m_fontNormal);
        icon->setTitle(entry.title);
        icon->setTitleId(entry.titleId);
        icon->setFocusable(true);
        icon->setCornerRadius(m_theme.iconCornerRadius);
        icon->setBaseColor(m_theme.iconDefault);
        icon->setLoadingColor(m_theme.cursorNormal);
        icon->setWidgetData(entry.widgetType, entry.widgetColumns, entry.widgetRows,
                            std::move(primary), std::move(secondary), assetPath,
                            &app().gpu(), &app().renderer(),
                            !assetPath.empty());
        if (entry.widgetType == switchu::widgets::WidgetType::RecentlyPlayed)
            icon->setWidgetHeader(i18n.tr("widget.recently_played", "Recently played"));
        if (entry.widgetType == switchu::widgets::WidgetType::RecentPlaytime)
            icon->setWidgetHeader(i18n.tr("widget.played_recently", "Played recently"));
        if (entry.widgetType == switchu::widgets::WidgetType::Batteries) {
            icon->setConsoleBattery(m_consoleBatteryPercent,
                                    m_consoleBatteryCharging);
            icon->setConsoleRailColors(m_batteryRailLeft, m_batteryRailRight);
            icon->setControllerBatteries(m_controllerBatteries);
        }
        icon->setBatteryIconTextures(&m_batteryConsoleTex,
                                     &m_batteryJoyconLeftTex,
                                     &m_batteryJoyconRightTex,
                                     &m_batteryProTex);
        if ((entry.widgetType == switchu::widgets::WidgetType::RecentlyPlayed ||
             entry.widgetType == switchu::widgets::WidgetType::RecentPlaytime) &&
            recent.titleId != 0) {
            ensureRecentWidgetAssets(recent.titleId);
            const bool assetsMatch = m_recentWidgetLoadedTitleId == recent.titleId;
            icon->setWidgetGameTextures(recent.titleId,
                assetsMatch ? m_recentWidgetHero.get() : nullptr,
                assetsMatch ? m_recentWidgetLogo.get() : nullptr,
                assetsMatch ? m_recentWidgetIcon.get() : nullptr);
        }
        icon->setAccessibilityLabel(entry.title);
        icon->setAccessibilityRole(i18n.tr("accessibility.roles.widget", "widget"));
        if (entry.widgetType == switchu::widgets::WidgetType::RecentlyPlayed &&
            recent.titleId != 0) {
            icon->setAccessibilityHint(i18n.tr(
                "accessibility.hints.recently_played_widget",
                "A to launch the recently played game. Plus for widget options. Y to move."));
#ifdef SWITCHU_MENU
            GlossyIcon* raw = icon.get();
            const std::uint64_t recentTitleId = recent.titleId;
            const std::string recentTitle = recent.title;
            icon->setOnActivate([this, raw, recentTitleId, recentTitle]() {
                auto found = std::find_if(m_allApps.begin(), m_allApps.end(),
                    [recentTitleId](const AppEntry& appEntry) {
                        return appEntry.titleId == recentTitleId;
                    });
                AppEntry* appEntry = found == m_allApps.end() ? nullptr : &*found;
                activateApplication(raw, appEntry, recentTitleId, recentTitle);
            });
#endif
        } else {
            icon->setAccessibilityHint(i18n.tr(
                "accessibility.hints.widget", "Plus for widget options. Y to move."));
        }
        // Match folders: tall frame in single-row when posters are enabled.
        icon->setPosterFrame(preferSingleRowPosters());
        return icon;
    }

    if (entry.isFolder()) {
        icon->setTag("glossy_icon");
        icon->setFont(&m_fontSmall);
        icon->setTitle(entry.title);
        icon->setTitleId(entry.titleId);
        icon->setFocusable(true);
        icon->setCornerRadius(m_theme.iconCornerRadius);
        icon->setBaseColor(m_theme.iconDefault);
        icon->setAccessibilityLabel(entry.title);
        auto& i18n = nxui::I18n::instance();
        icon->setAccessibilityRole(i18n.tr("accessibility.roles.folder", "folder"));
        icon->setAccessibilityHint(i18n.tr(
            "folder.open_hint", "A to open. Plus for folder options. Y to move."));
        const std::uint32_t folderId = entry.folderId;
        icon->setOnActivate([this, folderId]() {
            requestOpenFolder(folderId);
        });
        icon->setFolderCoverTitleId(entry.folderCoverTitleId);
        icon->setFolderShowCover(m_config.folderShowCover);
        icon->setFolderStyleIndex(m_config.folderStyle);
        icon->setFolderColorIndex(entry.folderColorIndex);
        icon->setFolderPreviewCount(entry.folderPreviewCount);
        icon->setGridSpan(entry.widgetColumns, entry.widgetRows);
        const bool tallPosterTile = switchu::widgets::isTallPosterGameTile(
            entry.widgetColumns, entry.widgetRows);
        const bool landscapeTile = switchu::widgets::isLandscapeWideGameTile(
            entry.widgetColumns, entry.widgetRows);
        const bool faceArt = steamgriddb::slots::hasFaceArt(
            entry.titleId, entry.widgetColumns, entry.widgetRows);
        icon->setPosterFrame(
            tallPosterTile ? faceArt
            : (preferSingleRowPosters()
               && SteamGridDbManager::hasPoster(entry.titleId)));
        // Queue decode only — applyFolderCovers attaches art inside folder chrome.
        if (m_appLayoutMode == AppLayoutMode::Grid
            && (landscapeTile || tallPosterTile) && faceArt) {
            ensureGameArtwork(entry.titleId);
        }
        icon->setWideGameTextures(nullptr, nullptr);
        icon->setTallGamePoster(nullptr);
        // Cover texture is applied in applyFolderCoversToIcons (poster-aware).
        return icon;
    }

    icon->setTag("glossy_icon");
    icon->setFont(&m_fontNormal);
    icon->setTitle(entry.title);
    icon->setTitleId(entry.titleId);
    icon->setAccessibilityLabel(entry.title);
    auto& i18n = nxui::I18n::instance();
    icon->setAccessibilityRole(entry.isGameCard()
        ? i18n.tr("accessibility.roles.game_card", "game card")
        : i18n.tr("accessibility.roles.game", "game"));
    if (!entry.isLaunchable()) {
        icon->setAccessibilityHint(i18n.tr(
            "accessibility.hints.game_blocked",
            "A to show why this item is blocked."));
    } else if (m_config.giftWrapNewInstalls && !entry.isGameCard()) {
        icon->setAccessibilityHint(m_config.pageEdgeJumpHold
            ? i18n.tr(
                "accessibility.hints.game_launchable_rewrap_edge",
                "A to launch. Plus for options. Hold Plus for actions. Hold Minus to rewrap as a gift. Y to move. ZL or ZR to change page. Hold ZL or ZR for first or last page.")
            : i18n.tr(
                "accessibility.hints.game_launchable_rewrap",
                "A to launch. Plus for options. Hold Plus for actions. Hold Minus to rewrap as a gift. Y to move. ZL or ZR to change page."));
    } else {
        icon->setAccessibilityHint(m_config.pageEdgeJumpHold
            ? i18n.tr(
                "accessibility.hints.game_launchable_edge",
                "A to launch. Plus for options. Y to move. ZL or ZR to change page. Hold ZL or ZR for first or last page.")
            : i18n.tr(
                "accessibility.hints.game_launchable",
                "A to launch. Plus for options. Y to move. ZL or ZR to change page."));
    }
    // Texture is set by IconStreamer::onPageChanged() — not here.
    icon->setCornerRadius(m_theme.iconCornerRadius);
    icon->setLoadingColor(m_theme.cursorNormal);
    icon->setIsGameCard(entry.isGameCard());
    icon->setGameCardTexture(&m_gameCardTex);
    icon->setGiftTexture(&m_giftTex);
    icon->setNotLaunchable(!entry.isLaunchable());
    const bool gifted = m_giftStore.isGifted(entry.titleId);
    if (gifted) {
        applyGiftPresentation(*icon, entry.titleId, entry.title);
    } else {
        icon->setGifted(false);
        {
            const bool tallPosterTile = switchu::widgets::isTallPosterGameTile(
                entry.widgetColumns, entry.widgetRows);
            const std::uint64_t artId = cartridgeHomeArtworkTitleId(entry.titleId);
            const bool faceArt = artId != 0 && steamgriddb::slots::hasFaceArt(
                artId, entry.widgetColumns, entry.widgetRows);
            icon->setPosterFrame(
                tallPosterTile ? faceArt
                : (preferSingleRowPosters()
                   && SteamGridDbManager::hasPoster(artId)));
        }
        icon->setGridSpan(entry.widgetColumns, entry.widgetRows);
        icon->setCartridgeSlot(isCartridgeSlotTitleId(entry.titleId));
        icon->setCartridgeEmpty(isCartridgeSlotTitleId(entry.titleId)
                                && !entry.isGameCardInserted());
        const bool landscapeTile = switchu::widgets::isLandscapeWideGameTile(
            entry.widgetColumns, entry.widgetRows);
        const bool tallTile = switchu::widgets::isTallPosterGameTile(
            entry.widgetColumns, entry.widgetRows);
        if (m_appLayoutMode == AppLayoutMode::Grid
            && (landscapeTile || tallTile)) {
            const std::uint64_t artId = cartridgeHomeArtworkTitleId(entry.titleId);
            const auto artwork = artId != 0 ? m_gameArtwork.find(artId)
                                            : m_gameArtwork.end();
            if (artwork != m_gameArtwork.end()) {
                if (landscapeTile)
                    icon->setWideGameTextures(artwork->second.hero.get(),
                                              artwork->second.logo.get());
                else
                    icon->setWideGameTextures(nullptr, nullptr);
                if (tallTile)
                    icon->setTallGamePoster(artwork->second.poster.get());
                else
                    icon->setTallGamePoster(nullptr);
                if ((landscapeTile && !artwork->second.decodedWide)
                    || (tallTile && !artwork->second.decodedTall))
                    ensureGameArtwork(artId);
            } else {
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
                ensureGameArtwork(artId);
            }
        } else {
            icon->setWideGameTextures(nullptr, nullptr);
            icon->setTallGamePoster(nullptr);
        }
    }

#ifdef SWITCHU_MENU
    // Gifts are not launchable → never show a suspend ring on a wrapped tile.
    if (!gifted && m_launcher.suspendedTitleId() != 0 &&
        entry.titleId == cartridgeFocusTitleId(m_launcher.suspendedTitleId()))
        icon->setSuspended(true);
    else
        icon->setSuspended(false);

    GlossyIcon* raw = icon.get();
    icon->setOnActivate([this, raw]() {
        AppEntry* appEntry = nullptr;
        const int entryIndex = findTitleIndex(raw->titleId());
        if (entryIndex >= 0)
            appEntry = &m_model.at(entryIndex);
        activateApplication(raw, appEntry, cartridgeLaunchTitleId(raw->titleId()),
                            raw->title());
    });
#else
    icon->setOnActivate([this]() {
        m_audio.playSfx(Sfx::Activate);
    });
#endif
    return icon;
}

void WiiUMenuApp::buildGrid() {
    loadStartupThemePresets();
    applyAutoThemeConfig();

    m_activePresetName = m_config.themePreset;

    // If automatic day/night switching is enabled, let it pick the startup
    // preset before any widget is built, so the correct theme is applied in one
    // pass instead of rebuilding after the fact. evaluate() consumes the current
    // phase, so onUpdate won't re-trigger until the phase actually changes.
    {
        const auto snapshot = m_clockService.refresh();
        if (auto desired = m_autoTheme.evaluate(snapshot)) {
            if (findPresetPtr(*desired)) {
                m_activePresetName = *desired;
                m_config.themePreset = *desired;
            }
        }
    }

    ThemePreset* preset = findPresetPtr(m_activePresetName);
    if (!preset) {
        m_activePresetName = "builtin:Default Light";
        preset = findPresetPtr(m_activePresetName);
    }
    if (!preset) {
        m_activePresetName = "Default Light";
        preset = findPresetPtr(m_activePresetName);
    }

    if (preset)
        m_activePresetName = preset->id.empty() ? preset->name : preset->id;

    m_activeColors = preset->colors;
    m_activeMode = preset->mode;

    m_effectivePreset = buildEffectiveThemePreset();
    m_theme = m_effectivePreset.toTheme();

    m_background = std::make_shared<WaraWaraBackground>();
    m_homeLayout.orientation = m_config.homeOrientation;
    m_background->setRect(m_homeLayout.contentCanvas());
    applyThemeResources(m_effectivePreset);

    GridLayoutMetrics gridMetrics = computeGridLayoutMetrics();

    // Compact empty pads before making icons when booting into single-row.
    // Do NOT call applyDisplayModel here — it wires focus callbacks that touch
    // titlePill/cursor/backdrop before those widgets exist (boot crash).
    ensureCartridgeSlotDefaultArtwork();
    if (!m_allApps.empty())
        m_model = buildRootFolderModel();

    const auto iconBuildStarted = std::chrono::steady_clock::now();
    std::vector<std::shared_ptr<GlossyIcon>> icons;
    std::vector<std::uint64_t> titleIds;
    icons.reserve(m_model.count());
    titleIds.reserve(m_model.count());
    for (int i = 0; i < m_model.count(); ++i) {
        icons.push_back(makeIcon(m_model.at(i)));
        titleIds.push_back(m_model.at(i).isApplication()
            ? cartridgeHomeArtworkTitleId(m_model.at(i).titleId) : 0);
    }
    m_iconStreamer.reconcileTitleIds(titleIds);
    DebugLog::log("[init] grid icon objects built count=%d in %ldms layout=%d",
                  m_model.count(),
                  static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - iconBuildStarted).count()),
                  static_cast<int>(m_appLayoutMode));

    m_grid = std::make_shared<IconGrid>();
    m_homeLayout.orientation = m_config.homeOrientation;
    m_grid->setRect(homeGridRect());
    // Snap to the saved layout immediately — morphing Grid→Line on HOME return
    // briefly showed the grid under/after the leave splash.
    m_grid->setLayoutMode(m_appLayoutMode, false);
    // The grid starts from IconGrid's own default (teleport), so the configured
    // mode has to be applied here too: without it the first page changes after
    // boot ignored the Translate setting until a rebuild happened to fix it.
    m_grid->setSlideTransition(m_config.pageTransitionMode == 0);
    m_grid->setLineWrap(m_config.infiniteScrollDynamicLine);
    m_grid->setup(std::move(icons),
                  activeGridColumns(),
                  activeGridRows(),
                  gridMetrics.cellW, gridMetrics.cellH,
                  gridMetrics.padX, gridMetrics.padY);
    maybeFetchCartridgeArtwork();
    m_grid->setLayoutMode(m_appLayoutMode, false);
    // Defer syncSingleRowPosterPresentation until after leave-session restore
    // so folder-peek warm uses the real focus (not index 0).

    m_cursor = std::make_shared<SelectionCursor>();
    m_cursor->setInstantMotion(m_config.cursorMotionMode == 1);

    m_clock = std::make_shared<DateTimeWidget>();
    m_clock->setSize(kClockHudWidth, kProfileLockHeight);
    m_clock->setMarginTop(ui::kMargin);
    m_clock->setFont(&m_fontNormal);
    m_clock->setSmallFont(&m_fontSmall);
    m_clock->setClockService(&m_clockService);
    m_clock->setUse12HourClock(m_config.clockUse12Hour);
    m_clock->setCornerRadius(m_theme.cellCornerRadius);
    m_clock->setForceLiquidGlass(true);
    m_clock->setBlurEnabled(false);
    m_clock->setOnActivate([this]() {
        if (m_editMode || leaveSplashActive())
            return;
        if (m_dialog && m_dialog->isActive())
            return;
        if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
            return;
        m_audio.playSfx(Sfx::ModalShow);
        showHomeLayoutMenu();
    });

    m_layoutFlip = std::make_shared<LayoutFlipButton>();
    m_layoutFlip->setTheme(&m_theme);
    m_layoutFlip->setIconFont(&m_fontMaterial);
    m_layoutFlip->setMaterialCodepoint(0xE8F0); // view_module
    syncLayoutFlipState();
    m_layoutFlip->ensureIcon(app().gpu(), app().renderer(),
                             resolveActiveIconGlyphPath(switchu::icons::kChangeViewFile));
    m_layoutFlip->setOnActivate([this]() {
        // HOME and open folders — Minus also flips (session-only in folders).
        if (m_editMode || leaveSplashActive())
            return;
        if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
            return;
        if (m_dialog && m_dialog->isActive())
            return;
        m_retainLayoutFlipFocus = true;
        m_audio.playSfx(Sfx::Navigate);
        toggleAppLayoutMode();
    });

    m_orientationBtn = std::make_shared<OrientationButton>();
    m_orientationBtn->setTheme(&m_theme);
    m_orientationBtn->setIconFont(&m_fontMaterial);
    m_orientationBtn->setMaterialCodepoint(0xE577); // screen_rotation
    syncOrientationButtonState();
    m_orientationBtn->ensureIcon(app().gpu(), app().renderer(),
                                 resolveActiveIconGlyphPath(switchu::icons::kScreenRotateFile));
    m_orientationBtn->setOnActivate([this]() {
        if (m_editMode || leaveSplashActive())
            return;
        if (m_dialog && m_dialog->isActive())
            return;
        if (!m_config.homeOrientationButton)
            return;
        m_audio.playSfx(Sfx::Navigate);
        cycleHomeOrientation();
    });
    m_orientationBtn->setVisible(false);

    m_battery = std::make_shared<BatteryWidget>();
    m_battery->setMarginTop(ui::kMargin);
    m_battery->setMarginRight(ui::kMargin);
    m_battery->setSize(kBatteryHudWidth, kProfileLockHeight);
    m_battery->setFont(&m_fontSmall);
    m_battery->setCornerRadius(m_theme.cellCornerRadius);
    m_battery->setForceLiquidGlass(true);
    m_battery->setBlurEnabled(false);
    m_battery->setOnActivate([this]() {
        if (m_editMode || leaveSplashActive())
            return;
        m_audio.playSfx(Sfx::Activate);
        openQuickSettings();
    });

    m_profileLock = std::make_shared<ProfileLockButton>();
    m_profileLock->setSize(kProfileLockWidth, kProfileLockHeight);
    m_profileLock->setMinWidth(kProfileLockWidth);
    m_profileLock->setMinHeight(kProfileLockHeight);
    m_profileLock->setShrink(0.f);
    m_profileLock->setMarginTop(ui::kMargin);
    m_profileLock->setMarginLeft(ui::kMargin);
    m_profileLock->setCornerRadius(m_theme.cellCornerRadius);
    // The HUD row spreads its items evenly; balance the square tile against the
    // battery widget so the clock lands on the screen's centre line.
    m_profileLock->setMarginRight((kBatteryHudWidth + ui::kMargin)
        - (kProfileLockWidth + ui::kMargin));
    m_profileLock->setTheme(&m_theme);
    m_profileLock->setOnActivate([this]() {
        m_audio.playSfx(Sfx::Activate);
        openProfileCarousel();
    });

    loadProfiles(!m_fastReturnRequested);

    m_titlePill = std::make_shared<TitlePillWidget>();
    m_titlePill->setPosition(0, 630.f);
    m_titlePill->setFont(&m_fontNormal);
    m_titlePill->setPadding(9.f, 22.f, 9.f, 22.f);
    m_titlePill->setBlurEnabled(false);

    m_pageIndicator = std::make_shared<PageIndicator>();
    m_pageIndicator->placeOnCanvas(1280.f, 685.f);
    m_pageIndicator->setTheme(&m_theme);
    m_pageIndicator->setForceLiquidGlass(true);
    m_pageIndicator->setBlurEnabled(false);

    m_launchAnim = std::make_shared<LaunchAnimation>();

    m_folderZoom = std::make_shared<FolderZoom>();
    m_folderZoom->setRect(m_homeLayout.contentCanvas());

    m_userSelect = std::make_shared<OverlayDialog>();
    m_userSelect->cursor().setInstantMotion(m_config.cursorMotionMode == 1);
    m_userSelect->setFont(&m_fontNormal);
    m_userSelect->setSmallFont(&m_fontSmall);
    m_userSelect->setTheme(&m_theme);
    m_userSelect->setAccessibilitySpeechPreferences(m_config.accessibilitySpeakHints,
                                                    m_config.accessibilitySpeakPosition);
    m_userSelect->onNavigateSfx([this]() { m_audio.playSfx(Sfx::Navigate); });
    m_userSelect->onActivateSfx([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::Activate);
    });
    m_userSelect->onCloseSfx([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::ModalHide);
    });
    m_userSelect->onAccessibilityAnnouncement([this](const std::string& text) {
        m_accessibility.announce(text);
    });
    m_userSelect->onAccessibilityStructuredAnnouncement([this](const std::string& context,
                                                               const std::string& position,
                                                               const std::string& summary,
                                                               bool forceRepeat,
                                                               bool forceContext) {
        m_accessibility.announceStructuredFocus(context, position, summary, forceRepeat, forceContext);
    });

    m_dialog = std::make_shared<OverlayDialog>();
    m_dialog->cursor().setInstantMotion(m_config.cursorMotionMode == 1);
    m_dialog->setFont(&m_fontNormal);
    m_dialog->setSmallFont(&m_fontSmall);
    m_dialog->setIconFont(&m_fontMaterial);
    m_dialog->setTheme(&m_theme);
    m_dialog->setAccessibilitySpeechPreferences(m_config.accessibilitySpeakHints,
                                                m_config.accessibilitySpeakPosition);
    m_dialog->onNavigateSfx([this]() { m_audio.playSfx(Sfx::Navigate); });
    m_dialog->onActivateSfx([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::Activate);
    });
    m_dialog->onCloseSfx([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::ModalHide);
    });
    m_dialog->onAccessibilityAnnouncement([this](const std::string& text) {
        m_accessibility.announce(text);
    });
    m_dialog->onAccessibilityStructuredAnnouncement([this](const std::string& context,
                                                           const std::string& position,
                                                           const std::string& summary,
                                                           bool forceRepeat,
                                                           bool forceContext) {
        m_accessibility.announceStructuredFocus(context, position, summary, forceRepeat, forceContext);
    });

    m_homeLayoutMenu = std::make_shared<HomeLayoutMenu>();
    m_homeLayoutMenu->setFont(&m_fontNormal);
    m_homeLayoutMenu->setSmallFont(&m_fontSmall);
    m_homeLayoutMenu->setTheme(&m_theme);
    m_homeLayoutMenu->onNavigate([this]() {
        m_audio.playSfx(Sfx::Navigate);
        syncHomeLayoutMenuTitlePill();
    });
    m_homeLayoutMenu->onActivate([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::Activate);
    });
    m_homeLayoutMenu->onClose([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::ModalHide);
        nxui::Widget* ret = m_homeLayoutMenuReturnFocus;
        m_homeLayoutMenuReturnFocus = nullptr;
        if (m_dialog && m_dialog->isActive())
            return;
        m_suppressNextNavigateSfx = true;
        if (isCurrentFocusableWidget(ret))
            focusManager().setFocus(ret);
        else if (m_clock && m_clock->isVisible() && m_clock->isFocusable())
            focusManager().setFocus(m_clock.get());
        else
            focusHomeGridFallback();
        snapCursorToFocus();
    });

    m_contextMenu = std::make_shared<ContextMenu>();
    m_contextMenu->setFont(&m_fontNormal);
    m_contextMenu->setSmallFont(&m_fontSmall);
    m_contextMenu->setTheme(&m_theme);
    m_contextMenu->onNavigate([this]() { m_audio.playSfx(Sfx::Navigate); });
    m_contextMenu->onActivate([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::Activate);
    });
    m_contextMenu->onClose([this]() {
        m_overlayActionConsumed = true;
        m_audio.playSfx(Sfx::ModalHide);
        if (!(m_dialog && m_dialog->isActive()) &&
            isCurrentFocusableWidget(m_contextMenuReturnFocus)) {
            m_suppressNextNavigateSfx = true;
            focusManager().setFocus(m_contextMenuReturnFocus);
        }
        m_contextMenuReturnFocus = nullptr;
        updateCursor();
    });

    m_progressDialog = std::make_shared<ProgressDialog>();
    m_progressDialog->setFont(&m_fontNormal);
    m_progressDialog->setSmallFont(&m_fontSmall);
    m_progressDialog->setTheme(&m_theme);

    m_lockAuthStore.load(switchu::lockauth::modeFromInt(m_config.lockAuthMode));
    if (m_lockAuthStore.failsafeCleared()) {
        m_config.lockAuthMode = 0;
        m_config.save();
        m_lockAuthStore.acknowledgeFailsafe();
        DebugLog::log("[lockauth] failsafe cleared Sign-in in settings");
    } else if (m_lockAuthStore.isEnabled()) {
        m_config.lockAuthMode = static_cast<int>(m_lockAuthStore.mode());
    } else {
        m_config.lockAuthMode = 0;
    }

    m_lockScreen = std::make_shared<LockScreen>();
    m_lockScreen->setFonts(&m_fontNormal, &m_fontSmall);
    applyLockScreenClockFont();
    m_lockScreen->setTheme(&m_theme);
    m_lockScreen->setClockService(&m_clockService);
    m_lockScreen->setUse12HourClock(m_config.clockUse12Hour);
    m_lockScreen->setTransition(static_cast<LockScreen::Transition>(
        std::clamp(m_config.lockScreenTransition, 0, 3)));
    m_lockScreen->setZoomDir(m_config.lockScreenZoomDir);
    m_lockScreen->setWipeDir(m_config.lockScreenWipeDir);
    m_lockScreen->setAuthGate([this](bool resume) -> bool {
        if (!m_lockAuthStore.isEnabled())
            return true;
        m_lockAuthFlow = LockAuthFlow::Unlock;
        m_lockAuthResumeIntent = resume;
        DebugLog::log("[lockauth] unlock gate mode=%u resume=%d",
                      static_cast<unsigned>(m_lockAuthStore.mode()),
                      resume ? 1 : 0);
        if (!beginLockAuthOverlayOrPassword(m_lockAuthStore.mode(), resume))
            return true; // no UI available — allow unlock rather than soft-brick
        return false;
    });
    m_lockScreen->setBackdropDrawer([this](nxui::Renderer& ren, float dy, float opacity, float scale) {
        if (m_background)
            m_background->renderShifted(ren, dy, opacity, scale);
    });
    m_lockScreen->setOnUnlocking([this]() {
        // HOME chrome returns under the Lock plane (Dissolve/Zoom fade; Curtain/Wipe cover).
        if (m_bgLayer) m_bgLayer->setVisible(true);
        if (m_contentLayer) m_contentLayer->setVisible(true);
        setAppLayoutMode(m_config.appLayoutMode);
        syncLayoutFlipState();
        // Park the blue ring on the destination tile immediately (teleport).
        // Otherwise Translate mode morphs from the full-screen Lock focusRect.
        beginForcedCursorTeleport();
        m_leaveCaptureLockCursor = true;
        if (m_cursor)
            m_cursor->setVisible(false);
        restoreFocusAfterLock();
        snapCursorToFocus();
    });
    m_lockScreen->setOnEnterSettled([this]() {
        // Enter finished — tuck HOME chrome away; live wallpaper stays on bgLayer.
        if (m_contentLayer)
            m_contentLayer->setVisible(false);
        if (m_cursor)
            m_cursor->setVisible(false);
    });
    // Parental (PlayGuard): Unlock → HOME is always allowed (browse only).
    // Resume / launch still require the stock PIN via pctlauth.
    m_lockScreen->setOnUnlocked([this]() {
        if (m_parentalLockActive) {
            DebugLog::log("[pctl] Unlock → HOME (play still gated until PIN on resume/launch)");
#ifdef SWITCHU_MENU
            switchu::menu::smi_cmd::parentalDismissLock();
#endif
        }
        m_parentalLockActive = false;
        finishExitLockView(false);
    });
    m_lockScreen->setOnResume([this]() {
        if (m_parentalLockActive) {
            requestParentalUnlock(switchu::smi::ParentalAuthMode::Resume);
            return;
        }
        finishExitLockView(true);
    });

    app().renderer().setBoxWireframeEnabled(m_showWireframe);

    wireFocusCallback();
    m_grid->onPageSwitched([this]() {
        // Single-row has no grid pages. Remapping with page * iconsPerPage
        // collapses the carried slot toward the front of the row.
        if (m_editMode && m_editTargetIndex >= 0
            && m_appLayoutMode != AppLayoutMode::DynamicLine) {
            const int perPage = std::max(1, m_grid->iconsPerPage());
            const int local = m_editTargetIndex % perPage;
            m_editTargetIndex = m_grid->currentPage() * perPage + local;
            if (m_editTargetIndex >= m_model.count())
                m_editTargetIndex = std::max(0, m_model.count() - 1);
            if (m_editGhostIcon)
                m_editGhostTargetRect = m_grid->gridSpanRect(
                    m_editTargetIndex,
                    m_editGhostIcon->gridSpanColumns(),
                    m_editGhostIcon->gridSpanRows());
        }
        // Stream icon textures for the new page / focused single-row tile.
        int page = 0, pageSize = 1;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        } else {
            page = m_grid->currentPage();
            pageSize = std::max(1, m_grid->iconsPerPage());
        }
        m_iconStreamer.setRetainedPage(
            m_grid->isTransitioning() ? m_grid->slideSourcePage() : -1);
        if (m_appLayoutMode != AppLayoutMode::DynamicLine)
            m_iconStreamer.startBurst(0.5f);
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
        syncWidgetPageAssets();
        auto* target = m_grid->focusManager().current();
        if (target)
            focusManager().setFocus(target);
        updateCursor();
    });

    // Prefer the leave-frame session from the last title launch/resume so the
    // live UI matches the splash. System applets do not rewrite that cache.
    // LockScreen wake must not restore HOME leave session under the Lock cover.
    bool restoredLeaveSession = false;
#ifdef SWITCHU_MENU
    if (m_leaveSession.valid && !m_startLocked) {
        restoreLeaveSession();
        restoredLeaveSession = true;
    } else if (m_launcher.suspendedTitleId() != 0) {
        int initialPage = 0;
        int suspendedIndex = findTitleIndex(m_launcher.suspendedTitleId());
        if (suspendedIndex >= 0 && m_grid->iconsPerPage() > 0)
            initialPage = suspendedIndex / m_grid->iconsPerPage();
        if (initialPage > 0)
            m_grid->setPage(initialPage);
    }
#endif

    // After focus/page restore: poster frames + budgeted folder peeks (±4).
    if (m_grid) {
        const auto posterSyncStarted = std::chrono::steady_clock::now();
        syncSingleRowPosterPresentation(false);
        // Under splash, keep full streamer radius so neighbours warm while
        // covered; soft-land arms at handoff. No-splash return arms here.
        if (m_fastReturnRequested && !leaveSplashActive()) {
            paceShelfAfterOverlayClose();
        }
        // Fast-return without a leave-splash hold still needs the fill armed.
        if (m_armFolderCoverFillAfterSplash && !leaveSplashActive()) {
            m_armFolderCoverFillAfterSplash = false;
            m_pendingFolderCoverFill = false;
            m_folderCoverFillDelayFrames = 12;
            m_pendingFolderCoverNext = 0;
            m_pendingFolderCoverSkipRadius = -1;
            m_streamerIdleSec = 0.f;
            m_frameTapStatus.probe(0.f, 0.f);
            if (frameTapArtSuppressed()) {
                clearFolderCoversForFrameTapLight();
            } else {
                warmFolderCompositesEarly();
                if (m_appLayoutMode == AppLayoutMode::Grid)
                    warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
            }
        }
        DebugLog::log("[init] single-row poster sync in %ldms focus=%d peeksOwned=%u pendingFill=%d armAfterSplash=%d",
                      static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - posterSyncStarted).count()),
                      m_grid->focusedGlobalIndex(),
                      static_cast<unsigned>(m_folderPeekCache.size()),
                      m_pendingFolderCoverFill ? 1 : 0,
                      m_armFolderCoverFillAfterSplash ? 1 : 0);
    }

    const bool fastReturn = m_fastReturnRequested;
    if (fastReturn) {
        // Application updates once before presenting its first frame. Two ticks
        // keep sidebar uploads off the pre-first-frame critical path.
        // App-exit return: a few more frames — SD is often still busy.
        m_deferredInitialAssetFrames = heavyReturnPace() ? 5 : 2;
        DebugLog::log("[init] return path: deferring initial icon/sidebar uploads "
                      "frames=%d heavyExit=%d lowMem=%d",
                      m_deferredInitialAssetFrames, m_heavyAppExitReturn ? 1 : 0,
                      m_lowMemoryHomeReturn ? 1 : 0);
        if (heavyReturnPace() && m_grid && !leaveSplashActive())
            paceShelfAfterOverlayClose();
    } else if (m_grid) {
        // Load textures for the initial visible page.
        int page = 0, pageSize = 1;
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        } else {
            page = m_grid->currentPage();
            pageSize = std::max(1, m_grid->iconsPerPage());
        }
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }

    if (fastReturn) {
        for (auto& icon : m_grid->allIcons())
            icon->forceVisible();
        // Placeholders cover progressively loaded artwork, so do not keep an
        // already usable HOME scene hidden behind the old opaque fade.
        m_returnFadeTimer = 0.f;
    } else if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        // Single-row boot: skip appear-from-zero so the outline ring and
        // centred tile are readable on first paint.
        for (auto& icon : m_grid->allIcons())
            icon->forceVisible();
    } else {
        // The first visible page can animate again: the black-screen issue was
        // caused by a blocking GPU icon-upload wait, not by the appear tween.
        m_grid->startAppearAnimation();
    }
    if (m_tutorialStartupFade) {
        m_tutorialStartupFadeTimer = kTutorialStartupFadeDur;
        const std::uint64_t freq = armGetSystemTickFreq();
        m_tutorialStartupFadeDeadlineTick =
            armGetSystemTick() + static_cast<std::uint64_t>(
                kTutorialStartupFadeDur * static_cast<float>(freq));
    } else {
        m_tutorialStartupFadeDeadlineTick = 0;
    }

    SidebarManager::Actions sidebarActions;
#ifdef SWITCHU_MENU
    sidebarActions.onAlbum = [this]() {
        handleAlbumAction();
    };
    sidebarActions.onMiiEditor = [this]() {
        scheduleLeaveCapture([this]() { m_launcher.launchMiiEditor(); });
    };
    // Sidebar Controllers = Change Grip/Order (stock shortcut). Wired Comm stays
    // under Settings → Controllers (#215).
    sidebarActions.onControllers = [this]() {
        scheduleLeaveCapture([this]() { m_launcher.launchControllerPairing(); });
    };
#else
    sidebarActions.onAlbum       = [this]() { m_audio.playSfx(Sfx::Activate); };
    sidebarActions.onMiiEditor   = [this]() { m_audio.playSfx(Sfx::Activate); };
    sidebarActions.onControllers = [this]() { m_audio.playSfx(Sfx::Activate); };
#endif
    sidebarActions.onSettings = [this]() {
        m_audio.playSfx(Sfx::ModalShow);
        if (m_settings) {
            m_navigator.navigate(switchu::navigation::Route::Settings);
            if (m_themeShop && m_themeShop->isActive())
                m_themeShop->hide();
            m_settings->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
            m_settings->rebuildCurrentTab();
            m_settings->setPreferredTabIndex(
                m_config.rememberMenuPosition ? m_config.rememberedSettingsTab : -1);
            m_settings->show();
            focusManager().setFocus(m_settings.get());
        }
    };
    sidebarActions.onSleep = [this]() {
        if (!m_dialog) return;
        auto& i18n = nxui::I18n::instance();
        m_audio.playSfx(Sfx::ModalShow);
        m_dialogReturnFocus = focusManager().current();
        std::vector<OverlayDialog::ButtonDef> buttons;
        if (m_config.lockScreenEnabled) {
            buttons.push_back({i18n.tr("power.lock", "Lock"), [this]() {
                m_audio.playSfx(Sfx::ConfirmPositive);
                enterLockView(false);
            }, true, 0xE897}); // lock
        }
        buttons.push_back({i18n.tr("power.sleep", "Sleep"), [this]() {
#ifdef SWITCHU_MENU
            m_audio.playSfx(Sfx::ConfirmPositive);
            m_launcher.enterSleep();
#else
            m_audio.playSfx(Sfx::ConfirmPositive);
            app().requestExit();
#endif
        }, true, 0xE3A8}); // brightness_3
        buttons.push_back({i18n.tr("power.reboot", "Reset"), [this]() {
#ifdef SWITCHU_MENU
            m_audio.playSfx(Sfx::ConfirmPositive);
            m_launcher.reboot();
#else
            m_audio.playSfx(Sfx::ConfirmPositive);
            app().requestExit();
#endif
        }, true, 0xF053}); // restart_alt
        buttons.push_back({i18n.tr("power.off", "Off"), [this]() {
#ifdef SWITCHU_MENU
            m_audio.playSfx(Sfx::ConfirmPositive);
            m_launcher.shutdown();
#else
            m_audio.playSfx(Sfx::ConfirmPositive);
            app().requestExit();
#endif
        }, true, 0xE8AC}); // power_settings_new
        m_dialog->show(
            i18n.tr("power.title", "Power"),
            i18n.tr("power.choose_action", "Choose a power action."),
            std::move(buttons),
            0,
            {}
        );
        focusManager().setFocus(m_dialog.get());
    };
    sidebarActions.onMiiverse = [this]() {
        m_audio.playSfx(Sfx::ModalShow);
        if (!m_themeShop) return;
        // Theme Shop is memory-heavy: while FT is capturing, drop browse
        // caches first so the Applet pool stays above FT's tight stop margin
        // (avoids donor teardown freezes mid-stream).
        if (m_frameTapStatus.viewerConnected())
            reclaimForFrameTapLaunch("theme-shop");
        m_navigator.navigate(switchu::navigation::Route::ThemeShop);
        if (m_settings && m_settings->isActive())
            m_settings->hide();
        {
            PerfProbe probeOpen("themeshop.open (refresh+show)", 15);
            refreshThemeShopState(true, /*forceEntries=*/false);
            m_themeShop->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
            m_themeShop->setPreferredTabIndex(
                m_config.rememberMenuPosition ? m_config.rememberedThemeShopTab : -1);
            PerfProbe probeShow("themeshop.open show()", 8);
            m_themeShop->show();
            // Thumbs skip GPU decode while inactive (boot hitch). Load now that
            // the shop is open, then rebuild so Customize rows pick up pointers
            // (refreshThemeShopState above rebuilt the tab before show).
            refreshCustomizeThemeShopState();
            m_themeShop->rebuildCurrentTab();
        }
        focusManager().setFocus(m_themeShop.get());
    };
    sidebarActions.onTitle = [this](std::uint64_t titleId) {
        activateRailTitle(titleId);
    };

    m_sidebar.setState(m_sideRail);
    m_sidebar.build(app().gpu(), app().renderer(), SD_ASSETS, sidebarActions);
    // Left/right boxes are created just below; Plus wiring runs again in
    // remountSidebarButtons once children are attached. Wire early too so a
    // focus before remount still gets Properties.
#ifdef SWITCHU_MENU
    {
        auto wirePlus = [this](const std::shared_ptr<AppletButton>& btn) {
            if (!btn) return;
            btn->removeAction(static_cast<uint64_t>(nxui::Button::Plus));
            btn->addAction(static_cast<uint64_t>(nxui::Button::Plus), [this]() {
                if (handleAccessibilityToggleCombo())
                    return;
                armHomeChordShortcut(HomeChordShortcut::Properties);
            });
        };
        for (auto& btn : m_sidebar.leftButtons())
            wirePlus(btn);
        for (auto& btn : m_sidebar.rightButtons())
            wirePlus(btn);
    }
#endif
    configureDynamicLineNavigation();
    if (!fastReturn)
        reloadSidebarIcons();
    // Apply the saved per-pack tint / contrast follow to the freshly built
    // sidebar so a boot never shows chrome-tinted icons unless asked for.
    syncColourIconContrast();
    // Fast return syncs these faces in the deferred sidebar pass.
    if (!fastReturn)
        syncSideRailTitleIcons();

    wireGlobalActions();
    applyTheme();

    auto& root = rootBox();
    root.clearChildren();

    m_bgLayer = std::make_shared<nxui::Box>();
    m_bgLayer->setRect(m_homeLayout.contentCanvas());
    m_bgLayer->setTag("bgLayer");
    m_bgLayer->setWireframeEnabled(false);
    m_bgLayer->addChild(m_background);
    m_steamGridDbBackdrop = std::make_shared<SteamGridDbBackdrop>(
        app().gpu(), app().renderer(), &m_threadPool);
    m_steamGridDbBackdrop->setEnabled(m_config.steamGridDbEnabled);
    m_steamGridDbBackdrop->setLayoutMode(m_appLayoutMode);
    applySteamGridDbHeroPresentation();
    syncSteamGridDbLogoArea();

    m_contentLayer = std::make_shared<nxui::Box>();
    m_contentLayer->setRect(m_homeLayout.contentCanvas());
    m_contentLayer->setTag("contentLayer");
    m_contentLayer->setWireframeEnabled(false);

    m_folderBackdrop = std::make_shared<FolderBackdrop>();
    m_folderBackdrop->setRect(m_homeLayout.contentCanvas());
    m_folderBackdrop->setVisible(false);

    m_folderHeader = std::make_shared<nxui::GlassPanel>();
    m_folderHeader->setRect({410.f, 78.f, 460.f, 58.f});
    m_folderHeader->setCornerRadius(22.f);
    m_folderHeader->setLiquidGlassEnabled(false);
    m_folderHeader->setForceLiquidGlass(false);
    m_folderHeader->setLiquidGlassShaderEnabled(false);
    m_folderHeader->setBlurEnabled(false);
    m_folderHeader->setPanelOpacity(1.f);
    m_folderHeader->setBackingEnabled(true);
    m_folderHeader->setVisible(false);
    m_folderHeaderLabel = std::make_shared<nxui::Label>("");
    // nxui child rectangles are screen-space; using {18, 6} placed this
    // label outside its bubble in the upper-left corner.
    m_folderHeaderLabel->setRect({428.f, 84.f, 424.f, 46.f});
    m_folderHeaderLabel->setFont(&m_fontNormal);
    m_folderHeaderLabel->setScale(0.66f);
    m_folderHeaderLabel->setMultiline(true);
    m_folderHeaderLabel->setLineSpacing(1.0f);
    m_folderHeaderLabel->setHAlign(nxui::Label::HAlign::Center);
    m_folderHeaderLabel->setVAlign(nxui::Label::VAlign::Center);
    m_folderHeader->addChild(m_folderHeaderLabel);

    m_topHud = std::make_shared<nxui::Box>(nxui::Axis::ROW);
    m_topHud->setRect(m_homeLayout.topHud());
    m_topHud->setTag("topHud");
    m_topHud->setWireframeEnabled(false);
    m_topHud->setJustifyContent(nxui::JustifyContent::SPACE_BETWEEN);
    m_topHud->setAlignItems(nxui::AlignItems::FLEX_START);
    m_topHud->addChild(m_profileLock);
    m_topHud->addChild(m_clock);
    m_topHud->addChild(m_battery);
    m_topHud->layout();
    placeLayoutFlipButton();
    // Flip/battery are visible only after HUD layout — rewire the full strip.
    configureDynamicLineNavigation();

    m_leftSidebar = std::make_shared<nxui::Box>(nxui::Axis::COLUMN);
    m_leftSidebar->setTag("leftSidebar");
    m_leftSidebar->setWireframeEnabled(false);
    for (auto& btn : m_sidebar.leftButtons())
        m_leftSidebar->addChild(btn);

    m_rightSidebar = std::make_shared<nxui::Box>(nxui::Axis::COLUMN);
    m_rightSidebar->setTag("rightSidebar");
    m_rightSidebar->setWireframeEnabled(false);
    for (auto& btn : m_sidebar.rightButtons())
        m_rightSidebar->addChild(btn);

    m_contentLayer->addChild(m_folderBackdrop);
    // Keep live SteamGridDB artwork above the folder's frozen transition
    // snapshot, while still placing it behind every interactive HOME widget.
    m_contentLayer->addChild(m_steamGridDbBackdrop);
    m_contentLayer->addChild(m_folderZoom);
    m_contentLayer->addChild(m_grid);
    m_contentLayer->addChild(m_folderHeader);
    m_contentLayer->addChild(m_leftSidebar);
    m_contentLayer->addChild(m_rightSidebar);
    applySideRailVisibility();
    m_contentLayer->addChild(m_topHud);
    // Sibling of topHud (not nested) so clock layout stays unchanged and the
    // flip control remains independently focusable / tappable.
    if (m_layoutFlip)
        m_contentLayer->addChild(m_layoutFlip);
    if (m_orientationBtn)
        m_contentLayer->addChild(m_orientationBtn);
    m_contentLayer->addChild(m_titlePill);
    m_contentLayer->addChild(m_pageIndicator);

    m_overlayLayer = std::make_shared<nxui::Box>();
    m_overlayLayer->setRect({0, 0, 1280, 720});
    m_overlayLayer->setTag("overlayLayer");
    m_overlayLayer->setWireframeEnabled(false);
    m_overlayLayer->addChild(m_cursor);
    m_overlayLayer->addChild(m_userSelect);

    createSettings();
    createThemeShop();
    createGameOptions();
    m_steamGridDbPicker = std::make_shared<SteamGridDbPickerScreen>(
        app().gpu(), app().renderer(), m_threadPool);
    m_steamGridDbPicker->setFont(&m_fontNormal);
    m_steamGridDbPicker->setSmallFont(&m_fontSmall);
    m_steamGridDbPicker->setTheme(&m_theme);
    m_steamGridDbPicker->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_steamGridDbPicker->onClosed([this]() {
        m_customizePendingSlot = -1;
        if (m_giftWrapPickPending) {
            m_giftWrapPickPending = false;
            m_steamGridDbPicker->setSteamGridDbAvailable(
                !m_config.steamGridDbApiKey.empty());
        }
        if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
        else if (m_gameOptions && m_gameOptions->isActive())
            focusManager().setFocus(m_gameOptions.get());
        else if (m_folderOptions && m_folderOptions->isActive())
            focusManager().setFocus(m_folderOptions.get());
        else if (m_settings && m_settings->isActive())
            focusManager().setFocus(m_settings.get());
        // Even under an options overlay, arm shelf pace so closing back to
        // HOME does not inherit a cold preload window.
        paceShelfAfterOverlayClose();
    });
    m_heroCustomize = std::make_shared<HeroCustomizeScreen>(
        app().gpu(), app().renderer());
    m_heroCustomize->setFont(&m_fontNormal);
    m_heroCustomize->setSmallFont(&m_fontSmall);
    m_heroCustomize->setTheme(&m_theme);
    m_heroCustomize->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_heroCustomize->onClosed([this]() {
        if (m_themeShop && m_themeShop->isActive() && m_customizePendingSlot >= 0) {
            m_customizePendingSlot = -1;
            focusManager().setFocus(m_themeShop.get());
        } else if (m_gameOptions && m_gameOptions->isActive())
            focusManager().setFocus(m_gameOptions.get());
        else if (m_folderOptions && m_folderOptions->isActive())
            focusManager().setFocus(m_folderOptions.get());
        else if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
    });
    m_heroCustomize->onSaved([this](std::uint64_t titleId, bool posterPresentation) {
        onArtworkCropSaved(titleId, posterPresentation);
    });
    if (m_overlayLayer)
        m_overlayLayer->addChild(m_heroCustomize);
    m_paletteCustomize = std::make_shared<PaletteCustomizeScreen>();
    m_paletteCustomize->setFont(&m_fontNormal);
    m_paletteCustomize->setSmallFont(&m_fontSmall);
    m_paletteCustomize->setTheme(&m_theme);
    m_paletteCustomize->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_paletteCustomize->onClosed([this]() {
        if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
    });
    if (m_overlayLayer)
        m_overlayLayer->addChild(m_paletteCustomize);
    m_steamGridDbPicker->onSearch([this]() { editSteamGridDbPickerQuery(); });
    m_steamGridDbPicker->onReload([this](SteamGridDbManager::ArtworkKind kind) {
        startSteamGridDbBrowse(kind);
    });
    m_steamGridDbPicker->onApplyLocal([this](const std::string& path) {
        if (m_giftWrapPickPending) {
            applyGiftWrapImage(path);
            return;
        }
        if (m_customizePendingSlot >= 0) {
            const auto slot = static_cast<themeshop::customize::WallpaperSlot>(
                m_customizePendingSlot);
            const bool ok = themeshop::customize::importImage(slot, path);
            m_customizePendingSlot = -1;
            if (m_steamGridDbPicker)
                m_steamGridDbPicker->setSteamGridDbAvailable(
                    !m_config.steamGridDbApiKey.empty());
            if (ok) {
                if (!m_config.customizeBackgroundOverride) {
                    m_config.customizeBackgroundOverride = true;
                    m_config.save();
                    if (m_themeShop)
                        m_themeShop->setCustomizeBackgroundOverrideState(true);
                }
                invalidateCustomizeWallpaperThumbs();
                m_forceThemeResourceReload = true;
                rebuildThemeFromColors();
                syncLockCustomizeWallpaper();
                refreshCustomizeThemeShopState();
                if (m_themeShop)
                    m_themeShop->rebuildCurrentTab();
                if (m_steamGridDbPicker && m_steamGridDbPicker->isActive())
                    m_steamGridDbPicker->hide();
                if (m_themeShop && m_themeShop->isActive())
                    focusManager().setFocus(m_themeShop.get());
            } else if (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) {
                DebugLog::log("[customize] local wallpaper import failed path=%s",
                              path.c_str());
                m_steamGridDbPicker->setMessage(
                    "Couldn't import wallpaper", false);
                focusManager().setFocus(m_steamGridDbPicker.get());
            }
            return;
        }
        applyLocalArtwork(path);
    });
    m_steamGridDbPicker->onApply(
        [this](const SteamGridDbManager::BrowseResult& browse,
               const SteamGridDbManager::Candidate& candidate) {
            applySteamGridDbCandidate(browse, candidate);
        });
    m_steamGridDbPicker->onPickGame(
        [this](const SteamGridDbManager::BrowseResult& browse,
               const SteamGridDbManager::GameMatch& match) {
            if (browse.titleId == 0 || match.id <= 0) return;
            if (m_steamGridDbApplyFuture.valid() || m_steamGridDb.running())
                return;
            if (m_overlayLayer && m_steamGridDbPicker) {
                m_overlayLayer->removeChild(m_steamGridDbPicker.get());
                m_overlayLayer->addChild(m_steamGridDbPicker);
            }
            // Prefer the picker's durable search string over a possibly-empty
            // browse.query after list/artwork transitions.
            const std::string query = !m_steamGridDbPicker->query().empty()
                ? m_steamGridDbPicker->query()
                : (!browse.query.empty() ? browse.query : browse.title);
            m_steamGridDbPicker->showLoading(
                browse.titleId, browse.title, query, browse.kind, true,
                SteamGridDbPickerScreen::Source::SteamGridDb,
                m_steamGridDbPicker->slotCols(), m_steamGridDbPicker->slotRows());
            m_steamGridDbPicker->setMessage("Loading artwork for " + match.name + "...",
                                            true);
            focusManager().setFocus(m_steamGridDbPicker.get());
            ++m_steamGridDbBrowseGeneration;
            m_steamGridDbBrowseFutureGeneration = m_steamGridDbBrowseGeneration;
            if (m_steamGridDbBrowseFuture.valid())
                m_steamGridDbRetiredBrowses.push_back(std::move(m_steamGridDbBrowseFuture));
            m_steamGridDbBrowseFuture = std::async(std::launch::async,
                [apiKey = m_config.steamGridDbApiKey, browse, match, query]() {
                    return SteamGridDbManager::browseGame(
                        apiKey, browse.titleId, browse.title, query,
                        browse.kind, match.id, match.name);
                });
        });
    // Picker is added after folder/game options so it paints above them; show
    // path also re-parents it to the top of the overlay stack.
    createFolderOptions();
    m_overlayLayer->addChild(m_steamGridDbPicker);
    createControllerTest();

    m_lockAuthOverlay = std::make_shared<switchu::lockauth::LockAuthOverlay>();
    m_lockAuthOverlay->setFonts(&m_fontNormal, &m_fontSmall);
    m_lockAuthOverlay->setTheme(&m_theme);
    m_lockAuthOverlay->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_lockAuthOverlay->setStore(&m_lockAuthStore);
    m_lockAuthOverlay->setOnSfx([this](bool ok) {
        m_audio.playSfx(ok ? Sfx::Activate : Sfx::ModalShow);
    });
    m_lockAuthOverlay->setOnDone([this](auto action) {
        handleLockAuthDone(action);
    });

    m_overlayLayer->addChild(m_homeLayoutMenu);
    m_overlayLayer->addChild(m_contextMenu);
    m_overlayLayer->addChild(m_dialog);
    m_overlayLayer->addChild(m_progressDialog);
    m_overlayLayer->addChild(m_lockScreen);
    m_overlayLayer->addChild(m_lockAuthOverlay);
    m_overlayLayer->addChild(m_launchAnim);

    root.addChild(m_bgLayer);
    root.addChild(m_contentLayer);
    root.addChild(m_overlayLayer);

#ifdef SWITCHU_MENU
    // Folder leave-restore must run after HUD/header/sidebars exist so
    // requestOpenFolder can capture the frosted root backdrop correctly.
    if (m_leaveRestoreFolderId != 0) {
        const std::uint32_t folderId = m_leaveRestoreFolderId;
        const std::uint64_t focusId = m_leaveRestoreFolderFocus;
        m_leaveRestoreFolderId = 0;
        m_leaveRestoreFolderFocus = 0;
        requestOpenFolder(folderId, focusId);
        DebugLog::log("[leave] folder restore capture armed id=%u", folderId);
    }

    const bool railReturn = m_leaveRestoreRailTitleId != 0
        && focusSideRailTitle(m_leaveRestoreRailTitleId);
    m_leaveRestoreRailTitleId = 0;

    // Prefer suspended → leave-restored title → last opened → first tile.
    // Always re-pin after the HUD/nav wire so chrome strip setup cannot leave
    // D-pad on a spatial orphan. A rail launch already landed on its pin.
    if (!railReturn) {
        std::uint64_t pin = 0;
#ifdef SWITCHU_MENU
        pin = m_launcher.suspendedTitleId();
#endif
        if (pin == 0 && restoredLeaveSession && m_grid) {
            if (auto* cur = m_grid->focusManager().current();
                cur && cur->tag() == "glossy_icon")
                pin = static_cast<GlossyIcon*>(cur)->titleId();
        }
        ensureHomeTitleFocus(pin);
    }
#else
    ensureHomeTitleFocus(0);
#endif
    if (m_appLayoutMode == AppLayoutMode::DynamicLine && m_grid) {
        for (auto& icon : m_grid->allIcons()) {
            if (icon)
                icon->forceVisible();
        }
    }
    applyHomeOrientationState(false);
    updateCursor();
    {
        std::uint64_t focusedTid = 0;
        if (auto* cur = focusManager().current();
            cur && cur->tag() == "glossy_icon")
            focusedTid = static_cast<GlossyIcon*>(cur)->titleId();
        DebugLog::log("[focus] boot focus ready layout=%d cur=%s gridIdx=%d tid=%016lX",
                      static_cast<int>(m_appLayoutMode),
                      focusManager().current()
                          ? focusManager().current()->tag().c_str() : "<none>",
                      m_grid ? m_grid->focusedGlobalIndex() : -1,
                      static_cast<unsigned long>(focusedTid));
    }
    showFocusedSteamGridDbArtwork();
    m_themeRenderDebugFrames = 12;

    if (m_layoutDirty)
        saveMenuLayout();
}

std::string WiiUMenuApp::resolveSoundPresetId(const std::string& preset) const {
    std::string effectivePreset = preset;
    if (!isPackageSoundPreset(effectivePreset) && effectivePreset != kBuiltInSoundPreset) {
        DebugLog::log("[audio] preset '%s' blocked, using '%s' instead",
                      effectivePreset.c_str(),
                      kBuiltInSoundPreset);
        return kBuiltInSoundPreset;
    }

    if (!isPackageSoundPreset(effectivePreset))
        return effectivePreset;

    if (!resolveThemeSoundBase(installedThemePathFromPackagePreset(effectivePreset)).empty()) {
        DebugLog::log("[audio] package preset '%s' resolved from install directory", effectivePreset.c_str());
        return effectivePreset;
    }

    for (const auto& themePreset : m_allPresets) {
        if (themePreset.source != ThemePresetSource::InstalledPackage || themePreset.installPath.empty())
            continue;
        if (themePreset.id != effectivePreset && themePreset.soundPreset != effectivePreset)
            continue;
        return effectivePreset;
    }

    DebugLog::log("[audio] package preset '%s' unavailable, using '%s' instead",
                  effectivePreset.c_str(),
                  kBuiltInSoundPreset);
    return kBuiltInSoundPreset;
}

void WiiUMenuApp::loadSoundPreset(const std::string& preset) {
    std::string effectivePreset = preset;
    const bool useBuiltInBase = (effectivePreset == kBuiltInSoundPreset);
    const std::string builtInBase = std::string(SD_ASSETS) + "/sounds/" + kBuiltInSoundPreset;

    std::string base;
    if (!useBuiltInBase) {
        base = resolveThemeSoundBase(installedThemePathFromPackagePreset(effectivePreset));

        for (const auto& themePreset : m_allPresets) {
            if (!base.empty())
                break;
            if (themePreset.source != ThemePresetSource::InstalledPackage || themePreset.installPath.empty())
                continue;
            if (themePreset.id != effectivePreset && themePreset.soundPreset != effectivePreset)
                continue;

            base = resolveThemeSoundBase(themePreset.installPath);
            break;
        }
    }

    if (base.empty()) {
        if (isPackageSoundPreset(effectivePreset)) {
            base = installedThemePathFromPackagePreset(effectivePreset);
        } else {
            base = std::string(SD_ASSETS) + "/sounds/" + effectivePreset;
        }
    }
    DebugLog::log("[audio] Loading preset '%s' from %s", effectivePreset.c_str(), base.c_str());

    const bool hasCustomSfx = directoryExists(base + "/sfx");
    const bool hasCustomMusic = directoryExists(base + "/music");
    const std::string musicBase = hasCustomMusic ? base : builtInBase;
    const std::string preferredSfxBase = (!useBuiltInBase && hasCustomSfx) ? base : std::string();
    auto sfxPath = [&](const char* relativePath) {
        return resolveAudioOverridePath(preferredSfxBase, builtInBase, relativePath);
    };

    if (!useBuiltInBase && !hasCustomSfx) {
        DebugLog::log("[audio] preset '%s' has no custom SFX directory, using '%s' SFX fallback",
                      effectivePreset.c_str(),
                      kBuiltInSoundPreset);
    }
    if (!useBuiltInBase && !hasCustomMusic) {
        DebugLog::log("[audio] preset '%s' has no custom music, using '%s' music fallback",
                      effectivePreset.c_str(),
                      kBuiltInSoundPreset);
    }

    m_audio.loadSfx(Sfx::Navigate,        sfxPath("sfx/navigation.wav"));
    m_audio.loadSfx(Sfx::Activate,        sfxPath("sfx/activation.wav"));
    m_audio.loadSfx(Sfx::PageChange,      sfxPath("sfx/tab_transition.wav"));
    m_audio.loadSfx(Sfx::ModalShow,       sfxPath("sfx/show_modal.wav"));
    m_audio.loadSfx(Sfx::ModalHide,       sfxPath("sfx/hide_modal.wav"));
    m_audio.loadSfx(Sfx::LaunchGame,      sfxPath("sfx/launch_game.wav"));
    m_audio.loadSfx(Sfx::ThemeToggle,     sfxPath("sfx/toggle_on.wav"));
    m_audio.loadSfx(Sfx::ToggleOff,       sfxPath("sfx/toggle_off.wav"));
    m_audio.loadSfx(Sfx::SliderUp,        sfxPath("sfx/slider_up.wav"));
    m_audio.loadSfx(Sfx::SliderDown,      sfxPath("sfx/slider_down.wav"));
    m_audio.loadSfx(Sfx::ConfirmPositive, sfxPath("sfx/confirm.wav"));
    m_audio.loadSfx(Sfx::Volume,          sfxPath("sfx/volume.wav"));
    m_audio.loadSfx(Sfx::GiftUnwrap,      sfxPath("sfx/gift.wav"));

    // Seed the user drop folder so it shows up on the SD even before anyone
    // copies tracks in. Preset music under sounds/<preset>/music still loads.
    ensureUserMusicDirectory();

    const std::string presetMusicDir = musicBase + "/music";
    const auto presetLib = loadMusicLibraryFromDir(m_audio, presetMusicDir);
    if (presetLib.tracks == 0) {
        DebugLog::log("[audio] No music directory for preset '%s' (%s)",
                      effectivePreset.c_str(), presetMusicDir.c_str());
    } else {
        DebugLog::log("[audio] Loaded %zu preset music tracks (%zu albums) from %s",
                      presetLib.tracks, presetLib.albums, presetMusicDir.c_str());
    }

    // Always also scan the official user library. Keep sounds/wiiu/music working
    // for anyone who already dropped files there.
    const auto userLib = loadMusicLibraryFromDir(m_audio, kUserMusicDir);
    if (userLib.tracks > 0) {
        DebugLog::log("[audio] Loaded %zu user music tracks (%zu albums) from %s",
                      userLib.tracks, userLib.albums, kUserMusicDir);
    }

    if (!m_config.musicPlaylistOrder.empty())
        m_audio.applyPlaylistOrder(m_config.musicPlaylistOrder);
    m_audio.setShuffle(m_config.musicShuffle);
    m_audio.setRepeatMode(static_cast<MusicRepeatMode>(
        std::clamp(m_config.musicRepeatMode, 0, 2)));
    DebugLog::log("[audio] Music library total=%zu (preset=%zu user=%zu)",
                  presetLib.tracks + userLib.tracks,
                  presetLib.tracks,
                  userLib.tracks);
}

void WiiUMenuApp::persistMusicPlaybackState(bool updateEnabledFlag) {
    m_config.musicTrackIndex = m_audio.currentIndex();
    m_config.musicTrackKey = m_audio.currentTrackKey();
    m_config.musicPositionSeconds = m_audio.positionSeconds();
    m_config.musicShuffle = m_audio.shuffle();
    m_config.musicRepeatMode = static_cast<int>(m_audio.repeatMode());
    m_config.musicPlaylistOrder = m_audio.playlistOrderKeys();
    if (updateEnabledFlag)
        m_config.musicEnabled = m_audio.isPlaying();
}

void WiiUMenuApp::resumeMenuMusicAfterReturn() {
    m_audio.setMusicFade(1.f);
    m_musicFadeActive = false;
    // Already-playing BGM must not Mix_PlayMusic again — that restarts the
    // decoder and sounds like a skip when HOME only dismisses an overlay.
    if (m_config.musicEnabled && m_audio.trackCount() > 0 && !m_audio.isPlaying())
        m_audio.play();
}


void WiiUMenuApp::changeSoundPreset(const std::string& preset) {
    if (m_themePresetsPartial && isPackageSoundPreset(preset)
        && resolveThemeSoundBase(installedThemePathFromPackagePreset(preset)).empty())
        ensureAllThemePresets();
    const std::string effectivePreset = resolveSoundPresetId(preset);
    if (m_presetChangePending && effectivePreset == m_pendingSoundPreset) {
        DebugLog::log("[audio] Preset change skipped; '%s' is already pending",
                      effectivePreset.c_str());
        return;
    }

    if (m_audioStarted && effectivePreset == m_loadedSoundPreset) {
        DebugLog::log("[audio] Preset change skipped; '%s' is already active",
                      effectivePreset.c_str());
        return;
    }

    m_audio.stop();
    m_audio.clearTracks();
    m_audio.clearSfx();

    m_presetChangePending = true;
    m_pendingSoundPreset = effectivePreset;
    m_audioFuture = m_threadPool.submit([this, effectivePreset]() {
        loadSoundPreset(effectivePreset);
    });
}

std::vector<std::string> WiiUMenuApp::scanAvailablePresets() {
    std::vector<std::string> presets;
    std::string soundsDir = std::string(SD_ASSETS) + "/sounds";
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(soundsDir, ec)) {
        if (ec)
            break;

        std::string name = entry.path().filename().string();
        if (name != kBuiltInSoundPreset) continue;

        std::string sub = entry.path().string();
        if (!entry.is_directory(ec)) {
            ec.clear();
            continue;
        }

        std::string sfxSub = sub + "/sfx";
        std::string musicSub = sub + "/music";
        bool hasSfx = directoryExists(sfxSub);
        bool hasMusic = directoryExists(musicSub);
        if (hasSfx || hasMusic)
            presets.push_back(name);
    }
    std::sort(presets.begin(), presets.end());
    return presets;
}

#ifdef SWITCHU_MENU
void WiiUMenuApp::refreshAppList() {
    DebugLog::log("[refresh] starting async app list fetch");

    if (m_editMode)
        exitEditMode();

    if (m_asyncRefreshPending) {
        DebugLog::log("[refresh] already in progress, queueing another pass");
        m_refreshQueued = true;
        return;
    }

    if (m_launchAnim && m_launchAnim->isPlaying()) m_launchAnim->stop();
    if (m_userSelect && m_userSelect->isActive()) m_userSelect->hide();

    m_refreshPrevPage = m_grid ? m_grid->currentPage() : 0;
    m_refreshPrevFocusTitleId = 0;
    if (m_grid) {
        // finalizeRefresh() rebuilds every icon object, so the grid's focus
        // manager falls back to the first slot. Remember what was focused and
        // put it back, otherwise the cursor visibly jumps to slot 1 shortly
        // after boot while the user is already browsing.
        if (auto* focused = m_grid->focusManager().current())
            if (focused->tag() == "glossy_icon")
                m_refreshPrevFocusTitleId =
                    static_cast<GlossyIcon*>(focused)->titleId();
    }
    m_asyncRefreshPending = true;
    m_refreshQueued = false;

    m_appLoader.startAsync(m_threadPool);
}

void WiiUMenuApp::finalizeRefresh() {
    DebugLog::log("[refresh] finalizing (GPU upload)");
    m_asyncRefreshPending = false;

    const bool slotWasInserted = insertedGameCard() != nullptr;
    const std::uint64_t previousSlotArt =
        cartridgeHomeArtworkTitleId(kCartridgeSlotTitleId);

    GridModel refreshedModel;
    IconStreamer refreshedStreamer;
    if (!m_appLoader.finalize(refreshedModel, refreshedStreamer)) {
        DebugLog::log("[refresh] failed; preserving the current grid");
        m_refreshCooldownFrames = 20;
        return;
    }
    DebugLog::log("[refresh] found %d apps", refreshedModel.count());

    if (gridModelsRefreshEquivalent(m_model, refreshedModel)) {
        DebugLog::log("[refresh] unchanged, keeping existing grid");
        const std::uint64_t nextSlotArt =
            cartridgeHomeArtworkTitleId(kCartridgeSlotTitleId);
        if (unifiedCartridgeEnabled() && m_cartridgeHomeArtKnown
            && nextSlotArt != previousSlotArt) {
            invalidateCartridgeRailFace();
            m_cartridgeSwapPending = captureCartridgeSlotSwap(
                previousSlotArt, !slotWasInserted && insertedGameCard());
            if (!m_cartridgeSwapPending)
                m_audio.playSfx(Sfx::Activate);
        }
        rememberCartridgeHomeArt();
        m_refreshCooldownFrames = 20;
        // Rail-only installs never change the HOME model, so gift faces still
        // need a sync even when the grid is kept.
        refreshSideRailAfterCatalog();
        beginCartridgeSlotSwap();
        if (m_layoutDirty)
            saveMenuLayout();
        return;
    }

    // Detect a newly inserted gamecard (e.g. cart hot-swapped while on HOME)
    // so we can auto-focus its tile without altering the user's layout (#252).
    std::uint64_t newlyInsertedGameCard = 0;
    for (const auto& entry : refreshedModel.entries()) {
        if (!entry.isGameCardInserted())
            continue;
        bool wasInserted = false;
        for (const auto& prev : m_model.entries()) {
            if (prev.titleId == entry.titleId) {
                wasInserted = prev.isGameCardInserted();
                break;
            }
        }
        if (!wasInserted) {
            newlyInsertedGameCard = cartridgeFocusTitleId(entry.titleId);
            break;
        }
    }

    // Keep already-uploaded textures mapped by title. Destroying and
    // rebuilding the complete streamer here forced a GPU idle and made every
    // icon reappear progressively after even a one-title catalogue change.
    // The refreshed compressed bytes were fetched on the worker already; move
    // those in as well so newly added titles do not need a second SD read.
    m_iconStreamer.reconcileCatalog(std::move(refreshedStreamer));

    const std::uint64_t nextSlotArt =
        cartridgeHomeArtworkTitleId(kCartridgeSlotTitleId);
    if (unifiedCartridgeEnabled() && m_cartridgeHomeArtKnown
        && nextSlotArt != previousSlotArt) {
        invalidateCartridgeRailFace();
        m_cartridgeSwapPending = captureCartridgeSlotSwap(
            previousSlotArt, !slotWasInserted && insertedGameCard());
        if (!m_cartridgeSwapPending) {
            m_audio.playSfx(Sfx::Activate);
        }
    }

    // Drop focus pointers into icons that applyDisplayModel is about to replace.
    for (const auto& icon : m_grid->allIcons()) {
        focusManager().invalidateWidget(icon.get());
        m_grid->focusManager().invalidateWidget(icon.get());
    }
    m_editBoundIcon = nullptr;
    m_editSourceIcon = nullptr;

    std::uint64_t focusId = m_refreshPrevFocusTitleId;
    m_refreshPrevFocusTitleId = 0;
    if (newlyInsertedGameCard != 0 && m_openFolderId == 0) {
        focusId = newlyInsertedGameCard;
        DebugLog::log("[refresh] auto-focusing newly inserted gamecard 0x%016lX",
                      static_cast<unsigned long>(newlyInsertedGameCard));
    }
    if (m_openFolderId != 0) {
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), focusId, false,
                          {}, true);
        m_refreshCooldownFrames = 20;
        refreshSideRailAfterCatalog();
        beginCartridgeSlotSwap();
        if (m_layoutDirty) saveMenuLayout();
        DebugLog::log("[refresh] folder view restored folder=%u", m_openFolderId);
        return;
    }

    // Layout-aware rebuild (compacts empty pads in single-row).
    applyDisplayModel(buildRootFolderModel(), focusId, false, {}, true);
    if (newlyInsertedGameCard != 0)
        maybeFetchCartridgeArtwork();
    if (newlyInsertedGameCard == 0 && m_appLayoutMode == AppLayoutMode::Grid && m_refreshPrevPage > 0)
        m_grid->setPage(m_refreshPrevPage);

    int page = 0, pageSize = 1;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        page = std::max(0, m_grid->focusedGlobalIndex());
        pageSize = 1;
    } else {
        page = m_grid->currentPage();
        pageSize = std::max(1, m_grid->iconsPerPage());
    }
    streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                 m_grid->allIcons());

    for (auto& icon : m_grid->allIcons())
        icon->forceVisible();
    // Wake refresh rebuilds the grid under Lock. Do not leave focus on a tile
    // the Lock plane is covering — Sign-in / Lock own input until unlock.
    if (m_lockAuthOverlay && m_lockAuthOverlay->isActive())
        focusManager().setFocus(m_lockAuthOverlay.get());
    else if (m_lockViewActive && m_lockScreen)
        focusManager().setFocus(m_lockScreen.get());
    else
        focusManager().setFocus(m_grid->focusManager().current());

    m_refreshCooldownFrames = 20;
    applyTheme();
    refreshSideRailAfterCatalog();
    beginCartridgeSlotSwap();
    if (m_layoutDirty)
        saveMenuLayout();
    DebugLog::log("[refresh] done, %d icons page=%d layout=%d",
                  m_model.count(), page, static_cast<int>(m_appLayoutMode));
}

#endif

void WiiUMenuApp::onUpdate(float dt) {
    if (m_homeLayoutMenuRebuild) {
        m_homeLayoutMenuRebuild = false;
        if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
            showHomeLayoutMenu();
    }
    if (m_systemAsleep) {
        // Console is asleep. Application stopped presenting frames, so the only
        // work left is reading the wake notification: the frame work in
        // onUpdateAwake() kept the console warm for the whole sleep otherwise.
        if (m_sleepHoldSec > 0.f) {
            m_sleepHoldSec -= dt;
            // Still presenting during the hold — keep Lock enter tweens moving
            // so power→sleep can show the chosen transition before frames stop.
            if (m_lockAuthOverlay && m_lockAuthOverlay->isActive())
                m_lockAuthOverlay->update(dt);
            if (m_lockScreen && m_lockScreen->isActive())
                m_lockScreen->update(dt);
            nxui::AnimationManager::instance().update(dt);
            if (m_sleepHoldSec <= 0.f) {
                m_sleepHoldSec = 0.f;
                DebugLog::log("[lock] sleep: hold done, stopping presents");
                app().setSleeping(true);
            }
            return;
        }
        pollSleepNotifications();
        return;
    }

    if (m_lockScreen)
        m_lockScreen->tickRelease(dt);

    onUpdateAwake(dt);
}

void WiiUMenuApp::enterSystemSleep() {
    if (m_systemAsleep)
        return;
    m_systemAsleep = true;
    DebugLog::log("[power] console sleeping: frames stopped, music paused");

    // Theme Shop preview workers (especially Icons HSL scrubbing) must not keep
    // decoding/uploading across sleep — overnight wake hung after swapchain
    // recreate with Icons detail still open and hundreds of in-flight primes.
    if (m_themeShop)
        m_themeShop->pausePreviewWorkForSleep();

    // Music keeps the mixer feeding the audio path for the whole sleep. The
    // wake path restores exactly what was audible before.
    m_musicWasPlayingBeforeSleep = m_audio.isPlaying();
    if (m_musicWasPlayingBeforeSleep) {
        persistMusicPlaybackState();
        m_audio.pause();
    }

    // Lock view becomes the last surface so wake retains it (native wake time
    // still varies). Daemon waits ~1.5s when lock is enabled — hold long enough
    // for the enter transition (Dissolve ~1.2s) to finish before presents stop.
    if (m_config.lockScreenEnabled) {
        enterLockView(false);
        if (m_lockViewActive) {
            if (m_lockScreen)
                m_lockScreen->refreshNow();
            m_sleepHoldSec = 1.40f;
            DebugLog::log("[lock] sleep: holding Lock view for enter transition (1.4s)");
            return;
        }
    }

    // Stop presenting. A loop that keeps submitting frames never lets the
    // console settle into its low-power sleep state.
    app().setSleeping(true);
}

void WiiUMenuApp::leaveSystemSleep() {
    if (!m_systemAsleep)
        return;
    m_systemAsleep = false;
    m_sleepHoldSec = 0.f;
    app().setSleeping(false);

    if (m_config.lockScreenEnabled)
        enterLockView(true);
    else
        sampleConsoleBatteryNow();
    DebugLog::log("[power] wake: lockView=%d", m_lockViewActive ? 1 : 0);

    // The vi layer/swapchain goes stale across sleep: PresentQueue::acquireImage
    // would block forever and freeze the menu on the last presented frame.
    // Rebuild the swapchain before presenting again. Underscan / audio / cursor
    // are deferred a few frames — overnight Icons-page wake logged swapchain OK
    // then never reached "console awake" (likely blocked in a follow-up call).
    DebugLog::log("[power] wake: recreating swapchain");
    app().gpu().recreateSwapchain();
    DebugLog::log("[power] wake: swapchain done");

    m_wakePostSwapchainFrames = 3;

    // Notifications pushed during sleep were only inspected for the wake
    // message, so re-read the catalogue and realign the screen state.
    m_refreshQueued = true;
    m_deferredRefreshFrames = std::max(m_deferredRefreshFrames, 3);
    DebugLog::log("[power] console awake: presentation resumed");
}

void WiiUMenuApp::ensureLockArtPrefetch() {
    // Low-memory HOME return: keep the 1280 lock hero off the SD while the
    // grid is still rebuilding under a short free-memory window.
    if (m_lowMemoryHomeReturn
        && (leaveSplashActive() || m_deferredInitialAssetFrames > 0
            || m_returnPreloadPaceSec > 0.f))
        return;
    const auto suspendedId = m_launcher.suspendedTitleId();
    if (suspendedId == 0) {
        if (m_lockArtPrefetch)
            m_lockArtPrefetch->cancelled.store(true);
        m_lockArtPrefetch.reset();
        return;
    }
    if (m_lockArtPrefetch && m_lockArtPrefetch->titleId == suspendedId)
        return;
    if (m_lockArtPrefetch)
        m_lockArtPrefetch->cancelled.store(true);

    auto state = std::make_shared<LockArtPrefetchState>();
    state->titleId = suspendedId;
    m_lockArtPrefetch = state;

    const bool wantHero = m_config.steamGridDbEnabled;
    const bool rail = switchu::siderail::holdsTitle(m_sideRail, suspendedId);
    const bool portrait = m_homeLayout.isPortrait();
    const int heroW = portrait ? 720 : 1280;
    const int heroH = portrait ? 1280 : 720;
    const std::string heroPath = SteamGridDbManager::heroPath(suspendedId);

    m_lockArtPrefetchFuture = m_threadPool.submit(
        [this, state, wantHero, rail, heroW, heroH, heroPath, suspendedId]() {
            if (state->cancelled.load())
                return;
            if (wantHero) {
                state->heroCompressed = steamgriddb::artwork::loadCompressed(
                    heroPath, heroW, heroH, true);
                if (!state->heroCompressed.blocks.empty()) {
                    state->heroW = heroW;
                    state->heroH = heroH;
                } else {
                    auto hero = steamgriddb::artwork::decode(heroPath, heroW, heroH, true);
                    if (!state->cancelled.load()
                        && hero.width == heroW && hero.height == heroH && !hero.rgba.empty()) {
                        state->heroCompressed = steamgriddb::artwork::compressRgba(
                            hero.rgba.data(), hero.width, hero.height);
                        if (!state->heroCompressed.blocks.empty()) {
                            steamgriddb::artwork::persistCompressed(
                                heroPath, heroW, heroH, true, 0.5f, 0.5f, 1.f,
                                state->heroCompressed);
                        }
                        state->hero = std::move(hero.rgba);
                        state->heroW = heroW;
                        state->heroH = heroH;
                    }
                }
            }
            if (!state->cancelled.load()) {
                IconStreamer::DecodedIcon decoded;
                if (rail) {
                    decoded = decodeRailTitleFace(suspendedId);
                } else {
                    auto compressed = AppListLoader::loadIconData(suspendedId, false);
                    if (!compressed.empty()) {
                        decoded = IconStreamer::decodeIconData(compressed);
                    }
                }
                if (!decoded.rgba.empty() && decoded.w > 0 && decoded.h > 0) {
                    state->icon = std::move(decoded.rgba);
                    state->iconW = decoded.w;
                    state->iconH = decoded.h;
                }
            }
            state->done.store(true, std::memory_order_release);
        });
}

void WiiUMenuApp::pollLockArtPrefetch() {
    if (!m_lockArtPrefetchFuture.valid())
        return;
    if (m_lockArtPrefetchFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try {
        m_lockArtPrefetchFuture.get();
    } catch (...) {
    }
}

void WiiUMenuApp::ensureLaunchExpandPrefetch() {
    if (m_config.launchAnimationStyle != 1 || !m_grid) {
        if (m_launchExpandPrefetch)
            m_launchExpandPrefetch->cancelled.store(true);
        m_launchExpandPrefetch.reset();
        return;
    }
    const int focus = m_grid->focusedGlobalIndex();
    if (focus < 0 || focus >= m_model.count())
        return;
    const auto& entry = m_model.at(focus);
    if (entry.titleId == 0 || entry.kind != GridEntryKind::Application)
        return;

    std::string path;
    GlossyIcon* icon = nullptr;
    if (focus < static_cast<int>(m_grid->allIcons().size()))
        icon = m_grid->allIcons()[static_cast<std::size_t>(focus)].get();
    const int cols = icon ? std::max(1, icon->gridSpanColumns()) : 1;
    const int rows = icon ? std::max(1, icon->gridSpanRows()) : 1;
    if (preferSingleRowPosters() && SteamGridDbManager::hasPoster(entry.titleId))
        path = SteamGridDbManager::posterPath(entry.titleId);
    else
        path = SteamGridDbManager::slotSourcePath(entry.titleId, cols, rows);
    if (path.empty())
        return;
    if (m_launchExpandPrefetch
        && m_launchExpandPrefetch->titleId == entry.titleId
        && m_launchExpandPrefetch->path == path)
        return;
    if (m_launchExpandPrefetch)
        m_launchExpandPrefetch->cancelled.store(true);

    auto state = std::make_shared<LaunchExpandPrefetchState>();
    state->titleId = entry.titleId;
    state->path = path;
    m_launchExpandPrefetch = state;
    m_launchExpandPrefetchFuture = m_threadPool.submit([state, path]() {
        if (state->cancelled.load())
            return;
        state->compressed = steamgriddb::artwork::loadCompressedFit(path, 720, 720);
        if (!state->compressed.blocks.empty()) {
            state->w = state->compressed.width;
            state->h = state->compressed.height;
        } else {
            auto decoded = steamgriddb::artwork::decodeFit(path, 720, 720, /*writeCache=*/false);
            if (!state->cancelled.load() && !decoded.rgba.empty()) {
                state->compressed = steamgriddb::artwork::compressRgba(
                    decoded.rgba.data(), decoded.width, decoded.height);
                if (!state->compressed.blocks.empty())
                    steamgriddb::artwork::persistCompressedFit(
                        path, 720, 720, state->compressed);
                state->rgba = std::move(decoded.rgba);
                state->w = decoded.width;
                state->h = decoded.height;
            }
        }
        state->done.store(true, std::memory_order_release);
    });
}

void WiiUMenuApp::pollLaunchExpandPrefetch() {
    if (!m_launchExpandPrefetchFuture.valid())
        return;
    if (m_launchExpandPrefetchFuture.wait_for(std::chrono::seconds(0))
        != std::future_status::ready)
        return;
    try {
        m_launchExpandPrefetchFuture.get();
    } catch (...) {
    }
}

bool WiiUMenuApp::consumeLaunchExpandPrefetch(std::uint64_t titleId,
                                              const std::string& path) {
    pollLaunchExpandPrefetch();
    if (!m_launchExpandPrefetch
        || m_launchExpandPrefetch->titleId != titleId
        || m_launchExpandPrefetch->path != path
        || !m_launchExpandPrefetch->done.load(std::memory_order_acquire)
        || m_launchExpandPrefetch->cancelled.load()
        || (m_launchExpandPrefetch->rgba.empty()
            && m_launchExpandPrefetch->compressed.blocks.empty())
        || m_launchExpandPrefetch->w <= 0
        || m_launchExpandPrefetch->h <= 0)
        return false;
    if (!m_launchExpandPrefetch->compressed.blocks.empty()) {
        return steamgriddb::artwork::uploadCompressedFace(
            m_launchExpandTex, app().gpu(), app().renderer(),
            m_launchExpandPrefetch->compressed);
    }
    return steamgriddb::artwork::uploadRgbaBc7(
        m_launchExpandTex, app().gpu(), app().renderer(),
        m_launchExpandPrefetch->rgba.data(),
        m_launchExpandPrefetch->w,
        m_launchExpandPrefetch->h,
        "launch-expand", titleId);
}

void WiiUMenuApp::enterLockView(bool instant) {
    if (!m_lockScreen)
        return;

    // Customize / picker re-add themselves as the last overlay child; dismiss
    // them before Lock so they cannot paint above the lock screen.
    if (m_heroCustomize && m_heroCustomize->isActive())
        m_heroCustomize->hide();
    if (m_paletteCustomize && m_paletteCustomize->isActive())
        m_paletteCustomize->hide();
    if (m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        m_steamGridDbPicker->hide();

    if (m_lockViewActive && m_lockScreen->isActive()) {
        m_lockScreen->rearmInput();
        m_lockScreen->refreshNow();
        sampleConsoleBatteryNow();
        if (m_contentLayer)
            m_contentLayer->setVisible(false);
        if (m_bgLayer)
            m_bgLayer->setVisible(true);
        raiseLockInputStack();
        if (m_lockAuthOverlay && m_lockAuthOverlay->isActive())
            focusManager().setFocus(m_lockAuthOverlay.get());
        else
            focusManager().setFocus(m_lockScreen.get());
        if (m_cursor)
            m_cursor->setVisible(false);
        return;
    }

    std::string suspendedGame;
    std::vector<std::uint8_t> gameHero;
    steamgriddb::artwork::CompressedImage gameHeroCompressed;
    std::vector<std::uint8_t> gameIcon;
    int heroW = 0, heroH = 0;
    int iconW = 0, iconH = 0;
    const auto suspendedId = m_launcher.suspendedTitleId();
    const bool canResume = suspendedId != 0;
    const bool portrait = m_homeLayout.isPortrait();
    const int wantHeroW = portrait ? 720 : 1280;
    const int wantHeroH = portrait ? 1280 : 720;
    if (canResume) {
        if (const AppEntry* entry = m_model.findByTitleId(suspendedId))
            suspendedGame = entry->title;
        pollLockArtPrefetch();
        const bool prefetched = m_lockArtPrefetch
            && m_lockArtPrefetch->titleId == suspendedId
            && m_lockArtPrefetch->done.load(std::memory_order_acquire)
            && !m_lockArtPrefetch->cancelled.load();
        if (prefetched) {
            gameHero = m_lockArtPrefetch->hero;
            gameHeroCompressed = m_lockArtPrefetch->heroCompressed;
            heroW = m_lockArtPrefetch->heroW;
            heroH = m_lockArtPrefetch->heroH;
            gameIcon = m_lockArtPrefetch->icon;
            iconW = m_lockArtPrefetch->iconW;
            iconH = m_lockArtPrefetch->iconH;
        }
        if (gameHero.empty() && gameHeroCompressed.blocks.empty()
            && m_config.steamGridDbEnabled) {
            const std::string heroPath = SteamGridDbManager::heroPath(suspendedId);
            gameHeroCompressed = steamgriddb::artwork::loadCompressed(
                heroPath, wantHeroW, wantHeroH, true);
            if (!gameHeroCompressed.blocks.empty()) {
                heroW = wantHeroW;
                heroH = wantHeroH;
            } else {
                auto hero = steamgriddb::artwork::decode(
                    heroPath, wantHeroW, wantHeroH, true);
                if (hero.width == wantHeroW && hero.height == wantHeroH && !hero.rgba.empty()) {
                    gameHeroCompressed = steamgriddb::artwork::compressRgba(
                        hero.rgba.data(), hero.width, hero.height);
                    if (!gameHeroCompressed.blocks.empty()) {
                        steamgriddb::artwork::persistCompressed(
                            heroPath, wantHeroW, wantHeroH, true, 0.5f, 0.5f, 1.f,
                            gameHeroCompressed);
                    }
                    gameHero = std::move(hero.rgba);
                    heroW = wantHeroW;
                    heroH = wantHeroH;
                }
            }
        } else if (gameHeroCompressed.blocks.empty() && !gameHero.empty()
                   && (heroW != wantHeroW || heroH != wantHeroH)
                   && m_config.steamGridDbEnabled) {
            auto hero = steamgriddb::artwork::decode(
                SteamGridDbManager::heroPath(suspendedId), wantHeroW, wantHeroH, true);
            if (hero.width == wantHeroW && hero.height == wantHeroH && !hero.rgba.empty()) {
                gameHero = std::move(hero.rgba);
                heroW = wantHeroW;
                heroH = wantHeroH;
            }
        }
        if (gameIcon.empty()) {
            IconStreamer::DecodedIcon decoded;
            if (switchu::siderail::holdsTitle(m_sideRail, suspendedId)) {
                decoded = decodeRailTitleFace(suspendedId);
            } else {
                auto compressed = AppListLoader::loadIconData(suspendedId, false);
                if (!compressed.empty()) {
                    decoded = IconStreamer::decodeIconData(compressed);
                }
            }
            if (!decoded.rgba.empty() && decoded.w > 0 && decoded.h > 0) {
                gameIcon = std::move(decoded.rgba);
                iconW = decoded.w;
                iconH = decoded.h;
            }
        }
    }
    if (!gameHeroCompressed.blocks.empty())
        m_lockScreen->setGameArtCompressed(std::move(gameHeroCompressed), heroW, heroH);
    else
        m_lockScreen->setGameArt(std::move(gameHero), heroW, heroH);
    m_lockScreen->setGameIcon(std::move(gameIcon), iconW, iconH);
    m_lockScreen->setSuspendedTitle(suspendedGame, canResume);

    // Fresh PSM sample — do not paint Lock from a stale HOME cache.
    sampleConsoleBatteryNow();
    m_lockScreen->setUse12HourClock(m_config.clockUse12Hour);
    m_lockScreen->setTransition(static_cast<LockScreen::Transition>(
        std::clamp(m_config.lockScreenTransition, 0, 3)));
    m_lockScreen->setZoomDir(m_config.lockScreenZoomDir);
    m_lockScreen->setWipeDir(m_config.lockScreenWipeDir);

    m_lockReturnFocus = focusManager().current();
    m_lockReturnTitleId = 0;
    if (m_lockReturnFocus && m_lockReturnFocus->tag() == "glossy_icon")
        m_lockReturnTitleId = static_cast<GlossyIcon*>(m_lockReturnFocus)->titleId();
    if (m_lockReturnTitleId == 0 && m_grid) {
        const int idx = m_grid->focusedGlobalIndex();
        const auto& icons = m_grid->allIcons();
        if (idx >= 0 && idx < static_cast<int>(icons.size()) && icons[idx])
            m_lockReturnTitleId = icons[idx]->titleId();
    }
    m_lockViewActive = true;
    if (m_bgLayer)
        m_bgLayer->setVisible(true);
    // Keep HOME under Lock during animated enter so Curtain/Wipe/Dissolve/Zoom
    // can mirror their exit (slide/clip/fade over the real view).
    if (m_contentLayer)
        m_contentLayer->setVisible(!instant && m_lockScreen->keepsHomeDuringEnter());

    m_lockScreen->show(instant);
    raiseLockInputStack();
    focusManager().setFocus(m_lockScreen.get());
    if (m_cursor)
        m_cursor->setVisible(false);
    DebugLog::log("[lock] Lock view shown hero=%d icon=%d resume=%d",
                  m_lockScreen->hasHero() ? 1 : 0, iconW > 0 ? 1 : 0, canResume ? 1 : 0);
}

void WiiUMenuApp::refreshLockClockFontEntries() {
    m_lockClockFontEntries = switchu::lockfonts::buildEntries(m_allPresets);
    if (m_themeShop)
        m_themeShop->setLockClockFontEntries(m_lockClockFontEntries);
}

void WiiUMenuApp::applyLockScreenClockFont() {
    if (!m_lockScreen)
        return;
    if (m_lockClockFontEntries.empty())
        m_lockClockFontEntries = switchu::lockfonts::buildEntries(m_allPresets);
    const std::string path = switchu::lockfonts::resolvePath(
        m_config.lockScreenClockFont,
        m_lockClockFontEntries,
        SD_ASSETS,
        m_loadedRegularFontPath.empty()
            ? std::string(SD_ASSETS) + "/fonts/DejaVuSans.ttf"
            : m_loadedRegularFontPath);
    m_lockScreen->setTimeFontSource(&app().gpu(), &app().renderer(), path);
    m_lockScreen->warmTimeFont();
}

void WiiUMenuApp::restoreFocusAfterLock() {
    if (m_lockReturnTitleId != 0 && focusTitle(m_lockReturnTitleId, true)) {
        if (auto* cur = focusManager().current();
            cur && cur->isFocusable() && isCurrentFocusableWidget(cur))
            return;
    }
    if (isCurrentFocusableWidget(m_lockReturnFocus)) {
        focusManager().setFocus(m_lockReturnFocus);
        if (auto* cur = focusManager().current();
            cur && cur->tag() == "glossy_icon")
            return;
    }
    ensureHomeTitleFocus(m_lockReturnTitleId);
}

void WiiUMenuApp::syncLockAuthToThemeShop() {
    if (!m_themeShop) return;
    m_themeShop->setLockScreenState(m_config.lockScreenEnabled);
    m_themeShop->setLockAuthModeState(m_config.lockAuthMode);
    m_themeShop->setLockAuthGuardState(m_config.lockAuthGuardSettings);
    m_themeShop->setLockAuthEnabledState(m_lockAuthStore.isEnabled());
}

bool WiiUMenuApp::beginLockAuthOverlayOrPassword(switchu::lockauth::Mode mode,
                                                 bool resumeIntent) {
    m_lockAuthResumeIntent = resumeIntent;
    m_lockAuthPasswordConfirm = false;
    m_lockAuthPasswordFirst.clear();
    if (mode == switchu::lockauth::Mode::Password) {
        promptLockAuthPassword();
        return true;
    }
    if (!m_lockAuthOverlay)
        return false;
    if (m_lockAuthFlow == LockAuthFlow::Enroll)
        m_lockAuthOverlay->beginEnroll(mode);
    else if (m_lockAuthFlow == LockAuthFlow::Unlock)
        m_lockAuthOverlay->beginUnlock(mode, resumeIntent);
    else
        m_lockAuthOverlay->beginVerify(mode);
    // Crop / palette editors re-add Lock as the last overlay child. Put Sign-in
    // back on top or the pad paints under an opaque Lock plane and looks dead.
    raiseLockInputStack();
    focusManager().setFocus(m_lockAuthOverlay.get());
    return true;
}

void WiiUMenuApp::raiseLockInputStack() {
    if (!m_overlayLayer)
        return;
    if (m_lockScreen) {
        m_overlayLayer->removeChild(m_lockScreen.get());
        m_overlayLayer->addChild(m_lockScreen);
    }
    if (m_lockAuthOverlay) {
        m_overlayLayer->removeChild(m_lockAuthOverlay.get());
        m_overlayLayer->addChild(m_lockAuthOverlay);
    }
    if (m_launchAnim) {
        m_overlayLayer->removeChild(m_launchAnim.get());
        m_overlayLayer->addChild(m_launchAnim);
    }
}

void WiiUMenuApp::promptLockAuthPassword() {
    auto& i18n = nxui::I18n::instance();
    std::string title;
    std::string guide = i18n.tr(
        "lockauth.hint_password",
        "Password · at least 4 characters · OK to confirm");
    if (m_lockAuthPasswordLockout > 0.f) {
        char buf[64];
        std::snprintf(buf, sizeof(buf),
                      i18n.tr("lockauth.try_again_in", "Try again in %.0fs").c_str(),
                      std::ceil(m_lockAuthPasswordLockout));
        title = buf;
        guide = i18n.tr("lockauth.rate_limited", "Wait a moment, then try again.");
    } else if (m_lockAuthFlow == LockAuthFlow::Enroll) {
        title = m_lockAuthPasswordConfirm
            ? i18n.tr("lockauth.confirm_again", "Enter it again")
            : i18n.tr("lockauth.enroll_password", "Choose a password (4+ characters)");
        guide = i18n.tr("lockauth.enroll_password_guide",
                        "Use at least 4 characters, then press OK.");
    } else if (m_lockAuthFlow == LockAuthFlow::Unlock) {
        title = i18n.tr("lockauth.unlock", "Sign in");
    } else {
        title = i18n.tr("lockauth.verify", "Confirm Sign-in");
    }

    requestTextEntry(title, guide, "", switchu::lockauth::kMaxPasswordLength, true,
                     [this](const std::string& value) {
                         handleLockAuthPasswordAccepted(value);
                     });
    // Override cancel so we clear the Sign-in flow instead of only restoring focus.
    if (m_textEntry) {
        m_textEntry->onCancel([this]() {
            handleLockAuthPasswordCancelled();
        });
    }
}

void WiiUMenuApp::handleLockAuthPasswordCancelled() {
    using PA = switchu::lockauth::LockAuthOverlay::PendingAction;
    m_lockAuthPasswordConfirm = false;
    m_lockAuthPasswordFirst.clear();
    handleLockAuthDone(PA::Cancelled);
    if (m_themeShop && m_themeShop->isActive())
        focusManager().setFocus(m_themeShop.get());
    else if (m_lockViewActive && m_lockScreen)
        focusManager().setFocus(m_lockScreen.get());
}

void WiiUMenuApp::handleLockAuthPasswordAccepted(const std::string& value) {
    using PA = switchu::lockauth::LockAuthOverlay::PendingAction;
    auto& i18n = nxui::I18n::instance();

    if (m_lockAuthPasswordLockout > 0.f) {
        promptLockAuthPassword();
        return;
    }

    if (m_lockAuthFlow == LockAuthFlow::Enroll) {
        if (static_cast<int>(value.size()) < switchu::lockauth::kMinPasswordLength) {
            m_audio.playSfx(Sfx::ModalShow);
            // Re-prompt with the same enroll title; guide already states 4+.
            promptLockAuthPassword();
            return;
        }
        if (!m_lockAuthPasswordConfirm) {
            m_lockAuthPasswordFirst = value;
            m_lockAuthPasswordConfirm = true;
            promptLockAuthPassword();
            return;
        }
        if (value != m_lockAuthPasswordFirst) {
            m_lockAuthPasswordConfirm = false;
            m_lockAuthPasswordFirst.clear();
            m_audio.playSfx(Sfx::ModalShow);
            promptLockAuthPassword();
            return;
        }
        m_lockAuthPasswordConfirm = false;
        m_lockAuthPasswordFirst.clear();
        const auto secret = switchu::lockauth::secretFromPassword(value);
        const bool ok = m_lockAuthStore.enroll(switchu::lockauth::Mode::Password, secret);
        if (ok) {
            m_config.lockAuthMode = static_cast<int>(switchu::lockauth::Mode::Password);
            m_config.save();
            DebugLog::log("[lockauth] enrolled mode=password");
        }
        m_lockAuthFlow = LockAuthFlow::None;
        m_lockAuthPendingMode = 0;
        syncLockAuthToThemeShop();
        m_audio.playSfx(Sfx::Activate);
        if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
        return;
    }

    const auto secret = switchu::lockauth::secretFromPassword(value);
    if (!m_lockAuthStore.verify(secret)) {
        ++m_lockAuthPasswordFails;
        m_audio.playSfx(Sfx::ModalShow);
        if (m_lockAuthPasswordFails >= switchu::lockauth::kFailLimit) {
            m_lockAuthPasswordLockout = switchu::lockauth::kFailLockoutSec;
            m_lockAuthPasswordFails = 0;
        }
        promptLockAuthPassword();
        return;
    }

    m_lockAuthPasswordFails = 0;
    m_lockAuthPasswordLockout = 0.f;
    m_audio.playSfx(Sfx::Activate);
    if (m_lockAuthFlow == LockAuthFlow::Unlock) {
        handleLockAuthDone(m_lockAuthResumeIntent ? PA::UnlockResume : PA::UnlockHome);
        return;
    }
    handleLockAuthDone(PA::VerifyOk);
    (void)i18n;
}

void WiiUMenuApp::beginLockAuthEnroll(int mode) {
    mode = std::clamp(mode, 1, 4);
    auto startEnroll = [this, mode]() {
        m_lockAuthFlow = LockAuthFlow::Enroll;
        m_lockAuthPendingMode = mode;
        beginLockAuthOverlayOrPassword(switchu::lockauth::modeFromInt(mode), false);
    };
    if (m_lockAuthStore.isEnabled() && m_config.lockAuthGuardSettings) {
        gateLockAuthSettingsChange(std::move(startEnroll));
        return;
    }
    startEnroll();
}

void WiiUMenuApp::beginLockAuthDisable() {
    if (!m_lockAuthStore.isEnabled()) {
        m_config.lockAuthMode = 0;
        m_config.save();
        syncLockAuthToThemeShop();
        return;
    }
    auto doDisable = [this]() {
        m_lockAuthStore.clear();
        m_config.lockAuthMode = 0;
        m_config.save();
        syncLockAuthToThemeShop();
        DebugLog::log("[lockauth] Sign-in disabled");
    };
    if (m_config.lockAuthGuardSettings) {
        gateLockAuthSettingsChange(std::move(doDisable));
        return;
    }
    doDisable();
}

bool WiiUMenuApp::gateLockAuthSettingsChange(std::function<void()> afterVerify,
                                            bool force) {
    if (!m_lockAuthStore.isEnabled()
        || (!force && !m_config.lockAuthGuardSettings)) {
        if (afterVerify) afterVerify();
        return true;
    }
    m_lockAuthPendingAfterVerify = std::move(afterVerify);
    m_lockAuthFlow = LockAuthFlow::Disable; // reused as "verify then run pending"
    if (!beginLockAuthOverlayOrPassword(m_lockAuthStore.mode(), false)) {
        m_lockAuthPendingAfterVerify = {};
        m_lockAuthFlow = LockAuthFlow::None;
        return false;
    }
    return false;
}

void WiiUMenuApp::handleLockAuthDone(switchu::lockauth::LockAuthOverlay::PendingAction action) {
    using PA = switchu::lockauth::LockAuthOverlay::PendingAction;
    using Flow = LockAuthFlow;

    if (action == PA::Cancelled) {
        m_lockAuthFlow = Flow::None;
        m_lockAuthPendingAfterVerify = {};
        syncLockAuthToThemeShop();
        if (m_lockViewActive && m_lockScreen)
            focusManager().setFocus(m_lockScreen.get());
        else if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
        return;
    }

    if (m_lockAuthFlow == Flow::Unlock) {
        const bool resume = (action == PA::UnlockResume);
        m_lockAuthFlow = Flow::None;
        if (!m_lockScreen) return;
        if (resume)
            m_lockScreen->completeResumeAfterAuth();
        else
            m_lockScreen->completeUnlockAfterAuth();
        return;
    }

    if (m_lockAuthFlow == Flow::Enroll && action == PA::EnrollDone) {
        const auto mode = switchu::lockauth::modeFromInt(m_lockAuthPendingMode);
        const bool ok = m_lockAuthStore.enroll(
            mode, m_lockAuthOverlay->pendingSecret(),
            m_lockAuthOverlay->pendingPinLength());
        if (ok) {
            m_config.lockAuthMode = m_lockAuthPendingMode;
            m_config.save();
            DebugLog::log("[lockauth] enrolled mode=%d", m_lockAuthPendingMode);
        }
        m_lockAuthFlow = Flow::None;
        m_lockAuthPendingMode = 0;
        syncLockAuthToThemeShop();
        if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
        return;
    }

    if ((m_lockAuthFlow == Flow::Disable || m_lockAuthFlow == Flow::ChangeGuard)
        && action == PA::VerifyOk) {
        auto pending = std::move(m_lockAuthPendingAfterVerify);
        m_lockAuthPendingAfterVerify = {};
        m_lockAuthFlow = Flow::None;
        if (pending) pending();
        syncLockAuthToThemeShop();
        if (m_themeShop && m_themeShop->isActive())
            focusManager().setFocus(m_themeShop.get());
        return;
    }

    m_lockAuthFlow = Flow::None;
    syncLockAuthToThemeShop();
}

void WiiUMenuApp::requestParentalUnlock(switchu::smi::ParentalAuthMode mode,
                                        std::uint64_t titleId,
                                        AccountUid uid) {
#ifdef SWITCHU_MENU
    DebugLog::log("[pctl] requesting parental PIN auth mode=%u tid=%016lX",
                  static_cast<unsigned>(mode), static_cast<unsigned long>(titleId));
    const Result rc = switchu::menu::smi_cmd::parentalAuthenticate(mode, titleId, uid);
    if (R_FAILED(rc)) {
        DebugLog::log("[pctl] ParentalAuthenticate send FAIL: 0x%X", rc);
        return;
    }
    // Daemon closes the menu, runs pctlauth, then MainMenu / resume / launch.
    app().requestExit();
#else
    (void)mode;
    (void)titleId;
    (void)uid;
#endif
}

void WiiUMenuApp::finishExitLockView(bool resumeSuspended) {
#ifdef SWITCHU_MENU
    // Resume while play-timer locked still needs PIN. Unlock→HOME does not.
    if (m_parentalLockActive && resumeSuspended) {
        requestParentalUnlock(switchu::smi::ParentalAuthMode::Resume);
        return;
    }
    if (m_parentalLockActive)
        switchu::menu::smi_cmd::parentalDismissLock();
    m_parentalLockActive = false;
    if (resumeSuspended) {
        // Stay on Lock until the title claims the foreground — revealing HOME
        // under a hide() caused a one-frame flash before resume.
        m_startLocked = false;
        m_leaveCaptureLockCursor = false;
        endForcedCursorTeleport();
        m_musicWasPlayingBeforeSleep = false;
        m_wakeMusicResumeFrames = 0;
        m_audio.playSfx(Sfx::Activate);
        DebugLog::log("[lock] Lock view -> resuming suspended title (hold Lock)");
        m_launcher.resumeApplication();
        return;
    }
#endif

    m_lockViewActive = false;
    if (m_lockScreen && m_lockScreen->isActive())
        m_lockScreen->hide();

    if (m_bgLayer)
        m_bgLayer->setVisible(true);
    if (m_contentLayer)
        m_contentLayer->setVisible(true);

    // Music paused for sleep: resume after Lock input is responsive again.
    if (m_musicWasPlayingBeforeSleep && m_config.musicEnabled) {
        m_wakeMusicResumeFrames = 20;
        DebugLog::log("[power] unlock: arm wake music resume in 20f");
    }
    m_musicWasPlayingBeforeSleep = false;

    m_audio.playSfx(Sfx::Activate);
    beginForcedCursorTeleport();
    m_leaveCaptureLockCursor = true;
    m_lockExitCursorHoldFrames = 3;
    restoreFocusAfterLock();
    snapCursorToFocus();
    if (m_cursor) {
        if (auto* cur = focusManager().current())
            m_cursor->moveTo(cur->focusRect().expanded(4.f), 0.f);
        m_cursor->setVisible(true);
    }
    // Keep forced teleport for a few frames so a follow-up updateCursor cannot
    // Translate from a stale fullscreen/grid rect.
    m_lockReturnFocus = nullptr;
    m_lockReturnTitleId = 0;

    m_startLocked = false;
    DebugLog::log("[lock] Lock view -> HOME layout=%d", static_cast<int>(m_appLayoutMode));
}

void WiiUMenuApp::pollSleepNotifications() {
#ifdef SWITCHU_MENU
    AppletStorage notifySt;
    while (R_SUCCEEDED(appletPopInteractiveInData(&notifySt))) {
        switchu::smi::DaemonNotification notif{};
        s64 sz = 0;
        appletStorageGetSize(&notifySt, &sz);
        if (sz >= (s64)sizeof(notif))
            appletStorageRead(&notifySt, 0, &notif, sizeof(notif));
        appletStorageClose(&notifySt);

        if (notif.magic != switchu::smi::kNotifyMagic)
            continue;
        DebugLog::log("[power] sleep-time notify msg=%u", (unsigned)notif.msg);
        if (notif.msg == switchu::smi::MenuMessage::WakeUp)
            leaveSystemSleep();
    }
#endif
}

void WiiUMenuApp::releaseLeaveSplashGpu(const char* reason) {
    if (!m_leaveSplashTex.valid())
        return;
    // Move-assign empty Texture → retireGpuResources (waitIdle + free MemBlock).
    m_leaveSplashTex = nxui::Texture{};
    DebugLog::log("[leave] splash GPU released (%s)", reason ? reason : "-");
    if (m_memInventoryEnabled)
        logMemInventory("after-splash-free");
}

void WiiUMenuApp::tickMemInventory(float dt) {
    m_memInventoryRecheckSec += dt;
    if (m_memInventoryRecheckSec >= kMemInventoryFlagRecheckSec) {
        m_memInventoryRecheckSec = 0.f;
        FILE* f = std::fopen(kMemInventoryFlag, "rb");
        const bool on = f != nullptr;
        if (f)
            std::fclose(f);
        if (on != m_memInventoryEnabled) {
            m_memInventoryEnabled = on;
            m_memInventoryAccumSec = 0.f;
            DebugLog::log("[mem] inventory %s (flag %s)",
                          on ? "ON" : "OFF", kMemInventoryFlag);
            if (on)
                logMemInventory("enable");
        }
    }
    if (!m_memInventoryEnabled)
        return;
    m_memInventoryAccumSec += dt;
    if (m_memInventoryAccumSec < kMemInventoryIntervalSec)
        return;
    m_memInventoryAccumSec = 0.f;
    logMemInventory("tick");
}

void WiiUMenuApp::logMemInventory(const char* tag) {
    u64 total = 0, used = 0, freeBytes = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total > used) {
        freeBytes = total - used;
    }
    const auto pool = m_iconStreamer.poolInventory();
    DebugLog::log(
        "[mem] %s free=%lluKB used=%lluKB/%lluKB img=%llu/%lluKB headroom=%lluKB "
        "streamer=bound:%d freeTex:%d empty:%d pending:%d compressedKB=%llu "
        "peeks=%zu composites=%zu covers=%zu fontN=%zu/%lluKB fontS=%zu/%lluKB "
        "splash=%d light=%d layout=%d",
        tag ? tag : "-",
        static_cast<unsigned long long>(freeBytes / 1024ull),
        static_cast<unsigned long long>(used / 1024ull),
        static_cast<unsigned long long>(total / 1024ull),
        static_cast<unsigned long long>(app().gpu().imageMemoryUsed() / 1024ull),
        static_cast<unsigned long long>(app().gpu().imageMemoryBudget() / 1024ull),
        static_cast<unsigned long long>(app().gpu().allocationHeadroom() / 1024ull),
        pool.bound, pool.freeWithTex, pool.freeEmpty, pool.pendingDecodes,
        static_cast<unsigned long long>(pool.compressedBytes / 1024ull),
        m_folderPeekCache.size(),
        m_folderPeekCompositeCache.size(),
        m_folderCoverCache.size(),
        m_fontNormal.cacheEntryCount(),
        static_cast<unsigned long long>(m_fontNormal.cacheBytes() / 1024ull),
        m_fontSmall.cacheEntryCount(),
        static_cast<unsigned long long>(m_fontSmall.cacheBytes() / 1024ull),
        m_leaveSplashTex.valid() ? 1 : 0,
        m_frameTapLightActive ? 1 : 0,
        static_cast<int>(m_appLayoutMode));
}

void WiiUMenuApp::logFrameTapLightSoak(const char* tag) {
    u64 total = 0, used = 0;
    u64 freeBytes = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total > used) {
        freeBytes = total - used;
    }
    DebugLog::log(
        "[ft-light] %s active=%d viewer=%d ftAvail=%d state=%u reserved3=0x%x "
        "free=%lluKB img=%llu/%lluKB headroom=%lluKB streamerCap=%d peeks=%zu composites=%zu",
        tag ? tag : "-",
        m_frameTapLightActive ? 1 : 0,
        m_frameTapStatus.viewerConnected() ? 1 : 0,
        m_frameTapStatus.available() ? 1 : 0,
        m_frameTapStatus.status().state,
        m_frameTapStatus.status().reserved3,
        static_cast<unsigned long long>(freeBytes / 1024ull),
        static_cast<unsigned long long>(app().gpu().imageMemoryUsed() / 1024ull),
        static_cast<unsigned long long>(app().gpu().imageMemoryBudget() / 1024ull),
        static_cast<unsigned long long>(app().gpu().allocationHeadroom() / 1024ull),
        m_iconStreamer.pageCacheRadiusCap(),
        m_folderPeekCache.size(),
        m_folderPeekCompositeCache.size());
}

void WiiUMenuApp::applyFrameTapLiteBackground(bool lite) {
    if (!m_background)
        return;
    // Shapes off; theme wallpaper / gradient stay (wallpaper ≠ WaraWara).
    m_background->setLiteSuppressed(lite);
}

void WiiUMenuApp::syncFrameTapVisualLite() {
    const bool lite = frameTapArtSuppressed();
    applyFrameTapLiteBackground(lite);
    if (lite == m_ftVisualLite)
        return;
    m_ftVisualLite = lite;
    if (lite) {
        clearFolderCoversForFrameTapLight();
        return;
    }
    if (!m_grid)
        return;
    m_pendingFolderCoverFill = true;
    m_pendingFolderCoverNext = 0;
    m_pendingFolderCoverSkipRadius = 4;
    m_folderCoverFillDone.clear();
    if (m_appLayoutMode == AppLayoutMode::Grid)
        warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
    else if (preferSingleRowPosters())
        warmFolderPeeksAroundFocus(1);
}

void WiiUMenuApp::enterFrameTapLightPath(const char* reason) {
    if (m_frameTapLightActive) {
        syncFrameTapVisualLite();
        return;
    }
    m_frameTapLightActive = true;

    // Focus ±4; neighbour hero preload stays paused. Posters, focused hero,
    // folder faces, and WaraWara stay unless frameTapArtSuppressed().
    // Cap also applies to grid. Cancel prefetch so soft-land cannot refill past it.
    m_iconStreamer.setPageCacheRadiusCap(kFrameTapLightBrowseRadius);
    m_iconStreamer.cancelShadowPrefetch();
    m_iconStreamer.cancelPending();
    const bool dropArt = frameTapArtSuppressed();
    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setPreloadPaused(true);
        if (dropArt) {
            // Heroes ~8 MiB — clear and keep cleared via showFocusedSteamGridDbArtwork.
            m_steamGridDbBackdrop->releaseGpuArtwork();
            m_steamGridDbBackdrop->setEnabled(false);
            m_steamGridDbBackdrop->showTitle(0, true);
        }
    }

    syncFrameTapVisualLite();
    // Drop poster tiles → square icons while art is suppressed (soft art-kind flip).
    if (dropArt)
        syncSingleRowPosterPresentation(false);

    if (m_grid && m_grid->iconsPerPage() > 0) {
        // Single-row streams by focus index even when posters are off.
        const bool singleRow = m_appLayoutMode == AppLayoutMode::DynamicLine;
        const int page = singleRow
            ? std::max(0, m_grid->focusedGlobalIndex())
            : m_grid->currentPage();
        const int pageSize = singleRow
            ? 1
            : std::max(1, m_grid->iconsPerPage());
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
        // Eviction only unbinds slots — free GPU MemBlocks so FT can remount.
        m_iconStreamer.releaseUnusedGpuMemory();
    }

    applyFrameTapLightHeadroom(true);
    DebugLog::log("[ft-light] ENTER reason=%s headroom=%lluKB",
                  reason ? reason : "-",
                  static_cast<unsigned long long>(app().gpu().allocationHeadroom() / 1024ull));
    logFrameTapLightSoak("enter");
}

void WiiUMenuApp::applyFrameTapLightHeadroom(bool preferHigherTarget) {
#ifdef NXUI_BACKEND_DEKO3D
    u64 total = 0, used = 0, freeBytes = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        total > used) {
        freeBytes = total - used;
    }
    // Never set headroom > free − UI reserve. Soak 2026-10-28: reclaim briefly
    // saw free≈58 MB and set headroom≈57 MB; free then fell to ~16 MB → every
    // clock/menu/icon alloc refused (thousands of GpuDevice refusing lines).
    constexpr u64 kUiReserve = 8ull * 1024ull * 1024ull;
    u64 headroom = preferHigherTarget
        ? nxui::GpuDevice::kFrameTapLightAllocationHeadroom
        : nxui::GpuDevice::kDefaultAllocationHeadroom;
    if (freeBytes > kUiReserve + nxui::GpuDevice::kDefaultAllocationHeadroom)
        headroom = std::min(headroom, freeBytes - kUiReserve);
    else
        headroom = nxui::GpuDevice::kDefaultAllocationHeadroom;
    app().gpu().setAllocationHeadroom(headroom);
#else
    (void)preferHigherTarget;
#endif
}

void WiiUMenuApp::reclaimForFrameTapLaunch(const char* reason) {
    m_frameTapStatus.probe(0.f, 0.f);
    const bool needHeadroom = reason && std::strcmp(reason, "need-headroom") == 0;
    // NeedHeadroom must run even if the viewer bit briefly drops; resume/launch
    // reclaim still requires an active viewer.
    if (!needHeadroom && !m_frameTapStatus.viewerConnected())
        return;

    // NeedHeadroom: drop ALL streamer GPU (incl. focus) and do not reload —
    // keep-one + onPageChanged raced the 2s donor map (ACK free stuck ~10 MB).
    // Launch/resume keep focus poster so HOME is not blank mid-transition.
    m_iconStreamer.setPageCacheRadiusCap(0);
    m_iconStreamer.cancelShadowPrefetch();
    m_iconStreamer.cancelPending();
    m_frameTapLightActive = true;
    syncFrameTapVisualLite();
    // NeedHeadroom on HOME return used to drop the leave cover (~0.2 MB) while
    // FT asked for 42 MB. Keep that splash so a slow rebuild stays hidden.
    if (needHeadroom && leaveSplashActive() && m_leaveSplashTex.valid()) {
        if (m_fastReturnRequested) {
            m_lowMemoryHomeReturn = true;
            m_leaveSplashHoldRemaining = std::max(m_leaveSplashHoldRemaining,
                                                  kCloseReturnSplashHoldDur);
        }
        DebugLog::log("[leave] splash kept during need-headroom lowMem=%d",
                      m_lowMemoryHomeReturn ? 1 : 0);
    } else {
        releaseLeaveSplashGpu("ft-reclaim");
    }

    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setPreloadPaused(true);
        // Heroes alone are ~2×1280×720; invalidateCaches kept MemBlocks alive.
        m_steamGridDbBackdrop->releaseGpuArtwork();
    }

    const int keepApp = (!needHeadroom && m_grid) ? m_grid->focusedGlobalIndex() : -1;
    if (m_grid) {
        for (int i = 0; i < (int)m_grid->allIcons().size(); ++i) {
            if (i == keepApp)
                continue;
            if (auto& icon = m_grid->allIcons()[(size_t)i])
                icon->setTexture(nullptr);
        }
        m_iconStreamer.releaseAllGpuExcept(keepApp);
        if (!needHeadroom && keepApp >= 0 && m_grid->iconsPerPage() > 0) {
            const bool singleRow = m_appLayoutMode == AppLayoutMode::DynamicLine;
            const int page = singleRow ? keepApp : m_grid->currentPage();
            const int pageSize = singleRow ? 1 : std::max(1, m_grid->iconsPerPage());
            streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                         m_grid->allIcons());
        }
    }

#ifdef NXUI_BACKEND_DEKO3D
    // Trim, do not wipe — clearCache left clock/menus without glyphs until
    // refuse headroom also blocked reloads (soak empty shell).
    m_fontNormal.trimCache(48, 768ull * 1024ull);
    m_fontSmall.trimCache(48, 768ull * 1024ull);
#endif

    applyFrameTapLightHeadroom(true);
    // Drop poster pitch immediately — otherwise squares sit on poster spacing
    // (huge gaps) until restoreFrameTapLightBrowse runs.
    syncSingleRowPosterPresentation(false);
    DebugLog::log("[ft-light] LAUNCH-RECLAIM reason=%s", reason ? reason : "-");
    logFrameTapLightSoak("launch");
}

void WiiUMenuApp::leaveFrameTapLightPath(const char* reason) {
    if (!m_frameTapLightActive)
        return;
    m_frameTapLightActive = false;

    // Viewer gone — give the boot heap back. Never shrinks without FT.
    switchu::menu::tryRestoreHeapAfterFrameTap();

#ifdef NXUI_BACKEND_DEKO3D
    app().gpu().setAllocationHeadroom(
        nxui::GpuDevice::kDefaultAllocationHeadroom);
#endif
    m_iconStreamer.setPageCacheRadiusCap(-1);
    // Pace refill so exit does not instantly re-eat FT headroom.
    // If FT is still installed/available, stay tight (±2) — full soft-land
    // refill after a brief viewer blip was starving the donor (free→8KB).
    if (m_frameTapStatus.available())
        m_iconStreamer.startSoftLanding(2.0f, 2, 0.f, kFrameTapLightBrowseRadius);
    else
        m_iconStreamer.startSoftLanding(2.0f, 2, 1.75f, 3);
    m_ftVisualLite = true; // force refill even if Battery Saver was already off
    syncFrameTapVisualLite();
    if (m_steamGridDbBackdrop) {
        m_steamGridDbBackdrop->setPreloadPaused(false);
        // Enter disabled heroes entirely — restore Settings preference here.
        m_steamGridDbBackdrop->setEnabled(m_config.steamGridDbEnabled);
    }
    // Restore single-row posters if Settings still wants them.
    syncSingleRowPosterPresentation(false);
    showFocusedSteamGridDbArtwork(true);

    DebugLog::log("[ft-light] LEAVE reason=%s", reason ? reason : "-");
    logFrameTapLightSoak("leave");
}

void WiiUMenuApp::applyConsoleBatteryStatus(int percent, bool charging) {
    percent = std::clamp(percent, 0, 100);
    const bool changed = percent != m_consoleBatteryPercent
        || charging != m_consoleBatteryCharging;
    m_consoleBatteryPercent = percent;
    m_consoleBatteryCharging = charging;
    if (m_battery)
        m_battery->setBatteryStatus(static_cast<uint32_t>(percent), charging);
    if (m_quickSettings)
        m_quickSettings->setBatteryStatus(percent, charging);
    // Prefer isActive() so a Lock surface that is painting still tracks charge
    // even if m_lockViewActive races a handoff.
    if (m_lockScreen && (m_lockViewActive || m_lockScreen->isActive()))
        m_lockScreen->setBatteryStatus(percent, charging);
    if (!changed || !m_grid)
        return;
    for (const auto& icon : m_grid->allIcons()) {
        if (icon && icon->widgetType() == switchu::widgets::WidgetType::Batteries)
            icon->setConsoleBattery(percent, charging);
    }
}

void WiiUMenuApp::sampleConsoleBatteryNow() {
#ifdef SWITCHU_MENU
    u32 pct = 0;
    if (R_FAILED(psmGetBatteryChargePercentage(&pct)))
        return;
    if (pct > 100)
        pct = 100;
    PsmChargerType ct = PsmChargerType_Unconnected;
    if (R_FAILED(psmGetChargerType(&ct)))
        ct = PsmChargerType_Unconnected;
    applyConsoleBatteryStatus(static_cast<int>(pct),
                              ct != PsmChargerType_Unconnected);
    m_consoleBatteryAge = 0.f;
#endif
}

void WiiUMenuApp::tickConsoleBattery(float dt) {
#ifdef SWITCHU_MENU
    // Quick Settings already samples ~2 Hz and pushes into applyConsoleBatteryStatus.
    if (m_quickSettings && m_quickSettings->isActive())
        return;
    if (leaveSplashActive())
        return;

    // Lock is the only battery chrome while up — poll a bit faster than HOME.
    const float interval = m_lockViewActive ? 5.f : 15.f;
    m_consoleBatteryAge += dt;
    if (m_consoleBatteryAge < interval)
        return;
    sampleConsoleBatteryNow();
#else
    (void)dt;
#endif
}

void WiiUMenuApp::tickControllerBatteries(float dt) {
#ifdef SWITCHU_MENU
    if (!m_grid || m_lockViewActive || leaveSplashActive())
        return;
    if (m_navigator.route() != switchu::navigation::Route::Home)
        return;
    if ((m_quickSettings && m_quickSettings->isActive())
        || (m_settings && m_settings->isActive())
        || (m_themeShop && m_themeShop->isActive()))
        return;

    m_controllerBatteryAge += dt;
    if (m_controllerBatteryAge < 8.f)
        return;
    m_controllerBatteryAge = 0.f;

    bool haveWidget = false;
    for (const auto& icon : m_grid->allIcons()) {
        if (icon && icon->widgetType() == switchu::widgets::WidgetType::Batteries) {
            haveWidget = true;
            break;
        }
    }
    if (!haveWidget) {
        m_controllerBatteries.clear();
        return;
    }

    std::vector<GlossyIcon::ControllerBattery> next;
    next.reserve(3);
    const auto hidTint = [](u32 rgba, nxui::Color fallback) {
        if (rgba == 0)
            return fallback;
        return nxui::Color((rgba & 0xFFu) / 255.f,
                           ((rgba >> 8) & 0xFFu) / 255.f,
                           ((rgba >> 16) & 0xFFu) / 255.f,
                           1.f);
    };
    const nxui::Color neonBlue{0.043f, 0.725f, 0.902f, 1.f};
    const nxui::Color neonRed{0.902f, 0.f, 0.071f, 1.f};
    const nxui::Color proGray{0.72f, 0.74f, 0.78f, 1.f};
    // Prefer last known shell colors while docked — Handheld often drops and
    // neon fallback made the console glyph look wrong next to a Pro-only list.
    nxui::Color railLeft = m_batteryRailLeft;
    nxui::Color railRight = m_batteryRailRight;
    bool railsFromHardware = false;

    const auto takeRails = [&](u32 leftMain, u32 rightMain) {
        if (leftMain == 0 && rightMain == 0)
            return;
        railLeft = hidTint(leftMain, railLeft.a > 0.f ? railLeft : neonBlue);
        railRight = hidTint(rightMain, railRight.a > 0.f ? railRight : neonRed);
        railsFromHardware = true;
    };
    const auto takeRailLeft = [&](u32 main) {
        if (main == 0)
            return;
        railLeft = hidTint(main, railLeft.a > 0.f ? railLeft : neonBlue);
        railsFromHardware = true;
    };
    const auto takeRailRight = [&](u32 main) {
        if (main == 0)
            return;
        railRight = hidTint(main, railRight.a > 0.f ? railRight : neonRed);
        railsFromHardware = true;
    };

    const auto add = [&next](const HidPowerInfo& info, std::string label,
                             GlossyIcon::BatteryDeviceKind kind,
                             nxui::Color tint) {
        if (next.size() >= 3)
            return;
        GlossyIcon::ControllerBattery row;
        row.percent = std::clamp(static_cast<int>(info.battery_level) * 25, 0, 100);
        row.charging = info.is_charging != 0;
        row.label = std::move(label);
        row.kind = kind;
        row.tint = tint;
        row.hasColor = true;
        next.push_back(std::move(row));
    };

    // Colors: Handheld when present, otherwise any wireless Joy-Con pair/side —
    // docked sessions often lose Handheld but still expose JoyDual on No1+.
    const u32 handheldStyle = hidGetNpadStyleSet(HidNpadIdType_Handheld);
    if (handheldStyle != 0) {
        HidNpadControllerColor leftColor{}, rightColor{};
        hidGetNpadControllerColorSplit(HidNpadIdType_Handheld, &leftColor, &rightColor);
        takeRails(leftColor.main, rightColor.main);
    }
    if (!railsFromHardware) {
        for (int player = 0; player < 8; ++player) {
            const auto id = static_cast<HidNpadIdType>(HidNpadIdType_No1 + player);
            const u32 style = hidGetNpadStyleSet(id);
            if (style == 0 || (style & HidNpadStyleTag_NpadHandheld))
                continue;
            if (style & HidNpadStyleTag_NpadJoyDual) {
                HidNpadControllerColor leftColor{}, rightColor{};
                hidGetNpadControllerColorSplit(id, &leftColor, &rightColor);
                takeRails(leftColor.main, rightColor.main);
                if (railsFromHardware)
                    break;
            } else if (style & HidNpadStyleTag_NpadJoyLeft) {
                HidNpadControllerColor color{};
                hidGetNpadControllerColorSingle(id, &color);
                takeRailLeft(color.main);
            } else if (style & HidNpadStyleTag_NpadJoyRight) {
                HidNpadControllerColor color{};
                hidGetNpadControllerColorSingle(id, &color);
                takeRailRight(color.main);
            }
        }
    }

    // Batteries: Joy-Cons before Pro so a docked Pro does not crowd out L/R.
    if (handheldStyle != 0) {
        HidPowerInfo left{}, right{};
        hidGetNpadPowerInfoSplit(HidNpadIdType_Handheld, &left, &right);
        add(left, "L", GlossyIcon::BatteryDeviceKind::JoyLeft, railLeft);
        add(right, "R", GlossyIcon::BatteryDeviceKind::JoyRight, railRight);
    }
    for (int player = 0; player < 8 && next.size() < 3; ++player) {
        const auto id = static_cast<HidNpadIdType>(HidNpadIdType_No1 + player);
        const u32 style = hidGetNpadStyleSet(id);
        if (style == 0 || (style & HidNpadStyleTag_NpadHandheld))
            continue;
        if (style & HidNpadStyleTag_NpadJoyDual) {
            HidPowerInfo left{}, right{};
            hidGetNpadPowerInfoSplit(id, &left, &right);
            add(left, "L", GlossyIcon::BatteryDeviceKind::JoyLeft, railLeft);
            add(right, "R", GlossyIcon::BatteryDeviceKind::JoyRight, railRight);
        } else if (style & HidNpadStyleTag_NpadJoyLeft) {
            HidPowerInfo info{};
            hidGetNpadPowerInfoSingle(id, &info);
            add(info, "L", GlossyIcon::BatteryDeviceKind::JoyLeft, railLeft);
        } else if (style & HidNpadStyleTag_NpadJoyRight) {
            HidPowerInfo info{};
            hidGetNpadPowerInfoSingle(id, &info);
            add(info, "R", GlossyIcon::BatteryDeviceKind::JoyRight, railRight);
        }
    }
    for (int player = 0; player < 8 && next.size() < 3; ++player) {
        const auto id = static_cast<HidNpadIdType>(HidNpadIdType_No1 + player);
        const u32 style = hidGetNpadStyleSet(id);
        if (style == 0 || (style & HidNpadStyleTag_NpadHandheld))
            continue;
        if (style & (HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadJoyLeft
                     | HidNpadStyleTag_NpadJoyRight))
            continue;
        HidPowerInfo info{};
        hidGetNpadPowerInfoSingle(id, &info);
        HidNpadControllerColor color{};
        hidGetNpadControllerColorSingle(id, &color);
        add(info, std::to_string(player + 1), GlossyIcon::BatteryDeviceKind::Pro,
            hidTint(color.main, proGray));
    }

    const auto colorsMatch = [](const nxui::Color& a, const nxui::Color& b) {
        return a.r == b.r && a.g == b.g && a.b == b.b;
    };
    const bool same = next.size() == m_controllerBatteries.size()
        && colorsMatch(railLeft, m_batteryRailLeft)
        && colorsMatch(railRight, m_batteryRailRight)
        && std::equal(next.begin(), next.end(), m_controllerBatteries.begin(),
                      [&colorsMatch](const GlossyIcon::ControllerBattery& a,
                                     const GlossyIcon::ControllerBattery& b) {
                          return a.percent == b.percent && a.charging == b.charging
                              && a.label == b.label && a.kind == b.kind
                              && a.hasColor == b.hasColor
                              && colorsMatch(a.tint, b.tint);
                      });
    if (same)
        return;
    m_controllerBatteries = std::move(next);
    m_batteryRailLeft = railLeft;
    m_batteryRailRight = railRight;
    for (const auto& icon : m_grid->allIcons()) {
        if (icon && icon->widgetType() == switchu::widgets::WidgetType::Batteries) {
            icon->setConsoleRailColors(m_batteryRailLeft, m_batteryRailRight);
            icon->setControllerBatteries(m_controllerBatteries);
        }
    }
#else
    (void)dt;
#endif
}

void WiiUMenuApp::applyBatterySaver(bool enabled) {
    if (m_config.batterySaver != enabled) {
        m_config.batterySaver = enabled;
        m_config.save();
        DebugLog::log("[battery-saver] %s", enabled ? "on" : "off");
    }
    if (m_quickSettings)
        m_quickSettings->setBatterySaver(enabled);
    if (m_themeShop)
        m_themeShop->setBatterySaverState(enabled);

    if (enabled) {
        if (!m_frameTapLightActive)
            enterFrameTapLightPath("battery-saver");
    } else if (m_frameTapLightActive && !m_frameTapStatus.viewerConnected()) {
        leaveFrameTapLightPath("battery-saver-off");
        m_frameTapViewerGoneSec = 0.f;
        m_ftHeadroomHoldActive = false;
        m_ftHeadroomHoldSec = 0.f;
        m_ftRemountBrowseRestored = false;
        return;
    }
    syncFrameTapVisualLite();
}

void WiiUMenuApp::tickDisplayMode() {
#ifdef SWITCHU_MENU
    // Do not drive layer fit from appletGetOperationMode() here.
    // The menu is a library applet: its libnx OperationMode cache stays frozen
    // (never processes msg=30), so polling it after a daemon-forwarded dock
    // immediately "reverts" Console → Handheld and undoes the TV layer size.
    // Live dock/undock: MenuMessage::OperationModeChanged from the daemon.
    // Boot / wake / settings still call applyScreenUnderscan() directly.
    (void)0;
#endif
}

void WiiUMenuApp::restoreFrameTapLightBrowse(const char* reason) {
    if (!m_frameTapLightActive)
        return;
    if (m_launchAnim && m_launchAnim->isPlaying())
        return;
    applyFrameTapLightHeadroom(true);
    m_iconStreamer.setPageCacheRadiusCap(kFrameTapLightBrowseRadius);
    // Soft-land 1→±3 so neighbors drip in instead of a one-frame dump.
    m_iconStreamer.startSoftLanding(0.75f, 1, 1.25f, kFrameTapLightBrowseRadius);
    m_iconStreamer.startBurst(1.5f);
    if (m_grid && m_grid->iconsPerPage() > 0) {
        const bool singleRow = m_appLayoutMode == AppLayoutMode::DynamicLine;
        const int page = singleRow
            ? std::max(0, m_grid->focusedGlobalIndex())
            : m_grid->currentPage();
        const int pageSize = singleRow
            ? 1
            : std::max(1, m_grid->iconsPerPage());
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }
    m_ftRemountBrowseRestored = true;
    // Capture memory is mapped: bring posters and the focused hero back
    // while the viewer keeps watching HOME.
    const bool artBack = !frameTapArtSuppressed();
    if (artBack) {
        if (m_steamGridDbBackdrop)
            m_steamGridDbBackdrop->setEnabled(m_config.steamGridDbEnabled);
        syncSingleRowPosterPresentation(false);
        showFocusedSteamGridDbArtwork(true);
    }
    syncFrameTapVisualLite();
    // Art just came back — drip folder peeks instead of cold-filling this frame.
    if (artBack && m_grid && !leaveSplashActive()) {
        m_pendingFolderCoverFill = false;
        m_folderCoverFillDelayFrames = std::max(m_folderCoverFillDelayFrames, 12);
    }
    DebugLog::log("[ft-light] restore browse radius=%d art=%d (%s)",
                  kFrameTapLightBrowseRadius, artBack ? 1 : 0, reason ? reason : "-");
    logFrameTapLightSoak("restore");
}

void WiiUMenuApp::tickFrameTapLightPath(float dt) {
    // FT asks via file while waiting for binders (cold-boot seed fallback).
    // Only touch sdmc: if Frame Tap's config directory exists or the service
    // is active; polling fopen() at 10 Hz on the UI thread when FT is not
    // installed causes severe SD-latency hitches on large libraries.
    m_ftBootElapsedSec += dt;
    const bool ftPresent = m_ftConfigDirPresent || m_frameTapStatus.available();
    if (ftPresent) {
        m_ftRemountFilePollSec += dt;
        const bool fastBootWindow =
            m_ftCaptureRemountNeeded && !m_ftCaptureRemountDone && m_ftBootElapsedSec < 10.f;
        const float remountFilePollSec = fastBootWindow ? 0.1f : 2.0f;
        if (m_ftRemountFilePollSec >= remountFilePollSec) {
            m_ftRemountFilePollSec = 0.f;
            m_ftAsksRemountFile = false;
            if (FILE* f = std::fopen("sdmc:/config/switch-frame-tap/need_capture_remount", "rb")) {
                std::fclose(f);
                m_ftAsksRemountFile = true;
            }
        }
    } else {
        m_ftAsksRemountFile = false;
    }
    const bool ftAsksRemount = m_ftAsksRemountFile;
    // Poll faster while FT is asking for headroom, or while a cold-boot
    // capture remount is armed on a console that actually has FT.
    const float pollMs = !ftPresent
        ? 2000.f
        : (m_frameTapStatus.needsHeadroom() || m_ftHeadroomHoldActive
           || ftAsksRemount
           || (m_ftCaptureRemountNeeded && !m_ftCaptureRemountDone && m_ftBootElapsedSec < 10.f)
               ? 100.f : 500.f);
    m_frameTapStatus.probe(dt, pollMs);
    const bool viewer = m_frameTapStatus.viewerConnected();
    // Remount only when FT asks (need_capture_remount) or a viewer connects
    // after a cold-boot arm. Firing on "sftap appeared" alone flashes HOME
    // whenever Frame Tap is installed but the PC viewer is not running.
#ifndef SWITCHU_HOMEBREW
    // Library-applet only: managed-layer remount + __nx_vi_layer_id. Homebrew
    // builds do not declare that symbol (CI) and are not the FT capture host.
    if (!m_ftCaptureRemountDone &&
        (ftAsksRemount || (m_ftCaptureRemountNeeded && viewer))) {
        m_ftCaptureRemountDone = true;
        DebugLog::log("[ft-light] remounting display for FT capture mitm (%s)",
                      ftAsksRemount ? "ft-request" : "viewer-connect");
        {
            if (FILE* f = std::fopen("sdmc:/config/SwitchU/ft_capture_remount.txt", "w")) {
                std::fputs(ftAsksRemount ? "fired-ft-request\n" : "fired-viewer\n", f);
                std::fclose(f);
            }
        }
        app().gpu().remountDisplayForCaptureMitm();
        // New managed layer id — re-bind underscan to it.
        switchu::menu::initScreenFitLayer(::__nx_vi_layer_id);
        applyHomeOrientationState(false);
        std::remove("sdmc:/config/switch-frame-tap/need_capture_remount");
        m_ftAsksRemountFile = false;
        m_wakePostSwapchainFrames = std::max(m_wakePostSwapchainFrames, 2);
    }
#endif

    if (viewer) {
        m_frameTapViewerGoneSec = 0.f;
    } else if (m_frameTapLightActive) {
        m_frameTapViewerGoneSec += dt;
    }

    if (m_ftHeadroomHoldActive) {
        m_ftHeadroomHoldSec += dt;
        // Re-clamp every tick so a drop in process free cannot leave refuse
        // headroom above free (empty clock/menus).
        applyFrameTapLightHeadroom(true);
        // Remount grace: soft-land browse back so posters/neighbours are not
        // empty for the full 30s ACK-only anti-thrash window. FT often keeps
        // NeedsHeadroom asserted while the viewer streams — do not wait for
        // that bit to clear (one hard reclaim per hold already ran).
        // Heap-shrink path waits longer so icon refill can't race the donor map.
        if (!m_ftRemountBrowseRestored
            && m_iconStreamer.pageCacheRadiusCap() == 0) {
            const float grace = switchu::menu::heapShrunkForFrameTap()
                ? kFtDonorMapBrowseGraceSec
                : kFtRemountBrowseGraceSec;
            // Don't dump ±4 neighbours + folder peeks onto D-pad frames.
            // Wait until browsing settles, but never hold past grace+2s.
            if (m_ftHeadroomHoldSec >= grace
                && (!holdHomeBrowseHeavyWork()
                    || m_ftHeadroomHoldSec >= grace + 2.0f))
                restoreFrameTapLightBrowse("remount-grace");
        }
        if (m_ftHeadroomHoldSec >= kFtHeadroomHoldSec) {
            m_ftHeadroomHoldActive = false;
            m_ftHeadroomHoldSec = 0.f;
            applyFrameTapLightHeadroom(true);
            if (!m_ftRemountBrowseRestored && m_iconStreamer.pageCacheRadiusCap() == 0)
                restoreFrameTapLightBrowse("hold-expired");
            DebugLog::log("[ft-light] headroom hold expired (%.0fs)", kFtHeadroomHoldSec);
        }
    }

    if (m_frameTapStatus.needsHeadroom()) {
        const std::uint32_t needMb = m_frameTapStatus.headroomNeedMb();
        // One hard reclaim per hold window. Re-ACK without destroy/reload so
        // icons do not flash (soak: restore±2 then hard-release 9 every ~0.5s).
        if (!m_ftHeadroomHoldActive) {
            if (prepareFrameTapHeadroom(needMb)) {
                m_ftRemountBrowseRestored = true;
            } else {
                reclaimForFrameTapLaunch("need-headroom");
                m_ftRemountBrowseRestored = false;
            }
            m_ftHeadroomHoldActive = true;
            m_ftHeadroomHoldSec = 0.f;
        } else if (!switchu::menu::heapShrunkForFrameTap()) {
            // Hold already served; keep the later shrink-only retry.
            switchu::menu::tryShrinkHeapForFrameTapAggressive(needMb);
        }
        std::uint32_t freeKb = 0;
#ifdef NXUI_BACKEND_DEKO3D
        u64 total = 0, used = 0;
        if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) &&
            total > used) {
            freeKb = static_cast<std::uint32_t>((total - used) / 1024ull);
        }
#endif
        m_frameTapStatus.ackHeadroom(freeKb);
        // FT re-asks ~every poll while NeedsHeadroom stays asserted. Logging
        // each ACK hammered menu.log on the SD during the post-return window.
        {
            static auto s_lastAckLog = std::chrono::steady_clock::time_point{};
            const auto now = std::chrono::steady_clock::now();
            if (s_lastAckLog.time_since_epoch().count() == 0
                || now - s_lastAckLog >= std::chrono::seconds(1)) {
                s_lastAckLog = now;
                DebugLog::log("[ft-light] ACK-HEADROOM need=%uMB free=%uKB hold=%d headroom=%lluKB heap=%zuKB shrunk=%d",
                              needMb, freeKb, m_ftHeadroomHoldActive ? 1 : 0,
                              static_cast<unsigned long long>(app().gpu().allocationHeadroom() / 1024ull),
                              switchu::menu::currentHeapSizeBytes() / 1024u,
                              switchu::menu::heapShrunkForFrameTap() ? 1 : 0);
            }
        }
    }

    const bool batterySaver = m_config.batterySaver;
    const bool wantLight = viewer || batterySaver
        || (m_frameTapLightActive && !batterySaver
            && m_frameTapViewerGoneSec < kFrameTapViewerGoneLeaveSec);

    // Viewer no longer forces the lite look. Leave Battery Saver user-controlled.
    if (m_quickSettings)
        m_quickSettings->setFrameTapLiteEngaged(false);
    if (m_themeShop)
        m_themeShop->setFrameTapLiteEngaged(false);

    if (wantLight && !m_frameTapLightActive) {
        const char* reason = batterySaver && !viewer ? "battery-saver"
            : (m_frameTapStatus.available() ? "viewer" : "force-file");
        enterFrameTapLightPath(reason);
    } else if (!wantLight && m_frameTapLightActive) {
        leaveFrameTapLightPath("viewer-gone");
        m_frameTapViewerGoneSec = 0.f;
        m_ftHeadroomHoldActive = false;
        m_ftHeadroomHoldSec = 0.f;
        m_ftRemountBrowseRestored = false;
    } else if (viewer && m_frameTapLightActive
               && m_iconStreamer.pageCacheRadiusCap() == 0
               && !m_ftRemountBrowseRestored
               && !(m_launchAnim && m_launchAnim->isPlaying())
               && !m_ftHeadroomHoldActive) {
        // Launch/resume reclaim left focus-only outside a NeedHeadroom hold.
        restoreFrameTapLightBrowse("post-reclaim");
    }
    syncFrameTapVisualLite();
}

void WiiUMenuApp::onUpdateAwake(float dt) {
    releaseCartridgeSlotSwapIfIdle();
    m_actionHintsFrameValid = false;
    // Touch can hide an overlay after pad dispatch. Drop a leftover consume
    // so the next A/B is not swallowed.
    m_overlayActionConsumed = false;
    syncCursorMotionForInput();
    tickPendingCloseSoftwareTerminate();

    // Frame-budget meter for the perf log and debug overlay. Normalize by swap
    // interval so idle 30 / 20 Hz presents do not count as hitches.
    const uint32_t swapInterval = std::max(1u, app().gpu().swapInterval());
    m_frameHealth.sample(dt / static_cast<float>(swapInterval));
    if (m_frameHealth.consumeLogPulse()
        && (m_frameHealth.hitchInWindow() > 0 || m_frameHealth.soft())) {
        DebugLog::log(
            "[perf] avg=%.1fms last=%.1fms hitches=%d/%d soft=%d stressed=%d uploads=%d",
            m_frameHealth.averageMs(), m_frameHealth.lastMs(),
            m_frameHealth.hitchInWindow(), FrameHealth::kWindow,
            m_frameHealth.soft() ? 1 : 0, m_frameHealth.stressed() ? 1 : 0,
            m_iconStreamer.lastUploadsThisFrame());
    }

    if (m_lockAuthPasswordLockout > 0.f)
        m_lockAuthPasswordLockout = std::max(0.f, m_lockAuthPasswordLockout - dt);

    if (m_lockExitCursorHoldFrames > 0) {
        --m_lockExitCursorHoldFrames;
        if (m_lockExitCursorHoldFrames == 0) {
            m_leaveCaptureLockCursor = false;
            endForcedCursorTeleport();
        }
    }

    if (m_wakePostSwapchainFrames > 0) {
        const int step = m_wakePostSwapchainFrames;
        --m_wakePostSwapchainFrames;
        if (step == 3) {
            DebugLog::log("[power] wake step: underscan mode=%d", m_lastOperationMode);
            // Prefer last daemon-forwarded mode; avoid stale local libnx cache.
            switchu::menu::applyScreenUnderscan(m_lastOperationMode);
            applyHomeOrientationState(false);
        } else if (step == 2) {
            // Never Mix_PlayMusic here. 2026-11-14 menu.log: wake reached
            // "wake step: audio" then froze on Lock — Mix_PlayMusic soft-locked
            // the UI thread so A/B never unlocked. Resume after unlock (or a
            // short delay when Lock is off).
            DebugLog::log("[power] wake step: audio lockView=%d wasPlaying=%d",
                          m_lockViewActive ? 1 : 0,
                          m_musicWasPlayingBeforeSleep ? 1 : 0);
            if (m_musicWasPlayingBeforeSleep && m_config.musicEnabled) {
                if (m_lockViewActive) {
                    DebugLog::log("[power] wake music held until unlock");
                } else {
                    m_wakeMusicResumeFrames = 45;
                    m_musicWasPlayingBeforeSleep = false;
                }
            } else {
                m_musicWasPlayingBeforeSleep = false;
            }
        } else if (step == 1) {
            DebugLog::log("[power] wake step: cursor");
            updateCursor();
        }
    }

    if (m_wakeMusicResumeFrames > 0) {
        --m_wakeMusicResumeFrames;
        if (m_wakeMusicResumeFrames == 0) {
            DebugLog::log("[power] wake music resume begin");
            m_audio.setResumePositionEnabled(m_config.musicResumePosition);
            PerfProbe probeRestore("boot.music restorePlaybackState", 15);
            m_audio.restorePlaybackState(m_config.musicTrackIndex,
                                         m_config.musicPositionSeconds,
                                         true,
                                         m_config.musicTrackKey);
            DebugLog::log("[power] wake music resume done deferredSeek=%d",
                          m_audio.hasDeferredSeek() ? 1 : 0);
        }
    }

    tickFrameTapLightPath(dt);
    tickConsoleBattery(dt);
    tickControllerBatteries(dt);
    tickDisplayMode();
    // Plus / Minus arm here (before the grace tick) so solo taps share the same
    // first-frame timing as L/R/Y/ZL/ZR actions armed during dispatchInput.
    if (handleAccessibilityToggleCombo()) {
        m_plusExitPending = false;
        m_plusExitPendingTimer = 0.f;
    }
    if (!app().input().isHeld(nxui::Button::Plus) || !app().input().isHeld(nxui::Button::Minus))
        m_accessibilityToggleComboHeld = false;
#ifdef SWITCHU_MENU
    if (app().input().isDown(nxui::Button::Plus) &&
        !app().input().isDown(nxui::Button::Minus) &&
        m_navigator.route() == switchu::navigation::Route::Home &&
        !m_editMode &&
        !(m_contextMenu && m_contextMenu->isActive()) &&
        !(m_homeLayoutMenu && m_homeLayoutMenu->isActive()) &&
        !(m_dialog && m_dialog->isActive()) &&
        !(m_quickSettings && m_quickSettings->isActive()) &&
        !(m_textEntry && m_textEntry->isActive()) &&
        !(m_settings && m_settings->isActive()) &&
        !(m_themeShop && m_themeShop->isActive()) &&
        !(m_gameOptions && m_gameOptions->isActive()) &&
        !(m_folderOptions && m_folderOptions->isActive()) &&
        !(m_controllerTest && m_controllerTest->isActive()) &&
        !(m_profileCarousel && m_profileCarousel->isActive()) &&
        !(m_userSelect && m_userSelect->isActive())) {
        auto* current = focusManager().current();
        if (current && (current->tag() == "glossy_icon" || isRailButton(current)))
            armHomeChordShortcut(HomeChordShortcut::Properties);
    }
#endif
    if (app().input().isDown(nxui::Button::Minus) &&
        !app().input().isDown(nxui::Button::Plus) &&
        !deletePageAvailable() &&
        m_navigator.route() == switchu::navigation::Route::Home &&
        !m_editMode &&
        !(m_contextMenu && m_contextMenu->isActive()) &&
        !(m_homeLayoutMenu && m_homeLayoutMenu->isActive()) &&
        !(m_dialog && m_dialog->isActive()) &&
        !(m_quickSettings && m_quickSettings->isActive()) &&
        !(m_settings && m_settings->isActive()) &&
        !(m_themeShop && m_themeShop->isActive()) &&
        !(m_gameOptions && m_gameOptions->isActive()) &&
        !(m_folderOptions && m_folderOptions->isActive()) &&
        !(m_controllerTest && m_controllerTest->isActive()) &&
        !(m_profileCarousel && m_profileCarousel->isActive()) &&
        !(m_userSelect && m_userSelect->isActive())) {
        armHomeChordShortcut(HomeChordShortcut::ChangeView);
    }
    // R3 legend: arm here (solo-tap settle in tick) so Ultrahand-style chords
    // that include R3 never toggle show/hide — same grace as L3 orientation.
    if (app().input().isDown(nxui::Button::RStick)
        && !leaveSplashActive() && !m_lockViewActive
        && !(m_controllerTest && m_controllerTest->isActive())
        && !(m_folderOptions && m_folderOptions->isActive()
            && m_folderOptions->isSoftwareTab())
        && !(m_heroCustomize && m_heroCustomize->isActive()
            && m_heroCustomize->isAdjusting())
        && !(m_paletteCustomize && m_paletteCustomize->isActive()
            && m_paletteCustomize->isAdjusting())
        && !(m_launchAnim && m_launchAnim->isPlaying())
        && !m_hintCapsules.empty()) {
        armHomeChordShortcut(HomeChordShortcut::ActionHints);
    }
    tickHomeChordShortcutGuards(dt);
    tickMemInventory(dt);

    updateLeaveSplashHandoff(dt);
    pollDeferredLeaveCapture();
    const float motionDt = m_leaveMotionFrozen ? 0.f : dt;

    // Widget-owned images are intentionally managed before recording the next
    // frame. This is the only safe point to retire Deko textures from pages
    // that have left the screen and to warm the next page.
    syncWidgetPageAssets();
    // Reading and decoding happens on a worker. Transfer at most one recent
    // widget texture to the GPU per frame so returning HOME remains smooth.
    pollRecentWidgetAssets();
    pollLockArtPrefetch();
    ensureLockArtPrefetch();
    pollLaunchExpandPrefetch();
    ensureLaunchExpandPrefetch();
    pollGameArtworkAssets();
    // Under the opaque return cover, finish faces that are ready in RAM.
    if (m_leaveSplashPhase == LeaveSplashPhase::Hold && m_deferredInitialAssetFrames == 0
        && switchu::return_snapshot::active()) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(12);
        for (int i = 0; i < 32 && std::chrono::steady_clock::now() < deadline; ++i) {
            if (m_recentWidgetAssetReady)
                break;
            if (!m_gameArtworkReady) {
                if (!m_gameArtworkFuture.valid()
                    || m_gameArtworkFuture.wait_until(deadline) != std::future_status::ready)
                    break;
            }
            pollGameArtworkAssets();
        }
    }
    syncFolderHeader();

#ifdef NXUI_BACKEND_DEKO3D
    // Text is cached as GPU textures. Keep a reserved image-memory margin for
    // labels that only appear after opening a screen (notably Settings).
    // Maintenance happens here, before Application starts recording the next
    // frame, so no texture referenced by the current command buffer is evicted.
    {
        auto& gpu = app().gpu();
        constexpr std::uint64_t kTextImageReserve = 4u * 1024u * 1024u;
        const std::size_t textBytesBefore =
            m_fontNormal.cacheBytes() + m_fontSmall.cacheBytes();
        const bool requested = m_fontNormal.maintenanceRequested() ||
                               m_fontSmall.maintenanceRequested();
        const bool memoryPressure = gpu.imageMemoryAvailable() < kTextImageReserve;
        constexpr std::size_t kPressureEntriesPerFont = 32;
        constexpr std::size_t kPressureBytesPerFont = 1u * 1024u * 1024u;
        const bool usefulPressureTrim = memoryPressure &&
            (m_fontNormal.cacheEntryCount() > kPressureEntriesPerFont ||
             m_fontSmall.cacheEntryCount() > kPressureEntriesPerFont ||
             m_fontNormal.cacheBytes() > kPressureBytesPerFont ||
             m_fontSmall.cacheBytes() > kPressureBytesPerFont);
        // waitIdle + trim is ~100ms. Keep it off navigation frames; memory
        // pressure still trims immediately so Settings labels can allocate.
        const bool browseBusy = holdHomeBrowseHeavyWork()
            || app().input().hasUserActivity();
        if ((requested || usefulPressureTrim) && !(browseBusy && !memoryPressure)) {
            DebugLog::log(
                "[text-cache] maintenance requested=%d pressure=%d gpu=%llu/%llu text=%zu entries=%zu",
                requested ? 1 : 0, memoryPressure ? 1 : 0,
                static_cast<unsigned long long>(gpu.imageMemoryUsed()),
                static_cast<unsigned long long>(gpu.imageMemoryBudget()),
                textBytesBefore,
                m_fontNormal.cacheEntryCount() + m_fontSmall.cacheEntryCount());
            // If no cached texture remains, merely acknowledge the request.
            // This avoids an idle-wait loop when non-text artwork alone has
            // consumed all available image memory.
            if (textBytesBefore > 0)
                gpu.waitIdle();
            if (memoryPressure) {
                // A failed allocation means the fixed pressure target was not
                // enough. Halve both caches on each request until enough room
                // exists; a passive pressure trim keeps the normal 32/1 MiB
                // target instead.
                const std::size_t normalEntries = requested
                    ? m_fontNormal.cacheEntryCount() / 2
                    : kPressureEntriesPerFont;
                const std::size_t smallEntries = requested
                    ? m_fontSmall.cacheEntryCount() / 2
                    : kPressureEntriesPerFont;
                const std::size_t normalBytes = requested
                    ? m_fontNormal.cacheBytes() / 2
                    : kPressureBytesPerFont;
                const std::size_t smallBytes = requested
                    ? m_fontSmall.cacheBytes() / 2
                    : kPressureBytesPerFont;
                m_fontNormal.trimCache(
                    std::min(normalEntries, kPressureEntriesPerFont),
                    std::min(normalBytes, kPressureBytesPerFont));
                m_fontSmall.trimCache(
                    std::min(smallEntries, kPressureEntriesPerFont),
                    std::min(smallBytes, kPressureBytesPerFont));
            } else {
                m_fontNormal.trimCache();
                m_fontSmall.trimCache();
            }
            if (textBytesBefore > 0)
                app().renderer().reclaimReleasedTextureSlotsAfterIdle();
            DebugLog::log(
                "[text-cache] maintenance done gpu=%llu/%llu text=%zu entries=%zu",
                static_cast<unsigned long long>(gpu.imageMemoryUsed()),
                static_cast<unsigned long long>(gpu.imageMemoryBudget()),
                m_fontNormal.cacheBytes() + m_fontSmall.cacheBytes(),
                m_fontNormal.cacheEntryCount() + m_fontSmall.cacheEntryCount());
        }
    }
#endif

    // Idle drip: unbound streamer slots keep MemBlocks for reuse (~25 MiB in
    // soaks). After quiet HOME browsing, retire one per frame — skip splash /
    // morph / soft-land / FT lite (those paths manage GPU explicitly).
    if (m_grid) {
        const int page = preferSingleRowPosters()
            ? std::max(0, m_grid->focusedGlobalIndex())
            : m_grid->currentPage();
        const int focus = m_grid->focusedGlobalIndex();
        if (page != m_streamerIdleLastPage || focus != m_streamerIdleLastFocus) {
            m_streamerIdleLastPage = page;
            m_streamerIdleLastFocus = focus;
            m_streamerIdleSec = 0.f;
        } else {
            m_streamerIdleSec += dt;
        }
        const bool streamerBusy = m_iconStreamer.softLandingActive()
            || leaveSplashActive()
            || m_frameTapLightActive
            || m_ftHeadroomHoldActive
            || (m_grid->isLayoutMorphing())
            || m_layoutTransition.kind != LayoutTransitionKind::Idle;
        if (!streamerBusy && m_streamerIdleSec >= kStreamerIdleReleaseSec) {
            if (m_iconStreamer.releaseUnusedGpuMemoryDrip(1) > 0)
                m_streamerIdleSec = kStreamerIdleReleaseSec; // keep dripping
            else
                m_streamerIdleSec = 0.f; // nothing left; wait for next idle
        }
    }

    syncSteamGridDb();

    // Dynamic-line navigation owns a small internal focus manager. Depending
    // on the route transition, its selected icon can change without producing
    // another global focus callback. Synchronise the artwork from that source
    // of truth while HOME is active; showTitle() is a no-op when unchanged.
    // Skip during prefetch — presentationLayoutMode() still guards, but avoid
    // any chance of enabling single-row hero while the grid is on screen.
    if (m_layoutTransition.kind != LayoutTransitionKind::PrefetchThenMorph
        && m_navigator.route() == switchu::navigation::Route::Home
        && !(m_dialog && m_dialog->isActive())
        && !(m_quickSettings && m_quickSettings->isActive())
        && !(m_textEntry && m_textEntry->isActive())
        && !(m_settings && m_settings->isActive())
        && !(m_themeShop && m_themeShop->isActive())
        && !(m_gameOptions && m_gameOptions->isActive())
        && !(m_folderOptions && m_folderOptions->isActive())
        && !(m_userSelect && m_userSelect->isActive())) {
        // Keep hero GPU freed while Frame Tap maps its capture memory (~8 MiB);
        // a connected viewer alone keeps the focused hero (neighbour preload
        // stays paused below).
        if (!frameTapArtSuppressed()) {
            // It rebuilt the neighbour list and logo area every frame: re-run
            // only when an input changes, plus a once-a-second safety net.
            BackdropSyncKey key;
            if (m_grid) {
                key.focus = m_grid->focusManager().current();
                key.focusIndex = m_grid->focusedGlobalIndex();
            }
            key.held = m_editMode ? m_editHeldTitleId : 0;
            key.layout = static_cast<int>(presentationLayoutMode());
            key.modelCount = m_model.count();
            key.edit = m_editMode;
            key.deferPreload = m_deferBackdropPreloadSec > 0.f;
            key.allowed = steamGridDbArtworkAllowedHere();
            m_backdropSyncSec += dt;
            if (!m_backdropSyncValid || !(key == m_lastBackdropSync)
                || m_backdropSyncSec >= 1.f) {
                m_lastBackdropSync = key;
                m_backdropSyncValid = true;
                m_backdropSyncSec = 0.f;
                showFocusedSteamGridDbArtwork();
            }
        } else {
            m_backdropSyncValid = false;
        }
        // Dynamic-line focus can move without a global focus callback — warm
        // folder peeks from the grid's source of truth the same way.
        if (m_grid && preferSingleRowPosters()
            && presentationLayoutMode() == AppLayoutMode::DynamicLine
            && !leaveSplashActive()) {
            const int focus = m_grid->focusedGlobalIndex();
            if (!frameTapArtSuppressed()
                && focus != m_lastFolderPeekWarmFocus
                && focus >= 0 && focus < m_model.count()
                && m_model.at(focus).isFolder()) {
                m_lastFolderPeekWarmFocus = focus;
                warmFolderPeeksAroundFocus(1);
            }
        }
        // Grid: page turns (and streamer churn) own the warm — not focus.
        // Focus used to cold-load radius 2 and made peeks "pop in" in bunches.
        if (m_grid && m_appLayoutMode == AppLayoutMode::Grid
            && !preferSingleRowPosters()
            && !leaveSplashActive()
            && !frameTapArtSuppressed()) {
            const int page = m_grid->currentPage();
            if (page != m_lastFolderCoverWarmPage) {
                warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
                m_pendingFolderCoverFill = true;
                m_pendingFolderCoverNext = 0;
                m_pendingFolderCoverSkipRadius = -1;
            }
        }
    }

    pumpFolderPeekComposites();
    trimFolderArtCachesDrip();

    if (m_deferBackdropPreloadSec > 0.f)
        m_deferBackdropPreloadSec = std::max(0.f, m_deferBackdropPreloadSec - dt);
    if (m_returnPreloadPaceSec > 0.f) {
        m_returnPreloadPaceSec = std::max(0.f, m_returnPreloadPaceSec - dt);
        if (m_returnPreloadPaceSec <= 0.f && m_steamGridDbBackdrop)
            m_steamGridDbBackdrop->setPreloadMinInterval(0.35f);
    }
    if (m_steamGridDbBackdrop) {
        // Pause neighbour hero warm while the user is navigating; focused art
        // still updates via showTitle above.
        const bool paceWindow = m_returnPreloadPaceSec > 0.f
            || m_deferBackdropPreloadSec > 0.f
            || m_iconStreamer.softLandingActive();
        const bool browsing = m_streamerIdleSec < 0.45f
            || app().input().hasUserActivity();
        m_steamGridDbBackdrop->setPreloadPaused(
            m_frameTapLightActive
            || (paceWindow && browsing));
        // Hero decode finishes async — re-check contrast when art lands/clears.
        updateHeroAwareChrome();
    }

    // Own borrowed folder peeks before IconStreamer overwrites those GPU slots
    // with posters. Prefer spreading decode across the morph; drain any
    // remainder before the post-morph neighbour burst. Never stack peek work
    // on a stressed frame or after IconStreamer already uploaded this tick.
    if (m_grid && !m_folderPeekBorrowed.empty()
        && (preferSingleRowPosters() || m_appLayoutMode == AppLayoutMode::Grid)) {
        const bool morphing = m_grid->isLayoutMorphing();
        int budget = morphing ? 2 : (m_pendingNeighborArtBurst ? 4 : 1);
        if (m_iconStreamer.lastUploadsThisFrame() > 0)
            budget = 0;
        if (budget > 0 && promoteBorrowedFolderPeeks(budget) > 0) {
            applyFolderCoversToIcons(m_grid->focusedGlobalIndex(),
                                    std::min(4, budget + 1));
        }
    }

    if (m_retainLayoutFlipFocus)
        restoreLayoutFlipFocusIfNeeded();

    if (m_pendingNeighborArtBurst && m_grid && !m_grid->isLayoutMorphing()) {
        // Last chance: do not let onPageChanged recycle textures still aliased
        // by folder peek stacks. Cap the drain so it cannot hitch the land frame.
        if (!m_folderPeekBorrowed.empty()
            && (preferSingleRowPosters() || m_appLayoutMode == AppLayoutMode::Grid)
            && m_iconStreamer.lastUploadsThisFrame() == 0) {
            if (promoteBorrowedFolderPeeks(8) > 0)
                applyFolderCoversToIcons(m_grid->focusedGlobalIndex(), 4);
        }
        // Keep the burst armed until borrowed peeks are owned. Recycling
        // streamer slots while a folder stack still aliases them is a GPU
        // use-after-free. Skip only the recycle this frame; the rest of the
        // update must still run.
        if (m_folderPeekBorrowed.empty()) {
            m_pendingNeighborArtBurst = false;
            // Far folder peeks only — nearby warm radius already applied on commit.
            m_pendingFolderCoverFill = true;
            m_pendingFolderCoverNext = 0;
            // Keep whatever skip radius the commit/sync path armed.
            // No startBurst — neighbours often already warmed during the morph.
            int page = 0, pageSize = 1;
            if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
                page = std::max(0, m_grid->focusedGlobalIndex());
                pageSize = 1;
            } else {
                page = m_grid->currentPage();
                pageSize = std::max(1, m_grid->iconsPerPage());
            }
            streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                         m_grid->allIcons());
            // Streamer page churn can drop folder faces; re-warm the visible set.
            if (preferSingleRowPosters()) {
                applyFolderCoversToIcons(m_grid->focusedGlobalIndex(), 4,
                                         /*allowColdLoad=*/false);
                m_pendingFolderCoverFill = true;
                m_pendingFolderCoverSkipRadius = 0;
            } else {
                warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
                m_pendingFolderCoverFill = true;
                m_pendingFolderCoverSkipRadius = -1;
            }
        }
    }

    // Composites: disk/async — do not wait on soft-land / hero preload.
    if (m_folderCoverFillDelayFrames > 0
        && !leaveSplashActive()
        && m_deferredInitialAssetFrames <= 0) {
        --m_folderCoverFillDelayFrames;
        if (m_folderCoverFillDelayFrames == 0) {
            m_pendingFolderCoverFill = true;
            m_pendingFolderCoverNext = 0;
            ensureFolderCoverFillDoneSize();
            // Do not fake-mark a skip radius as filled — that left blank peeks
            // sticky until focus. Cold-warm the visible page, then drip the rest.
            if (m_appLayoutMode == AppLayoutMode::Grid && !preferSingleRowPosters())
                warmFolderCoversOnCurrentPage(/*allowColdLoad=*/true);
            else if (m_grid)
                applyFolderCoversToIcons(m_grid->focusedGlobalIndex(), 4,
                                         /*allowColdLoad=*/false);
            DebugLog::log("[leave] folder peek fill armed after delay (outward from focus)");
        }
    }

    // Outward fill from live focus; composites attach via pump when baked.
    // Grid: 1 folder/frame (each may still cold-load up to 2 peeks). Was 4 and
    // hitching ~300ms/frame on dense folder libraries (#251). Single-row: 1.
    if (m_pendingFolderCoverFill && m_grid
        && m_deferredInitialAssetFrames <= 0
        && m_folderCoverFillDelayFrames <= 0
        && !leaveSplashActive()
        // Never cold-load folder art mid-morph: the transition is exactly when
        // frames must stay cheap. The post-morph arm restarts the walk.
        && !m_grid->isLayoutMorphing()
        && !holdHomeBrowseHeavyWork()) {
        const int focus = m_grid->focusedGlobalIndex();
        const int budget = 1;
        prefetchFolderCoverDecodes(focus, 2);
        for (int n = 0; n < budget; ++n) {
            const int index = nextFolderCoverFillIndex(focus);
            if (index < 0) {
                m_pendingFolderCoverFill = false;
                break;
            }
            const std::uint64_t pseudoKey = m_model.at(index).titleId;
            const std::uint64_t coverKey = m_model.at(index).folderCoverTitleId;
            const auto stillDecoding = [this](std::uint64_t key) {
                const auto it = m_folderCoverPrefetch.find(key);
                return it != m_folderCoverPrefetch.end()
                    && !it->second->done.load(std::memory_order_acquire);
            };
            const bool decoding = stillDecoding(pseudoKey)
                || (coverKey != 0 && stillDecoding(coverKey));
            // Still decoding on a worker: look again next frame instead of
            // duplicating the work on the main thread.
            if (decoding)
                break;
            applyFolderCoversToIcons(index, 0);
            m_folderCoverPrefetch.erase(pseudoKey);
            if (coverKey != 0)
                m_folderCoverPrefetch.erase(coverKey);
        }
    }

    if (m_folderCaptureReady)
        openCapturedFolder();

    // Periodically re-check whether the automatic day/night theme should switch.
    // Cheap: ClockService::refresh() is cached and shared with the clock widget.
    if (m_autoTheme.mode() != switchu::services::AutoThemeMode::Off) {
        pollGeoLocationFetch();
        maybeFetchGeoLocation();
        m_autoThemeCheckTimer += dt;
        if (m_autoThemeCheckTimer >= 30.f) {
            m_autoThemeCheckTimer = 0.f;
            evaluateAutoTheme(false);
        }
    }

    if (m_config.actionHintStyle != "panel")
        syncHintCapsules(dt);

    if (m_grid) { // smooth animation of the page arrow center position
        const nxui::Rect gr = m_grid->rect();
        const float target = gr.y + gr.height * 0.5f;
        if (!m_arrowCenterInit) {
            m_arrowCenterInit = true;
            m_arrowCenterY.setImmediate(target);
        } else if (std::abs(m_arrowCenterY.target() - target) > 0.5f) {
            m_arrowCenterY.set(target, 0.28f, nxui::Easing::outCubic);
        }
    }

    {
        const bool paging = pagingAvailable();
        const int page = m_grid ? m_grid->currentPage() : 0;
        const int total = m_grid ? m_grid->totalPages() : 1;
        auto step = [dt](PageArrowAnim& a, bool visible) {
            const float d = dt / kPageArrowFade;
            a.show = std::clamp(a.show + (visible ? d : -d), 0.f, 1.f);
            a.press = std::max(0.f, a.press - dt / kPageArrowKick);
        };
        m_addPageMode = addPageAvailable();
        // Chevrons honor showPageArrows; add-page (+) still uses the right slot.
        // Snap show to 0 when hidden so a page-kick press cannot flash residue.
        const bool wrapPages = infiniteScrollActive() && total > 1;
        const bool showLeft = paging && m_config.showPageArrows
            && (page > 0 || wrapPages);
        const bool showRightChevron =
            paging && m_config.showPageArrows
            && (page < total - 1 || wrapPages);
        step(m_arrowAnimLeft, showLeft);
        if (!showLeft)
            m_arrowAnimLeft.show = 0.f;
        step(m_arrowAnimRight, showRightChevron || m_addPageMode);
        if (!showRightChevron && !m_addPageMode)
            m_arrowAnimRight.show = 0.f;

        {
            const float d = dt / kPageArrowFade;
            const bool showDelete = deletePageAvailable();
            m_deletePageShow = std::clamp(
                m_deletePageShow + (showDelete ? d : -d), 0.f, 1.f);
            if (!showDelete) {
                m_touchDeletePage = false;
                m_deletePageHold = 0.f;
                m_deletePageMinusArmed = false;
            }
        }

        if (m_addPageMode) {
            const bool holding = m_addPageTouchHold
                              || app().input().isHeld(nxui::Button::ZR);
            if (holding) {
                m_addPageHold = std::min(1.f, m_addPageHold + dt / kAddPageHoldDur);
                if (m_addPageHold >= 1.f) {
                    m_addPageHold = 0.f;
                    m_addPageTouchHold = false;
                    createPage();
                }
            } else {
                m_addPageHold = std::max(0.f, m_addPageHold - dt / (kAddPageHoldDur * 0.4f));
            }
        } else {
            m_addPageHold = 0.f;
            m_addPageTouchHold = false;
        }

        // Hold Minus (Select) on an empty page to open the delete-page menu —
        // matches the on-screen − control. Short Minus still switches view.
        // While the delete (or any) dialog is open, ignore Minus entirely so a
        // press cannot flip layout under the modal.
        if (deletePageAvailable()
            && !(m_dialog && m_dialog->isActive())
            && !(m_contextMenu && m_contextMenu->isActive())
            && !(m_homeLayoutMenu && m_homeLayoutMenu->isActive())) {
            if (app().input().isDown(nxui::Button::Minus)
                && !app().input().isDown(nxui::Button::Plus))
                m_deletePageMinusArmed = true;
            const bool holdingMinus = m_deletePageMinusArmed
                && app().input().isHeld(nxui::Button::Minus)
                && !app().input().isDown(nxui::Button::Plus);
            if (holdingMinus) {
                m_deletePageHold = std::min(1.f, m_deletePageHold + dt / kAddPageHoldDur);
                if (m_deletePageHold >= 1.f) {
                    m_deletePageHold = 0.f;
                    m_deletePageMinusArmed = false;
                    showDeletePageDialog();
                }
            } else {
                if (m_deletePageMinusArmed && app().input().isUp(nxui::Button::Minus)
                    && m_deletePageHold < 0.35f) {
                    // Short tap: same as normal Minus — switch grid view.
                    toggleAppLayoutMode();
                }
                m_deletePageHold = std::max(0.f,
                    m_deletePageHold - dt / (kAddPageHoldDur * 0.4f));
                if (!app().input().isHeld(nxui::Button::Minus))
                    m_deletePageMinusArmed = false;
            }
        } else {
            m_deletePageHold = 0.f;
            m_deletePageMinusArmed = false;
        }
    }

    const bool sliding = m_grid && m_grid->isTransitioning();
    if (sliding != m_gridSliding) {
        m_gridSliding = sliding;
        if (sliding) {
            if (m_cursor) m_cursor->setVisible(false);
        } else {
            snapCursorToFocus();
        }
    }
#ifdef SWITCHU_DEBUG_UI
    if (m_debugOverlay) {
        m_debugOverlay->setDeltaTime(dt);
        m_debugOverlay->setFrameHealth(m_frameHealth.averageMs(),
                                       m_frameHealth.lastMs(),
                                       m_frameHealth.hitchInWindow(),
                                       m_frameHealth.soft(),
                                       m_frameHealth.stressed());
    }
#endif

    syncSoftwareDeletion();

    if (!m_accessibilityReady && m_accessibilityFuture.valid() &&
        m_accessibilityFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            m_accessibilityFuture.get();
            m_accessibilityReady = true;
            DebugLog::log("[init] accessibility background task completed");
        } catch (const std::exception& ex) {
            DebugLog::log("[init] accessibility task failed: %s", ex.what());
        } catch (...) {
            DebugLog::log("[init] accessibility task failed: unknown exception");
        }
    }

    updateLayoutTransition(dt);

    int streamPage = 0;
    int streamPageSize = 1;
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        layoutPrefetchWindow(streamPage, streamPageSize);
    else if (m_grid && m_appLayoutMode == AppLayoutMode::DynamicLine) {
        streamPage = std::max(0, m_grid->focusedGlobalIndex());
        streamPageSize = 1;
    } else if (m_grid) {
        streamPage = m_grid->currentPage();
        streamPageSize = m_grid->iconsPerPage();
    }
    // Don't upload during splash Fade — HOME punch / close dissolve need steady dt.
    if (m_grid && m_appLayoutMode != AppLayoutMode::DynamicLine) {
        const bool slidingNow = m_grid->isTransitioning();
        m_iconStreamer.setRetainedPage(slidingNow ? m_grid->slideSourcePage() : -1);
        // Slide just finished: drop the outgoing page now that it is off screen.
        if (!slidingNow && m_iconGridSlideActive && m_deferredInitialAssetFrames == 0
            && m_layoutTransition.kind == LayoutTransitionKind::Idle
            && m_leaveSplashPhase != LeaveSplashPhase::Fade) {
            streamerOnPageChanged(streamPage, streamPageSize,
                                         app().gpu(), app().renderer(),
                                         m_grid->allIcons());
        }
        m_iconGridSlideActive = slidingNow;
    } else {
        m_iconStreamer.setRetainedPage(-1);
        m_iconGridSlideActive = false;
    }
    if (m_deferredInitialAssetFrames == 0 && m_grid && m_iconStreamer.needsVisibleLoads(
            streamPage, streamPageSize)
        && m_layoutTransition.kind == LayoutTransitionKind::Idle
        && m_leaveSplashPhase != LeaveSplashPhase::Fade) {
        streamerOnPageChanged(streamPage, streamPageSize,
                                     app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }

    if (m_deferredProfileListFuture.valid() &&
        m_deferredProfileListFuture.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready) {
        try {
            m_deferredProfileListFuture.get();
            if (m_deferredProfileList) {
                m_pendingProfileUids = std::move(m_deferredProfileList->uids);
                m_pendingProfileIndex = 0;
                m_deferredProfileFrames = 1;
                DebugLog::log("[profiles] deferred accountListAllUsers rc=0x%X count=%d",
                              m_deferredProfileList->result,
                              static_cast<int>(m_pendingProfileUids.size()));
                if (m_pendingProfileUids.empty())
                    finishProfileLoading();
            }
        } catch (const std::exception& ex) {
            DebugLog::log("[profiles] deferred enumeration failed: %s", ex.what());
            finishProfileLoading();
        } catch (...) {
            DebugLog::log("[profiles] deferred enumeration failed: unknown exception");
            finishProfileLoading();
        }
        m_deferredProfileList.reset();
    }

    if (m_configSaveDeferred && m_configSaveFuture.valid()
        && m_configSaveFuture.wait_for(std::chrono::seconds(0))
            == std::future_status::ready) {
        try { m_configSaveFuture.get(); } catch (...) {}
        m_configSaveDeferred = false;
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
    }

    if (m_deferredProfileFrames > 0) {
        --m_deferredProfileFrames;
    } else if (m_pendingProfileIndex < m_pendingProfileUids.size()) {
        const bool visibleIconsBusy = m_grid && m_iconStreamer.needsVisibleLoads(
            streamPage, streamPageSize);
        if (!visibleIconsBusy)
            loadNextProfile();
    }

    if (m_returnFadeTimer > 0.f)
        m_returnFadeTimer = std::max(0.f, m_returnFadeTimer - dt);
    if (m_tutorialStartupFadeTimer > 0.f)
        m_tutorialStartupFadeTimer = std::max(0.f, m_tutorialStartupFadeTimer - dt);
    if (m_tutorialStartupFadeDeadlineTick != 0 &&
        armGetSystemTick() >= m_tutorialStartupFadeDeadlineTick) {
        m_tutorialStartupFadeTimer = 0.f;
        m_tutorialStartupFadeDeadlineTick = 0;
    }

    if (m_launchAnim && m_launchAnim->isPlaying()) { // fade out music while the launch animation is playing
        const float t = m_launchAnim->musicFadeProgress();
        m_audio.setMusicFade(1.f - nxui::Easing::outQuad(t));
        m_musicFadeActive = true;
        if (t >= 0.98f && m_audio.isPlaying()) {
            persistMusicPlaybackState();
            m_audio.pause();
        }
    } else if (m_musicFadeActive) { // cancel fade if the animation was interrupted
        m_musicFadeActive = false;
        m_audio.setMusicFade(1.f);
    }

    if (m_audioStarted)
        m_audio.update(dt);

    if (m_quickSettings && m_quickSettings->isActive())
        m_quickSettings->refreshMusicState();

    syncThemePackageTransfer();
    retryPendingBackgroundImage();

    // Pause GPU work during leave-splash Fade (smooth punch / dissolve).
    // During Hold, drain immediately and load grid + sidebar under the opaque
    // cover so HOME/Close don't reveal empty tiles or blank side panel icons.
    if (m_deferredInitialAssetFrames > 0
        && m_leaveSplashPhase != LeaveSplashPhase::Fade
        && m_fastReturnStartupTick == 0) {
        if (m_leaveSplashPhase == LeaveSplashPhase::Hold)
            m_deferredInitialAssetFrames = 1;
        --m_deferredInitialAssetFrames;
        if (m_deferredInitialAssetFrames == 0) {
            DebugLog::log("[init] deferred initial icon/sidebar uploads start");
            auto stageStart = std::chrono::steady_clock::now();
            auto stageMs = [&stageStart]() {
                const auto now = std::chrono::steady_clock::now();
                const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - stageStart).count());
                stageStart = now;
                return ms;
            };
            if (m_deferredStaticTextures) {
                m_deferredStaticTextures = false;
                loadStaticTextures();
            }
            const long staticMs = stageMs();
            if (m_grid) {
                int page = 0, pageSize = 1;
                if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
                    page = std::max(0, m_grid->focusedGlobalIndex());
                    pageSize = 1;
                } else {
                    page = m_grid->currentPage();
                    pageSize = std::max(1, m_grid->iconsPerPage());
                }
                streamerOnPageChanged(page, pageSize,
                                             app().gpu(), app().renderer(),
                                             m_grid->allIcons());
            }
            const long gridMs = stageMs();
            // Hitch is fine under opaque Hold; empty sidebars after fade are not.
            reloadSidebarIcons();
            m_leaveSplashPendingSidebarReload = false;
            DebugLog::log("[return] deferred uploads static=%ldms grid=%ldms sidebar=%ldms",
                          staticMs, gridMs, stageMs());
            DebugLog::log("[init] deferred initial icon/sidebar uploads done");
        }
    }

    if (m_returnSnapshotSettleSec > 0.f && m_deferredInitialAssetFrames == 0
        && m_fastReturnStartupTick == 0 && !leaveSplashActive()) {
        m_returnSnapshotSettleSec -= dt;
        if (m_returnSnapshotSettleSec <= 0.f) {
            m_returnSnapshotSaveWaiting = true;
            m_returnSnapshotSaveFuture = m_threadPool.submit([]() {
                switchu::return_snapshot::finish();
            });
        }
    }
    // Rewrite the snapshot only once music has resumed and close-return has
    // settled, so the write doesn't compete with them for the SD card.
    if (m_returnSnapshotSaveWaiting
        && (!m_returnSnapshotSaveFuture.valid()
            || m_returnSnapshotSaveFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        if (!switchu::return_snapshot::savePending()) {
            m_returnSnapshotSaveWaiting = false;
        } else {
            const bool audioBusy = (m_audioInitPending && !m_launcher.appHasForeground())
                || m_audioFuture.valid() || m_audioPlaybackRestorePending
                || m_audioSeekAfterHoldoff || m_wakeMusicResumeFrames > 0
                || (m_audioStarted && m_audio.seekInProgress());
            const bool busy = audioBusy || m_themePresetScanFuture.valid() || heavyReturnPace()
                || m_returnPreloadPaceSec > 0.f || leaveSplashActive();
            m_returnSnapshotWaitSec += dt;
            m_returnSnapshotQuietSec = busy ? 0.f : m_returnSnapshotQuietSec + dt;
            if (m_returnSnapshotQuietSec >= 1.f || m_returnSnapshotWaitSec >= 30.f) {
                m_returnSnapshotSaveWaiting = false;
                if (audioBusy)
                    switchu::return_snapshot::cancelSave();
                else
                    m_returnSnapshotSaveFuture = m_threadPool.submit([]() {
                        switchu::return_snapshot::save();
                    });
            }
        }
    }

    // Warm the poster-presence cache off-thread once the first frames are out,
    // so the first grid<->row switch doesn't stat every title on the UI thread.
    // Close-return keeps SD free while browse soft-lands / paced preload runs.
    if (m_heavyAppExitReturn && !leaveSplashActive()
        && m_returnPreloadPaceSec <= 0.f
        && !m_iconStreamer.softLandingActive()) {
        m_heavyAppExitReturn = false;
        DebugLog::log("[leave] heavy app-exit settled");
    }
    if (m_lowMemoryHomeReturn && !leaveSplashActive()
        && m_returnPreloadPaceSec <= 0.f
        && !m_iconStreamer.softLandingActive()
        && m_ftRemountBrowseRestored) {
        m_lowMemoryHomeReturn = false;
        DebugLog::log("[leave] low-memory HOME return settled");
    }
    const bool closeReturnSettling = heavyReturnPace()
        && (m_returnPreloadPaceSec > 0.f || m_iconStreamer.softLandingActive()
            || (m_lowMemoryHomeReturn && !m_ftRemountBrowseRestored));
    if (!m_posterPresenceWarmStarted && m_deferredInitialAssetFrames == 0
        && !leaveSplashActive() && m_model.count() > 0
        && !closeReturnSettling) {
        m_posterPresenceWarmStarted = true;
        std::vector<std::uint64_t> ids;
        ids.reserve(static_cast<std::size_t>(m_model.count()));
        for (int i = 0; i < m_model.count(); ++i) {
            const auto id = m_model.at(i).titleId;
            if (id != 0)
                ids.push_back(id);
        }
        (void)m_threadPool.submit([ids = std::move(ids)]() {
            SteamGridDbManager::warmPosterPresence(ids);
        });
    }

    // Pre-scan installed themes / icon packs off-thread once HOME has settled
    // (music restore done) so the first Theme Shop open doesn't walk the SD card.
    pollThemePresetScan();
    if (!m_themeShopScanWarmStarted && m_posterPresenceWarmStarted
        && !m_audioPlaybackRestorePending && !m_audioSeekAfterHoldoff
        && !m_themePresetScanFuture.valid()
        && !m_allPresets.empty()
        && !m_lowMemoryHomeReturn) {
        if (m_themeShopScanWarmDelay > 0)
            --m_themeShopScanWarmDelay;
        else
            warmThemeShopScan();
    }

    // Public HTTPS clock sync once per console boot (quiet; bounded offline retries).
    if (m_config.webClockSyncEnabled && !m_webClockBootSyncStarted) {
        if (leaveSplashActive() || m_deferredInitialAssetFrames > 0) {
            m_webClockBootSyncDelayFrames =
                std::max(m_webClockBootSyncDelayFrames, 90);
        } else if (m_webClockBootSyncDelayFrames > 0) {
            --m_webClockBootSyncDelayFrames;
        } else if (!themeshop::http::isInternetReadyForHttp()) {
            constexpr int kMaxOfflineChecks = 5;
            if (++m_webClockBootInternetChecks >= kMaxOfflineChecks) {
                m_webClockBootSyncStarted = true;
                DebugLog::log("[boot] public web clock sync skipped (offline)");
            } else {
                m_webClockBootSyncDelayFrames = 300;
            }
        } else {
            m_webClockBootSyncStarted = true;
            createSettings();
            if (m_settings) {
                m_settings->setWebClockSyncState(true);
                DebugLog::log("[boot] starting public web clock sync");
                m_settings->startWebClockSync(true);
            }
        }
    }
    // Quiet SwitchU release check once per boot (About toggle; default on).
    if (m_config.checkForUpdatesEnabled && !m_updateBootCheckStarted) {
        if (leaveSplashActive() || m_deferredInitialAssetFrames > 0) {
            m_updateBootCheckDelayFrames =
                std::max(m_updateBootCheckDelayFrames, 120);
        } else if (m_updateBootCheckDelayFrames > 0) {
            --m_updateBootCheckDelayFrames;
        } else if (!themeshop::http::isInternetReadyForHttp()) {
            constexpr int kMaxOfflineChecks = 5;
            if (++m_updateBootInternetChecks >= kMaxOfflineChecks) {
                m_updateBootCheckStarted = true;
                DebugLog::log("[boot] SwitchU update check skipped (offline)");
            } else {
                m_updateBootCheckDelayFrames = 300;
            }
        } else {
            m_updateBootCheckStarted = true;
            createSettings();
            if (m_settings) {
                m_settings->setCheckForUpdatesState(
                    m_config.checkForUpdatesEnabled,
                    m_config.dismissedUpdateVersion);
                DebugLog::log("[boot] starting SwitchU update check");
                m_settings->startUpdateCheck(true);
            }
        }
    }
    if (m_settings) {
        m_settings->pollClockSync();
        m_settings->pollClockVerify();
        m_settings->pollUpdateCheck();
    }

    // Finish music start only after leave-splash + deferred assets. Doing
    // Mix_PlayMusic/seek in the same burst as sidebar/icon GPU uploads was
    // freezing AppletReturn (menu.log stopped right after deferred uploads).
    if (m_audioPlaybackRestorePending
        && m_audioStarted
        && !leaveSplashActive()
        && m_deferredInitialAssetFrames == 0) {
        if (m_audioPlaybackRestoreDelayFrames > 0)
            --m_audioPlaybackRestoreDelayFrames;
        if (m_audioPlaybackRestoreDelayFrames == 0) {
            DebugLog::log("[boot] restoring music playback");
            m_audioPlaybackRestorePending = false;
            if (m_audio.reconcileResumeConfig(m_config.musicTrackIndex,
                                              m_config.musicPositionSeconds,
                                              m_config.musicTrackKey,
                                              m_config.musicPlaylistOrder)) {
                DebugLog::log(
                    "[boot] music resume config reconciled key=%s index=%d pos=%.2f order=%zu",
                    m_config.musicTrackKey.c_str(),
                    m_config.musicTrackIndex,
                    m_config.musicPositionSeconds,
                    m_config.musicPlaylistOrder.size());
                if (!m_config.musicPlaylistOrder.empty())
                    m_audio.applyPlaylistOrder(m_config.musicPlaylistOrder);
                m_config.save();
            }
            DebugLog::log(
                "[boot] music restore target key=%s index=%d pos=%.2f enabled=%d resumePos=%d",
                m_config.musicTrackKey.c_str(),
                m_config.musicTrackIndex,
                m_config.musicPositionSeconds,
                m_config.musicEnabled ? 1 : 0,
                m_config.musicResumePosition ? 1 : 0);
            m_audio.setResumePositionEnabled(m_config.musicResumePosition);
            PerfProbe probeRestore("boot.music restorePlaybackState", 15);
            m_audio.restorePlaybackState(m_config.musicTrackIndex,
                                         m_config.musicPositionSeconds,
                                         m_config.musicEnabled,
                                         m_config.musicTrackKey);
            // Hard seeks run from AudioManager::update after a short warm-up so
            // Mix_SetMusicPosition is not on the splash/GPU-upload frame (deep
            // MP3 seeks have frozen AppletReturn). Unsafe seeks are dropped
            // inside sanitizeResumeSeekUnlocked — resume still picks the track.
            m_audioSeekAfterHoldoff = m_audio.hasDeferredSeek();
            DebugLog::log("[boot] music playback restore returned deferredSeek=%d",
                          m_audio.hasDeferredSeek() ? 1 : 0);
        }
    } else if (m_audioSeekAfterHoldoff
               && !leaveSplashActive()
               && !m_audio.hasDeferredSeek()) {
        DebugLog::log("[boot] deferred music seek settled");
        m_audioSeekAfterHoldoff = false;
    }

    // Keep the SD card free for the first HOME art on a fast return.
    if (m_audioInitPending && m_deferredInitialAssetFrames == 0) {
        if (m_launcher.appHasForeground()) {
            if (!m_audioHeldLogged) {
                m_audioHeldLogged = true;
                DebugLog::log("[audio] held back: an application still has foreground");
            }
        } else {
            m_audioInitPending = false;
            DebugLog::log("[audio] no foreground application; starting audio subsystem");
            m_audioFuture = m_threadPool.submit([this]() {
                m_audio.initialize();
                m_availablePresets = scanAvailablePresets();
                if (!isPackageSoundPreset(m_config.soundPreset) &&
                    m_config.soundPreset != kBuiltInSoundPreset) {
                    DebugLog::log("[audio] preset '%s' is no longer shipped, falling back to '%s'",
                                  m_config.soundPreset.c_str(), kBuiltInSoundPreset);
                    m_config.soundPreset = kBuiltInSoundPreset;
                }
                loadSoundPreset(resolveSoundPresetId(m_config.soundPreset));
            });
        }
    }

    if (!m_audioStarted && m_audioFuture.valid() &&
        m_audioFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        DebugLog::log("[boot] audio future ready — applying volume/playlist (playback delayed)");
        PerfProbe probeAudioReady("boot.audio future apply", 15);
        m_audioFuture.get();
        m_audio.setVolume(m_config.musicVolume);
        m_audio.setSfxVolume(m_config.sfxVolume);
        m_audio.setResumePositionEnabled(m_config.musicResumePosition);
        m_audio.setShuffle(m_config.musicShuffle);
        m_audio.setRepeatMode(static_cast<MusicRepeatMode>(
            std::clamp(m_config.musicRepeatMode, 0, 2)));
        if (!m_config.musicPlaylistOrder.empty())
            m_audio.applyPlaylistOrder(m_config.musicPlaylistOrder);
        m_loadedSoundPreset = resolveSoundPresetId(m_config.soundPreset);
        m_audioStarted = true;
        m_audioPlaybackRestorePending = true;
        // Music was never the deferred spike — resume as soon as splash clears.
        m_audioPlaybackRestoreDelayFrames = 0;
        DebugLog::log("[init] Audio ready (deferred); playback restore armed delay=%d",
                      m_audioPlaybackRestoreDelayFrames);
    }

    if (m_presetChangePending && m_audioFuture.valid() &&
        m_audioFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_audioFuture.get();
        m_audio.setVolume(m_config.musicVolume);
        m_audio.setSfxVolume(m_config.sfxVolume);
        m_audio.setShuffle(m_config.musicShuffle);
        m_audio.setRepeatMode(static_cast<MusicRepeatMode>(
            std::clamp(m_config.musicRepeatMode, 0, 2)));
        if (!m_config.musicPlaylistOrder.empty())
            m_audio.applyPlaylistOrder(m_config.musicPlaylistOrder);
        // A preset change swaps the whole playlist, so the saved index/position
        // can point past the new tracks. Arm a delayed start — Mix_PlayMusic on
        // the same frame as theme Apply / shop GPU work has soft-locked (BOTW).
        m_audio.restorePlaybackState(0, 0.f, /*playing=*/false);
        m_config.musicTrackIndex = 0;
        m_config.musicPositionSeconds = 0.f;
        m_config.musicTrackKey = m_audio.currentTrackKey();
        m_audioSeekAfterHoldoff = false;
        m_loadedSoundPreset = m_pendingSoundPreset.empty() ? resolveSoundPresetId(m_config.soundPreset)
                                                           : m_pendingSoundPreset;
        m_pendingSoundPreset.clear();
        m_presetChangePending = false;
        if (m_config.musicEnabled && m_audio.trackCount() > 0) {
            m_themeMusicStartPending = true;
            m_themeMusicStartDelayFrames = 8;
            m_themeMusicStartTrackIndex = 0;
        } else {
            m_themeMusicStartPending = false;
        }
        DebugLog::log("[audio] Preset change complete: %s (playArmed=%d)",
                      m_config.soundPreset.c_str(),
                      m_themeMusicStartPending ? 1 : 0);
    }

    if (m_themeMusicMergePending && m_audioFuture.valid() &&
        m_audioFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_audioFuture.get();
        m_themeMusicMergePending = false;
        persistMusicPlaybackState(false);
        m_config.save();
        const int startIdx = std::clamp(m_themeMusicMergeFirstIndex,
                                        0,
                                        std::max(0, m_audio.trackCount() - 1));
        if (m_themeMusicMergePlay && m_audio.trackCount() > m_themeMusicMergeFirstIndex) {
            m_themeMusicStartPending = true;
            m_themeMusicStartDelayFrames = 8;
            m_themeMusicStartTrackIndex = startIdx;
            DebugLog::log("[audio] theme music merge complete; play armed index=%d", startIdx);
        } else {
            DebugLog::log("[audio] theme music merge complete; play skipped");
        }
        m_themeMusicMergePlay = false;
    }

    if (m_themeMusicStartPending) {
        if (m_themeMusicStartDelayFrames > 0) {
            --m_themeMusicStartDelayFrames;
        } else {
            m_themeMusicStartPending = false;
            const int idx = std::clamp(m_themeMusicStartTrackIndex,
                                       0,
                                       std::max(0, m_audio.trackCount() - 1));
            if (m_audio.trackCount() > 0) {
                DebugLog::log("[audio] delayed theme music start index=%d", idx);
                m_audio.playTrackAt(idx);
                m_config.musicTrackIndex = idx;
                m_config.musicPositionSeconds = 0.f;
                m_config.musicTrackKey = m_audio.currentTrackKey();
                persistMusicPlaybackState(true);
            }
        }
    }

    if (m_settingsNeedRefresh && m_settings) {
        m_settingsNeedRefresh = false;
        m_settings->refreshTranslations();
    }

    if (m_pendingNetConnect) {
        m_pendingNetConnect = false;
        scheduleLeaveCapture([this]() { m_launcher.launchNetConnect(); });
        return;
    }

#ifdef SWITCHU_MENU
    {
        AppletStorage notifySt;
        while (R_SUCCEEDED(appletPopInteractiveInData(&notifySt))) {
            switchu::smi::DaemonNotification notif{};
            s64 sz = 0;
            appletStorageGetSize(&notifySt, &sz);
            if (sz >= (s64)sizeof(notif))
                appletStorageRead(&notifySt, 0, &notif, sizeof(notif));
            appletStorageClose(&notifySt);

            if (notif.magic != switchu::smi::kNotifyMagic) continue;
            DebugLog::log("[notify] msg=%u", (unsigned)notif.msg);

            switch (notif.msg) {
            case switchu::smi::MenuMessage::HomeRequest:
                // Already on the menu — dismiss open folders/overlays. Do not
                // reuse HomeButton: that path re-focuses a title and can reopen
                // the folder (and re-capture a dimmed frosted backdrop).
                m_sysMsg.pushAction(SysAction::HomeDismiss);
                break;
            case switchu::smi::MenuMessage::ApplicationExited:
                m_launcher.setAppRunning(false);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(0);
                m_launcher.clearTerminatePending();
                // Soft-land after Close Software — menu stayed resident, but the
                // closed title's teardown still fights icon/backdrop I/O.
                m_heavyAppExitReturn = true;
                m_deferBackdropPreloadSec = std::max(m_deferBackdropPreloadSec, 3.5f);
                m_returnPreloadPaceSec = std::max(m_returnPreloadPaceSec, 6.0f);
                if (m_grid)
                    m_iconStreamer.startSoftLanding(4.0f, 1, 3.0f, 2);
                if (m_steamGridDbBackdrop)
                    m_steamGridDbBackdrop->setPreloadMinInterval(0.70f);
                switchu::usb::mtpStart(); // HOME foreground again — optional MTP OK
                m_sysMsg.pushAction(SysAction::HomeButton);
                break;
            case switchu::smi::MenuMessage::ApplicationSuspended:
                m_launcher.setAppRunning(true);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(notif.app_id);
                switchu::usb::mtpStart(); // HOME foreground again — optional MTP OK
                m_sysMsg.pushAction(SysAction::HomeButton);
                break;
            case switchu::smi::MenuMessage::GameCardMountFailure:
                // payload = Horizon Result. Module 2 = FS; shown as Nintendo
                // formats it (2000+module)-(description), e.g. 2002-2674.
                if (m_dialog && !m_dialog->isActive()) {
                    const unsigned mod = static_cast<unsigned>(notif.payload & 0x1FFu);
                    const unsigned desc = static_cast<unsigned>((notif.payload >> 9) & 0x1FFFu);
                    char code[48]{};
                    std::snprintf(code, sizeof(code), "Error %04u-%04u", 2000u + mod, desc);
                    auto& i18n = nxui::I18n::instance();
                    const std::string message =
                        i18n.tr("gamecard.read_failed",
                                "The game card could not be read. Make sure it is fully "
                                "seated, then remove and reinsert it.") +
                        "\n" + code;
                    m_dialogReturnFocus = focusManager().current();
                    m_dialog->show(i18n.tr("gamecard.read_failed_title", "Game card"),
                                   message,
                                   {{i18n.tr("button.ok", "OK"), []() {}, true}},
                                   0, {});
                    focusManager().setFocus(m_dialog.get());
                }
                m_refreshQueued = true;
                m_deferredRefreshFrames = std::max(m_deferredRefreshFrames, 3);
                break;
            case switchu::smi::MenuMessage::AppRecordsChanged:
                m_refreshQueued = true;
                m_deferredRefreshFrames = std::max(m_deferredRefreshFrames, 3);
                break;
            case switchu::smi::MenuMessage::AppViewFlagsUpdate: {
                uint64_t tid = notif.app_id;
                uint32_t flags = notif.payload;
                bool wasInserted = false;
                for (const auto& entry : m_model.entries()) {
                    if (entry.titleId == tid) {
                        wasInserted = entry.isGameCardInserted();
                        break;
                    }
                }
                const bool nowInserted =
                    switchu::ns::viewHasFlag(flags, switchu::ns::AppViewFlag_IsGameCard) &&
                    switchu::ns::viewHasFlag(flags, switchu::ns::AppViewFlag_IsGameCardInserted);
                if (unifiedCartridgeEnabled()
                    && switchu::ns::viewHasFlag(flags, switchu::ns::AppViewFlag_IsGameCard)) {
                    m_refreshQueued = true;
                    m_deferredRefreshFrames = std::max(m_deferredRefreshFrames, 3);
                    break;
                }
                m_model.updateViewFlags(tid, flags);
                for (auto& icon : m_grid->allIcons()) {
                    if (icon->titleId() == tid) {
                        bool launchable = (flags == 0) ||
                            (flags & switchu::ns::AppViewFlag_CanLaunch);
                        icon->setNotLaunchable(!launchable);
                        icon->setIsGameCard(
                            flags & switchu::ns::AppViewFlag_IsGameCard);
                        break;
                    }
                }
                if (!wasInserted && nowInserted && m_openFolderId == 0 && !m_editMode &&
                    (!m_lockScreen || !m_lockScreen->isActive()) &&
                    (!m_settings || !m_settings->isActive()) &&
                    (!m_quickSettings || !m_quickSettings->isActive()) &&
                    (!m_themeShop || !m_themeShop->isActive()) &&
                    (!m_dialog || !m_dialog->isActive())) {
                    if (focusTitle(tid)) {
                        DebugLog::log("[gamecard] auto-focusing inserted gamecard 0x%016lX",
                                      static_cast<unsigned long>(tid));
                    }
                }
                break;
            }
            case switchu::smi::MenuMessage::BatteryStatusChanged: {
                const uint32_t percent = switchu::smi::batteryPayloadPercentage(notif.payload);
                const bool charging = switchu::smi::batteryPayloadCharging(notif.payload);
                applyConsoleBatteryStatus(static_cast<int>(percent), charging);
                DebugLog::log("[battery] daemon status percent=%u charging=%d",
                              (unsigned)percent,
                              charging ? 1 : 0);
                break;
            }
            case switchu::smi::MenuMessage::OperationModeChanged: {
                // Daemon processed AppletMessage_OperationModeChanged and sent
                // the fresh Console/Handheld value (menu libnx cache is stale).
                const int mode = static_cast<int>(notif.payload);
                DebugLog::log("[display] daemon operation mode -> %d (was %d)",
                              mode, m_lastOperationMode);
                m_lastOperationMode = mode;
                switchu::menu::applyScreenUnderscan(mode);
                applyHomeOrientationState(false);
                break;
            }
            case switchu::smi::MenuMessage::ShowLock:
                if (m_config.lockScreenEnabled)
                    enterLockView(false);
                break;
            case switchu::smi::MenuMessage::ParentalLock:
                m_parentalLockActive = true;
                DebugLog::log("[pctl] ParentalLock notification — showing Lock");
                enterLockView(false);
                break;
            case switchu::smi::MenuMessage::SleepSequence:
                // The daemon announces the sleep while the applet can still
                // react: stop presenting, pause the music and park the frame
                // work before the console stops responding.
                enterSystemSleep();
                break;
            case switchu::smi::MenuMessage::WakeUp:
                leaveSystemSleep();
                m_clockService.invalidate();
                // Time may have jumped across the day/night boundary while
                // asleep; force an immediate re-evaluation on the next check.
                m_autoThemeCheckTimer = 30.f;
                evaluateAutoTheme(true);
                break;
            case switchu::smi::MenuMessage::OperationFailed:
                m_launcher.clearTerminatePending();
                if (m_dialog) {
                    char message[96]{};
                    std::snprintf(message, sizeof(message),
                                  "%s (0x%08X)",
                                  nxui::I18n::instance().tr(
                                      "error.operation_failed", "Operation failed").c_str(),
                                  notif.payload);
                    m_dialogReturnFocus = focusManager().current();
                    m_dialog->show(
                        nxui::I18n::instance().tr(
                            "error.operation_failed", "Operation failed"),
                        message,
                        {{nxui::I18n::instance().tr("button.ok", "OK"),
                          []() {}, true}},
                        0, {});
                    focusManager().setFocus(m_dialog.get());
                }
                break;
            default:
                break;
            }
        }
    }
    m_sysMsg.pump();
    if (m_refreshCooldownFrames > 0)
        --m_refreshCooldownFrames;
    if (m_deferredRefreshFrames > 0)
        --m_deferredRefreshFrames;
    if (m_refreshQueued && m_deferredRefreshFrames == 0 &&
        !m_asyncRefreshPending && m_refreshCooldownFrames == 0) {
        DebugLog::log("[update] deferred refresh triggered, starting refreshAppList");
        refreshAppList();
    }
    if (m_asyncRefreshPending && m_appLoader.isReady()) {
        finalizeRefresh();
    }
#endif

    bool debugTouchBlocked = false;
#ifdef SWITCHU_DEBUG_UI
    debugTouchBlocked = m_showDebugOverlay;
#endif

    if (m_plusExitPending) {
        m_plusExitPendingTimer -= dt;
        if (m_plusExitPendingTimer <= 0.f) {
            m_plusExitPending = false;
            m_plusExitPendingTimer = 0.f;
#ifdef SWITCHU_HOMEBREW
            m_audio.playSfx(Sfx::ModalHide);
            app().requestExit();
#endif
        }
    }

    if (!debugTouchBlocked
        && !m_launchAnim->isPlaying()
        && !m_folderClosing
        && !m_lockViewActive
        && !(m_contextMenu && m_contextMenu->isActive())
        && !(m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        && !(m_dialog && m_dialog->isActive())
        && !(m_quickSettings && m_quickSettings->isActive())
        && !(m_textEntry && m_textEntry->isActive())
        && !(m_themeShop && m_themeShop->isActive())
        && !(m_settings && m_settings->isActive())
        && !(m_gameOptions && m_gameOptions->isActive())
        && !(m_folderOptions && m_folderOptions->isActive())
        && !(m_controllerTest && m_controllerTest->isActive())
        && !(m_profileCarousel && m_profileCarousel->isActive())
        && !(m_userSelect && m_userSelect->isActive())
        && !(m_progressDialog && m_progressDialog->isActive()))
    {
        handleTouch();
    }

    bool dialogActiveNow = (m_dialog && m_dialog->isActive());
    const bool textEntryActive = m_textEntry && m_textEntry->isActive();
    if (!debugTouchBlocked && !textEntryActive &&
        m_homeLayoutMenu && m_homeLayoutMenu->isActive()) {
        m_homeLayoutMenu->handleTouch(app().input());
        syncHomeLayoutMenuTitlePill();
    }
    if (!debugTouchBlocked && !textEntryActive &&
        m_contextMenu && m_contextMenu->isActive())
        m_contextMenu->handleTouch(app().input());
    if (!debugTouchBlocked && !textEntryActive && dialogActiveNow)
        m_dialog->handleTouch(app().input());

    const bool lockAuthActive = m_lockAuthOverlay && m_lockAuthOverlay->isActive();
    // Dialog is modal for touch: do not also feed Settings / Theme Shop / etc.
    // or button taps pass through to whatever is behind the popup.
    const bool overlayTouchOk = !debugTouchBlocked && !textEntryActive
        && !lockAuthActive && !dialogActiveNow;

    if (overlayTouchOk && m_themeShop && m_themeShop->isActive()
        && !(m_heroCustomize && m_heroCustomize->isActive())
        && !(m_paletteCustomize && m_paletteCustomize->isActive())
        && !(m_steamGridDbPicker && m_steamGridDbPicker->isActive()))
        m_themeShop->handleTouch(app().input());

    if (overlayTouchOk && m_settings && m_settings->isActive()
        && !(m_controllerTest && m_controllerTest->isActive())) {
        m_settings->handleTouch(app().input());
    }

    if (overlayTouchOk && m_gameOptions && m_gameOptions->isActive()
        && !(m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        && !(m_heroCustomize && m_heroCustomize->isActive()))
        m_gameOptions->handleTouch(app().input());

    if (overlayTouchOk && m_heroCustomize && m_heroCustomize->isActive())
        m_heroCustomize->handleFrame(app().input());
    if (overlayTouchOk && m_paletteCustomize && m_paletteCustomize->isActive())
        m_paletteCustomize->handleFrame(app().input());

    if (overlayTouchOk && m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        m_steamGridDbPicker->handleTouch(app().input());

    if (overlayTouchOk && m_folderOptions && m_folderOptions->isActive()
        && !(m_steamGridDbPicker && m_steamGridDbPicker->isActive()))
        m_folderOptions->handleTouch(app().input());

    if (overlayTouchOk && m_controllerTest && m_controllerTest->isActive())
        m_controllerTest->handleTouch(app().input());

    if (overlayTouchOk && m_profileCarousel && m_profileCarousel->isActive())
        m_profileCarousel->handleTouch(app().input());

    if (!debugTouchBlocked && m_textEntry && m_textEntry->isActive())
        m_textEntry->handleTouch(app().input());

    if (!debugTouchBlocked && m_progressDialog && m_progressDialog->isActive())
        m_progressDialog->handleTouch(app().input());

    if (!debugTouchBlocked && m_lockAuthOverlay && m_lockAuthOverlay->isActive()) {
        m_lockAuthOverlay->handleInput(app().input());
    } else if (!debugTouchBlocked && m_lockViewActive && m_lockScreen
               && !(m_textEntry && m_textEntry->isActive())) {
        m_lockScreen->handleTouch(app().input());
    }

    if (m_dialogWasActive && !dialogActiveNow) {
        if (isCurrentFocusableWidget(m_dialogReturnFocus)) {
            m_suppressNextNavigateSfx = true;
            focusManager().setFocus(m_dialogReturnFocus);
        }
        m_dialogReturnFocus = nullptr;
    }
    m_dialogWasActive = dialogActiveNow;

    if (!debugTouchBlocked && m_userSelect && m_userSelect->isActive())
        m_userSelect->handleTouch(app().input());

    if (!(m_userSelect && m_userSelect->isActive())
        && !(m_dialog && m_dialog->isActive())
        && !(m_quickSettings && m_quickSettings->isActive())
        && !(m_textEntry && m_textEntry->isActive())
        && !(m_lockAuthOverlay && m_lockAuthOverlay->isActive())
        && !m_launchAnim->isPlaying())
    {
        auto* cur = focusManager().current();
        if (!cur || !cur->isFocusable()) {
            if (m_themeShop && m_themeShop->isActive()) {
                focusManager().setFocus(m_themeShop.get());
            } else if (m_controllerTest && m_controllerTest->isActive()) {
                focusManager().setFocus(m_controllerTest.get());
            } else if (m_profileCarousel && m_profileCarousel->isOpen()) {
                focusManager().setFocus(m_profileCarousel.get());
            } else if (m_gameOptions && m_gameOptions->isActive()) {
                focusManager().setFocus(m_gameOptions.get());
            } else if (m_folderOptions && m_folderOptions->isActive()) {
                focusManager().setFocus(m_folderOptions.get());
            } else if (m_settings && m_settings->isActive()) {
                focusManager().setFocus(m_settings.get());
            } else {
                auto* target = m_grid->focusManager().current();
                if (target)
                    focusManager().setFocus(target);
            }
        }
    }

    m_sidebar.update(dt, focusManager().current());

    nxui::AnimationManager::instance().update(motionDt);

    // Re-sample the focus ring every frame when the focused tile is moving or
    // focus-scaling: dynamic-line / morph (carousel motion), and grid 2x3 /
    // 4x2 / 2x1 (outside-fit ring must track focusScale like the green pulse).
    if (m_grid) {
        auto* focused = focusManager().current();
        if (focused && focused->tag() == "glossy_icon") {
            bool resample = m_grid->isDynamicLine() || m_grid->isLayoutMorphing();
            if (!resample && !m_editMode) {
                auto* icon = static_cast<GlossyIcon*>(focused);
                const int cols = icon->gridSpanColumns();
                const int rows = icon->gridSpanRows();
                resample =
                    switchu::widgets::isTallPosterGameTile(cols, rows)
                    || switchu::widgets::isLandscapeWideGameTile(cols, rows);
            }
            if (resample)
                updateCursor();
        }
    }

    // Sample the cursor after animation update to avoid one-frame lag.
    updateEditGhost(dt);

    if (m_editMode && m_editGhostIcon)
        m_editGhostIcon->update(dt);
}

// Legend entries for the current screen, plus the always-visible R3 "Info" chip.
// With the legend hidden only Info remains.
const std::vector<WiiUMenuApp::ActionHint>& WiiUMenuApp::cachedActionHints() {
    if (!m_actionHintsFrameValid) {
        m_actionHintsFrame = buildActionHints();
        m_actionHintsFrameValid = true;
    }
    return m_actionHintsFrame;
}

std::vector<WiiUMenuApp::ActionHint> WiiUMenuApp::buildActionHints() {
    std::vector<ActionHint> hints = buildScreenActionHints();
    if (hints.empty())
        return hints;
    const bool controllerTest = m_controllerTest && m_controllerTest->isActive();
    // Adjust Screen Size / Adjust Artwork: the legend is the only place those
    // controls are shown, so keep it expanded (like Controller Test); R3 cannot
    // hide it while adjusting.
    const bool screenSizeAdjust = m_settings && m_settings->isScreenSizeAdjusting();
    const bool artworkAdjust = m_heroCustomize && m_heroCustomize->isActive()
        && m_heroCustomize->isAdjusting();
    const bool paletteAdjust = m_paletteCustomize && m_paletteCustomize->isActive()
        && m_paletteCustomize->isAdjusting();
    // Software tab shortcuts live in the legend, so keep it open there too.
    const bool folderSoftware = m_folderOptions && m_folderOptions->isActive()
        && m_folderOptions->isSoftwareTab();
    // Controller Test: always expand Hold close / Touch test. L3/R3 are part of
    // the button grid here, so the Info toggle is unreachable / misleading —
    // a hidden legend soft-locks players who don't know to hold B.
    if (!m_config.actionHintsVisible
        && !controllerTest && !screenSizeAdjust && !artworkAdjust && !paletteAdjust
        && !folderSoftware)
        hints.clear();
    const bool textEntry = m_textEntry && m_textEntry->isActive();
    // Cap screen hints so Info (always last) is not dropped by kHintMaxItems.
    // Keyboard keeps the full shortcut set (+ Info) and wraps inside its footer.
    const int screenCap = textEntry ? 10 : (kHintMaxItems - 1);
    if ((int)hints.size() > screenCap)
        hints.resize((size_t)screenCap);
    // Hero adjust binds R-Stick to zoom. Controller Test skips Info because R3
    // is under test and cannot hide/show the legend. Keyboard keeps Info so
    // the dense shortcut row can be tucked with R3.
    const bool skipInfo =
        artworkAdjust
        || controllerTest
        || screenSizeAdjust
        || folderSoftware;
    if (!skipInfo) {
        hints.push_back({buttonGlyph(nxui::Button::RStick),
                         nxui::I18n::instance().tr("hint.info", "Info")});
    }
    return hints;
}

std::vector<WiiUMenuApp::ActionHint> WiiUMenuApp::buildScreenActionHints() {
    std::vector<ActionHint> hints;
    auto& i18n = nxui::I18n::instance();
    auto add = [&](const std::string& icon, const std::string& label) {
        if (!icon.empty() && !label.empty())
            hints.push_back({icon, label});
    };
    auto addVoiceControls = [&]() {
        if (!m_config.accessibilityEnabled)
            return;
        // HOME + orientation button: L3 cycles orientation (QS still owns L3
        // for Repeat while open). Keep L3=Repeat elsewhere.
        const bool l3IsOrientation =
            m_navigator.route() == switchu::navigation::Route::Home
            && m_config.homeOrientationButton
            && !(m_quickSettings && m_quickSettings->isActive());
        if (!l3IsOrientation)
            add(buttonGlyph(nxui::Button::LStick), i18n.tr("hint.repeat", "Repeat"));
        add(buttonGlyph(nxui::Button::Plus) + buttonGlyph(nxui::Button::Minus),
            i18n.tr("hint.voice", "Voice"));
    };

    if (m_launchAnim && m_launchAnim->isPlaying())
        return hints;

    // Adjust Screen Size template: the only controls on the TV while adjusting.
    if (m_settings && m_settings->isScreenSizeAdjusting()) {
        add(dpadGlyph(), i18n.tr("hint.resize", "Resize"));
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.save", "Save"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.cancel", "Cancel"));
        return hints;
    }

    if (m_quickSettings && m_quickSettings->isActive()) {
        if (m_quickSettings->isCoverFullscreen()) {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
            add(buttonGlyph(nxui::Button::ZL), i18n.tr("quicksettings.prev", "Prev"));
            add(buttonGlyph(nxui::Button::ZR), i18n.tr("quicksettings.next", "Next"));
            add(buttonGlyph(nxui::Button::R), i18n.tr("quicksettings.play_pause", "Play/Pause"));
            add(buttonGlyph(nxui::Button::Plus),
                i18n.tr("quicksettings.playlist", "Playlist"));
            add(buttonGlyph(nxui::Button::B) + buttonGlyph(nxui::Button::Minus),
                i18n.tr("hint.close", "Close"));
            return hints;
        }
        if (m_quickSettings->isPlaylistReorderMode()) {
            add(dpadGlyph(), i18n.tr("hint.move", "Move"));
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.place", "Place"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.cancel", "Cancel"));
        } else if (m_quickSettings->isPlaylistOpen()) {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
            if (!m_quickSettings->hasAlbumFolders())
                add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.artwork", "Art"));
            add(buttonGlyph(nxui::Button::Plus), i18n.tr("quicksettings.playlist", "Playlist"));
            if (m_quickSettings->isCoverFullscreen() == false)
                add(buttonGlyph(nxui::Button::Minus), i18n.tr("hint.fullscreen", "Fullscreen"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        } else {
            // Lean legend: Navigate / Select / Close are obvious here.
            add(buttonGlyph(nxui::Button::ZL) + buttonGlyph(nxui::Button::ZR),
                i18n.tr("hint.skip", "Skip"));
            add(buttonGlyph(nxui::Button::R), i18n.tr("quicksettings.play_pause", "Play/Pause"));
            add(buttonGlyph(nxui::Button::Plus), i18n.tr("quicksettings.playlist", "Playlist"));
            add(buttonGlyph(nxui::Button::Minus), i18n.tr("hint.fullscreen", "Fullscreen"));
        }
        return hints;
    }

    if (m_textEntry && m_textEntry->isActive()) {
        if (m_textEntry->fieldFocused()) {
            add(dpadGlyph(), i18n.tr("hint.caret", "Caret"));
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.keys", "Keys"));
            add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.select_all", "Select all"));
        } else {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.type", "Type"));
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.erase", "Erase"));
            add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.shift", "Shift"));
            if (m_textEntry->isPassword()) {
                add(buttonGlyph(nxui::Button::Minus), i18n.tr("hint.show_hide", "Show/Hide"));
            } else {
                add(buttonGlyph(nxui::Button::L) + buttonGlyph(nxui::Button::R),
                    i18n.tr("hint.symbols", "Symbols"));
                // Minus toggles Compact ↔ Full (same as the Size chip).
                add(buttonGlyph(nxui::Button::Minus), i18n.tr("hint.size", "Size"));
            }
        }
        add(buttonGlyph(nxui::Button::ZL), i18n.tr("hint.clear", "Clear"));
        add(buttonGlyph(nxui::Button::ZR), i18n.tr("hint.style", "Style"));
        add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.ok", "OK"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.cancel", "Cancel"));
        return hints;
    }

    if (m_homeLayoutMenu && m_homeLayoutMenu->isActive()) {
        if (m_homeLayoutMenu->stepperLocked()) {
            add(buttonGlyph(nxui::Button::DLeft) + buttonGlyph(nxui::Button::DRight),
                i18n.tr("hint.adjust", "Adjust"));
            add(buttonGlyph(nxui::Button::LStick), i18n.tr("hint.adjust", "Adjust"));
            add(buttonGlyph(nxui::Button::A) + buttonGlyph(nxui::Button::B),
                i18n.tr("hint.done", "Done"));
        } else if (m_homeLayoutMenu->dualStepperFocused()) {
            add(buttonGlyph(nxui::Button::DLeft) + buttonGlyph(nxui::Button::DRight),
                i18n.tr("hint.columns_rows", "Columns/Rows"));
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.adjust", "Adjust"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        } else {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        }
        return hints;
    }
    if (m_contextMenu && m_contextMenu->isActive()) {
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        return hints;
    }

    if (m_dialog && m_dialog->isActive()) {
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.confirm", "Confirm"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        addVoiceControls();
        return hints;
    }

    if (m_progressDialog && m_progressDialog->isActive()) {
        if (m_progressDialog->isCancellable())
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.cancel", "Cancel"));
        return hints;
    }

    if (m_userSelect && m_userSelect->isActive()) {
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        addVoiceControls();
        return hints;
    }

    if (m_heroCustomize && m_heroCustomize->isActive()) {
        if (m_heroCustomize->isAdjusting()) {
            add(buttonGlyph(nxui::Button::LStick), i18n.tr("hint.pan", "Pan"));
            add(buttonGlyph(nxui::Button::RStick), i18n.tr("hint.zoom", "Zoom"));
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.fit_fill", "Fit/Fill"));
            add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.reset", "Reset"));
            add(buttonGlyph(nxui::Button::A) + buttonGlyph(nxui::Button::B),
                i18n.tr("hint.done", "Done"));
        } else {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        }
        return hints;
    }

    if (m_paletteCustomize && m_paletteCustomize->isActive()) {
        if (m_paletteCustomize->isAdjusting()) {
            add(buttonGlyph(nxui::Button::DLeft) + buttonGlyph(nxui::Button::DRight),
                i18n.tr("hint.adjust", "Adjust"));
            add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.reset", "Reset"));
            add(buttonGlyph(nxui::Button::A) + buttonGlyph(nxui::Button::B),
                i18n.tr("hint.done", "Done"));
        } else {
            add(buttonGlyph(nxui::Button::ZL) + buttonGlyph(nxui::Button::ZR),
                i18n.tr("hint.page", "Page"));
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        }
        return hints;
    }

    if (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) {
        if (m_steamGridDbPicker->isLoading()) {
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
            return hints;
        }
        if (m_steamGridDbPicker->pickingGame()) {
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.choose_game", "Choose game"));
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.search", "Search"));
            return hints;
        }
        const bool filesSource =
            m_steamGridDbPicker->source() == SteamGridDbPickerScreen::Source::Files;
        const std::string sourceHint =
            buttonGlyph(nxui::Button::L) + buttonGlyph(nxui::Button::R);
        if (m_steamGridDbPicker->candidateCount() <= 0) {
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
            add(sourceHint, i18n.tr("hint.source", "Source"));
            if (m_steamGridDbPicker->canChangeType())
                add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.type", "Type"));
            if (!filesSource)
                add(buttonGlyph(nxui::Button::X), i18n.tr("hint.search", "Search"));
            return hints;
        }
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.apply", "Apply"));
        add(buttonGlyph(nxui::Button::B),
            m_steamGridDbPicker->gameMatchCount() > 0 && !filesSource
                ? i18n.tr("hint.games", "Games")
                : i18n.tr("hint.back", "Back"));
        add(sourceHint, i18n.tr("hint.source", "Source"));
        if (m_steamGridDbPicker->canChangeType())
            add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.type", "Type"));
        if (!filesSource)
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.search", "Search"));
        add(buttonGlyph(nxui::Button::ZL) + buttonGlyph(nxui::Button::ZR),
            i18n.tr("hint.zoom", "Zoom") + " "
                + std::to_string(m_steamGridDbPicker->zoomLevel() + 1) + "/5");
        return hints;
    }

    if (m_themeShop && m_themeShop->isActive()) {
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        add(buttonGlyph(nxui::Button::X), i18n.tr("hint.search", "Search"));
        // L/R cycle tabs; ZL/ZR page shelves when there is more than one page.
        if (m_themeShop->shelfPageCount() > 1) {
            add(buttonGlyph(nxui::Button::ZL) + buttonGlyph(nxui::Button::ZR),
                i18n.tr("hint.page", "Page"));
        }
        addVoiceControls();
        return hints;
    }

    if (m_controllerTest && m_controllerTest->isActive()) {
        // Touch fullscreen is entered by touching the panel — X never did
        // anything on the main page. Fullscreen: B returns; else Hold B leaves.
        if (m_controllerTest->isTouchFullscreen())
            add(buttonGlyph(nxui::Button::B), i18n.tr("hint.close", "Close"));
        else
            add(buttonGlyph(nxui::Button::B),
                i18n.tr("hint.hold_close", "Hold close"));
        return hints;
    }

    if (m_profileCarousel && m_profileCarousel->isActive()) {
        using Kind = ProfileCarouselScreen::CardKind;
        const Kind kind = m_profileCarousel->selectedKind();
        if (kind == Kind::Profile)
            add(buttonGlyph(nxui::Button::A), i18n.tr("profilelock.open_profile", "View profile"));
        else if (kind == Kind::AddUser)
            add(buttonGlyph(nxui::Button::A), i18n.tr("profilelock.create_user", "Create"));
        if (kind != Kind::AddUser && !m_profileCarousel->selectedIsLocked())
            add(buttonGlyph(nxui::Button::X), kind == Kind::Nobody
                ? i18n.tr("profilelock.always_ask", "Always ask")
                : i18n.tr("profilelock.set_default", "Set as default"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        addVoiceControls();
        return hints;
    }

    if (m_gameOptions && m_gameOptions->isActive()) {
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        return hints;
    }

    if (m_folderOptions && m_folderOptions->isActive()) {
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        if (m_folderOptions->isSoftwareTab()) {
            if (m_folderOptions->softwareDropdownActive())
                return hints;
            add(buttonGlyph(nxui::Button::Y),
                i18n.tr("folder.software_sort_short", "Sort"));
            add(buttonGlyph(nxui::Button::ZL),
                i18n.tr("folder.software_filter_short", "Filter"));
            add(buttonGlyph(nxui::Button::ZR),
                i18n.tr("folder.software_origin_short", "Type"));
            add(buttonGlyph(nxui::Button::X), i18n.tr("hint.search", "Search"));
            if (m_folderOptions->softwareSearchActive())
                add(buttonGlyph(nxui::Button::Plus),
                    i18n.tr("folder.software_clear", "Clear"));
        }
        return hints;
    }

    if (m_settings && m_settings->isActive()) {
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.select", "Select"));
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
        addVoiceControls();
        return hints;
    }

    if (m_editMode) {
        add(dpadGlyph(), i18n.tr("hint.move", "Move"));
        add(buttonGlyph(nxui::Button::A), i18n.tr("hint.place", "Place"));
        add(buttonGlyph(nxui::Button::B), m_openFolderId != 0
            ? i18n.tr("folder.leave_while_moving", "Leave folder")
            : i18n.tr("hint.cancel", "Cancel"));
        if (addPageAvailable())
            add(buttonGlyph(nxui::Button::ZR), i18n.tr("page.add", "Add page"));
        addVoiceControls();
        return hints;
    }

    if (m_openFolderId != 0)
        add(buttonGlyph(nxui::Button::B), i18n.tr("hint.back", "Back"));
    else
        add(buttonGlyph(nxui::Button::L),
            i18n.tr("quicksettings.hint_shortcut", "Quick Settings"));

    nxui::Widget* cur = focusManager().current();
    if (cur && cur->tag() == "glossy_icon") {
        auto* icon = static_cast<GlossyIcon*>(cur);
        if (icon->titleId() != 0) {
            const int index = findTitleIndex(icon->titleId());
            const AppEntry* entry = index >= 0 ? &m_model.at(index) : nullptr;
            if (entry && entry->isFolder()) {
                add(buttonGlyph(nxui::Button::A), i18n.tr("folder.open", "Open"));
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
                if (m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            } else if (entry && entry->isWidget()) {
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
                if (m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            } else if (m_giftStore.isGifted(icon->titleId())) {
                add(buttonGlyph(nxui::Button::A), i18n.tr("gift.unwrap", "Unwrap"));
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
                if (m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            } else {
#ifdef SWITCHU_MENU
                add(buttonGlyph(nxui::Button::A),
                    m_launcher.isAppSuspended(icon->titleId())
                        ? i18n.tr("hint.resume", "Resume")
                        : i18n.tr("hint.launch", "Launch"));
                if (m_launcher.isAppSuspended(icon->titleId()))
                    add(buttonGlyph(nxui::Button::X), i18n.tr("hint.close", "Close"));
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
#else
                add(buttonGlyph(nxui::Button::A), i18n.tr("hint.open", "Open"));
#endif
                if (m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
                else
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("folder.move", "Move"));
            }
        } else if (m_openFolderId == 0 && deletePageAvailable()) {
#ifdef SWITCHU_MENU
            add(buttonGlyph(nxui::Button::A), i18n.tr("page.delete", "Delete page"));
            add(buttonGlyph(nxui::Button::Plus), i18n.tr("add.title", "Add"));
#else
            add(buttonGlyph(nxui::Button::A), i18n.tr("page.delete", "Delete page"));
#endif
        } else if (m_openFolderId != 0 && deletePageAvailable()) {
            add(buttonGlyph(nxui::Button::A), i18n.tr("page.delete", "Delete page"));
        } else if (m_openFolderId == 0) {
#ifdef SWITCHU_MENU
            add(buttonGlyph(nxui::Button::Plus), i18n.tr("add.title", "Add"));
#endif // in homebrew builds Plus quits the app, so no hint here
        }
        // R cycles grid order for every HOME tile, not only titles.
        if (m_openFolderId == 0 &&
            m_appLayoutMode != AppLayoutMode::DynamicLine)
            add(buttonGlyph(nxui::Button::R), sortModeLabel());
    } else if (cur && isRailButton(cur)) {
        int side = -1, slot = -1;
        if (resolveFocusedRailSlot(side, slot)) {
            const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
            const auto& slotData = railSide[static_cast<std::size_t>(slot)];
            if (slotData.isTitle() && slotData.titleId != 0) {
                const std::uint64_t tid = slotData.titleId;
                if (m_giftStore.isGifted(tid)) {
                    add(buttonGlyph(nxui::Button::A), i18n.tr("gift.unwrap", "Unwrap"));
                } else {
#ifdef SWITCHU_MENU
                    add(buttonGlyph(nxui::Button::A),
                        m_launcher.isAppSuspended(tid)
                            ? i18n.tr("hint.resume", "Resume")
                            : i18n.tr("hint.launch", "Launch"));
                    if (m_launcher.isAppSuspended(tid))
                        add(buttonGlyph(nxui::Button::X), i18n.tr("hint.close", "Close"));
#else
                    add(buttonGlyph(nxui::Button::A), i18n.tr("hint.open", "Open"));
#endif
                }
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
                if (!m_editMode && m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            } else if (slotData.isSystem()) {
                // A opens the system applet — keep the button's localized name.
                if (AppletButton* btn = m_sidebar.findButtonForSystem(slotData.systemId))
                    add(buttonGlyph(nxui::Button::A), btn->label());
                add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
                if (!m_editMode && m_openFolderId == 0)
                    add(buttonGlyph(nxui::Button::Y), i18n.tr("hint.move", "Move"));
            } else if (slotData.empty()) {
                // Empty hole during move — no A action.
                if (!m_editMode)
                    add(buttonGlyph(nxui::Button::Plus), i18n.tr("hint.options", "Options"));
            }
        }
    } else if (cur) {
        if (m_profileLock && m_profileLock.get() == cur)
            add(buttonGlyph(nxui::Button::A), i18n.tr("profilelock.choose", "Change profile"));
        if (m_layoutFlip && m_layoutFlip.get() == cur)
            add(buttonGlyph(nxui::Button::A), i18n.tr("hint.switch_layout", "Switch view"));
        if (m_orientationBtn && m_orientationBtn.get() == cur)
            add(buttonGlyph(nxui::Button::A),
                i18n.tr("hint.switch_orientation", "Switch orientation"));
        if (m_battery && m_battery.get() == cur)
            add(buttonGlyph(nxui::Button::A), i18n.tr("quick_settings.title", "Quick Settings"));
    }

    if (m_navigator.route() == switchu::navigation::Route::Home && !m_editMode) {
        if (deletePageAvailable())
            add(buttonGlyph(nxui::Button::Minus),
                i18n.tr("page.minus_hint", "View · hold delete"));
        else
            add(buttonGlyph(nxui::Button::Minus),
                i18n.tr("hint.switch_layout", "Switch view"));
        if (m_config.homeOrientationButton)
            add(buttonGlyph(nxui::Button::LStick),
                i18n.tr("hint.switch_orientation", "Switch orientation"));
    }

    // Paging lives on the arrows flanking the grid, not in the capsules.
    addVoiceControls();

    return hints;
}

float WiiUMenuApp::hintCapsuleWidth(const std::string& icon, const std::string& label) {
    return kHintCapPadX * 2.f
         + m_fontIcons.measure(icon).x * kHintIconScale
         + kHintIconGap
         + m_fontSmall.measure(label).x * kHintTextScale;
}

void WiiUMenuApp::syncHintCapsules(float dt) {
    std::vector<ActionHint> hints = cachedActionHints();
    // Keyboard may carry ~9 shortcuts + Info across two footer rows.
    const int cap = (m_textEntry && m_textEntry->isActive()) ? 11 : kHintMaxItems;
    if ((int)hints.size() > cap)
        hints.resize((size_t)cap);

    bool sameBindings = hints.size() == m_hintCapsules.size();
    for (size_t i = 0; sameBindings && i < hints.size(); ++i)
        sameBindings = (hints[i].icon == m_hintCapsules[i].icon);

    if (!sameBindings) {
        m_hintCapsules.clear();
        m_hintCapsules.reserve(hints.size());
        for (const auto& h : hints) {
            HintCapsule c;
            c.icon = h.icon;
            c.label = h.label;
            c.width = c.widthFrom = c.widthTo = hintCapsuleWidth(h.icon, h.label);
            m_hintCapsules.push_back(std::move(c));
        }
        if (!hints.empty()) {
            if (!m_hintCapsulesInitialized) {
                m_hintCapsulesInitialized = true;
                m_hintContentReveal.setImmediate(1.f);
            } else {
                m_hintContentReveal.setImmediate(0.45f);
                m_hintContentReveal.set(1.f, 0.18f, nxui::Easing::outCubic);
            }
        }
    } else { // if the button key is the same, just change string
        for (size_t i = 0; i < hints.size(); ++i) {
            HintCapsule& c = m_hintCapsules[i];
            if (c.label == hints[i].label)
                continue;
            c.outgoing  = c.label;
            c.label     = hints[i].label;
            c.swapT     = 0.f;
            c.widthFrom = c.width;
            c.widthTo   = hintCapsuleWidth(c.icon, c.label);
            c.widthT    = 0.f;
        }
    }

    for (HintCapsule& c : m_hintCapsules) {
        if (c.widthT < 1.f) {
            c.widthT = std::min(1.f, c.widthT + dt / kHintWidthDur);
            c.width  = c.widthFrom + (c.widthTo - c.widthFrom) * nxui::Easing::outCubic(c.widthT);
        }
        if (c.swapT < 1.f) {
            c.swapT = std::min(1.f, c.swapT + dt / kHintSwapDur);
            if (c.swapT >= 1.f)
                c.outgoing.clear();
        }
    }
}

void WiiUMenuApp::renderActionHintBar(nxui::Renderer& ren) {
    const int count = (int)m_hintCapsules.size();
    m_hintInfoHitRect = {};
    if (count <= 0)
        return;

    // QS (no playlist sheet) and settings-like windows: one right-aligned row
    // so a second column cannot climb into the panel chrome.
    const bool qsForceOneRow = m_quickSettings && m_quickSettings->isActive()
        && !m_quickSettings->isCoverFullscreen()
        && !m_quickSettings->isPlaylistOpen();
    const bool forceOneRow = qsForceOneRow || settingsLikeWindowActive();
    const float canvasW = m_homeLayout.logicalW();
    const float canvasH = m_homeLayout.logicalH();
    const bool portrait = m_homeLayout.isPortrait();

    // The legend mirrors the controller: buttons on the left half of a Switch
    // controller sit in a column bottom-left, the right half bottom-right, each
    // ordered top to bottom as on the controller:
    //   left : ZL, L, -, L3 (D-pad)         right: ZR, R, +, X, Y, A, B, R3
    // Combined entries (e.g. B+-) sort by their first glyph. Portrait HOME uses
    // one centred row when everything fits; otherwise the same left/right
    // columns (folding to two per side at 3+) so chips are never dropped.
    struct Slot { const HintCapsule* cap; bool left; int rank; };
    const nxui::Button leftOrder[] = {nxui::Button::ZL, nxui::Button::L,
                                      nxui::Button::Minus, nxui::Button::LStick};
    const nxui::Button rightOrder[] = {nxui::Button::ZR, nxui::Button::R, nxui::Button::Plus,
                                       nxui::Button::X, nxui::Button::Y, nxui::Button::A,
                                       nxui::Button::B, nxui::Button::RStick};
    const std::string dpad = dpadGlyph();
    const std::string infoGlyph = buttonGlyph(nxui::Button::RStick);
    auto startsWith = [](const std::string& s, const std::string& g) {
        return !g.empty() && s.compare(0, g.size(), g) == 0;
    };
    std::vector<Slot> slots;
    slots.reserve((size_t)count);
    for (const auto& c : m_hintCapsules) {
        Slot s{&c, false, 99};
        bool found = false;
        for (int i = 0; i < (int)std::size(leftOrder) && !found; ++i)
            if (startsWith(c.icon, buttonGlyph(leftOrder[i]))) {
                s.left = true; s.rank = i; found = true;
            }
        if (!found && startsWith(c.icon, dpad)) {
            s.left = true; s.rank = (int)std::size(leftOrder); found = true;
        }
        for (int i = 0; i < (int)std::size(rightOrder) && !found; ++i)
            if (startsWith(c.icon, buttonGlyph(rightOrder[i]))) {
                s.left = false; s.rank = i; found = true;
            }
        slots.push_back(s);
    }
    // Stable: equal ranks keep their built order.
    std::stable_sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) {
        if (a.left != b.left)
            return a.left;
        return a.rank < b.rank;
    });

    const float reveal = std::clamp(m_hintContentReveal.value(), 0.f, 1.f);
    const nxui::Color tint = m_homeChrome.panelBase.withAlpha(
        m_homeChrome.mode == nxui::ThemeMode::Dark ? 0.42f : 0.36f);

    auto drawChip = [&](const HintCapsule& c, float x, float y) {
        const nxui::Rect cap = {x, y, c.width, kHintCapH};
        const float radius = kHintCapH * 0.5f;

        ren.drawRoundedRect({cap.x, cap.y + 3.f, cap.width, cap.height},
                            nxui::Color(0.f, 0.f, 0.f, 0.14f * reveal), radius);
        ren.drawFrostedInset(cap, tint.withAlpha(tint.a * reveal),
                             m_homeChrome.panelBorder.withAlpha(0.24f * reveal),
                             m_homeChrome.panelHighlight.withAlpha(0.08f * reveal),
                             radius, 0.86f);

        const nxui::Vec2 iconSize = m_fontIcons.measure(c.icon);
        const float iconW = iconSize.x * kHintIconScale;
        ren.drawText(c.icon,
                     {cap.x + kHintCapPadX,
                      cap.y + (kHintCapH - iconSize.y * kHintIconScale) * 0.5f},
                     &m_fontIcons, m_homeChrome.textPrimary.withAlpha(0.94f * reveal),
                     kHintIconScale);

        const float textX = cap.x + kHintCapPadX + iconW + kHintIconGap;
        const float swap  = nxui::Easing::outCubic(std::clamp(c.swapT, 0.f, 1.f));

        ren.pushClipRect(cap);
        if (!c.outgoing.empty()) {
            const nxui::Vec2 os = m_fontSmall.measure(c.outgoing);
            ren.drawText(c.outgoing,
                         {textX - 7.f * swap,
                          cap.y + (kHintCapH - os.y * kHintTextScale) * 0.5f},
                         &m_fontSmall,
                         m_homeChrome.textPrimary.withAlpha(0.92f * reveal * (1.f - swap)),
                         kHintTextScale);
        }
        const nxui::Vec2 ls = m_fontSmall.measure(c.label);
        ren.drawText(c.label,
                     {textX + 7.f * (1.f - swap),
                      cap.y + (kHintCapH - ls.y * kHintTextScale) * 0.5f},
                     &m_fontSmall,
                     m_homeChrome.textPrimary.withAlpha(0.92f * reveal * swap),
                     kHintTextScale);
        ren.popClipRect();

        // Touch target for legend show/hide (R3 Info stays when the rest hides).
        if (startsWith(c.icon, infoGlyph))
            m_hintInfoHitRect = cap.expanded(10.f);
    };

    float fullRowW = 0.f;
    for (size_t i = 0; i < slots.size(); ++i)
        fullRowW += slots[i].cap->width + (i > 0 ? kHintCapGap : 0.f);
    // Portrait HOME: if the full set won't fit a single bottom row, reuse the
    // landscape left/right column layout instead of dropping chips.
    const bool portraitUseColumns = portrait && !forceOneRow
        && fullRowW > canvasW - 2.f * kHintEdgeX + 0.5f;

    if ((portrait || forceOneRow) && !portraitUseColumns) {
        // One row, controller order. Portrait (fits): keep every chip centred.
        // QS/windows: forceOneRow uses a wide rowMax; windows may still wrap
        // below when the footer is narrow.
        const float rowMax = forceOneRow ? 4096.f : canvasW - 2.f * kHintEdgeX;
        std::vector<bool> keep(slots.size(), false);
        float used = 0.f;
        auto tryAdd = [&](size_t i) {
            const float w = slots[i].cap->width + (used > 0.f ? kHintCapGap : 0.f);
            if (keep[i] || used + w > rowMax)
                return;
            used += w;
            keep[i] = true;
        };
        if (portrait && !forceOneRow) {
            // Everything already fits — keep the full set (no priority drops).
            for (size_t i = 0; i < slots.size(); ++i)
                keep[i] = true;
        } else {
            const std::string r3 = buttonGlyph(nxui::Button::RStick);
            for (size_t i = 0; i < slots.size(); ++i)
                if (startsWith(slots[i].cap->icon, r3))
                    tryAdd(i);
            for (size_t i = 0; i < slots.size(); ++i)
                if (!slots[i].left && slots[i].rank >= 3 && slots[i].rank <= 6)
                    tryAdd(i);
            for (size_t i = 0; i < slots.size(); ++i)
                tryAdd(i);
        }
        float rowW = 0.f;
        bool firstKept = true;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (!keep[i]) continue;
            rowW += slots[i].cap->width + (firstKept ? 0.f : kHintCapGap);
            firstKept = false;
        }
        // Customize Hero / keyboard / Controller Test own the legend. Parent
        // Settings / Game Options / SGDB stay isActive underneath — if we bind
        // to their footer first, nested overlays never reach the wrap below.
        if (m_heroCustomize && m_heroCustomize->isActive()) {
            const nxui::Rect footer = m_heroCustomize->legendFooterRect();
            float x = footer.x + (footer.width - rowW) * 0.5f;
            const float y = footer.y + (footer.height - kHintCapH) * 0.5f
                + (1.f - reveal) * 4.f;
            for (size_t i = 0; i < slots.size(); ++i) {
                if (!keep[i]) continue;
                drawChip(*slots[i].cap, x, y);
                x += slots[i].cap->width + kHintCapGap;
            }
            return;
        }
        if (m_paletteCustomize && m_paletteCustomize->isActive()) {
            const nxui::Rect footer = m_paletteCustomize->legendFooterRect();
            float x = footer.x + (footer.width - rowW) * 0.5f;
            const float y = footer.y + (footer.height - kHintCapH) * 0.5f
                + (1.f - reveal) * 4.f;
            for (size_t i = 0; i < slots.size(); ++i) {
                if (!keep[i]) continue;
                drawChip(*slots[i].cap, x, y);
                x += slots[i].cap->width + kHintCapGap;
            }
            return;
        }
        if (m_controllerTest && m_controllerTest->isActive()) {
            const nxui::Rect footer = m_controllerTest->legendFooterRect();
            // Right-align in the right-column footer (portrait: full band).
            float x = footer.right() - rowW;
            const float y = footer.y + (footer.height - kHintCapH) * 0.5f
                + (1.f - reveal) * 4.f;
            const float hold = m_controllerTest->bHoldProgress();
            const std::string bGlyph = buttonGlyph(nxui::Button::B);
            for (size_t i = 0; i < slots.size(); ++i) {
                if (!keep[i]) continue;
                drawChip(*slots[i].cap, x, y);
                // ZR add-page style ring on the B glyph while Hold close fills.
                if (hold > 0.002f && startsWith(slots[i].cap->icon, bGlyph)) {
                    const nxui::Vec2 iconSize = m_fontIcons.measure(slots[i].cap->icon);
                    const float iconW = iconSize.x * kHintIconScale;
                    const float cx = x + kHintCapPadX + iconW * 0.5f;
                    const float cy = y + kHintCapH * 0.5f;
                    const float rr = std::max(iconW, kHintCapH) * 0.55f + 2.f;
                    constexpr int kSegments = 44;
                    const int lit = std::max(1, (int)std::ceil(kSegments * hold));
                    const nxui::Color arc =
                        m_homeChrome.cursorNormal.withAlpha(0.95f * reveal);
                    for (int s = 0; s < lit; ++s) {
                        const float a0 = -1.5707963f + 6.2831853f * (float)s / kSegments;
                        const float a1 = -1.5707963f + 6.2831853f * (float)(s + 1) / kSegments;
                        ren.drawLine({cx + std::cos(a0) * rr, cy + std::sin(a0) * rr},
                                     {cx + std::cos(a1) * rr, cy + std::sin(a1) * rr},
                                     arc, 2.5f);
                    }
                }
                x += slots[i].cap->width + kHintCapGap;
            }
            return;
        }
        if (m_textEntry && m_textEntry->isActive()) {
            // Own the panel footer — never right-align to the full canvas or
            // chips clip past Compact glass (B Cancel was hard against the edge).
            const nxui::Rect footer = m_textEntry->legendFooterRect();
            const float maxRowW = std::max(1.f, footer.width);
            std::vector<size_t> kept;
            kept.reserve(slots.size());
            for (size_t i = 0; i < slots.size(); ++i)
                if (keep[i]) kept.push_back(i);
            std::vector<std::vector<size_t>> rows(1);
            float rowUsed = 0.f;
            for (size_t idx : kept) {
                const float w = slots[idx].cap->width;
                const float need = w + (rowUsed > 0.f ? kHintCapGap : 0.f);
                if (rowUsed > 0.f && rowUsed + need > maxRowW + 0.5f) {
                    rows.emplace_back();
                    rowUsed = 0.f;
                }
                rows.back().push_back(idx);
                rowUsed += (rowUsed > 0.f ? kHintCapGap : 0.f) + w;
            }
            while (rows.size() > 2) {
                auto& last = rows.back();
                auto& prev = rows[rows.size() - 2];
                prev.insert(prev.end(), last.begin(), last.end());
                rows.pop_back();
            }
            auto rowWidth = [&](const std::vector<size_t>& row) {
                float w = 0.f;
                for (size_t i = 0; i < row.size(); ++i)
                    w += slots[row[i]].cap->width + (i > 0 ? kHintCapGap : 0.f);
                return w;
            };
            const float stackH = rows.size() > 1
                ? (kHintCapH * 2.f + kHintRowGap) : kHintCapH;
            const float yTop = footer.y + (footer.height - stackH) * 0.5f
                + (1.f - reveal) * 4.f;
            auto drawRow = [&](const std::vector<size_t>& row, float y) {
                const float rw = std::min(rowWidth(row), maxRowW);
                float x = footer.x + (footer.width - rw) * 0.5f;
                for (size_t idx : row) {
                    drawChip(*slots[idx].cap, x, y);
                    x += slots[idx].cap->width + kHintCapGap;
                }
            };
            if (rows.size() > 1)
                drawRow(rows[0], yTop);
            drawRow(rows.back(),
                    rows.size() > 1 ? yTop + kHintCapH + kHintRowGap : yTop);
            return;
        }
        // Tabbed windows: legend in the content-column footer band.
        if (const TabbedOverlayScreen* win = activeTabbedWindow()) {
            const nxui::Rect footer = win->footerRect();
            const float inset = win->overlayInnerPad();
            float x = footer.right() - inset - rowW;
            const float y = footer.y + (footer.height - kHintCapH) * 0.5f;
            for (size_t i = 0; i < slots.size(); ++i) {
                if (!keep[i]) continue;
                drawChip(*slots[i].cap, x, y);
                x += slots[i].cap->width + kHintCapGap;
            }
            return;
        }
        // Dense legends (portrait keyboard, etc.): pack into centered rows when
        // a single row would overrun. Width-greedy so wide chips don't clip.
        const float maxRowW = canvasW - 2.f * kHintEdgeX;
        if (rowW > maxRowW + 0.5f) {
            std::vector<size_t> kept;
            kept.reserve(slots.size());
            for (size_t i = 0; i < slots.size(); ++i)
                if (keep[i]) kept.push_back(i);
            std::vector<std::vector<size_t>> rows(1);
            float rowUsed = 0.f;
            for (size_t idx : kept) {
                const float w = slots[idx].cap->width;
                const float need = w + (rowUsed > 0.f ? kHintCapGap : 0.f);
                if (rowUsed > 0.f && rowUsed + need > maxRowW + 0.5f) {
                    rows.emplace_back();
                    rowUsed = 0.f;
                }
                rows.back().push_back(idx);
                rowUsed += (rowUsed > 0.f ? kHintCapGap : 0.f) + w;
            }
            // Cap at two rows: fold overflow into the bottom row (still better
            // than one clipped strip; chips stay discoverable).
            while (rows.size() > 2) {
                auto& last = rows.back();
                auto& prev = rows[rows.size() - 2];
                prev.insert(prev.end(), last.begin(), last.end());
                rows.pop_back();
            }
            auto rowWidth = [&](const std::vector<size_t>& row) {
                float w = 0.f;
                for (size_t i = 0; i < row.size(); ++i)
                    w += slots[row[i]].cap->width + (i > 0 ? kHintCapGap : 0.f);
                return w;
            };
            const float yBot = canvasH - kHintEdgeY - kHintCapH + (1.f - reveal) * 4.f;
            const float yTop = rows.size() > 1
                ? yBot - (kHintCapH + kHintRowGap) : yBot;
            auto drawRow = [&](const std::vector<size_t>& row, float y) {
                const float rw = rowWidth(row);
                float x = (canvasW - std::min(rw, maxRowW)) * 0.5f;
                for (size_t idx : row) {
                    drawChip(*slots[idx].cap, x, y);
                    x += slots[idx].cap->width + kHintCapGap;
                }
            };
            if (rows.size() > 1)
                drawRow(rows[0], yTop);
            drawRow(rows.back(), yBot);
            return;
        }
        // Settings-like landscape: right-align. Portrait / fitting rows: center.
        // Never right-align past the left edge.
        float x = (forceOneRow && !portrait)
            ? canvasW - kHintEdgeX - rowW
            : (canvasW - rowW) * 0.5f;
        const float y = canvasH - kHintEdgeY - kHintCapH + (1.f - reveal) * 4.f;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (!keep[i]) continue;
            drawChip(*slots[i].cap, x, y);
            x += slots[i].cap->width + kHintCapGap;
        }
        return;
    }

    // Landscape + portrait overflow: left / right controller halves, bottom-
    // anchored, first entry on top. A long side folds into two columns so the
    // legend never grows past two columns when only one side is used.
    int nLeft = 0, nRight = 0;
    for (const auto& s : slots)
        (s.left ? nLeft : nRight)++;
    auto drawSide = [&](bool left, int n) {
        if (n == 0)
            return;
        // Three or more chips fold into two columns (shorter, wider spread).
        const bool split = n >= 3;
        // The column against the screen edge takes the extra chip, so nothing dangles
        // on the inside: left side fills its first column, right side its last.
        const int perCol = split ? (left ? (n + 1) / 2 : n / 2) : n;
        const int edgeCol = left ? 0 : (split ? 1 : 0);
        std::vector<const Slot*> cols[2];
        int idx = 0;
        for (const auto& s : slots) {
            if (s.left != left)
                continue;
            cols[split ? (idx < perCol ? 0 : 1) : 0].push_back(&s);
            ++idx;
        }
        // Rows are bottom-aligned; an inner chip sits right against the edge chip
        // on its row (no uniform column gap), so each row is one tight clump.
        auto rowsFromBottom = [&](int col, int i) {
            return (int)cols[col].size() - 1 - i;
        };
        for (int col = 0; col < 2; ++col) {
            const int rows = (int)cols[col].size();
            for (int i = 0; i < rows; ++i) {
                const Slot& s = *cols[col][(size_t)i];
                const int rb = rowsFromBottom(col, i);
                const float y = canvasH - kHintEdgeY - kHintCapH
                    - rb * (kHintCapH + kHintRowGap) + (1.f - reveal) * 4.f;
                float x;
                if (col == edgeCol || !split) {
                    x = left ? kHintEdgeX : canvasW - kHintEdgeX - s.cap->width;
                } else {
                    // Width of the edge chip sharing this row (edge column is never shorter).
                    const int ei = (int)cols[edgeCol].size() - 1 - rb;
                    const float ew = (ei >= 0) ? cols[edgeCol][(size_t)ei]->cap->width : 0.f;
                    x = left ? kHintEdgeX + ew + kHintCapGap
                             : canvasW - kHintEdgeX - ew - kHintCapGap - s.cap->width;
                }
                drawChip(*s.cap, x, y);
            }
        }
    };    drawSide(true, nLeft);
    drawSide(false, nRight);
}
void WiiUMenuApp::renderActionHintPanel(nxui::Renderer& ren) {
    const std::vector<ActionHint>& hints = cachedActionHints();
    if (hints.empty())
        return;

    constexpr float kIconScale = ui::fontScale(ui::kHintIconPx, ui::kIconFontPx);
    constexpr float kTextScale = ui::fontScale(ui::kCaptionPx, ui::kSmallFontPx);
    constexpr float kRowH = 26.f;
    constexpr float kRowGap = 4.f;
    constexpr float kPadX = 12.f;
    constexpr float kPadY = 9.f;
    constexpr float kIconTextGap = 7.f;
    constexpr float kScreenMargin = ui::kMargin;

    const int count = std::min((int)hints.size(), kHintMaxItems);
    float contentW = 0.f;
    std::string signature;
    for (int i = 0; i < count; ++i) {
        const ActionHint& hint = hints[(size_t)i];
        const nxui::Vec2 iconSize = m_fontIcons.measure(hint.icon);
        const nxui::Vec2 labelSize = m_fontSmall.measure(hint.label);
        contentW = std::max(contentW,
                            iconSize.x * kIconScale + kIconTextGap + labelSize.x * kTextScale);
        signature += hint.icon;
        signature += '\n';
        signature += hint.label;
        signature += '\n';
    }

    float panelW = std::clamp(contentW + kPadX * 2.f, 132.f, 280.f);
    float panelH = kPadY * 2.f + count * kRowH + (count - 1) * kRowGap;
    if (!m_hintPanelInitialized) {
        m_hintPanelInitialized = true;
        m_hintPanelW.setImmediate(panelW);
        m_hintPanelH.setImmediate(panelH);
        m_hintContentReveal.setImmediate(1.f);
        m_hintSignature = signature;
    } else {
        if (std::abs(m_hintPanelW.target() - panelW) > 0.5f)
            m_hintPanelW.set(panelW, 0.20f, nxui::Easing::outCubic);
        if (std::abs(m_hintPanelH.target() - panelH) > 0.5f)
            m_hintPanelH.set(panelH, 0.20f, nxui::Easing::outCubic);
        if (m_hintSignature != signature) {
            m_hintSignature = signature;
            m_hintContentReveal.setImmediate(0.45f);
            m_hintContentReveal.set(1.f, 0.18f, nxui::Easing::outCubic);
        }
    }

    panelW = std::max(1.f, m_hintPanelW.value());
    panelH = std::max(1.f, m_hintPanelH.value());
    const nxui::Rect panel = {
        m_homeLayout.logicalW() - kScreenMargin - panelW,
        m_homeLayout.logicalH() - kScreenMargin - panelH,
        panelW,
        panelH
    };
    constexpr float kRadius = 14.f;
    const float reveal = std::clamp(m_hintContentReveal.value(), 0.f, 1.f);

    ren.drawRoundedRect({panel.x, panel.y + 4.f, panel.width, panel.height},
                        nxui::Color(0.f, 0.f, 0.f, 0.12f), kRadius);
    const nxui::Color tint = m_homeChrome.panelBase.withAlpha(
        m_homeChrome.mode == nxui::ThemeMode::Dark ? 0.38f : 0.32f);
    ren.drawFrostedInset(panel, tint,
                        m_homeChrome.panelBorder.withAlpha(0.26f),
                        m_homeChrome.panelHighlight.withAlpha(0.09f),
                        kRadius, 0.86f);

    ren.pushClipRect(panel.shrunk(3.f));
    float y = panel.y + kPadY + (1.f - reveal) * 4.f;
    for (int i = 0; i < count; ++i) {
        const ActionHint& hint = hints[(size_t)i];
        const nxui::Vec2 iconSize = m_fontIcons.measure(hint.icon);
        const nxui::Vec2 labelSize = m_fontSmall.measure(hint.label);
        const float iconX = panel.x + kPadX;
        const float iconY = y + (kRowH - iconSize.y * kIconScale) * 0.5f;
        const float labelX = iconX + iconSize.x * kIconScale + kIconTextGap;
        const float labelY = y + (kRowH - labelSize.y * kTextScale) * 0.5f;

        ren.drawText(hint.icon, {iconX, iconY}, &m_fontIcons,
                     m_homeChrome.textPrimary.withAlpha(0.88f * reveal), kIconScale);
        ren.drawText(hint.label, {labelX, labelY}, &m_fontSmall,
                     m_homeChrome.textPrimary.withAlpha(0.90f * reveal), kTextScale);
        y += kRowH + kRowGap;
    }
    ren.popClipRect();
}

bool WiiUMenuApp::pagingAvailable() {
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return false;
    if (m_navigator.route() != switchu::navigation::Route::Home)
        return false;
    // Clock layout menu steals focusRoot, but HOME arrows should stay so the
    // Page arrows toggle can be seen live.
    const bool homeFocus = focusRoot() == &rootBox()
        || (m_homeLayoutMenu && m_homeLayoutMenu->isActive());
    return homeFocus && m_grid && m_grid->totalPages() > 1;
}

nxui::Rect WiiUMenuApp::pageArrowRect(bool left) {
    const float canvasW = m_homeLayout.logicalW();
    const float canvasH = m_homeLayout.logicalH();
    if (m_homeLayout.isPortrait()) {
        // Sit in the side gutter mid-X (between screen edge and grid/folder
        // plate). Home grid: below the centred side-icon columns. Folders
        // (no side icons): vertically centred on the plate.
        float contentLeft = m_homeLayout.gridSafeSideMargin();
        float contentRight = canvasW - contentLeft;
        float contentMidY = canvasH * 0.5f;
        if (m_openFolderId != 0) {
            const nxui::Rect panel = folderPanelRect();
            contentLeft = panel.x;
            contentRight = panel.x + panel.width;
            contentMidY = panel.y + panel.height * 0.5f;
        } else if (m_grid) {
            const nxui::Rect content = m_grid->contentRect();
            if (content.width > 8.f) {
                contentLeft = content.x;
                contentRight = content.x + content.width;
            }
        }

        const float leftGutterMid = contentLeft * 0.5f;
        const float rightGutterMid = (contentRight + canvasW) * 0.5f;
        const float cx = left ? leftGutterMid : rightGutterMid;

        // Folders: vertically mid on the plate. Home grid: just under the
        // live side-rail columns so arrows stay aligned as rails grow/shrink.
        float cy = (m_openFolderId != 0)
            ? contentMidY
            : (portraitRailBottomY() + 18.f + kPageArrowH * 0.5f);
        if (m_openFolderId == 0) {
            const float minCy = portraitRailBottomY() + 8.f + kPageArrowH * 0.5f;
            const float maxCy = m_homeLayout.pageIndicator().y - 8.f - kPageArrowH * 0.5f;
            cy = std::max(minCy, std::min(cy, maxCy));
        }
        return {cx - kPageArrowW * 0.5f, cy - kPageArrowH * 0.5f, kPageArrowW, kPageArrowH};
    }

    // Landscape: park arrows in the gutter between the side applet columns and
    // the tile band so the grid can use more width (Elfer15 #243).
    float contentLeft = kGridSafeSideMargin;
    float contentRight = canvasW - contentLeft;
    if (m_openFolderId != 0) {
        const nxui::Rect panel = folderPanelRect();
        if (panel.width > 8.f) {
            contentLeft = panel.x;
            contentRight = panel.x + panel.width;
        }
    } else if (m_grid) {
        const nxui::Rect content = m_grid->contentRect();
        if (content.width > 8.f) {
            contentLeft = content.x;
            contentRight = content.x + content.width;
        }
    }
    const float leftGutterMid =
        (kLandscapeSideBtnInner + std::max(kLandscapeSideBtnInner, contentLeft)) * 0.5f;
    const float rightBtnInner = canvasW - kLandscapeSideBtnInner;
    const float rightGutterMid =
        (std::min(rightBtnInner, contentRight) + rightBtnInner) * 0.5f;
    float cx = left ? leftGutterMid : rightGutterMid;
    // Fallback when content has not laid out yet.
    if (contentLeft <= kLandscapeSideBtnInner + 1.f)
        cx = left ? kPageArrowInset : canvasW - kPageArrowInset;
    const float cy = m_arrowCenterY.value();
    return {cx - kPageArrowW * 0.5f, cy - kPageArrowH * 0.5f, kPageArrowW, kPageArrowH};
}

void WiiUMenuApp::kickPageArrow(int dir) {
    // No chevron kick while hidden. Allow the add-page (+) press on the right.
    if (!m_config.showPageArrows) {
        if (!(dir > 0 && m_addPageMode))
            return;
    }
    (dir < 0 ? m_arrowAnimLeft : m_arrowAnimRight).press = 1.f;
}

bool WiiUMenuApp::addPageAvailable() {
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return false;
    if (!m_grid)
        return false;
    if (m_navigator.route() != switchu::navigation::Route::Home || focusRoot() != &rootBox())
        return false;
    if (m_grid->currentPage() < m_grid->totalPages() - 1)
        return false;

    if (m_openFolderId != 0) {
        const auto* folder = m_folderStore.find(m_openFolderId);
        if (!folder || folder->pageCount >= switchu::folders::kMaxFolderPages)
            return false;
        return true;
    }

    return m_grid->totalPages() < kMaxHomePages;
}

bool WiiUMenuApp::currentPageEmpty() const {
    if (!m_grid || m_editMode)
        return false;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return false;
    if (m_navigator.route() != switchu::navigation::Route::Home)
        return false;
    for (auto* icon : m_grid->pageIcons()) {
        if (icon && icon->titleId() != 0)
            return false;
    }
    return true;
}

bool WiiUMenuApp::deletePageAvailable() const {
    if (!currentPageEmpty() || !m_grid)
        return false;
    return m_grid->totalPages() > 1;
}

nxui::Rect WiiUMenuApp::deletePageButtonRect() const {
    constexpr float kSize = 64.f;
    if (!m_grid)
        return {640.f - kSize * 0.5f, 360.f - kSize * 0.5f, kSize, kSize};
    const nxui::Rect content = m_grid->contentRect();
    return {
        content.x + content.width * 0.5f - kSize * 0.5f,
        content.y + content.height * 0.5f - kSize * 0.5f,
        kSize,
        kSize
    };
}

void WiiUMenuApp::createPage() {
    if (!addPageAvailable() || !m_grid)
        return;

    const bool editing = m_editMode;
    auto landNewPage = [this, editing](int target, int perPage) {
        m_grid->setPage(std::max(0, target - 1));
        m_grid->startPageTransition(target);
        const int land = target * std::max(1, perPage);
        if (editing) {
            // Keep the carried title. The rebuild replaced the grid icons, so
            // reattach move mode on the new page instead of dropping the grab.
            m_editTargetRailSide = -1;
            m_editTargetRailSlot = -1;
            m_editTargetIndex = land;
            if (m_editTargetIndex >= m_model.count())
                m_editTargetIndex = std::max(0, m_model.count() - 1);
            syncEditPlacementAfterModelChange(false);
            reattachEditSourceIcon();
            if (auto* cur = m_grid->focusManager().current()) {
                focusManager().setFocus(cur);
                if (cur->tag() == "glossy_icon")
                    bindEditActions(static_cast<GlossyIcon*>(cur));
            }
            if (m_titlePill && !m_editHeldTitle.empty()) {
                m_titlePill->setText(nxui::I18n::instance().tr("game.move_prefix", "Move: ")
                                     + m_editHeldTitle);
                m_titlePill->setVisible(true);
            }
        } else if (m_grid->focusGlobalIndex(land)) {
            if (auto* cur = m_grid->focusManager().current())
                focusManager().setFocus(cur);
        }
    };

    if (m_openFolderId != 0) {
        const auto* folder = m_folderStore.find(m_openFolderId);
        if (!folder)
            return;

        const auto [cols, rows] = folderGridDimensions(m_openFolderId);
        const int perPage = std::max(1, cols * rows);
        const int pages = std::max(folder->pageCount, m_grid->totalPages());
        if (pages >= switchu::folders::kMaxFolderPages)
            return;
        if (!m_folderStore.setPageCount(m_openFolderId, pages + 1))
            return;
        // Keep titleIds padded to the declared page count so empty trailing
        // pages are real slots (delete-all can see and remove them).
        if (auto* folderMut = m_folderStore.find(m_openFolderId))
            folderMut->titleIds.resize(
                static_cast<std::size_t>((pages + 1) * perPage), 0);
        if (!saveFoldersOrReport("add_folder_page"))
            return;

        if (editing) {
            detachEditSourceIcon();
            unbindEditActions();
            unbindEditRailActions();
        }
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), 0, false);
        syncPageIndicator();
        landNewPage(pages, perPage);
        kickPageArrow(+1);
        m_audio.playSfx(Sfx::ConfirmPositive);
        m_accessibility.announce(nxui::I18n::instance().tr(
            "folder.page_added", "Page added"), true, true);
        updateCursor();
        return;
    }

    const int cols = activeGridColumns();
    const int rows = activeGridRows();
    const int perPage = std::max(1, cols * rows);
    const int pages = m_grid->totalPages();
    if (pages >= kMaxHomePages)
        return;

    mutableLayoutSlots().resize(static_cast<std::size_t>((pages + 1) * perPage), 0);
    m_layoutDirty = true;
    saveMenuLayout();

    if (editing) {
        detachEditSourceIcon();
        unbindEditActions();
        unbindEditRailActions();
    }
    applyDisplayModel(buildRootFolderModel(), 0, false);
    syncPageIndicator();
    landNewPage(pages, perPage);
    kickPageArrow(+1);
    m_audio.playSfx(Sfx::ConfirmPositive);
    m_accessibility.announce(nxui::I18n::instance().tr(
        "folder.page_added", "Page added"), true, true);
    updateCursor();
}

namespace {

bool pageSlotsEmpty(const std::vector<std::uint64_t>& slots, int page, int perPage) {
    if (perPage <= 0 || page < 0)
        return true;
    const int start = page * perPage;
    const int end = start + perPage;
    for (int index = start; index < end; ++index) {
        if (index < static_cast<int>(slots.size()) &&
            slots[static_cast<std::size_t>(index)] != 0)
            return false;
    }
    return true;
}

bool removeSlotPage(std::vector<std::uint64_t>& slots, int page, int perPage) {
    if (perPage <= 0 || page < 0)
        return false;
    const int pages = std::max(1,
        (static_cast<int>(slots.size()) + perPage - 1) / perPage);
    if (page >= pages || pages <= 1)
        return false;
    slots.resize(static_cast<std::size_t>(pages * perPage), 0);
    slots.erase(slots.begin() + page * perPage,
                slots.begin() + (page + 1) * perPage);
    return true;
}

int removeEmptySlotPages(std::vector<std::uint64_t>& slots, int perPage) {
    if (perPage <= 0)
        return 0;
    int pages = std::max(1,
        (static_cast<int>(slots.size()) + perPage - 1) / perPage);
    slots.resize(static_cast<std::size_t>(pages * perPage), 0);
    int removed = 0;
    for (int page = pages - 1; page >= 0 && pages - removed > 1; --page) {
        if (!pageSlotsEmpty(slots, page, perPage))
            continue;
        slots.erase(slots.begin() + page * perPage,
                    slots.begin() + (page + 1) * perPage);
        ++removed;
    }
    return removed;
}

} // namespace

void WiiUMenuApp::syncGiftWrapFromCatalog(const std::vector<std::uint64_t>& titleIds) {
    m_giftStore.noteCatalogTitles(titleIds, m_config.giftWrapNewInstalls);
}

void WiiUMenuApp::setGiftWrapNewInstalls(bool enabled) {
    if (m_config.giftWrapNewInstalls == enabled)
        return;
    m_config.giftWrapNewInstalls = enabled;
    m_config.save();
    if (m_themeShop)
        m_themeShop->setGiftWrapNewInstallsState(enabled);
    // Opting out clears wraps so HOME never shows gifts with the feature off.
    if (!enabled && m_giftStore.clearGifts() && m_openFolderId == 0 && m_grid) {
        const int idx = m_grid->focusedGlobalIndex();
        const std::uint64_t focus =
            (idx >= 0 && idx < m_model.count()) ? m_model.at(idx).titleId : 0;
        applyDisplayModel(buildRootFolderModel(), focus, false, {}, true);
    }
}

namespace {

constexpr const char* kGiftImagePath = "sdmc:/config/SwitchU/gift.img";
constexpr const char* kGiftCropPath = "sdmc:/config/SwitchU/gift.json";
constexpr std::uint64_t kGiftWrapBrowseId = 0xC0570F12DB000002ull;

bool giftFileExists(const char* path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

bool writeGiftBytes(const char* path, const std::vector<std::uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
    const std::string staging = std::string(path) + ".part";
    {
        std::ofstream out(staging, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return false;
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        if (!out.good())
            return false;
    }
    std::filesystem::remove(path, ec);
    std::filesystem::rename(staging, path, ec);
    return !ec;
}

bool copyGiftFile(const std::string& from, const char* to) {
    std::ifstream in(from, std::ios::binary);
    if (!in.is_open())
        return false;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    return !bytes.empty() && writeGiftBytes(to, bytes);
}

SteamGridDbManager::HeroPresentation loadGiftPresentation() {
    SteamGridDbManager::HeroPresentation out;
    std::ifstream in(kGiftCropPath);
    if (!in.is_open())
        return out;
    try {
        nlohmann::json j;
        in >> j;
        out.fill = j.value("fill", true);
        out.focusX = std::clamp(j.value("focusX", 0.5f), 0.f, 1.f);
        out.focusY = std::clamp(j.value("focusY", 0.5f), 0.f, 1.f);
        out.zoomFill = std::clamp(j.value("zoomFill", 1.f), 1.f, 2.5f);
        out.zoomFit = std::clamp(j.value("zoomFit", 1.f), 1.f, 2.5f);
    } catch (...) {
    }
    return out;
}

bool saveGiftPresentation(const SteamGridDbManager::HeroPresentation& p) {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
    nlohmann::json j = {
        {"fill", p.fill},
        {"focusX", std::clamp(p.focusX, 0.f, 1.f)},
        {"focusY", std::clamp(p.focusY, 0.f, 1.f)},
        {"zoomFill", std::clamp(p.zoomFill, 1.f, 2.5f)},
        {"zoomFit", std::clamp(p.zoomFit, 1.f, 2.5f)},
    };
    const std::string staging = std::string(kGiftCropPath) + ".part";
    {
        std::ofstream out(staging, std::ios::trunc);
        if (!out.is_open())
            return false;
        out << j.dump(2);
        if (!out.good())
            return false;
    }
    std::filesystem::remove(kGiftCropPath, ec);
    std::filesystem::rename(staging, kGiftCropPath, ec);
    return !ec;
}

} // namespace

bool WiiUMenuApp::hasCustomGiftImage() const {
    return giftFileExists(kGiftImagePath);
}

void WiiUMenuApp::reloadGiftTexture() {
    app().gpu().waitIdle();
#ifdef NXUI_BACKEND_DEKO3D
    app().renderer().reclaimReleasedTextureSlotsAfterIdle();
#endif
    const std::string bundled = std::string(SD_ASSETS) + "/icons/default/gift.png";
    bool loaded = false;
    if (hasCustomGiftImage()) {
        if (giftFileExists(kGiftCropPath)) {
            const auto p = loadGiftPresentation();
            auto image = steamgriddb::artwork::decode(
                kGiftImagePath, 256, 256, p.fill, p.focusX, p.focusY,
                p.activeZoom(), /*writeCache=*/false);
            if (!image.rgba.empty())
                loaded = m_giftTex.loadFromPixels(
                    app().gpu(), app().renderer(),
                    image.rgba.data(), image.width, image.height);
        }
        if (!loaded)
            loaded = switchu::icons::loadPlainTexture(m_giftTex,
                app().gpu(), app().renderer(), kGiftImagePath, 256);
    }
    if (!loaded)
        switchu::icons::loadPlainTexture(m_giftTex, app().gpu(), app().renderer(), bundled, 256);
    rebindGiftTextures();
}

void WiiUMenuApp::rebindGiftTextures() {
    nxui::Texture* tex = m_giftTex.valid() ? &m_giftTex : nullptr;
    if (m_grid) {
        for (auto& icon : m_grid->allIcons()) {
            if (icon)
                icon->setGiftTexture(tex);
        }
    }
    for (auto* side : {&m_sidebar.leftButtons(), &m_sidebar.rightButtons()}) {
        for (auto& btn : *side) {
            if (btn)
                btn->setGiftTexture(tex);
        }
    }
}

void WiiUMenuApp::refreshGiftWrapOptions() {
    if (!m_gameOptions || !m_gameOptions->isActive())
        return;
    m_gameOptions->refreshGiftWrapImage(
        m_giftTex.valid() ? &m_giftTex : nullptr, hasCustomGiftImage());
}

void WiiUMenuApp::openGiftWrapPicker() {
    if (!m_steamGridDbPicker)
        return;
    if (m_steamGridDbApplyFuture.valid() || m_steamGridDb.running()) {
        showArtworkToast(nxui::I18n::instance().tr(
            "settings.steamgriddb.already_running",
            "A SteamGridDB operation is already running."), 2.6f);
        return;
    }
    m_giftWrapPickPending = true;
    if (m_overlayLayer) {
        m_overlayLayer->removeChild(m_steamGridDbPicker.get());
        m_overlayLayer->addChild(m_steamGridDbPicker);
    }
    m_steamGridDbPicker->setSteamGridDbAvailable(false);
    m_steamGridDbPicker->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_steamGridDbPicker->showLoading(
        kGiftWrapBrowseId, nxui::I18n::instance().tr("game.gift_wrap_image", "Gift wrap image"),
        "", SteamGridDbManager::ArtworkKind::Icon, false,
        SteamGridDbPickerScreen::Source::Files, 1, 1,
        steamgriddb::local::kLocalIconsRoot);
    focusManager().setFocus(m_steamGridDbPicker.get());
}

void WiiUMenuApp::applyGiftWrapImage(const std::string& path) {
    auto& i18n = nxui::I18n::instance();
    const auto check = steamgriddb::local::validateLocalArtworkFile(path);
    if (!check.ok) {
        if (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) {
            m_steamGridDbPicker->setMessage(
                check.error.empty() ? i18n.tr("game.gift_wrap_image_bad",
                                              "That image could not be used.")
                                    : check.error,
                false);
            focusManager().setFocus(m_steamGridDbPicker.get());
        }
        return;
    }
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!steamgriddb::local::readLocalArtworkForStorage(path, bytes, error)
        || !writeGiftBytes(kGiftImagePath, bytes)) {
        if (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) {
            m_steamGridDbPicker->setMessage(
                error.empty() ? i18n.tr("game.gift_wrap_image_bad",
                                        "That image could not be used.")
                              : error,
                false);
            focusManager().setFocus(m_steamGridDbPicker.get());
        }
        return;
    }
    std::error_code ec;
    std::filesystem::remove(kGiftCropPath, ec);
    steamgriddb::artwork::remove(kGiftImagePath, 256, 256);
    reloadGiftTexture();
    refreshGiftWrapOptions();
    m_giftWrapPickPending = false;
    if (m_steamGridDbPicker) {
        m_steamGridDbPicker->setSteamGridDbAvailable(!m_config.steamGridDbApiKey.empty());
        if (m_steamGridDbPicker->isActive())
            m_steamGridDbPicker->hide();
    }
    if (m_gameOptions && m_gameOptions->isActive())
        focusManager().setFocus(m_gameOptions.get());
    showArtworkToast(i18n.tr("game.gift_wrap_image_applied", "Gift wrap image updated."), 2.2f);
}

void WiiUMenuApp::openGiftWrapCustomize() {
    if (!m_heroCustomize)
        return;
    auto& i18n = nxui::I18n::instance();
    const std::string bundled = std::string(SD_ASSETS) + "/icons/default/gift.png";
    const std::string source = hasCustomGiftImage() ? std::string(kGiftImagePath) : bundled;
    if (hasCustomGiftImage() && !giftFileExists(kGiftImagePath)) {
        showArtworkToast(i18n.tr("game.artwork.no_source", "No artwork to adjust."), 2.6f);
        return;
    }
    HeroCustomizeScreen::ArtSlotInfo slot;
    slot.path = source;
    slot.label = i18n.tr("game.gift_wrap_image", "Gift wrap image");
    slot.detail = i18n.tr("game.gift_wrap_image_desc", "Image shown on wrapped titles.");
    slot.cols = 1;
    slot.rows = 1;
    if (giftFileExists(kGiftCropPath))
        slot.presentation = loadGiftPresentation();
    raiseHeroCustomizeOverlay();
    m_heroCustomize->onArtSlotsSaved(
        [this, source](const std::vector<HeroCustomizeScreen::ArtSlotInfo>&,
                       const std::vector<SteamGridDbManager::HeroPresentation>& drafts,
                       const std::vector<SteamGridDbManager::HeroPresentation>&,
                       const std::vector<bool>& dirty) {
            if (drafts.empty() || dirty.empty() || !dirty.front())
                return;
            if (!hasCustomGiftImage() && !copyGiftFile(source, kGiftImagePath)) {
                showArtworkToast(nxui::I18n::instance().tr(
                    "game.gift_wrap_image_bad", "That image could not be used."), 2.6f);
                return;
            }
            if (!saveGiftPresentation(drafts.front())) {
                showArtworkToast(nxui::I18n::instance().tr(
                    "game.gift_wrap_image_bad", "That image could not be used."), 2.6f);
                return;
            }
            steamgriddb::artwork::remove(kGiftImagePath, 256, 256);
            reloadGiftTexture();
            refreshGiftWrapOptions();
            showArtworkToast(nxui::I18n::instance().tr(
                "game.gift_wrap_image_applied", "Gift wrap image updated."), 2.2f);
        });
    if (!m_heroCustomize->showForArtBundle(
            kGiftWrapBrowseId,
            i18n.tr("game.gift_wrap_image", "Gift wrap image"),
            {slot}, 0)) {
        showArtworkToast(i18n.tr("game.artwork.no_source", "No artwork to adjust."), 2.6f);
        return;
    }
    focusManager().setFocus(m_heroCustomize.get());
}

void WiiUMenuApp::clearGiftWrapImage() {
    if (!hasCustomGiftImage() && !giftFileExists(kGiftCropPath))
        return;
    std::error_code ec;
    std::filesystem::remove(kGiftImagePath, ec);
    std::filesystem::remove(kGiftCropPath, ec);
    steamgriddb::artwork::remove(kGiftImagePath, 256, 256);
    reloadGiftTexture();
    refreshGiftWrapOptions();
    showArtworkToast(nxui::I18n::instance().tr(
        "game.gift_wrap_image_cleared", "Gift wrap image cleared."), 2.2f);
}

void WiiUMenuApp::applyGiftPresentation(GlossyIcon& icon, std::uint64_t titleId,
                                        const std::string& realTitle) {
    auto& i18n = nxui::I18n::instance();
    (void)titleId;
    icon.setGiftTexture(&m_giftTex);
    icon.setGifted(true);
    icon.setPosterFrame(false);
    icon.setGridSpan(1, 1);
    icon.setWideGameTextures(nullptr, nullptr);
    icon.setTallGamePoster(nullptr);
    icon.setSuspended(false);
    icon.setTitle(i18n.tr("gift.title", "Gift"));
    icon.setAccessibilityLabel(i18n.tr("gift.title", "Gift"));
    icon.setAccessibilityRole(i18n.tr("accessibility.roles.gift", "gift"));
    icon.setAccessibilityHint(i18n.tr(
        "accessibility.hints.gift",
        "A to unwrap. Plus for gift options."));
    icon.setNotLaunchable(true);
    (void)realTitle;
}

void WiiUMenuApp::unwrapGift(std::uint64_t titleId, GlossyIcon* icon) {
    if (!m_giftStore.isGifted(titleId))
        return;
    if (icon && icon->isGiftUnwrapping())
        return;

    // Prefer the wiggle → pop → confetti beat when we still have the tile.
    if (icon && icon->isGifted()) {
        icon->startGiftUnwrap(
            [this, titleId, icon]() {
                finishUnwrapGift(titleId, icon);
            },
            [this]() {
                m_audio.playSfx(Sfx::GiftUnwrap);
            });
        return;
    }

    // Side-rail pin: same beat on AppletButton when no grid tile owns unwrap.
    if (!icon) {
        if (AppletButton* btn = m_sidebar.findButtonForTitle(titleId)) {
            if (btn->isGiftUnwrapping())
                return;
            if (btn->isGifted()) {
                btn->startGiftUnwrap(
                    [this, titleId]() {
                        finishUnwrapGift(titleId, nullptr);
                    },
                    [this]() {
                        m_audio.playSfx(Sfx::GiftUnwrap);
                    });
                return;
            }
        }
    }

    m_audio.playSfx(Sfx::GiftUnwrap);
    finishUnwrapGift(titleId, icon);
}

void WiiUMenuApp::finishUnwrapGift(std::uint64_t titleId, GlossyIcon* icon) {
    // Side-rail unwrap passes icon=nullptr. Bind the matching HOME tile so the
    // title pill, poster frame, and line layout still refresh in place.
    if (!icon && m_grid) {
        for (const auto& candidate : m_grid->allIcons()) {
            if (candidate && candidate->titleId() == titleId) {
                icon = candidate.get();
                break;
            }
        }
    }

    if (!m_giftStore.unwrap(titleId)) {
        // Already cleared (e.g. Open all raced a single unwrap) — still refresh UI.
        if (!icon)
            return;
    }

    const int idx = findTitleIndex(titleId);
    std::string realTitle = (idx >= 0 && idx < m_model.count())
        ? m_model.at(idx).title : std::string{};
    // Rail pins are exclusive of the HOME model, so the catalog is the fallback.
    if (realTitle.empty()) {
        for (const auto& app : m_allApps) {
            if (app.titleId == titleId && !app.title.empty()) {
                realTitle = app.title;
                break;
            }
        }
    }

    auto refreshUnwrappedTitlePill = [this](std::uint64_t unwrappedId,
                                            const std::string& title) {
        if (!m_titlePill || title.empty() || unwrappedId == 0)
            return;
        auto* current = focusManager().current();
        if (!current)
            return;
        // Match by title id: the wrap animation can finish after the focused
        // widget pointer no longer equals the tile that started unwrap.
        if (current->tag() == "glossy_icon") {
            if (static_cast<GlossyIcon*>(current)->titleId() != unwrappedId)
                return;
            m_titlePill->setText(title);
            m_titlePill->setVisible(true);
            return;
        }
        if (!isRailButton(current))
            return;
        int side = -1, slot = -1;
        if (!resolveFocusedRailSlot(side, slot) || slot < 0)
            return;
        const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
        if (static_cast<std::size_t>(slot) >= railSide.size())
            return;
        const auto& slotData = railSide[static_cast<std::size_t>(slot)];
        if (!slotData.isTitle() || slotData.titleId != unwrappedId)
            return;
        m_titlePill->setText(title);
        m_titlePill->setVisible(true);
    };

    // Larger saved spans need a layout rebuild once the wrap lifts.
    const bool needsReflow = [&]() {
        const auto found = m_gameSizes.find(titleId);
        if (found == m_gameSizes.end())
            return false;
        return found->second.columns > 1 || found->second.rows > 1;
    }();

    if (needsReflow && m_openFolderId == 0 && m_grid) {
        // A grid rebuild may complete an in-flight unwrap; skip nested apply —
        // the outer rebuild already seeds from the unwrapped gift store.
        if (!m_applyingDisplayModel) {
            applyDisplayModel(buildRootFolderModel(), titleId, false, {}, true);
            paceShelfAfterOverlayClose();
        }
        refreshUnwrappedTitlePill(titleId, realTitle);
        return;
    }

    if (icon) {
        icon->setGifted(false);
        icon->setNotLaunchable(false);
        if (!realTitle.empty()) {
            icon->setTitle(realTitle);
            icon->setAccessibilityLabel(realTitle);
            refreshUnwrappedTitlePill(titleId, realTitle);
        }
        auto& i18n = nxui::I18n::instance();
        icon->setAccessibilityRole(i18n.tr("accessibility.roles.game", "game"));
        if (m_config.giftWrapNewInstalls) {
            icon->setAccessibilityHint(m_config.pageEdgeJumpHold
                ? i18n.tr(
                    "accessibility.hints.game_launchable_rewrap_edge",
                    "A to launch. Plus for options. Hold Plus for actions. Hold Minus to rewrap as a gift. Y to move. ZL or ZR to change page. Hold ZL or ZR for first or last page.")
                : i18n.tr(
                    "accessibility.hints.game_launchable_rewrap",
                    "A to launch. Plus for options. Hold Plus for actions. Hold Minus to rewrap as a gift. Y to move. ZL or ZR to change page."));
        } else {
            icon->setAccessibilityHint(m_config.pageEdgeJumpHold
                ? i18n.tr(
                    "accessibility.hints.game_launchable_edge",
                    "A to launch. Plus for options. Y to move. ZL or ZR to change page. Hold ZL or ZR for first or last page.")
                : i18n.tr(
                    "accessibility.hints.game_launchable",
                    "A to launch. Plus for options. Y to move. ZL or ZR to change page."));
        }
        {
            const int cols = icon->gridSpanColumns();
            const int rows = icon->gridSpanRows();
            const bool tallPosterTile =
                switchu::widgets::isTallPosterGameTile(cols, rows);
            icon->setPosterFrame(
                tallPosterTile
                    ? steamgriddb::slots::hasFaceArt(
                          cartridgeHomeArtworkTitleId(titleId), cols, rows)
                    : (preferSingleRowPosters()
                       && SteamGridDbManager::hasPoster(
                              cartridgeHomeArtworkTitleId(titleId))));
        }
        icon->startAppear(0.f);
        if (m_grid) {
            // Single-row caches strip geometry; a 1×1 Gift that unwraps into a
            // poster stayed square until focus moved.
            m_grid->invalidateLineLayout();
            streamerReloadTitle(titleId, m_grid->currentPage(),
                                       m_grid->iconsPerPage(),
                                       app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
    }
    if (switchu::siderail::holdsTitle(m_sideRail, titleId)) {
        m_sideRailTitleIcons.erase(titleId);
        m_sideRailTitleContrastMasks.erase(titleId);
        m_sideRailTitleIconKeys.erase(titleId);
        syncSideRailTitleIcons();
    }
    // Rail unwrap binds the HOME tile (or none). Refresh after the rail label
    // so the focused pin does not keep showing "Gift" until focus moves.
    refreshUnwrappedTitlePill(titleId, realTitle);
}

void WiiUMenuApp::unwrapAllGifts() {
    if (!m_giftStore.unwrapAll())
        return;
    m_audio.playSfx(Sfx::ConfirmPositive);
    const std::uint64_t focus = [&]() -> std::uint64_t {
        if (!m_grid)
            return 0;
        const int idx = m_grid->focusedGlobalIndex();
        if (idx >= 0 && idx < m_model.count())
            return m_model.at(idx).titleId;
        return 0;
    }();
    if (m_openFolderId == 0)
        applyDisplayModel(buildRootFolderModel(), focus, false, {}, true);
    // Rail pins may still show gift faces until sync.
    m_sideRailTitleIcons.clear();
    m_sideRailTitleContrastMasks.clear();
    m_sideRailTitleIconKeys.clear();
    syncSideRailTitleIcons();
    if (m_titlePill) {
        auto* current = focusManager().current();
        if (current && current->tag() == "glossy_icon") {
            auto* icon = static_cast<GlossyIcon*>(current);
            if (icon->titleId() != 0 && !icon->title().empty()) {
                m_titlePill->setText(icon->title());
                m_titlePill->setVisible(true);
            }
        } else if (current && isRailButton(current)) {
            if (AppletButton* btn = static_cast<AppletButton*>(current);
                btn && !btn->label().empty()) {
                m_titlePill->setText(btn->label());
                m_titlePill->setVisible(true);
            }
        }
    }
    paceShelfAfterOverlayClose();
}

std::uint64_t WiiUMenuApp::focusedRewappableTitleId() {
    if (!m_config.giftWrapNewInstalls || m_editMode)
        return 0;
    if (m_navigator.route() != switchu::navigation::Route::Home
        || focusRoot() != &rootBox())
        return 0;
    auto* current = focusManager().current();
    if (!current)
        return 0;

    auto isRewappableApp = [this](std::uint64_t titleId) -> bool {
        if (titleId == 0 || m_giftStore.isGifted(titleId))
            return false;
        if (switchu::siderail::isSystemTitleId(titleId)
            || isFolderTitleId(titleId)
            || switchu::widgets::isWidgetTitleId(titleId)
            || isCartridgeSlotTitleId(titleId))
            return false;
        for (const auto& app : m_allApps) {
            if (app.titleId == titleId && app.isApplication() && !app.isGameCard())
                return true;
        }
        return false;
    };

    if (current->tag() == "glossy_icon") {
        auto* icon = static_cast<GlossyIcon*>(current);
        const std::uint64_t titleId = icon->titleId();
        if (icon->isGifted() || !isRewappableApp(titleId))
            return 0;
        return titleId;
    }

    // Side-rail title pins (not in the HOME model while exclusive on a rail).
    if (isRailButton(current)) {
        int side = -1, slot = -1;
        if (!resolveFocusedRailSlot(side, slot))
            return 0;
        const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
        const auto& slotData = railSide[static_cast<std::size_t>(slot)];
        if (!slotData.isTitle() || !isRewappableApp(slotData.titleId))
            return 0;
        return slotData.titleId;
    }
    return 0;
}

bool WiiUMenuApp::rewrapGift(std::uint64_t titleId) {
    if (!m_config.giftWrapNewInstalls)
        return false;
    if (titleId == 0 || m_giftStore.isGifted(titleId))
        return false;
    if (switchu::siderail::isSystemTitleId(titleId)
        || isFolderTitleId(titleId)
        || switchu::widgets::isWidgetTitleId(titleId)
        || isCartridgeSlotTitleId(titleId))
        return false;
    bool knownApp = false;
    for (const auto& app : m_allApps) {
        if (app.titleId == titleId && app.isApplication() && !app.isGameCard()) {
            knownApp = true;
            break;
        }
    }
    if (!knownApp)
        return false;
    if (!m_giftStore.wrap(titleId))
        return false;

    m_audio.playSfx(Sfx::ConfirmPositive);
    m_rewrapHold = 0.f;
    m_rewrapPressSec = 0.f;
    m_rewrapHoldTitleId = 0;

    // Drop cached real face so sync can show the gift texture.
    m_sideRailTitleIcons.erase(titleId);
    m_sideRailTitleContrastMasks.erase(titleId);
    m_sideRailTitleIconKeys.erase(titleId);

    // Rail-only pins are absent from the HOME model — still succeed the wrap.
    if (!m_applyingDisplayModel && m_grid) {
        const int index = findTitleIndex(titleId);
        if (index >= 0) {
            if (m_openFolderId != 0)
                applyDisplayModel(buildOpenFolderModel(m_openFolderId), titleId,
                                  false, {}, true);
            else
                applyDisplayModel(buildRootFolderModel(), titleId, false, {}, true);
            paceShelfAfterOverlayClose();
        }
    }
    if (switchu::siderail::holdsTitle(m_sideRail, titleId))
        syncSideRailTitleIcons();
    return true;
}

void WiiUMenuApp::renderRewrapHoldProgress(nxui::Renderer& ren) {
    if (m_rewrapHold <= 0.002f || m_rewrapHoldTitleId == 0)
        return;
    if (m_lockViewActive || leaveSplashActive())
        return;
    if ((m_dialog && m_dialog->isActive())
        || (m_contextMenu && m_contextMenu->isActive())
        || (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        || (m_gameOptions && m_gameOptions->isActive())
        || (m_folderOptions && m_folderOptions->isActive())
        || (m_settings && m_settings->isActive())
        || (m_themeShop && m_themeShop->isActive())
        || (m_quickSettings && m_quickSettings->isActive()))
        return;

    auto* current = focusManager().current();
    if (!current)
        return;
    nxui::Rect fr{};
    if (current->tag() == "glossy_icon") {
        auto* icon = static_cast<GlossyIcon*>(current);
        if (icon->titleId() != m_rewrapHoldTitleId)
            return;
        fr = icon->focusRect();
    } else if (isRailButton(current)) {
        int side = -1, slot = -1;
        if (!resolveFocusedRailSlot(side, slot))
            return;
        const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
        if (!railSide[static_cast<std::size_t>(slot)].isTitle()
            || railSide[static_cast<std::size_t>(slot)].titleId != m_rewrapHoldTitleId)
            return;
        fr = current->focusRect();
    } else {
        return;
    }
    if (fr.width <= 1.f || fr.height <= 1.f)
        return;
    const float cx = fr.x + fr.width * 0.5f;
    const float cy = fr.y + fr.height * 0.5f;
    const float ring = std::min(fr.width, fr.height) * 0.22f;
    const float e = std::clamp(m_rewrapHold * 4.f, 0.f, 1.f);

    ren.drawCircle({cx, cy + 2.f}, ring,
                   nxui::Color(0.02f, 0.04f, 0.06f, 0.32f * e), 28);
    ren.drawCircle({cx, cy}, ring,
                   m_theme.panelBase.withAlpha(0.88f * e), 28);
    ren.drawCircle({cx, cy}, ring - 1.6f,
                   m_theme.panelHighlight.withAlpha(0.10f * e), 28);

    // Material card_giftcard fills the empty disc (same family as Settings icons).
    if (m_fontMaterial.valid()) {
        constexpr char32_t kGiftCp = 0xE8F6;
        char utf8[8]{};
        if (kGiftCp <= 0xFFFFu) {
            utf8[0] = static_cast<char>(0xE0u | (kGiftCp >> 12));
            utf8[1] = static_cast<char>(0x80u | ((kGiftCp >> 6) & 0x3Fu));
            utf8[2] = static_cast<char>(0x80u | (kGiftCp & 0x3Fu));
        }
        const std::string glyph = utf8;
        const nxui::Vec2 gs = m_fontMaterial.measure(glyph);
        if (gs.y > 1.f) {
            const float target = ring * 0.95f;
            const float s = std::clamp(target / gs.y, 0.45f, 1.6f);
            ren.drawText(glyph,
                         {cx - gs.x * s * 0.5f, cy - gs.y * s * 0.5f},
                         &m_fontMaterial,
                         m_theme.textPrimary.withAlpha(0.92f * e), s);
        }
    }

    constexpr int kSegments = 44;
    const float rr = ring + 3.5f;
    const int lit = std::max(1, (int)std::ceil(kSegments * m_rewrapHold));
    const nxui::Color arc = m_theme.cursorNormal.withAlpha(0.95f * e);
    for (int i = 0; i < lit; ++i) {
        const float a0 = -1.5707963f + 6.2831853f * (float)i / kSegments;
        const float a1 = -1.5707963f + 6.2831853f * (float)(i + 1) / kSegments;
        ren.drawLine({cx + std::cos(a0) * rr, cy + std::sin(a0) * rr},
                     {cx + std::cos(a1) * rr, cy + std::sin(a1) * rr},
                     arc, 3.f);
    }
}

void WiiUMenuApp::showGiftOptionsDialog(GlossyIcon* icon) {
    if (!icon || !m_dialog || !m_giftStore.isGifted(icon->titleId()))
        return;

    const std::uint64_t titleId = icon->titleId();
    // Real name from the model — the tile title is "Gift" while wrapped.
    std::string realTitle;
    const int idx = findTitleIndex(titleId);
    if (idx >= 0 && idx < m_model.count())
        realTitle = m_model.at(idx).title;
    if (realTitle.empty())
        realTitle = icon->title();

    auto& i18n = nxui::I18n::instance();
    m_audio.playSfx(Sfx::ModalShow);
    m_dialogReturnFocus = icon;
    const std::size_t giftCount = m_giftStore.giftedCount();

    std::vector<OverlayDialog::ButtonDef> buttons;
    buttons.push_back({
        i18n.tr("gift.open", "Open gift"),
        [this, titleId, icon]() {
            unwrapGift(titleId, icon);
            if (m_dialogReturnFocus)
                focusManager().setFocus(m_dialogReturnFocus);
            m_dialogReturnFocus = nullptr;
        },
        true});
    if (giftCount > 1) {
        buttons.push_back({
            i18n.tr("gift.open_all", "Open all gifts"),
            [this]() {
                unwrapAllGifts();
                m_dialogReturnFocus = nullptr;
            },
            true});
    }
    buttons.push_back({
        i18n.tr("button.delete", "Delete"),
        [this, titleId, realTitle]() {
            auto& localI18n = nxui::I18n::instance();
            m_dialog->show(
                localI18n.tr("game.uninstall_title", "Delete software"),
                localI18n.tr("game.delete_confirmation",
                             "The software will be deleted. Save data will remain.")
                    + std::string("\n") + realTitle,
                {
                    {localI18n.tr("button.cancel", "Cancel"), [this]() {
                        if (m_dialogReturnFocus)
                            focusManager().setFocus(m_dialogReturnFocus);
                        m_dialogReturnFocus = nullptr;
                    }, true},
                    {localI18n.tr("button.delete", "Delete"),
                     [this, titleId, realTitle]() {
                         m_giftStore.unwrap(titleId);
                         startSoftwareDeletion(titleId, realTitle, false);
                         m_dialogReturnFocus = nullptr;
                     }, true},
                },
                0,
                [this]() {
                    if (m_dialogReturnFocus)
                        focusManager().setFocus(m_dialogReturnFocus);
                    m_dialogReturnFocus = nullptr;
                });
            focusManager().setFocus(m_dialog.get());
        },
        true});
    buttons.push_back({
        i18n.tr("button.cancel", "Cancel"),
        [this]() {
            m_audio.playSfx(Sfx::ModalHide);
            if (m_dialogReturnFocus)
                focusManager().setFocus(m_dialogReturnFocus);
            m_dialogReturnFocus = nullptr;
        },
        true});

    m_dialog->show(
        i18n.tr("gift.options_title", "Gift"),
        i18n.tr("gift.options_message", "This software is still wrapped."),
        buttons,
        0,
        [this]() {
            if (m_dialogReturnFocus)
                focusManager().setFocus(m_dialogReturnFocus);
            m_dialogReturnFocus = nullptr;
        });
    focusManager().setFocus(m_dialog.get());
}

void WiiUMenuApp::showDeletePageDialog() {
    if (!deletePageAvailable() || !m_dialog)
        return;

    auto& i18n = nxui::I18n::instance();
    m_audio.playSfx(Sfx::ModalShow);
    m_dialogReturnFocus = focusManager().current();
    m_dialog->show(
        i18n.tr("page.delete_title", "Delete page"),
        i18n.tr("page.delete_message", "This page is empty. What would you like to remove?"),
        {
            {i18n.tr("page.delete_this", "Delete this page"), [this]() {
                m_audio.playSfx(Sfx::ConfirmPositive);
                deleteCurrentPage();
            }, true},
            {i18n.tr("page.delete_unused", "Delete all unused pages"), [this]() {
                m_audio.playSfx(Sfx::ConfirmPositive);
                deleteAllUnusedPages();
            }, true},
            {i18n.tr("button.cancel", "Cancel"), [this]() {
                m_audio.playSfx(Sfx::ModalHide);
                if (m_dialogReturnFocus)
                    focusManager().setFocus(m_dialogReturnFocus);
                m_dialogReturnFocus = nullptr;
            }, true},
        },
        0,
        [this]() {
            if (m_dialogReturnFocus)
                focusManager().setFocus(m_dialogReturnFocus);
            m_dialogReturnFocus = nullptr;
        });
    focusManager().setFocus(m_dialog.get());
}

void WiiUMenuApp::deleteCurrentPage() {
    if (!m_grid || m_grid->totalPages() <= 1)
        return;
    m_dialogReturnFocus = nullptr;

    const int page = m_grid->currentPage();
    const int perPage = std::max(1, m_grid->iconsPerPage());

    if (m_openFolderId != 0) {
        auto* folder = m_folderStore.find(m_openFolderId);
        if (!folder)
            return;
        const int pages = std::max(folder->pageCount, m_grid->totalPages());
        folder->titleIds.resize(static_cast<std::size_t>(pages * perPage), 0);
        if (!removeSlotPage(folder->titleIds, page, perPage))
            return;
        folder->pageCount = std::max(1,
            (static_cast<int>(folder->titleIds.size()) + perPage - 1) / perPage);
        if (!saveFoldersOrReport("delete_folder_page"))
            return;

        const int focusPage = std::min(page, folder->pageCount - 1);
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), 0, false);
        syncPageIndicator();
        m_grid->setPage(focusPage);
        if (m_grid->focusGlobalIndex(focusPage * perPage)) {
            if (auto* cur = m_grid->focusManager().current())
                focusManager().setFocus(cur);
        }
        m_accessibility.announce(nxui::I18n::instance().tr(
            "page.deleted", "Page deleted"), true, true);
        updateCursor();
        return;
    }

    if (!removeSlotPage(m_layoutSlots, page, perPage))
        return;
    m_layoutDirty = true;
    saveMenuLayout();

    const int newPages = std::max(1,
        (static_cast<int>(m_layoutSlots.size()) + perPage - 1) / perPage);
    const int focusPage = std::min(page, newPages - 1);
    applyDisplayModel(buildRootFolderModel(), 0, false);
    syncPageIndicator();
    m_grid->setPage(focusPage);
    if (m_grid->focusGlobalIndex(focusPage * perPage)) {
        if (auto* cur = m_grid->focusManager().current())
            focusManager().setFocus(cur);
    }
    m_accessibility.announce(nxui::I18n::instance().tr(
        "page.deleted", "Page deleted"), true, true);
    updateCursor();
}

void WiiUMenuApp::deleteAllUnusedPages() {
    if (!m_grid || m_grid->totalPages() <= 1)
        return;
    m_dialogReturnFocus = nullptr;

    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int stayPage = m_grid->currentPage();

    if (m_openFolderId != 0) {
        auto* folder = m_folderStore.find(m_openFolderId);
        if (!folder)
            return;
        // Uninstalled titles still occupy slots in folders.json, so the page
        // looks empty in the UI while pageSlotsEmpty() saw it as occupied —
        // "delete all unused" then no-op'd until a second try. Drop missing
        // titles first so empty pages are actually empty.
        bool purgedMissing = false;
        for (auto& titleId : folder->titleIds) {
            if (titleId == 0)
                continue;
            const bool known = std::any_of(
                m_allApps.begin(), m_allApps.end(),
                [titleId](const AppEntry& app) { return app.titleId == titleId; });
            if (!known) {
                titleId = 0;
                purgedMissing = true;
            }
        }
        const int pages = std::max({
            folder->pageCount,
            m_grid->totalPages(),
            std::max(1, (static_cast<int>(folder->titleIds.size()) + perPage - 1) / perPage)
        });
        folder->titleIds.resize(static_cast<std::size_t>(pages * perPage), 0);

        // Count how many empty pages before stayPage so focus can shift left.
        int removedBefore = 0;
        for (int page = 0; page < stayPage; ++page) {
            if (pageSlotsEmpty(folder->titleIds, page, perPage))
                ++removedBefore;
        }
        const int removed = removeEmptySlotPages(folder->titleIds, perPage);
        const int newPageCount = std::max(1,
            (static_cast<int>(folder->titleIds.size()) + perPage - 1) / perPage);
        // pageCount alone can keep phantom empty pages alive even when titleIds
        // was already compact — always sync it. Also persist purged missing
        // titles even when no page was removed.
        const bool changed = removed > 0 || purgedMissing
            || folder->pageCount != newPageCount;
        folder->pageCount = newPageCount;
        if (!changed)
            return;
        if (!saveFoldersOrReport("delete_unused_folder_pages"))
            return;

        const int focusPage = std::clamp(stayPage - removedBefore, 0, folder->pageCount - 1);
        applyDisplayModel(buildOpenFolderModel(m_openFolderId), 0, false);
        syncPageIndicator();
        m_grid->setPage(focusPage);
        if (m_grid->focusGlobalIndex(focusPage * perPage)) {
            if (auto* cur = m_grid->focusManager().current())
                focusManager().setFocus(cur);
        }
        m_accessibility.announce(nxui::I18n::instance().tr(
            "page.unused_deleted", "Unused pages deleted"), true, true);
        updateCursor();
        return;
    }

    int removedBefore = 0;
    {
        auto& slots = mutableLayoutSlots();
        const int pages = std::max(1,
            (static_cast<int>(slots.size()) + perPage - 1) / perPage);
        slots.resize(static_cast<std::size_t>(pages * perPage), 0);
        for (int page = 0; page < stayPage; ++page) {
            if (pageSlotsEmpty(slots, page, perPage))
                ++removedBefore;
        }
    }
    const int removed = removeEmptySlotPages(mutableLayoutSlots(), perPage);
    if (removed <= 0)
        return;
    m_layoutDirty = true;
    saveMenuLayout();

    const int newPages = std::max(1,
        (static_cast<int>(mutableLayoutSlots().size()) + perPage - 1) / perPage);
    const int focusPage = std::clamp(stayPage - removedBefore, 0, newPages - 1);
    applyDisplayModel(buildRootFolderModel(), 0, false);
    syncPageIndicator();
    m_grid->setPage(focusPage);
    if (m_grid->focusGlobalIndex(focusPage * perPage)) {
        if (auto* cur = m_grid->focusManager().current())
            focusManager().setFocus(cur);
    }
    m_accessibility.announce(nxui::I18n::instance().tr(
        "page.unused_deleted", "Unused pages deleted"), true, true);
    updateCursor();
}

bool WiiUMenuApp::flipDynamicLinePage(int dir) {
    if (!m_grid || dir == 0 || m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return false;

    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int focus = m_grid->focusedGlobalIndex();
    if (focus < 0)
        return false;

    const auto& icons = m_grid->allIcons();
    const int totalIcons = static_cast<int>(icons.size());
    if (totalIcons <= 0)
        return false;

    auto nearestFocusable = [&](int prefer) -> int {
        if (prefer < 0) prefer = 0;
        if (prefer >= totalIcons) prefer = totalIcons - 1;
        if (icons[static_cast<std::size_t>(prefer)]
            && icons[static_cast<std::size_t>(prefer)]->isFocusable())
            return prefer;
        for (int dist = 1; dist < totalIcons; ++dist) {
            const int right = prefer + dist;
            if (right < totalIcons && icons[static_cast<std::size_t>(right)]
                && icons[static_cast<std::size_t>(right)]->isFocusable())
                return right;
            const int left = prefer - dist;
            if (left >= 0 && icons[static_cast<std::size_t>(left)]
                && icons[static_cast<std::size_t>(left)]->isFocusable())
                return left;
        }
        return -1;
    };

    // Predictable half-page landmarks: page start, page mid, … last title.
    // Shorter hops than a full page, and always landing on the same spots.
    std::vector<int> landmarks;
    landmarks.reserve(static_cast<std::size_t>(
        (totalIcons + perPage - 1) / perPage * 2 + 1));
    const int totalPages = std::max(1, (totalIcons + perPage - 1) / perPage);
    for (int page = 0; page < totalPages; ++page) {
        const int pageStart = page * perPage;
        const int pageEnd = std::min(totalIcons, pageStart + perPage);
        if (pageStart >= pageEnd)
            break;
        const int start = nearestFocusable(pageStart);
        if (start >= 0
            && (landmarks.empty() || landmarks.back() != start))
            landmarks.push_back(start);
        const int midPrefer = std::min(pageStart + perPage / 2, pageEnd - 1);
        const int mid = nearestFocusable(midPrefer);
        if (mid >= 0 && mid != start
            && (landmarks.empty() || landmarks.back() != mid))
            landmarks.push_back(mid);
    }
    const int last = nearestFocusable(totalIcons - 1);
    if (last >= 0
        && (landmarks.empty() || landmarks.back() != last))
        landmarks.push_back(last);
    if (landmarks.empty())
        return false;

    int best = -1;
    if (dir < 0) {
        for (int i = static_cast<int>(landmarks.size()) - 1; i >= 0; --i) {
            if (landmarks[static_cast<std::size_t>(i)] < focus) {
                best = landmarks[static_cast<std::size_t>(i)];
                break;
            }
        }
    } else {
        for (int landmark : landmarks) {
            if (landmark > focus) {
                best = landmark;
                break;
            }
        }
    }
    if (best < 0 && infiniteScrollActive() && !landmarks.empty())
        best = (dir < 0) ? landmarks.back() : landmarks.front();
    if (best < 0 || best == focus)
        return false;

    // Slightly slower than D-pad steps so the half-page glide reads clearly.
    constexpr float kTriggerScrollDuration = 0.48f;
    if (!m_grid->focusGlobalIndex(best, false, kTriggerScrollDuration))
        return false;
    if (auto* focused = m_grid->focusManager().current())
        focusManager().setFocus(focused);
    // Grid paging already carries the drop slot. Single-row ZL/ZR only moved
    // focus, so the ghost stayed on the old tile and A dropped nowhere useful.
    if (m_editMode)
        followSingleRowEditFocus(best);

    streamerOnPageChanged(best, 1, app().gpu(), app().renderer(),
                                 m_grid->allIcons());
    m_audio.playSfx(Sfx::PageChange);
    kickPageArrow(dir);
    updateCursor();
    syncSteamGridDbLogoArea();
    showFocusedSteamGridDbArtwork(false);
    return true;
}

bool WiiUMenuApp::snapGridRowEdge(int dir) {
    if (!m_grid || dir == 0 || m_appLayoutMode == AppLayoutMode::DynamicLine)
        return false;
    const int cols = std::max(1, m_grid->columns());
    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int page = m_grid->currentPage();
    const int focus = m_grid->focusedGlobalIndex();
    if (focus < 0)
        return false;

    const auto& icons = m_grid->allIcons();
    const int totalIcons = static_cast<int>(icons.size());
    if (totalIcons <= 0)
        return false;

    const int local = focus - page * perPage;
    const int row = std::clamp(local / cols, 0, std::max(0, m_grid->rowsPerPage() - 1));
    const int rowStart = page * perPage + row * cols;
    const int rowEnd = std::min(totalIcons - 1, rowStart + cols - 1);

    auto nearestFocusableInRow = [&](int prefer, int lo, int hi) -> int {
        prefer = std::clamp(prefer, lo, hi);
        if (prefer >= 0 && prefer < totalIcons
            && icons[static_cast<std::size_t>(prefer)]
            && icons[static_cast<std::size_t>(prefer)]->isFocusable())
            return prefer;
        for (int dist = 1; dist <= (hi - lo); ++dist) {
            const int right = prefer + dist;
            if (right <= hi && right < totalIcons
                && icons[static_cast<std::size_t>(right)]
                && icons[static_cast<std::size_t>(right)]->isFocusable())
                return right;
            const int left = prefer - dist;
            if (left >= lo
                && icons[static_cast<std::size_t>(left)]
                && icons[static_cast<std::size_t>(left)]->isFocusable())
                return left;
        }
        return -1;
    };

    const int target = (dir < 0)
        ? nearestFocusableInRow(rowStart, rowStart, rowEnd)
        : nearestFocusableInRow(rowEnd, rowStart, rowEnd);
    if (target < 0 || target == focus)
        return false;

    if (!m_grid->focusGlobalIndex(target, true))
        return false;
    if (auto* focused = m_grid->focusManager().current())
        focusManager().setFocus(focused);
    if (m_editMode)
        m_editTargetIndex = target;

    streamerOnPageChanged(page, perPage, app().gpu(), app().renderer(),
                                 m_grid->allIcons());
    m_audio.playSfx(Sfx::PageChange);
    kickPageArrow(dir);
    updateCursor();
    return true;
}

void WiiUMenuApp::retargetEditDropAfterPageFlip(int page) {
    if (!m_editMode || !m_grid || m_editTargetIndex < 0)
        return;
    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int sourcePage = m_editSourceIndex >= 0
        ? m_editSourceIndex / perPage : -1;
    if (page == sourcePage && m_editSourceIndex >= 0) {
        m_editTargetIndex = m_editSourceIndex;
    } else {
        const auto size = m_editHeldTitleId != 0
            ? layoutSlotSpan(m_editHeldTitleId)
            : switchu::widgets::WidgetSize{1, 1};
        std::vector<std::uint64_t> slots = viewLayoutSlots();
        if (m_editHeldTitleId != 0)
            std::replace(slots.begin(), slots.end(), m_editHeldTitleId,
                         std::uint64_t{0});
        const int local = m_editTargetIndex % perPage;
        int cand = page * perPage + local;
        if (cand >= m_model.count())
            cand = std::max(0, m_model.count() - 1);
        int drop = layoutDropAnchorFor(slots, cand, size);
        if (drop < 0 || drop / perPage != page) {
            drop = -1;
            const int pageEnd = std::min(page * perPage + perPage,
                                         static_cast<int>(slots.size()));
            for (int i = page * perPage; i < pageEnd; ++i) {
                if (!layoutFitsAt(slots, i, size))
                    continue;
                drop = i;
                break;
            }
        }
        m_editTargetIndex = drop >= 0 ? drop : cand;
    }
    if (m_editGhostIcon && m_editTargetIndex >= 0) {
        m_editGhostTargetRect = m_grid->gridSpanRect(
            m_editTargetIndex,
            m_editGhostIcon->gridSpanColumns(),
            m_editGhostIcon->gridSpanRows());
    }
}

bool WiiUMenuApp::flipPage(int dir) {
    if (!m_grid || m_grid->isTransitioning())
        return false;
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return false;
    if (m_appLayoutMode == AppLayoutMode::DynamicLine)
        return flipDynamicLinePage(dir);

    const int total = m_grid->totalPages();
    int p = m_grid->currentPage() + dir;
    if (p < 0 || p >= total) {
        if (infiniteScrollActive() && total > 1)
            p = (dir < 0) ? total - 1 : 0;
        else {
            // Already on first/last page: ZL → row start, ZR → row end.
            return snapGridRowEdge(dir);
        }
    }
    if (m_editMode && m_editTargetIndex >= 0)
        retargetEditDropAfterPageFlip(p);
    m_grid->startPageTransition(p, dir);
    m_audio.playSfx(Sfx::PageChange);
    kickPageArrow(dir);
    if (m_editMode) {
        const int perPage = std::max(1, m_grid->iconsPerPage());
        streamerOnPageChanged(p, perPage, app().gpu(), app().renderer(),
                              m_grid->allIcons());
    }
    updateCursor();
    return true;
}

bool WiiUMenuApp::jumpToPageEdge(int dir) {
    if (!m_grid || dir == 0 || m_grid->isTransitioning())
        return false;
    if (m_layoutTransition.kind != LayoutTransitionKind::Idle)
        return false;
    if (m_navigator.route() != switchu::navigation::Route::Home
        || focusRoot() != &rootBox())
        return false;

    // Last-page ZR hold is owned by add-page — do not steal it.
    if (dir > 0 && addPageAvailable())
        return false;

    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        const auto& icons = m_grid->allIcons();
        const int totalIcons = static_cast<int>(icons.size());
        if (totalIcons <= 0)
            return false;
        int target = -1;
        if (dir < 0) {
            for (int i = 0; i < totalIcons; ++i) {
                if (icons[static_cast<std::size_t>(i)]
                    && icons[static_cast<std::size_t>(i)]->isFocusable()) {
                    target = i;
                    break;
                }
            }
        } else {
            for (int i = totalIcons - 1; i >= 0; --i) {
                if (icons[static_cast<std::size_t>(i)]
                    && icons[static_cast<std::size_t>(i)]->isFocusable()) {
                    target = i;
                    break;
                }
            }
        }
        if (target < 0 || target == m_grid->focusedGlobalIndex())
            return false;
        constexpr float kJumpDur = 0.48f;
        if (!m_grid->focusGlobalIndex(target, false, kJumpDur))
            return false;
        if (auto* focused = m_grid->focusManager().current())
            focusManager().setFocus(focused);
        if (m_editMode)
            followSingleRowEditFocus(target);
        streamerOnPageChanged(target, 1, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
        m_audio.playSfx(Sfx::PageChange);
        kickPageArrow(dir);
        updateCursor();
        syncSteamGridDbLogoArea();
        showFocusedSteamGridDbArtwork(false);
        return true;
    }

    const int total = m_grid->totalPages();
    if (total <= 1)
        return false;
    const int target = (dir < 0) ? 0 : total - 1;
    const int cur = m_grid->currentPage();
    if (target == cur)
        return false;
    if (m_editMode && m_editTargetIndex >= 0)
        retargetEditDropAfterPageFlip(target);
    m_grid->startPageTransition(target, dir < 0 ? -1 : 1);
    m_audio.playSfx(Sfx::PageChange);
    kickPageArrow(dir);
    return true;
}

void WiiUMenuApp::renderPageArrows(nxui::Renderer& ren) {
    // Match hint-bar glyph size; default chevron uses soft textPrimary tint.
    constexpr float kGlyphScale = kHintIconScale;

    auto drawArrow = [&](bool left, const nxui::Texture& tex,
                         const PageArrowAnim& anim, const std::string& glyph,
                         bool plus) {
        // Hard gate: never paint chevrons when the option is off (add-page + ok).
        if (!plus && !m_config.showPageArrows)
            return;
        if (anim.show <= 0.002f || (!plus && !tex.valid()))
            return;

        const float e = anim.show * anim.show * (3.f - 2.f * anim.show);
        const float bump = anim.press * anim.press;
        const nxui::Rect base = pageArrowRect(left);
        const float outward = (left ? -1.f : 1.f) * ((1.f - e) * 16.f + bump * 9.f);
        const float grow = plus ? 0.10f * m_addPageHold : 0.f;
        const float scale = (0.86f + 0.14f * e) * (1.f + 0.18f * bump + grow);

        const float cx = base.x + base.width * 0.5f + outward;
        const float cy = base.y + base.height * 0.5f;
        const float w = base.width * scale;
        const float h = base.height * scale;

        if (plus) {
            const float ring = std::min(w, h) * 0.40f;
            ren.drawCircle({cx, cy + 2.f}, ring,
                           nxui::Color(0.02f, 0.04f, 0.06f, 0.32f * e), 28);
            ren.drawCircle({cx, cy}, ring,
                           m_theme.panelBase.withAlpha(0.88f * e), 28);
            ren.drawCircle({cx, cy}, ring - 1.6f,
                           m_theme.panelHighlight.withAlpha(0.10f * e), 28);

            const float bar = ring * 0.92f;
            const float thick = std::max(2.f, ring * 0.17f);
            const nxui::Color ink = m_theme.textPrimary.withAlpha(0.92f * e);
            ren.drawRoundedRect({cx - bar * 0.5f, cy - thick * 0.5f, bar, thick},
                                ink, thick * 0.5f);
            ren.drawRoundedRect({cx - thick * 0.5f, cy - bar * 0.5f, thick, bar},
                                ink, thick * 0.5f);

            if (m_addPageHold > 0.002f) {
                constexpr int kSegments = 44;
                const float rr = ring + 3.5f;
                const int lit = std::max(1, (int)std::ceil(kSegments * m_addPageHold));
                const nxui::Color arc = m_theme.cursorNormal.withAlpha(0.95f * e);
                for (int i = 0; i < lit; ++i) {
                    const float a0 = -1.5707963f + 6.2831853f * (float)i / kSegments;
                    const float a1 = -1.5707963f + 6.2831853f * (float)(i + 1) / kSegments;
                    ren.drawLine({cx + std::cos(a0) * rr, cy + std::sin(a0) * rr},
                                 {cx + std::cos(a1) * rr, cy + std::sin(a1) * rr},
                                 arc, 3.f);
                }
            }
        } else {
            ren.drawTexture(&tex, {cx - w * 0.5f, cy - h * 0.5f, w, h},
                            m_theme.textPrimary.withAlpha(0.70f * e));
        }

        const nxui::Vec2 gs = m_fontIcons.measure(glyph);
        ren.drawText(glyph, {cx - gs.x * kGlyphScale * 0.5f, cy + h * 0.5f + 6.f},
                     &m_fontIcons, m_theme.textPrimary.withAlpha(0.9f * e), kGlyphScale);
    };

    drawArrow(true, m_arrowTexLeft, m_arrowAnimLeft, buttonGlyph(nxui::Button::ZL), false);
    drawArrow(false, m_arrowTexRight, m_arrowAnimRight, buttonGlyph(nxui::Button::ZR),
              m_addPageMode);
}

void WiiUMenuApp::renderDeletePageButton(nxui::Renderer& ren) {
    if (m_deletePageShow <= 0.002f)
        return;
    if ((m_dialog && m_dialog->isActive()) ||
        (m_progressDialog && m_progressDialog->isActive()) ||
        (m_contextMenu && m_contextMenu->isActive()) ||
        (m_homeLayoutMenu && m_homeLayoutMenu->isActive()) ||
        (m_textEntry && m_textEntry->isActive()) ||
        (m_userSelect && m_userSelect->isActive()) ||
        (m_settings && m_settings->isActive()) ||
        (m_themeShop && m_themeShop->isActive()) ||
        (m_gameOptions && m_gameOptions->isActive()) ||
        (m_folderOptions && m_folderOptions->isActive()) ||
        (m_quickSettings && m_quickSettings->isActive()) ||
        (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) ||
        (m_profileCarousel && m_profileCarousel->isActive()))
        return;

    const float e = m_deletePageShow * m_deletePageShow * (3.f - 2.f * m_deletePageShow);
    const nxui::Rect base = deletePageButtonRect();
    const float grow = 0.10f * m_deletePageHold;
    const float scale = 1.f + grow;
    const float cx = base.x + base.width * 0.5f;
    const float cy = base.y + base.height * 0.5f;
    const float ring = std::min(base.width, base.height) * 0.42f * scale;

    ren.drawCircle({cx, cy + 2.f}, ring,
                   nxui::Color(0.02f, 0.04f, 0.06f, 0.32f * e), 28);
    ren.drawCircle({cx, cy}, ring,
                   m_theme.panelBase.withAlpha(0.88f * e), 28);
    ren.drawCircle({cx, cy}, ring - 1.6f,
                   m_theme.panelHighlight.withAlpha(0.10f * e), 28);

    const float bar = ring * 0.92f;
    const float thick = std::max(2.f, ring * 0.17f);
    const nxui::Color ink = m_theme.textPrimary.withAlpha(0.92f * e);
    ren.drawRoundedRect({cx - bar * 0.5f, cy - thick * 0.5f, bar, thick},
                        ink, thick * 0.5f);

    if (m_deletePageHold > 0.002f) {
        constexpr int kSegments = 44;
        const float rr = ring + 3.5f;
        const int lit = std::max(1, (int)std::ceil(kSegments * m_deletePageHold));
        const nxui::Color arc = m_theme.cursorNormal.withAlpha(0.95f * e);
        for (int i = 0; i < lit; ++i) {
            const float a0 = -1.5707963f + 6.2831853f * (float)i / kSegments;
            const float a1 = -1.5707963f + 6.2831853f * (float)(i + 1) / kSegments;
            ren.drawLine({cx + std::cos(a0) * rr, cy + std::sin(a0) * rr},
                         {cx + std::cos(a1) * rr, cy + std::sin(a1) * rr},
                         arc, 3.f);
        }
    }

    // Match the on-screen −: Minus glyph sits under the circle (hold to delete).
    constexpr float kGlyphScale = 0.70f;
    const std::string glyph = buttonGlyph(nxui::Button::Minus);
    const nxui::Vec2 gs = m_fontIcons.measure(glyph);
    ren.drawText(glyph, {cx - gs.x * kGlyphScale * 0.5f, cy + ring + 6.f},
                 &m_fontIcons, m_theme.textPrimary.withAlpha(0.9f * e), kGlyphScale);
}

void WiiUMenuApp::onRender(nxui::Renderer& ren) {
    if (m_folderCaptureRequested) {
        if (ren.gpu().offscreenReady()) {
            // Cache one complete HOME frame, then use the fork's compact,
            // overlapping blur kernel. Keeping the sample spread below 2.5
            // avoids the visible square lattice produced by wide taps.
            ren.captureToOffscreen(false);
            ren.applyBlur(4.f, 2);
            ren.copyOffscreen(0, 2);
        }
        m_folderCaptureRequested = false;
        m_folderCaptureReady = true;
    }
    if (m_fastReturnStartupTick != 0) {
        const auto elapsedMs = static_cast<unsigned long>(
            armTicksToNs(armGetSystemTick() - m_fastReturnStartupTick) / 1'000'000ULL);
        DebugLog::log("[first-frame] fast HOME return rendered in %lums", elapsedMs);
        m_fastReturnStartupTick = 0;
    }
    if (m_returnFadeTimer > 0.f) {
        float alpha = m_returnFadeTimer / kReturnFadeInDur;
        ren.drawRect({0, 0, 1280, 720}, nxui::Color(0, 0, 0, alpha));
    }
    if (m_tutorialStartupFadeTimer > 0.f &&
        (m_tutorialStartupFadeDeadlineTick == 0 ||
         armGetSystemTick() < m_tutorialStartupFadeDeadlineTick)) {
        float t = std::clamp(m_tutorialStartupFadeTimer / kTutorialStartupFadeDur, 0.f, 1.f);
        float alpha = nxui::Easing::outCubic(t);
        ren.drawRect({0, 0, 1280, 720}, nxui::Color(1.f, 1.f, 1.f, alpha));
    } else if (m_tutorialStartupFadeTimer > 0.f) {
        m_tutorialStartupFadeTimer = 0.f;
        m_tutorialStartupFadeDeadlineTick = 0;
    }

    if (m_touchHitIndex >= 0 && !m_touchOnFocused && app().input().isTouching()) {
        const auto& icons = m_grid->pageIcons();
        if (m_touchHitIndex < (int)icons.size()) {
            nxui::Rect r = icons[m_touchHitIndex]->focusRect();
            float cr = icons[m_touchHitIndex]->cornerRadius();
            ren.drawRoundedRect(r, nxui::Color(1.f, 1.f, 1.f, 0.18f), cr);
        }
    }

    syncPageIndicator();

    if (m_themeRenderDebugFrames > 0) {
        nxui::Widget* focus = focusManager().current();
        nxui::Widget* focusParent = focus ? focus->parent() : nullptr;
        const std::vector<GlossyIcon*> emptyPageIcons;
        const std::vector<GlossyIcon*>& pageIcons =
            m_grid ? m_grid->pageIcons() : emptyPageIcons;
        GlossyIcon* firstPageIcon = pageIcons.empty() ? nullptr : pageIcons.front();
        const nxui::Texture* firstTexture = firstPageIcon ? firstPageIcon->texture() : nullptr;

        DebugLog::log("[theme-render] preset=%s focus=%s parent=%s rootChildren=%zu contentChildren=%zu overlayChildren=%zu grid(all=%zu page=%zu vis=%d op=%.2f firstTex=%d firstIconVis=%d firstIconOp=%.2f) settings(active=%d vis=%d op=%.2f) themeshop(active=%d vis=%d op=%.2f)",
                      m_activePresetName.c_str(),
                      safeTag(focus),
                      safeTag(focusParent),
                      rootBox().children().size(),
                      m_contentLayer ? m_contentLayer->children().size() : 0,
                      m_overlayLayer ? m_overlayLayer->children().size() : 0,
                      m_grid ? m_grid->allIcons().size() : 0,
                      pageIcons.size(),
                      m_grid && m_grid->isVisible() ? 1 : 0,
                      m_grid ? m_grid->opacity() : 0.f,
                      (firstTexture && firstTexture->valid()) ? 1 : 0,
                      (firstPageIcon && firstPageIcon->isVisible()) ? 1 : 0,
                      firstPageIcon ? firstPageIcon->opacity() : 0.f,
                      (m_settings && m_settings->isActive()) ? 1 : 0,
                      (m_settings && m_settings->isVisible()) ? 1 : 0,
                      m_settings ? m_settings->opacity() : 0.f,
                      (m_themeShop && m_themeShop->isActive()) ? 1 : 0,
                      (m_themeShop && m_themeShop->isVisible()) ? 1 : 0,
                      m_themeShop ? m_themeShop->opacity() : 0.f);
        --m_themeRenderDebugFrames;
    }

    // Final topmost pass for move-mode ghost.
    if (m_editMode && m_editGhostIcon) {
        const nxui::Rect gr = m_editGhostIcon->rect();
        ren.drawRoundedRect({gr.x + 2.f, gr.y + 12.f, gr.width, gr.height},
                            nxui::Color(0.02f, 0.04f, 0.06f, 0.32f),
                            m_editGhostIcon->cornerRadius() + 2.f);
        m_editGhostIcon->render(ren);
    }

    if (!m_lockViewActive) {
        renderPageArrows(ren);
        renderDeletePageButton(ren);
        renderRewrapHoldProgress(ren);
        if (m_config.actionHintStyle == "panel")
            renderActionHintPanel(ren);
        else
            renderActionHintBar(ren);
    }

    // Leave splash last (under debug only) so bottom-right action hints /
    // arrows do not pop on top of the frosted cover before the crossfade.
    if (leaveSplashActive() && m_leaveSplashTex.valid()) {
        // Smoothstep the dissolve so mid-fade doesn't look like 2–3 hard steps
        // when a frame hitch still eats a chunk of linear alpha.
        float alpha = 1.f;
        if (m_leaveSplashPhase != LeaveSplashPhase::Hold) {
            const float t = std::clamp(m_leaveSplashFade, 0.f, 1.f);
            alpha = t * t * (3.f - 2.f * t);
        }
        float scale = 1.f;
        // HOME suspend: 1.02 → 1.0 punch overlaps the dissolve (looks cooler).
        // Close Software stays 1.0 — no zoom. Don't advance punch by icon-wait
        // time — that finished the zoom under cover and killed the sync.
        // Longer eased fade + Fade dt cap keep concurrent zoom+alpha smooth.
        if (!m_heavyAppExitReturn) {
            float elapsed = 0.f;
            if (m_leaveSplashPhase == LeaveSplashPhase::Hold)
                elapsed = leaveSplashHoldDur() - m_leaveSplashHoldRemaining;
            else
                elapsed = leaveSplashHoldDur()
                    + (1.f - m_leaveSplashFade) * leaveSplashFadeDur();
            constexpr float kPunchDur = 0.20f;
            const float punchT = std::clamp(elapsed / kPunchDur, 0.f, 1.f);
            scale = 1.f + 0.02f * (1.f - nxui::Easing::outCubic(punchT));
        }
        // FB-captured splash — map into the current layout so portrait stays tall.
        ren.drawTextureFramebufferCover(&m_leaveSplashTex,
                                        nxui::Color::white().withAlpha(alpha),
                                        scale);
    }

#ifdef SWITCHU_DEBUG_UI
    if (m_debugOverlay) {
        m_debugOverlay->render(ren, app().input(), m_showDebugOverlay);
    }
#endif
}
