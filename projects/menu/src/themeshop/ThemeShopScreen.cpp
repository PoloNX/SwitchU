#include "ThemeShopScreen.hpp"

#include "ThemeShopLayout.hpp"
#include "ThemeShopPreviewPipeline.hpp"
#include "ThemeHttp.hpp"
#include "widgets/AdaptiveIconLoad.hpp"
#include "widgets/LockClockFonts.hpp"

#include "core/DebugLog.hpp"
#include "core/PerfProbe.hpp"

#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/ImageDecode.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <nxui/third_party/stb/stb_image.h>

#include <curlpp/Easy.hpp>
#include <curlpp/Infos.hpp>
#include <curlpp/Options.hpp>
#include <curlpp/cURLpp.hpp>
#include <switch.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <unordered_set>

namespace {

constexpr int kCommunityPreviewGridCols = themeshop::layout::kGridCols;
constexpr int kCommunityPreviewVisibleRows = themeshop::layout::kVisibleRows;
constexpr int kCommunityPreviewEntriesPerPage = themeshop::layout::kEntriesPerPage;
// Fill a 3x2 shelf quickly; still capped so GPU/HTTP stay polite.
constexpr int kMaxPreviewUploadsPerFrame = themeshop::preview::kMaxUploadsPerFrame;
// Current + ±1 neighbor shelves in flight so the next ZL/ZR is already decoding.
// Downloaded (awaiting GPU upload) must NOT count — that used to block prefetch.
constexpr int kMaxPreviewDownloadsInFlight = kCommunityPreviewEntriesPerPage * 3;
constexpr int kMaxInstalledPreviewDecodesInFlight = kCommunityPreviewEntriesPerPage * 2;
constexpr int kCommunityPreviewGridMaxSide = themeshop::preview::kGridMaxSide;
constexpr int kCommunityPreviewDetailMaxSide = themeshop::preview::kDetailMaxSide;
constexpr int kCommunityPreviewMaxSide = kCommunityPreviewGridMaxSide; // legacy alias
constexpr int kInstalledPreviewCachePages = 4; // current ± neighbors (2-row pages)

bool startsWith(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

// Decode + downscale off the UI thread (Community used to stbi+upload on main).
bool decodeCommunityCoverPixels(const std::vector<std::uint8_t>& bytes,
                                int maxSide,
                                std::vector<std::uint8_t>& outPixels,
                                int& outW,
                                int& outH) {
    outPixels.clear();
    outW = 0;
    outH = 0;
    if (bytes.empty())
        return false;

    int w = 0, h = 0;
    std::uint8_t* owned = nxui::image::decodeMemory(
        bytes.data(), bytes.size(), maxSide, w, h);
    if (!owned || w <= 0 || h <= 0) {
        if (owned)
            std::free(owned);
        return false;
    }

    outPixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
    std::memcpy(outPixels.data(), owned, outPixels.size());
    std::free(owned);
    outW = w;
    outH = h;
    return true;
}

std::string trimLeadingSlashes(std::string value) {
    while (!value.empty() && value.front() == '/')
        value.erase(value.begin());
    return value;
}

std::string trimWhitespace(std::string value) {
    auto isSpace = [](unsigned char ch) {
        return std::isspace(ch) != 0;
    };

    while (!value.empty() && isSpace((unsigned char)value.front()))
        value.erase(value.begin());
    while (!value.empty() && isSpace((unsigned char)value.back()))
        value.pop_back();
    return value;
}

std::string asciiLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return (char)std::tolower(ch);
    });
    return value;
}

bool containsInsensitive(const std::string& haystack, const std::string& needleLower) {
    if (needleLower.empty())
        return true;
    return asciiLower(haystack).find(needleLower) != std::string::npos;
}

bool matchesSearch(const ThemeShopScreen::ThemeShopEntry& entry, const std::string& needleLower) {
    return needleLower.empty()
        || containsInsensitive(entry.name, needleLower)
        || containsInsensitive(entry.author, needleLower)
        || containsInsensitive(entry.id, needleLower)
        || containsInsensitive(entry.version, needleLower)
        || containsInsensitive(entry.source, needleLower)
        || containsInsensitive(entry.soundPreset, needleLower);
}

bool matchesSearch(const ThemeCatalogClient::Entry& entry, const std::string& needleLower) {
    return needleLower.empty()
        || containsInsensitive(entry.name, needleLower)
        || containsInsensitive(entry.id, needleLower)
        || containsInsensitive(entry.version, needleLower)
        || containsInsensitive(entry.author, needleLower);
}

} // namespace

ThemeShopScreen::ThemeShopScreen()
    : TabbedOverlayScreen(ScreenMode::ThemeShop) {
}

void ThemeShopScreen::setThreadPool(nxui::ThreadPool* pool) {
    m_threadPool = pool;
}

void ThemeShopScreen::setRenderContext(nxui::GpuDevice* gpu, nxui::Renderer* renderer) {
    m_gpu = gpu;
    m_renderer = renderer;
}

nxui::Font* ThemeShopScreen::ensureLockClockPreviewFont(const std::string& id) {
    if (!m_gpu || !m_renderer)
        return nullptr;

    const std::string key = id.empty() ? std::string("theme") : id;
    if (auto it = m_lockClockPreviewFonts.find(key); it != m_lockClockPreviewFonts.end())
        return it->second.get();

    const auto& entries = m_lockClockFontEntries.empty()
        ? switchu::lockfonts::builtinEntries()
        : m_lockClockFontEntries;
    const std::string path = switchu::lockfonts::resolvePath(
        key,
        entries,
        m_lockClockAssetsRoot.empty() ? std::string("sdmc:/switch/SwitchU")
                                      : m_lockClockAssetsRoot,
        m_lockClockThemeFontPath);

    auto font = std::make_unique<nxui::Font>();
    // Row-height sample beside the selector (Lock itself still uses 108pt).
    if (!font->load(*m_gpu, *m_renderer, path, 28))
        return nullptr;

    nxui::Font* raw = font.get();
    m_lockClockPreviewFonts.emplace(key, std::move(font));
    return raw;
}

void ThemeShopScreen::show() {
    m_catalogNeedsNetworkRefresh = true;
    m_lastCustomTabIndex = -1;
    m_shopBranchFocused = false;
    TabbedOverlayScreen::show();
}

void ThemeShopScreen::refreshCommunityCatalog(bool forceNetwork) {
    if (!m_threadPool)
        return;

    // Explicit Refresh still deletes the SD copy so a corrupt/partial cache
    // cannot stick. Routine opens re-fetch over the network while keeping the
    // file as an offline fallback (see ThemeCatalogClient::loadCatalog).
    if (forceNetwork) {
        std::error_code ec;
        const std::string catalogIndex =
            std::string(themeshop::preview::kCommunityDiskDir) + "/catalog_index.json";
        std::filesystem::remove(catalogIndex, ec);
    }

    m_catalogNeedsNetworkRefresh = false;
    m_catalogClient.refresh(*m_threadPool);
    syncCommunityCatalog(m_catalogClient.snapshot());
}

void ThemeShopScreen::ensureCommunityCatalogWarm() {
    if (!m_threadPool)
        return;
    if (m_communityTransferState.isRunning())
        return;
    if (m_communityRevision == 0 || m_catalogNeedsNetworkRefresh) {
        refreshCommunityCatalog(false);
        return;
    }
    // Prefetch is owned by updateCustomContent (once/frame) — do not double-queue
    // the neighborhood from here (was re-scanning Idle slots every tick).
}

void ThemeShopScreen::prefetchCommunityShelfNeighborhood() {
    if (m_communityEntries.empty() || !m_threadPool)
        return;
    if (m_packageTransferState.isRunning())
        return;

    std::unordered_set<std::string> queued;
    auto queueCover = [&](int index) {
        if (index < 0 || index >= static_cast<int>(m_communityEntries.size()))
            return;
        const std::string& cover = m_communityEntries[static_cast<std::size_t>(index)].cover;
        std::string url = resolveCommunityPreviewUrl(cover);
        if (url.empty() || !queued.emplace(std::move(url)).second)
            return;
        primeCommunityPreview(cover);
    };

    // Always keep page 1 warm (first focus / reset).
    for (int i = 0; i < kCommunityPreviewEntriesPerPage; ++i)
        queueCover(i);

    // Pin the last Community scroll window ±2 shelves so the next cold flip
    // is already downloading/decoding off-thread.
    const int scroll = m_communityScrollRow;
    const int start = std::max(0, (scroll - kCommunityPreviewVisibleRows * 2) * kCommunityPreviewGridCols);
    const int end = std::min(static_cast<int>(m_communityEntries.size()),
                             (scroll + kCommunityPreviewVisibleRows * 3) * kCommunityPreviewGridCols);
    for (int i = start; i < end; ++i)
        queueCover(i);
}

void ThemeShopScreen::setThemeShopState(const std::vector<ThemeShopEntry>& entries,
                                        const std::string& activeId) {
    m_allThemeShopEntries = entries;
    // Keep Ready GPU covers across refreshThemeShopState / reopen — clearing here
    // forced a full re-decode every Theme Shop open (logs: decode storm on show()).
    applySearchFilter();

    auto hasId = [&](const std::string& id) {
        return std::any_of(m_themeShopEntries.begin(), m_themeShopEntries.end(),
                           [&](const ThemeShopEntry& entry) {
                               return entry.id == id;
                           });
    };

    if (m_themeShopEntries.empty()) {
        m_themeShopSelectedId.clear();
        return;
    }

    if (!hasId(m_themeShopSelectedId))
        m_themeShopSelectedId = activeId;
    if (!hasId(m_themeShopSelectedId))
        m_themeShopSelectedId = m_themeShopEntries.front().id;
}

void ThemeShopScreen::setIconPackState(const std::vector<ThemeShopEntry>& entries,
                                       const std::string& activeId) {
    m_allIconPackEntries = entries;
    applySearchFilter();

    auto hasId = [&](const std::string& id) {
        return std::any_of(m_iconPackEntries.begin(), m_iconPackEntries.end(),
                           [&](const ThemeShopEntry& entry) {
                               return entry.id == id;
                           });
    };

    if (m_iconPackEntries.empty()) {
        m_iconPackSelectedId.clear();
        return;
    }

    if (!hasId(m_iconPackSelectedId))
        m_iconPackSelectedId = activeId;
    if (!hasId(m_iconPackSelectedId))
        m_iconPackSelectedId = m_iconPackEntries.front().id;
}

void ThemeShopScreen::setPackageTransferState(const ThemeTransferState& state,
                                              std::string themeId,
                                              bool installMode) {
    m_packageTransferState = state;
    m_packageTransferThemeId = std::move(themeId);
    m_packageTransferInstallMode = installMode;
    // Do not clearCommunityPreviewCache() here — install used to waitIdle-nuke
    // every cover. Progress lives on-card / thin sheet instead.
}

const ThemeShopScreen::ThemeShopEntry* ThemeShopScreen::selectedThemeShopEntry() const {
    if (isIconsTab()) {
        if (m_iconPackEntries.empty())
            return nullptr;
        for (const auto& entry : m_iconPackEntries) {
            if (entry.id == m_iconPackSelectedId)
                return &entry;
        }
        return &m_iconPackEntries.front();
    }

    if (m_themeShopEntries.empty())
        return nullptr;

    for (const auto& entry : m_themeShopEntries) {
        if (entry.id == m_themeShopSelectedId)
            return &entry;
    }

    return &m_themeShopEntries.front();
}

const ThemeCatalogClient::Entry* ThemeShopScreen::selectedCommunityThemeEntry() const {
    if (m_communityEntries.empty())
        return nullptr;

    for (const auto& entry : m_communityEntries) {
        if (entry.id == m_communitySelectedId)
            return &entry;
    }

    return &m_communityEntries.front();
}

const ThemeCatalogClient::Entry* ThemeShopScreen::findCommunityThemeEntry(const std::string& themeId) const {
    for (const auto& entry : m_allCommunityEntries) {
        if (entry.id == themeId)
            return &entry;
    }
    return nullptr;
}

int ThemeShopScreen::detailScreenshotCount() const {
    if (!isCommunityTab())
        return 0;

    const auto* entry = selectedCommunityThemeEntry();
    if (!entry)
        return 0;

    return (int)entry->screenshots.size();
}

std::string ThemeShopScreen::currentDetailCommunityPreviewPath() const {
    const auto* entry = selectedCommunityThemeEntry();
    if (!entry)
        return {};

    if (!entry->screenshots.empty()) {
        int index = std::clamp(m_detailScreenshotIndex, 0, (int)entry->screenshots.size() - 1);
        return entry->screenshots[(size_t)index];
    }

    return entry->cover;
}

void ThemeShopScreen::clampDetailScreenshotIndex() {
    int count = detailScreenshotCount();
    if (count <= 0) {
        m_detailScreenshotIndex = 0;
        m_detailFullscreen = false;
        if (m_detailFocusArea == DetailFocusArea::Preview)
            m_detailFocusArea = DetailFocusArea::Buttons;
        return;
    }

    m_detailScreenshotIndex = std::clamp(m_detailScreenshotIndex, 0, count - 1);
}

void ThemeShopScreen::stepDetailScreenshot(int delta) {
    int count = detailScreenshotCount();
    if (count <= 0)
        return;

    int nextIndex = std::clamp(m_detailScreenshotIndex + delta, 0, count - 1);
    if (nextIndex == m_detailScreenshotIndex)
        return;

    m_detailScreenshotIndex = nextIndex;
    primeCommunityPreview(currentDetailCommunityPreviewPath());
}

void ThemeShopScreen::applySearchFilter() {
    const std::string needleLower = asciiLower(trimWhitespace(m_searchQuery));
    const bool newestFirst = m_catalogSortMode == CatalogSortMode::Newest;

    m_themeShopEntries.clear();
    m_themeShopEntries.reserve(m_allThemeShopEntries.size());
    for (const auto& entry : m_allThemeShopEntries) {
        if (matchesSearch(entry, needleLower))
            m_themeShopEntries.push_back(entry);
    }

    m_communityEntries.clear();
    m_communityEntries.reserve(m_allCommunityEntries.size());
    for (const auto& entry : m_allCommunityEntries) {
        if (matchesSearch(entry, needleLower))
            m_communityEntries.push_back(entry);
    }

    m_iconPackEntries.clear();
    m_iconPackEntries.reserve(m_allIconPackEntries.size());
    for (const auto& entry : m_allIconPackEntries) {
        if (!matchesSearch(entry, needleLower))
            continue;
        // Icons Installed = on console; Icons Shop = catalog (incl. already
        // installed packs — same as Theme Shop Community listing everything).
        if (m_iconsShelfMode == ShelfMode::Installed) {
            if (!entry.installed)
                continue;
        } else if (!entry.catalog) {
            continue;
        }
        m_iconPackEntries.push_back(entry);
    }

    auto byName = [](const auto& lhs, const auto& rhs) {
        if (lhs.name != rhs.name)
            return lhs.name < rhs.name;
        return lhs.id < rhs.id;
    };
    auto byNewest = [&](const auto& lhs, const auto& rhs) {
        if (lhs.sortStamp != rhs.sortStamp)
            return lhs.sortStamp > rhs.sortStamp;
        return byName(lhs, rhs);
    };

    if (newestFirst) {
        std::stable_sort(m_themeShopEntries.begin(), m_themeShopEntries.end(), byNewest);
        std::stable_sort(m_communityEntries.begin(), m_communityEntries.end(), byNewest);
        std::stable_sort(m_iconPackEntries.begin(), m_iconPackEntries.end(), byNewest);
    } else {
        std::stable_sort(m_themeShopEntries.begin(), m_themeShopEntries.end(), byName);
        std::stable_sort(m_communityEntries.begin(), m_communityEntries.end(), byName);
        std::stable_sort(m_iconPackEntries.begin(), m_iconPackEntries.end(), byName);
    }

    auto syncSelection = [](const auto& entries, std::string& selectedId) {
        auto hasId = [&](const std::string& id) {
            return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
                return entry.id == id;
            });
        };

        if (entries.empty()) {
            selectedId.clear();
            return;
        }

        if (!hasId(selectedId))
            selectedId = entries.front().id;
    };

    syncSelection(m_themeShopEntries, m_themeShopSelectedId);
    syncSelection(m_communityEntries, m_communitySelectedId);
    syncSelection(m_iconPackEntries, m_iconPackSelectedId);

    if (m_themeShopEntries.empty())
        m_installedScrollRow = 0;
    if (m_communityEntries.empty())
        m_communityScrollRow = 0;
    if (m_iconPackEntries.empty())
        m_iconPackScrollRow = 0;
}

bool ThemeShopScreen::promptSearchQuery() {
    if (m_searchRequestCb) m_searchRequestCb(m_searchQuery);
    return true;
}

void ThemeShopScreen::setSearchQuery(std::string query) {
    m_searchQuery = trimWhitespace(query);
    closeDetail();
    applySearchFilter();
    ensureSelectionVisible();
}

void ThemeShopScreen::clearSearchQuery() {
    if (m_searchQuery.empty())
        return;
    setSearchQuery({});
}

void ThemeShopScreen::cycleCatalogSortMode() {
    m_catalogSortMode = (m_catalogSortMode == CatalogSortMode::Newest)
        ? CatalogSortMode::NameAsc
        : CatalogSortMode::Newest;
    applySearchFilter();
    ensureSelectionVisible();
}

bool ThemeShopScreen::pollCommunityCatalog() {
    if (!m_catalogClient.poll())
        return false;

    auto snapshot = m_catalogClient.snapshot();
    if (snapshot.revision == m_communityRevision)
        return false;

    syncCommunityCatalog(snapshot);
    return true;
}

std::string ThemeShopScreen::resolveCommunityPreviewUrl(const ThemeCatalogClient::Entry& entry) const {
    return resolveCommunityPreviewUrl(entry.cover);
}

std::string ThemeShopScreen::resolveCommunityPreviewUrl(const std::string& previewPath) const {
    if (previewPath.empty())
        return {};
    if (startsWith(previewPath, "https://") || startsWith(previewPath, "http://"))
        return previewPath;

    const std::string& catalogUrl = m_catalogClient.catalogUrl();
    std::size_t slash = catalogUrl.find_last_of('/');
    if (slash == std::string::npos)
        return previewPath;
    return catalogUrl.substr(0, slash + 1) + trimLeadingSlashes(previewPath);
}

std::shared_ptr<ThemeShopScreen::PreviewImageState> ThemeShopScreen::communityPreviewState(const std::string& previewPath) const {
    std::string url = resolveCommunityPreviewUrl(previewPath);
    if (url.empty())
        return nullptr;

    auto it = m_communityPreviewCache.find(url);
    if (it == m_communityPreviewCache.end())
        return nullptr;
    return it->second;
}

std::shared_ptr<ThemeShopScreen::PreviewImageState> ThemeShopScreen::communityPreviewState(const ThemeCatalogClient::Entry& entry) const {
    return communityPreviewState(entry.cover);
}

ThemeShopScreen::PreviewPhase ThemeShopScreen::communityPreviewPhase(const std::string& previewPath) const {
    auto state = communityPreviewState(previewPath);
    if (!state)
        return previewPath.empty() ? PreviewPhase::Failed : PreviewPhase::Idle;

    std::lock_guard<std::mutex> lk(state->mutex);
    return state->phase;
}

ThemeShopScreen::PreviewPhase ThemeShopScreen::communityPreviewPhase(const ThemeCatalogClient::Entry& entry) const {
    return communityPreviewPhase(entry.cover);
}

const nxui::Texture* ThemeShopScreen::communityPreviewTexture(const std::string& previewPath) const {
    auto state = communityPreviewState(previewPath);
    if (!state)
        return nullptr;

    std::lock_guard<std::mutex> lk(state->mutex);
    if (state->phase != PreviewPhase::Ready || !state->texture.valid())
        return nullptr;
    return &state->texture;
}

const nxui::Texture* ThemeShopScreen::communityPreviewTexture(const ThemeCatalogClient::Entry& entry) const {
    return communityPreviewTexture(entry.cover);
}

std::string ThemeShopScreen::installedPreviewCacheKey(const std::string& previewPath,
                                                      bool adaptiveLoad,
                                                      const std::string& iconPackId,
                                                      const switchu::icons::HslAdjust* hslOverride) const {
    if (!adaptiveLoad)
        return previewPath;
    // Draft detail scrubbing reuses one slot (reloads in place). Committed grid
    // previews key by HSL so they stay frozen while drafting.
    if (hslOverride)
        return previewPath + "#draft";
    const switchu::icons::HslAdjust hsl = hslAdjustForPack(iconPackId);
    const bool hasPres = hsl.enabled || hsl.flatten || hsl.grayscale;
    const std::uint32_t hslKey = hasPres
        ? ((hsl.enabled ? 1u : 0u) << 26)
          | ((hsl.flatten ? 1u : 0u) << 25)
          | ((hsl.grayscale ? 1u : 0u) << 24)
          | (static_cast<std::uint32_t>(std::lround(hsl.hue * 255.f)) << 16)
          | (static_cast<std::uint32_t>(std::lround(hsl.sat * 255.f)) << 8)
          | static_cast<std::uint32_t>(std::lround(hsl.light * 255.f))
        : 0u;
    return previewPath + "#" + std::to_string(hslKey);
}

ThemeShopScreen::PreviewPhase ThemeShopScreen::installedPreviewPhase(
    const std::string& previewPath,
    bool adaptiveLoad,
    const std::string& iconPackId,
    const switchu::icons::HslAdjust* hslOverride) const {
    if (previewPath.empty())
        return PreviewPhase::Failed;

    auto it = m_installedPreviewCache.find(
        installedPreviewCacheKey(previewPath, adaptiveLoad, iconPackId, hslOverride));
    if (it == m_installedPreviewCache.end() || !it->second)
        return PreviewPhase::Idle;

    std::lock_guard<std::mutex> lk(it->second->mutex);
    return it->second->phase;
}

const nxui::Texture* ThemeShopScreen::installedPreviewTexture(
    const std::string& previewPath,
    bool adaptiveLoad,
    const std::string& iconPackId,
    const switchu::icons::HslAdjust* hslOverride) const {
    if (previewPath.empty())
        return nullptr;

    auto it = m_installedPreviewCache.find(
        installedPreviewCacheKey(previewPath, adaptiveLoad, iconPackId, hslOverride));
    if (it == m_installedPreviewCache.end() || !it->second)
        return nullptr;

    std::lock_guard<std::mutex> lk(it->second->mutex);
    // Stale-while-revalidate: keep showing the last good frame across Idle /
    // Loading / Downloaded so HSL scrubbing never flashes the spinner.
    if (!it->second->texture.valid())
        return nullptr;
    return &it->second->texture;
}

bool ThemeShopScreen::installedPreviewAdaptive(
    const std::string& previewPath,
    bool adaptiveLoad,
    const std::string& iconPackId,
    const switchu::icons::HslAdjust* hslOverride) const {
    if (previewPath.empty())
        return false;

    auto it = m_installedPreviewCache.find(
        installedPreviewCacheKey(previewPath, adaptiveLoad, iconPackId, hslOverride));
    if (it == m_installedPreviewCache.end() || !it->second)
        return false;

    std::lock_guard<std::mutex> lk(it->second->mutex);
    return it->second->adaptive && it->second->phase == PreviewPhase::Ready;
}

const nxui::Texture* ThemeShopScreen::installedPreviewContrastMask(
    const std::string& previewPath,
    bool adaptiveLoad,
    const std::string& iconPackId,
    const switchu::icons::HslAdjust* hslOverride) const {
    if (previewPath.empty())
        return nullptr;

    auto it = m_installedPreviewCache.find(
        installedPreviewCacheKey(previewPath, adaptiveLoad, iconPackId, hslOverride));
    if (it == m_installedPreviewCache.end() || !it->second)
        return nullptr;

    std::lock_guard<std::mutex> lk(it->second->mutex);
    if (it->second->phase != PreviewPhase::Ready || !it->second->hasContrastMask
        || !it->second->contrastMask.valid())
        return nullptr;
    return &it->second->contrastMask;
}

bool ThemeShopScreen::selectedIconPackIsColour() const {
    if (!isIconsTab())
        return false;
    const auto* entry = selectedThemeShopEntry();
    return entry && entry->colourPack;
}

bool ThemeShopScreen::showSelectedIconTintControls() const {
    // Tint/Match only on Installed Icons — Icon Shop stays vanilla catalog.
    if (!isIconsInstalledMode())
        return false;
    const auto* entry = selectedThemeShopEntry();
    return entry && entry->installed;
}

bool ThemeShopScreen::selectedIconShowsHueSat() const {
    if (!selectedIconCustomTint())
        return false;
    // Grayscale + Custom tint colorizes with H/S (uniform hue). Flatten alone
    // still shows H/S unless grayscale+flatten uses the flat gray fill path —
    // keep H/S visible whenever Custom tint is on so Match/tint stay editable.
    return true;
}

ThemeShopScreen::IconPackTintState ThemeShopScreen::iconPackTintFor(const std::string& packId) const {
    auto it = m_iconPackTints.find(packId.empty() ? "default" : packId);
    if (it != m_iconPackTints.end())
        return it->second;
    return {};
}

ThemeShopScreen::IconPackTintState& ThemeShopScreen::selectedIconPackTint() {
    if (m_draftTintActive)
        return m_draftTint;
    const auto* entry = selectedThemeShopEntry();
    const std::string id = (entry && !entry->id.empty()) ? entry->id : "default";
    return m_iconPackTints[id];
}

const ThemeShopScreen::IconPackTintState& ThemeShopScreen::selectedIconPackTint() const {
    if (m_draftTintActive)
        return m_draftTint;
    const auto* entry = selectedThemeShopEntry();
    const std::string id = (entry && !entry->id.empty()) ? entry->id : "default";
    auto it = m_iconPackTints.find(id);
    if (it != m_iconPackTints.end())
        return it->second;
    static const IconPackTintState kDefault{};
    return kDefault;
}

void ThemeShopScreen::beginIconPackTintDraft() {
    if (!showSelectedIconTintControls()) {
        discardIconPackTintDraft();
        return;
    }
    const auto* entry = selectedThemeShopEntry();
    m_draftTintPackId = (entry && !entry->id.empty()) ? entry->id : "default";
    m_draftTint = iconPackTintFor(m_draftTintPackId);
    m_draftTintActive = true;
    m_tintSliderHoldTime = 0.f;
}

void ThemeShopScreen::discardIconPackTintDraft() {
    // B / close detail: keep the draft as the pack's committed tint and persist
    // it (settings.json) so reopening Theme Shop shows how the user left it.
    // HOME chrome still only rematches when this pack is active (emit callback).
    if (m_draftTintActive && !m_draftTintPackId.empty()) {
        const std::string id = m_draftTintPackId;
        m_iconPackTints[id] = m_draftTint;
        emitIconPackTint(id, m_draftTint);
        std::string coverFilter;
        if (const auto* entry = selectedThemeShopEntry())
            coverFilter = entry->coverPath;
        invalidateIconPackPreviews(coverFilter);
    }
    m_draftTintActive = false;
    m_draftTintPackId.clear();
    m_draftTint = {};
    m_tintSliderHoldTime = 0.f;
}

void ThemeShopScreen::commitDraftIconPackTint() {
    if (!m_draftTintActive)
        return;
    // Apply path: same persist as B-close (discard emits + invalidates).
    discardIconPackTintDraft();
}

void ThemeShopScreen::emitIconPackTint(const std::string& packId, const IconPackTintState& tint) {
    if (m_iconPackTintCb)
        m_iconPackTintCb(packId, tint);
}

bool ThemeShopScreen::applyMatchThemePivotsToTint(IconPackTintState& tint,
                                                 const std::string& meanSamplePath) const {
    if (!m_themeMatchAccentValid)
        return false;
    float meanH = 0.f, meanS = 0.45f, meanL = 0.55f;
    if (!meanSamplePath.empty())
        switchu::icons::probeIconMeanHsl(meanSamplePath, meanH, meanS, meanL);
    float accentH = m_themeMatchAccentH;
    float accentS = m_themeMatchAccentS;
    float accentL = m_themeMatchAccentL;
    // Prefer cursor-like accent when theme accent is near-black with no chroma.
    if (accentS < 0.05f && accentL < 0.08f) {
        accentS = std::max(accentS, 0.45f);
        accentL = std::max(accentL, 0.45f);
    }
    tint.enabled = true;
    tint.matchTheme = true;
    if (tint.grayscale) {
        // Grayscale colorize uses absolute H/S (one accent hue over gray luma).
        tint.hue = accentH - std::floor(accentH);
        tint.sat = accentS;
        tint.light = switchu::icons::computeMatchThemePivots(
            meanH, meanS, meanL, accentH, accentS, accentL).light;
    } else {
        const auto pivots = switchu::icons::computeMatchThemePivots(
            meanH, meanS, meanL, accentH, accentS, accentL);
        tint.hue = pivots.hue;
        tint.sat = pivots.sat;
        tint.light = pivots.light;
    }
    return true;
}

void ThemeShopScreen::setIconCustomTintEnabled(bool enabled) {
    auto& tint = selectedIconPackTint();
    if (tint.enabled == enabled)
        return;
    tint.enabled = enabled;
    if (!enabled)
        tint.matchTheme = false;
}

void ThemeShopScreen::setIconMatchThemeEnabled(bool enabled) {
    auto& tint = selectedIconPackTint();
    if (enabled) {
        std::string samplePath;
        if (const auto* entry = selectedThemeShopEntry())
            samplePath = entry->coverPath;
        if (!applyMatchThemePivotsToTint(tint, samplePath)) {
            // Still enable Custom tint so the user can edit; Match stays off.
            tint.enabled = true;
            tint.matchTheme = false;
        }
    } else {
        if (!tint.matchTheme)
            return;
        // Leave auto-adjusted HSL as the Custom tint starting point.
        tint.matchTheme = false;
        tint.enabled = true;
    }
    // Persist Match immediately so theme switches keep the mode (and HOME
    // rematch) even if the user has not pressed Apply yet.
    if (m_draftTintActive && !m_draftTintPackId.empty()) {
        m_iconPackTints[m_draftTintPackId] = tint;
        emitIconPackTint(m_draftTintPackId, tint);
        std::string coverFilter;
        if (const auto* entry = selectedThemeShopEntry())
            coverFilter = entry->coverPath;
        invalidateIconPackPreviews(coverFilter);
    }
}

void ThemeShopScreen::setIconFlattenEnabled(bool enabled) {
    auto& tint = selectedIconPackTint();
    if (tint.flatten == enabled)
        return;
    tint.flatten = enabled;
    // Solid keeps the pack's mean hue now — do not seed Light to 0/1 (that
    // forced black-on-Light / white-on-Dark and made L feel broken).
    if (tint.matchTheme) {
        std::string samplePath;
        if (const auto* entry = selectedThemeShopEntry())
            samplePath = entry->coverPath;
        applyMatchThemePivotsToTint(tint, samplePath);
    }
}

void ThemeShopScreen::setIconGrayscaleEnabled(bool enabled) {
    auto& tint = selectedIconPackTint();
    if (tint.grayscale == enabled)
        return;
    tint.grayscale = enabled;
    // Keep Match theme: rematch so H/S become absolute accent colorize pivots.
    if (tint.matchTheme) {
        std::string samplePath;
        if (const auto* entry = selectedThemeShopEntry())
            samplePath = entry->coverPath;
        applyMatchThemePivotsToTint(tint, samplePath);
    }
}

void ThemeShopScreen::maybeSeedFlattenLightDefault() {
    // No-op: Solid no longer forces theme-polarity black/white.
}

void ThemeShopScreen::setIconTintHue(float hue01) {
    hue01 = std::clamp(hue01, 0.f, 1.f);
    auto& tint = selectedIconPackTint();
    if (std::fabs(tint.hue - hue01) < 0.0005f)
        return;
    tint.hue = hue01;
    tint.matchTheme = false;
}

void ThemeShopScreen::setIconTintSat(float sat01) {
    sat01 = std::clamp(sat01, 0.f, 1.f);
    auto& tint = selectedIconPackTint();
    if (std::fabs(tint.sat - sat01) < 0.0005f)
        return;
    tint.sat = sat01;
    tint.matchTheme = false;
}

void ThemeShopScreen::setIconTintLight(float light01) {
    light01 = std::clamp(light01, 0.f, 1.f);
    auto& tint = selectedIconPackTint();
    if (std::fabs(tint.light - light01) < 0.0005f)
        return;
    tint.light = light01;
    tint.matchTheme = false;
}

void ThemeShopScreen::nudgeIconTintHue(float delta) {
    float hue = selectedIconPackTint().hue + delta;
    hue -= std::floor(hue);
    setIconTintHue(hue);
}

void ThemeShopScreen::nudgeIconTintSat(float delta) {
    setIconTintSat(selectedIconPackTint().sat + delta);
}

void ThemeShopScreen::nudgeIconTintLight(float delta) {
    setIconTintLight(selectedIconPackTint().light + delta);
}

switchu::icons::HslAdjust ThemeShopScreen::hslAdjustFromTint(const IconPackTintState& tint) const {
    switchu::icons::HslAdjust adj;
    adj.enabled = tint.enabled;
    adj.flatten = tint.flatten;
    adj.grayscale = tint.grayscale;
    adj.hue = std::clamp(tint.hue, 0.f, 1.f);
    adj.sat = std::clamp(tint.sat, 0.f, 1.f);
    adj.light = std::clamp(tint.light, 0.f, 1.f);
    return adj;
}

switchu::icons::HslAdjust ThemeShopScreen::hslAdjustForPack(const std::string& packId) const {
    // Committed tint only - Icons grid + HOME stay frozen while drafting.
    return hslAdjustFromTint(iconPackTintFor(packId));
}

void ThemeShopScreen::updateTintSliderAnalog(float dt) {
    if (!m_input || !m_detailOpen || !selectedIconCustomTint())
        return;
    if (m_detailFocusArea != DetailFocusArea::TintHue
        && m_detailFocusArea != DetailFocusArea::TintSat
        && m_detailFocusArea != DetailFocusArea::TintLight)
        return;

    // Stick only here - D-pad uses discrete steps in handleCustomNavLeft/Right.
    // Stick magnitude = walk→run; hold time adds a light accel curve.
    float axis = m_input->leftStickX();

    constexpr float kDead = 0.16f;
    if (std::fabs(axis) < kDead) {
        m_tintSliderHoldTime = 0.f;
        return;
    }

    m_tintSliderHoldTime += dt;
    const float mag = std::clamp((std::fabs(axis) - kDead) / (1.f - kDead), 0.f, 1.f);
    // Walk→run from stick throw; hold accel ramps slower and caps lower.
    const float speed = 0.14f + mag * mag * 1.40f;
    const float accel = 1.f + std::min(1.55f, m_tintSliderHoldTime * 0.42f);
    const float delta = std::copysign(speed * accel * dt, axis);

    if (m_detailFocusArea == DetailFocusArea::TintHue)
        nudgeIconTintHue(delta);
    else if (m_detailFocusArea == DetailFocusArea::TintSat)
        nudgeIconTintSat(delta);
    else
        nudgeIconTintLight(delta);
}

void ThemeShopScreen::invalidateIconPackPreviews(const std::string& coverPathFilter) {
    // Soft invalidate only — Texture::~Texture waitIdle's. Only mark slots that
    // need a new HSL bake Idle; do not zero hslKey (that forced a decode storm
    // and starved Community cover fetches).
    for (auto& entry : m_installedPreviewCache) {
        if (!entry.second)
            continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        if (!entry.second->adaptiveRequested)
            continue;
        if (!coverPathFilter.empty()
            && entry.second->url != coverPathFilter
            && entry.first.find(coverPathFilter) == std::string::npos)
            continue;
        entry.second->cancelled = true;
        entry.second->pixels.clear();
        entry.second->maskPixels.clear();
        if (entry.second->phase == PreviewPhase::Loading
            || entry.second->phase == PreviewPhase::Downloaded) {
            entry.second->phase = entry.second->texture.valid()
                ? PreviewPhase::Ready : PreviewPhase::Idle;
        } else if (entry.second->phase == PreviewPhase::Ready) {
            // Keep stale GPU frame; next prime sees hslKey mismatch and reloads.
            entry.second->phase = PreviewPhase::Idle;
        }
        entry.second->cancelled = false;
    }
}

void ThemeShopScreen::pausePreviewWorkForSleep() {
    // Cancel workers only — do not destroy textures (Texture dtor waitIdle can
    // wedge the GPU path if sleep/wake is already delicate).
    for (auto& entry : m_installedPreviewCache) {
        if (!entry.second)
            continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        entry.second->cancelled = true;
        entry.second->pixels.clear();
        entry.second->maskPixels.clear();
        if (entry.second->phase == PreviewPhase::Loading
            || entry.second->phase == PreviewPhase::Downloaded)
            entry.second->phase = entry.second->texture.valid()
                ? PreviewPhase::Ready : PreviewPhase::Idle;
    }
    for (auto& entry : m_communityPreviewCache) {
        if (!entry.second)
            continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        entry.second->cancelled = true;
        entry.second->bytes.clear();
        if (entry.second->phase == PreviewPhase::Loading
            || entry.second->phase == PreviewPhase::Downloaded)
            entry.second->phase = entry.second->texture.valid()
                ? PreviewPhase::Ready : PreviewPhase::Idle;
    }
    m_hasPendingInstalledPreviewWork = false;
    m_hasPendingCommunityPreviewWork = false;
}

void ThemeShopScreen::primeInstalledPreview(const std::string& previewPath,
                                            bool adaptiveLoad,
                                            const std::string& iconPackId,
                                            const switchu::icons::HslAdjust* hslOverride,
                                            int maxSide) {
    if (!m_gpu || !m_renderer || previewPath.empty())
        return;

    const int decodeSide = maxSide > 0 ? maxSide : kCommunityPreviewGridMaxSide;

    const switchu::icons::HslAdjust hsl = adaptiveLoad
        ? (hslOverride ? *hslOverride : hslAdjustForPack(iconPackId))
        : switchu::icons::HslAdjust{};
    const bool hasPres = hsl.enabled || hsl.flatten || hsl.grayscale;
    const std::uint32_t hslKey = adaptiveLoad && hasPres
        ? ((hsl.enabled ? 1u : 0u) << 26)
          | ((hsl.flatten ? 1u : 0u) << 25)
          | ((hsl.grayscale ? 1u : 0u) << 24)
          | (static_cast<std::uint32_t>(std::lround(hsl.hue * 255.f)) << 16)
          | (static_cast<std::uint32_t>(std::lround(hsl.sat * 255.f)) << 8)
          | static_cast<std::uint32_t>(std::lround(hsl.light * 255.f))
        : 0u;

    // Key by path + HSL so draft detail previews don't overwrite grid cards.
    const std::string cacheKey =
        installedPreviewCacheKey(previewPath, adaptiveLoad, iconPackId, hslOverride);
    auto& slot = m_installedPreviewCache[cacheKey];
    if (!slot)
        slot = std::make_shared<PreviewImageState>();

    {
        std::lock_guard<std::mutex> lk(slot->mutex);
        const bool identityChanged = slot->url != previewPath
            || slot->adaptiveRequested != adaptiveLoad
            || slot->hslKey != hslKey;
        // Never downgrade a Ready/in-flight higher-res decode (grid 512 after
        // fullscreen 720 was thrashing waitIdle every open/close).
        const bool needsUpgrade = !identityChanged
            && decodeSide > slot->maxSide
            && (slot->phase == PreviewPhase::Ready
                || slot->phase == PreviewPhase::Failed
                || slot->phase == PreviewPhase::Idle);
        if (identityChanged || needsUpgrade) {
            // Keep the last GPU frame while HSL rematches / Match theme Apply —
            // destroying textures waitIdle's and was hitching Community after.
            const bool sameImage = slot->texture.valid()
                && slot->url == previewPath
                && slot->adaptiveRequested == adaptiveLoad;
            const bool keepStale = sameImage || (hslOverride != nullptr && slot->texture.valid());
            // Coalesce: if a draft decode is already running, cancel it and wait
            // for Idle/Ready. Next frame primes once with the latest HSL — not
            // dozens of overlapping decodes per second while scrubbing.
            if (hslOverride
                && (slot->phase == PreviewPhase::Loading
                    || slot->phase == PreviewPhase::Downloaded)) {
                slot->cancelled = true;
                slot->maxSide = std::max(slot->maxSide, decodeSide);
                return;
            }
            slot->cancelled = true; // drop any in-flight decode for this slot
            slot->url = previewPath;
            slot->adaptiveRequested = adaptiveLoad;
            slot->hslKey = hslKey;
            slot->maxSide = decodeSide;
            slot->phase = PreviewPhase::Idle;
            slot->failureCount = 0;
            slot->adaptive = keepStale ? slot->adaptive : false;
            slot->hasContrastMask = keepStale ? slot->hasContrastMask : false;
            slot->pixelW = 0;
            slot->pixelH = 0;
            slot->pixels.clear();
            slot->maskPixels.clear();
            slot->future = std::future<void>();
            slot->cancelled = false;
            if (!keepStale) {
                slot->texture = nxui::Texture();
                slot->contrastMask = nxui::Texture();
            }
        } else if (slot->maxSide < decodeSide) {
            slot->maxSide = decodeSide;
        }
        if (slot->phase == PreviewPhase::Ready || slot->phase == PreviewPhase::Failed
            || slot->phase == PreviewPhase::Loading || slot->phase == PreviewPhase::Downloaded)
            return;
    }

    // Prefer async decode so page flips don't hitch the UI thread.
    if (m_threadPool) {
        int inFlight = 0;
        for (const auto& entry : m_installedPreviewCache) {
            if (!entry.second) continue;
            std::lock_guard<std::mutex> lk(entry.second->mutex);
            // Only active decodes — Downloaded slots are waiting on GPU upload.
            if (entry.second->phase == PreviewPhase::Loading)
                ++inFlight;
        }
        if (inFlight >= kMaxInstalledPreviewDecodesInFlight)
            return;

        bool shouldStart = false;
        {
            std::lock_guard<std::mutex> lk(slot->mutex);
            if (slot->phase == PreviewPhase::Idle) {
                // pausePreviewWorkForSleep / pauseInstalledPreviewDecodes leave
                // cancelled=true on Idle slots with no texture. Starting a new
                // decode without clearing it makes the worker immediately fall
                // back to Idle — endless "decode start" spam (BOTW / Minimalist).
                if (slot->failureCount >= 4) {
                    slot->phase = PreviewPhase::Failed;
                    return;
                }
                slot->cancelled = false;
                slot->phase = PreviewPhase::Loading;
                shouldStart = true;
            }
        }
        if (!shouldStart)
            return;

        m_hasPendingInstalledPreviewWork = true;
        DebugLog::log("[themeshop] installed preview decode start: %s side=%d", previewPath.c_str(), decodeSide);
        const std::string pathCopy = previewPath;
        const bool adaptiveCopy = adaptiveLoad;
        const switchu::icons::HslAdjust hslCopy = hsl;
        const bool hasPresCopy = hasPres;
        const int sideCopy = decodeSide;
        const std::uint32_t expectedHslKey = hslKey;
        slot->future = m_threadPool->submit([slot, pathCopy, adaptiveCopy, hslCopy, hasPresCopy,
                                             sideCopy, expectedHslKey]() {
            try {
                {
                    std::lock_guard<std::mutex> lk(slot->mutex);
                    if (slot->cancelled || slot->hslKey != expectedHslKey) {
                        // Must leave Loading or scrub cancel + sleep leave the
                        // slot stuck and every later prime coalesces forever.
                        if (slot->phase == PreviewPhase::Loading) {
                            if (slot->texture.valid()) {
                                slot->phase = PreviewPhase::Ready;
                            } else {
                                slot->failureCount += 1;
                                slot->phase = (slot->failureCount >= 4)
                                    ? PreviewPhase::Failed
                                    : PreviewPhase::Idle;
                            }
                        }
                        return;
                    }
                }

                bool ok = false;
                bool adaptive = false;
                int pw = 0, ph = 0;
                std::vector<std::uint8_t> pixels;
                std::vector<std::uint8_t> maskPixels;

                if (adaptiveCopy) {
                    switchu::icons::DecodedAdaptiveIcon decoded;
                    ok = switchu::icons::decodeMaybeAdaptiveIcon(
                        pathCopy, decoded, sideCopy,
                        hasPresCopy ? &hslCopy : nullptr,
                        /*wantContrastMask=*/true);
                    if (ok) {
                        adaptive = decoded.adaptive;
                        pw = decoded.w;
                        ph = decoded.h;
                        pixels = std::move(decoded.rgba);
                        maskPixels = std::move(decoded.contrastMask);
                    }
                } else {
                    switchu::icons::DecodedAdaptiveIcon decoded;
                    // Reuse decoder without adaptive/HSL - still gets maxSide downscale.
                    ok = switchu::icons::decodeMaybeAdaptiveIcon(
                        pathCopy, decoded, sideCopy, nullptr, false);
                    if (ok) {
                        pw = decoded.w;
                        ph = decoded.h;
                        pixels = std::move(decoded.rgba);
                    }
                }

                std::lock_guard<std::mutex> lk(slot->mutex);
                if (slot->cancelled || slot->hslKey != expectedHslKey) {
                    slot->pixels.clear();
                    slot->maskPixels.clear();
                    // Superseded draft scrub / sleep cancel: free the slot so the
                    // next prime can start with the latest HSL key.
                    if (slot->phase == PreviewPhase::Loading) {
                        if (slot->texture.valid()) {
                            slot->phase = PreviewPhase::Ready;
                        } else {
                            slot->failureCount += 1;
                            slot->phase = (slot->failureCount >= 4)
                                ? PreviewPhase::Failed
                                : PreviewPhase::Idle;
                        }
                    }
                    return;
                }
                if (!ok || pixels.empty()) {
                    slot->failureCount += 1;
                    slot->phase = PreviewPhase::Failed;
                    slot->pixels.clear();
                    slot->maskPixels.clear();
                    DebugLog::log("[themeshop] installed preview decode failed: %s",
                                  pathCopy.c_str());
                    return;
                }
                slot->adaptive = adaptive;
                slot->hasContrastMask = !maskPixels.empty();
                slot->pixelW = pw;
                slot->pixelH = ph;
                slot->pixels = std::move(pixels);
                slot->maskPixels = std::move(maskPixels);
                slot->failureCount = 0;
                slot->phase = PreviewPhase::Downloaded;
            } catch (const std::exception& ex) {
                std::lock_guard<std::mutex> lk(slot->mutex);
                if (slot->cancelled) {
                    if (slot->phase == PreviewPhase::Loading)
                        slot->phase = slot->texture.valid()
                            ? PreviewPhase::Ready : PreviewPhase::Idle;
                    return;
                }
                slot->pixels.clear();
                slot->maskPixels.clear();
                slot->failureCount += 1;
                slot->phase = PreviewPhase::Failed;
                DebugLog::log("[themeshop] installed preview decode failed: %s", ex.what());
            } catch (...) {
                std::lock_guard<std::mutex> lk(slot->mutex);
                if (slot->cancelled) {
                    if (slot->phase == PreviewPhase::Loading)
                        slot->phase = slot->texture.valid()
                            ? PreviewPhase::Ready : PreviewPhase::Idle;
                    return;
                }
                slot->pixels.clear();
                slot->maskPixels.clear();
                slot->failureCount += 1;
                slot->phase = PreviewPhase::Failed;
            }
        });
        return;
    }

    // No thread pool - keep previous synchronous path.
    {
        std::lock_guard<std::mutex> lk(slot->mutex);
        slot->phase = PreviewPhase::Loading;
    }

    nxui::Texture uploaded;
    nxui::Texture contrastMask;
    bool adaptive = false;
    bool ok = false;
    if (adaptiveLoad) {
        ok = switchu::icons::loadMaybeAdaptiveIcon(uploaded, *m_gpu, *m_renderer,
                                                   previewPath, &adaptive,
                                                   decodeSide,
                                                   nullptr,
                                                   &contrastMask,
                                                   hasPres ? &hsl : nullptr);
    } else {
        ok = uploaded.loadFromFile(*m_gpu, *m_renderer, previewPath, decodeSide);
    }

    std::lock_guard<std::mutex> lk(slot->mutex);
    if (ok) {
        slot->texture = std::move(uploaded);
        slot->adaptive = adaptive;
        slot->hasContrastMask = contrastMask.valid();
        slot->contrastMask = std::move(contrastMask);
        slot->phase = PreviewPhase::Ready;
        slot->failureCount = 0;
    } else {
        slot->adaptive = false;
        slot->hasContrastMask = false;
        slot->phase = PreviewPhase::Failed;
        slot->failureCount += 1;
    }
}

void ThemeShopScreen::syncFinishedInstalledPreviewLoads() {
    if (!m_gpu || !m_renderer || !m_hasPendingInstalledPreviewWork)
        return;

    bool hasPendingWork = false;
    int uploadsThisFrame = 0;
    for (auto& entry : m_installedPreviewCache) {
        auto state = entry.second;
        if (!state)
            continue;

        if (state->future.valid()) {
            if (state->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                try {
                    state->future.get();
                } catch (const std::exception& ex) {
                    std::lock_guard<std::mutex> lk(state->mutex);
                    state->phase = PreviewPhase::Failed;
                    state->failureCount += 1;
                    state->pixels.clear();
                    state->maskPixels.clear();
                    DebugLog::log("[themeshop] installed preview task failed: %s", ex.what());
                } catch (...) {
                    std::lock_guard<std::mutex> lk(state->mutex);
                    state->phase = PreviewPhase::Failed;
                    state->failureCount += 1;
                    state->pixels.clear();
                    state->maskPixels.clear();
                }
            } else {
                hasPendingWork = true;
            }
        }

        std::vector<std::uint8_t> pixels;
        std::vector<std::uint8_t> maskPixels;
        int pw = 0, ph = 0;
        bool adaptive = false;
        bool hasMask = false;
        {
            std::lock_guard<std::mutex> lk(state->mutex);
            if (state->phase == PreviewPhase::Downloaded) {
                // Scrub cancel: drop superseded pixels; keep last texture on screen.
                if (state->cancelled) {
                    state->pixels.clear();
                    state->maskPixels.clear();
                    state->phase = state->texture.valid() ? PreviewPhase::Ready
                                                         : PreviewPhase::Idle;
                } else if (uploadsThisFrame >= previewUploadsBudgetThisFrame()) {
                    hasPendingWork = true;
                } else {
                    pixels = std::move(state->pixels);
                    maskPixels = std::move(state->maskPixels);
                    pw = state->pixelW;
                    ph = state->pixelH;
                    adaptive = state->adaptive;
                    hasMask = state->hasContrastMask;
                    state->pixels.clear();
                    state->maskPixels.clear();
                }
            } else if (state->phase == PreviewPhase::Loading) {
                hasPendingWork = true;
            }
        }

        if (pixels.empty() || pw <= 0 || ph <= 0)
            continue;

        ++uploadsThisFrame;
        nxui::Texture uploaded;
        nxui::Texture contrastMask;
        const bool ok = uploaded.loadFromPixels(*m_gpu, *m_renderer, pixels.data(), pw, ph);
        if (ok && hasMask && !maskPixels.empty())
            contrastMask.loadFromPixels(*m_gpu, *m_renderer, maskPixels.data(), pw, ph);

        std::lock_guard<std::mutex> lk(state->mutex);
        if (ok) {
            state->texture = std::move(uploaded);
            state->contrastMask = std::move(contrastMask);
            state->adaptive = adaptive;
            state->hasContrastMask = contrastMask.valid();
            state->failureCount = 0;
            state->phase = PreviewPhase::Ready;
        } else {
            state->failureCount = 8;
            state->phase = PreviewPhase::Failed;
            DebugLog::log("[themeshop] installed preview upload skipped (GPU budget): %dx%d", pw, ph);
        }
    }

    m_hasPendingInstalledPreviewWork = hasPendingWork;
}

void ThemeShopScreen::trimInstalledPreviewCache() {
    if (m_installedPreviewCache.empty())
        return;

    // Keep current page ±1 and the open detail key; drop the rest without waitIdle.
    std::unordered_set<std::string> retain;
    const bool icons = isIconsTab();
    const auto& entries = icons ? m_iconPackEntries : m_themeShopEntries;
    const int scroll = icons ? m_iconPackScrollRow : m_installedScrollRow;
    const int start = std::max(0, (scroll - 1) * kCommunityPreviewGridCols);
    const int end = std::min((int)entries.size(),
                             (scroll + kInstalledPreviewCachePages) * kCommunityPreviewGridCols);
    for (int i = start; i < end; ++i) {
        const auto& e = entries[(size_t)i];
        if (e.coverPath.empty()) continue;
        const std::string packId = icons ? e.id : std::string{};
        retain.insert(installedPreviewCacheKey(e.coverPath, icons, packId, nullptr));
    }
    if (m_detailOpen) {
        const auto* sel = selectedThemeShopEntry();
        if (sel && !sel->coverPath.empty()) {
            const std::string packId = icons ? sel->id : std::string{};
            if (icons && showSelectedIconTintControls()) {
                // Always keep the #draft slot while tint controls are open —
                // including when every toggle is off (identity / original look).
                auto draft = hslAdjustFromTint(selectedIconPackTint());
                retain.insert(installedPreviewCacheKey(sel->coverPath, true, packId, &draft));
            }
            retain.insert(installedPreviewCacheKey(sel->coverPath, icons, packId, nullptr));
        }
    }

    constexpr int kMaxDropsPerCall = 2;
    int erased = 0;
    for (auto it = m_installedPreviewCache.begin();
         it != m_installedPreviewCache.end() && erased < kMaxDropsPerCall; ) {
        if (retain.find(it->first) != retain.end()) {
            ++it;
            continue;
        }
        if (it->second) {
            std::lock_guard<std::mutex> lk(it->second->mutex);
            // Don't drop in-flight decodes mid-flight - let them finish then GC later.
            if (it->second->phase == PreviewPhase::Loading
                || it->second->phase == PreviewPhase::Downloaded) {
                ++it;
                continue;
            }
            it->second->cancelled = true;
            it->second->pixels.clear();
            it->second->maskPixels.clear();
            // Soft demote: keep GPU frame. Erasing a live Texture waitIdle's and
            // was part of the Community first-focus hitch after Match storms.
            if (it->second->texture.valid()) {
                it->second->phase = PreviewPhase::Ready;
                ++it;
                continue;
            }
            it->second->contrastMask = nxui::Texture();
        }
        it = m_installedPreviewCache.erase(it);
        ++erased;
    }
}

void ThemeShopScreen::primeCommunityPreview(const std::string& previewPath) {
    if (!m_threadPool)
        return;

    constexpr int kMaxPreviewFailureCount = 2;

    std::string url = resolveCommunityPreviewUrl(previewPath);
    if (url.empty())
        return;

    auto& slot = m_communityPreviewCache[url];
    if (!slot)
        slot = std::make_shared<PreviewImageState>();

    bool canStart = false;
    {
        std::lock_guard<std::mutex> lk(slot->mutex);
        if (slot->url != url) {
            slot->phase = PreviewPhase::Idle;
            slot->failureCount = 0;
            slot->cancelled = false;
            slot->url = url;
            slot->bytes.clear();
            slot->future = std::future<void>();
            slot->texture = nxui::Texture();
        } else {
            slot->cancelled = false;
        }

        if (slot->phase == PreviewPhase::Idle
            || (slot->phase == PreviewPhase::Failed && slot->failureCount < kMaxPreviewFailureCount)) {
            canStart = true;
        }
    }

    if (!canStart)
        return;

    int inFlightDownloads = 0;
    for (const auto& entry : m_communityPreviewCache) {
        const auto& state = entry.second;
        if (!state)
            continue;

        std::lock_guard<std::mutex> lk(state->mutex);
        // Only active HTTP/disk loads — Downloaded awaits GPU upload.
        if (state->phase == PreviewPhase::Loading)
            ++inFlightDownloads;
    }

    if (inFlightDownloads >= kMaxPreviewDownloadsInFlight)
        return;

    bool shouldStart = false;
    {
        std::lock_guard<std::mutex> lk(slot->mutex);
        if (slot->phase == PreviewPhase::Idle
            || (slot->phase == PreviewPhase::Failed && slot->failureCount < kMaxPreviewFailureCount)) {
            slot->phase = PreviewPhase::Loading;
            shouldStart = true;
        }
    }

    if (!shouldStart)
        return;

    m_hasPendingCommunityPreviewWork = true;
    const int decodeSide = kCommunityPreviewGridMaxSide;
    slot->future = m_threadPool->submit([slot, url, decodeSide]() {
        try {
            {
                std::lock_guard<std::mutex> lk(slot->mutex);
                if (slot->cancelled) {
                    if (slot->phase == PreviewPhase::Loading)
                        slot->phase = slot->texture.valid() ? PreviewPhase::Ready
                                                           : PreviewPhase::Idle;
                    return;
                }
            }

            std::vector<std::uint8_t> bytes;
            if (!themeshop::preview::loadCommunityDiskCache(url, bytes)) {
                bytes = themeshop::http::getBytes(url);
                if (!bytes.empty())
                    themeshop::preview::saveCommunityDiskCache(url, bytes);
            }

            std::vector<std::uint8_t> pixels;
            int pw = 0, ph = 0;
            const bool decoded = !bytes.empty()
                && decodeCommunityCoverPixels(bytes, decodeSide, pixels, pw, ph);
            bytes.clear();

            std::lock_guard<std::mutex> lk(slot->mutex);
            if (slot->cancelled) {
                slot->bytes.clear();
                slot->pixels.clear();
                // Free the Loading slot so the next prime can restart.
                if (slot->phase == PreviewPhase::Loading)
                    slot->phase = slot->texture.valid() ? PreviewPhase::Ready
                                                       : PreviewPhase::Idle;
                return;
            }
            slot->bytes.clear();
            if (!decoded || pixels.empty() || pw <= 0 || ph <= 0) {
                slot->pixels.clear();
                slot->pixelW = 0;
                slot->pixelH = 0;
                slot->failureCount += 1;
                slot->phase = PreviewPhase::Failed;
            } else {
                slot->pixels = std::move(pixels);
                slot->pixelW = pw;
                slot->pixelH = ph;
                slot->maxSide = decodeSide;
                slot->failureCount = 0;
                slot->phase = PreviewPhase::Downloaded;
            }
        } catch (const std::exception& ex) {
            std::lock_guard<std::mutex> lk(slot->mutex);
            if (slot->cancelled) {
                if (slot->phase == PreviewPhase::Loading)
                    slot->phase = slot->texture.valid() ? PreviewPhase::Ready
                                                       : PreviewPhase::Idle;
                return;
            }
            slot->bytes.clear();
            slot->pixels.clear();
            slot->failureCount += 1;
            slot->phase = PreviewPhase::Failed;
            DebugLog::log("[themeshop] preview fetch failed: %s", ex.what());
        } catch (...) {
            std::lock_guard<std::mutex> lk(slot->mutex);
            if (slot->cancelled) {
                if (slot->phase == PreviewPhase::Loading)
                    slot->phase = slot->texture.valid() ? PreviewPhase::Ready
                                                       : PreviewPhase::Idle;
                return;
            }
            slot->bytes.clear();
            slot->pixels.clear();
            slot->failureCount += 1;
            slot->phase = PreviewPhase::Failed;
            DebugLog::log("[themeshop] preview fetch failed: unknown error");
        }
    });
}

void ThemeShopScreen::primeCommunityPreview(const ThemeCatalogClient::Entry& entry) {
    primeCommunityPreview(entry.cover);
}

int ThemeShopScreen::previewUploadsBudgetThisFrame() const {
    // During the shelf slide, push a few more GPU uploads so a cold landing
    // page settles inside the animation (decode already happened off-thread).
    if (m_pageSlideAnim.value() > 0.05f)
        return std::max(3, kMaxPreviewUploadsPerFrame);
    return kMaxPreviewUploadsPerFrame;
}

void ThemeShopScreen::primeVisibleInstalledPreviews() {
    if ((!isInstalledTab() && !isIconsTab()) || !m_gpu || !m_renderer)
        return;

    const bool icons = isIconsTab();
    const auto& entries = icons ? m_iconPackEntries : m_themeShopEntries;
    if (entries.empty())
        return;

    const int scroll = currentScrollRowRef();
    const int pageStart = scroll * kCommunityPreviewGridCols;
    const int pageEnd = std::min(static_cast<int>(entries.size()),
                                 pageStart + kCommunityPreviewEntriesPerPage);
    // Prefetch ±1 page (2 visible rows each) so the next ZL/ZR lands warm.
    const int preStart = std::max(0, (scroll - kCommunityPreviewVisibleRows) * kCommunityPreviewGridCols);
    const int preEnd = std::min(static_cast<int>(entries.size()),
                                (scroll + kCommunityPreviewVisibleRows * 2) * kCommunityPreviewGridCols);

    auto primeEntry = [&](int index) {
        if (index < 0 || index >= static_cast<int>(entries.size()))
            return;
        const auto& entry = entries[static_cast<std::size_t>(index)];
        // Icon Shop: catalog covers only (no per-pack HSL). Installed Icons:
        // on-device mosaic with that pack's tint.
        if (icons && isIconsShopMode()) {
            if (!entry.coverUrl.empty()) {
                primeCommunityPreview(entry.coverUrl);
                return;
            }
            if (!entry.coverPath.empty())
                primeInstalledPreview(entry.coverPath, /*adaptiveLoad=*/false, {},
                                      nullptr, kCommunityPreviewGridMaxSide);
            return;
        }
        if (!entry.coverPath.empty()) {
            const std::string packId = icons ? entry.id : std::string{};
            primeInstalledPreview(entry.coverPath, icons, packId, nullptr,
                                  kCommunityPreviewGridMaxSide);
            return;
        }
        if (!entry.coverUrl.empty())
            primeCommunityPreview(entry.coverUrl);
    };

    for (int i = pageStart; i < pageEnd; ++i)
        primeEntry(i);
    for (int i = preStart; i < preEnd; ++i)
        primeEntry(i);
    // Do NOT prime the entire shelf every frame — that decode-stormed the
    // thread pool (logs: atmos/Default Dark spam) and starved Community covers.
}

void ThemeShopScreen::primeVisibleCommunityPreviews() {
    if (!isCommunityTab() || m_communityEntries.empty())
        return;

    // Count Loading once — primeCommunityPreview used to re-scan the whole cache
    // per cover, which went O(n²) when a full-catalog warm was also queued.
    int inFlightDownloads = 0;
    for (const auto& entry : m_communityPreviewCache) {
        if (!entry.second)
            continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        if (entry.second->phase == PreviewPhase::Loading)
            ++inFlightDownloads;
    }

    std::unordered_set<std::string> queuedUrls;
    auto queuePreview = [&](const std::string& previewPath) {
        if (inFlightDownloads >= kMaxPreviewDownloadsInFlight)
            return;
        std::string url = resolveCommunityPreviewUrl(previewPath);
        if (url.empty() || !queuedUrls.emplace(url).second)
            return;
        auto it = m_communityPreviewCache.find(url);
        if (it != m_communityPreviewCache.end() && it->second) {
            std::lock_guard<std::mutex> lk(it->second->mutex);
            if (it->second->phase != PreviewPhase::Idle
                && !(it->second->phase == PreviewPhase::Failed && it->second->failureCount < 2))
                return;
        }
        primeCommunityPreview(previewPath);
        // Optimistic: assume a start so we stop queueing at the in-flight cap
        // without re-scanning the whole cache after every prime.
        ++inFlightDownloads;
    };

    const int scrollRow = m_communityScrollRow;
    const int pageStart = scrollRow * kCommunityPreviewGridCols;
    const int pageEnd = std::min((int)m_communityEntries.size(),
                                 pageStart + kCommunityPreviewEntriesPerPage);

    // 1) Visible page covers first - never starve these for prefetch.
    for (int i = pageStart; i < pageEnd; ++i)
        queuePreview(m_communityEntries[(size_t)i].cover);

    const auto* selected = selectedCommunityThemeEntry();
    if (selected) {
        if (m_detailOpen) {
            std::string current = currentDetailCommunityPreviewPath();
            if (!current.empty())
                queuePreview(current);
        } else if (!selected->cover.empty()) {
            queuePreview(selected->cover);
        }
    }

    // 2) Neighbor shelves (±2) after the visible set — cold ZL/ZR lands warm.
    const int preStart = std::max(0, (scrollRow - kCommunityPreviewVisibleRows * 2) * kCommunityPreviewGridCols);
    const int preEnd = std::min((int)m_communityEntries.size(),
                                (scrollRow + kCommunityPreviewVisibleRows * 3) * kCommunityPreviewGridCols);
    for (int i = preStart; i < preEnd; ++i)
        queuePreview(m_communityEntries[(size_t)i].cover);

    // 3) Detail screenshots last (and only while detail is open).
    if (selected && m_detailOpen) {
        for (const auto& shot : selected->screenshots)
            queuePreview(shot);
    }

    // Do NOT warm the entire catalog here — that re-primed every cover every
    // frame (main-thread mutex storm) and made first Community visits hitchy.
}

void ThemeShopScreen::syncFinishedCommunityPreviewLoads() {
    if (!m_gpu || !m_renderer || !m_hasPendingCommunityPreviewWork)
        return;

    // Prefer uploading the visible shelf (and next shelf mid-slide) before
    // background neighbor frames so cold flips paint first.
    std::unordered_set<std::string> preferUpload;
    if (isCommunityTab() && !m_communityEntries.empty()) {
        const int scroll = m_communityScrollRow;
        const int first = scroll * kCommunityPreviewGridCols;
        const int last = std::min(static_cast<int>(m_communityEntries.size()),
                                  first + kCommunityPreviewEntriesPerPage);
        for (int i = first; i < last; ++i) {
            std::string url = resolveCommunityPreviewUrl(
                m_communityEntries[static_cast<std::size_t>(i)].cover);
            if (!url.empty())
                preferUpload.insert(std::move(url));
        }
        if (m_pageSlideAnim.value() > 0.05f) {
            const int nextFirst = last;
            const int nextLast = std::min(static_cast<int>(m_communityEntries.size()),
                                          nextFirst + kCommunityPreviewEntriesPerPage);
            for (int i = nextFirst; i < nextLast; ++i) {
                std::string url = resolveCommunityPreviewUrl(
                    m_communityEntries[static_cast<std::size_t>(i)].cover);
                if (!url.empty())
                    preferUpload.insert(std::move(url));
            }
        }
    }

    bool hasPendingWork = false;
    int uploadsThisFrame = 0;
    const int uploadBudget = previewUploadsBudgetThisFrame();

    auto pumpFutures = [&](const std::shared_ptr<PreviewImageState>& state) {
        if (!state || !state->future.valid())
            return;
        if (state->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                state->future.get();
            } catch (const std::exception& ex) {
                std::lock_guard<std::mutex> lk(state->mutex);
                state->phase = PreviewPhase::Failed;
                state->failureCount += 1;
                state->bytes.clear();
                state->pixels.clear();
                DebugLog::log("[themeshop] preview task failed: %s", ex.what());
            } catch (...) {
                std::lock_guard<std::mutex> lk(state->mutex);
                state->phase = PreviewPhase::Failed;
                state->failureCount += 1;
                state->bytes.clear();
                state->pixels.clear();
                DebugLog::log("[themeshop] preview task failed: unknown error");
            }
        } else {
            hasPendingWork = true;
        }
    };

    auto tryUpload = [&](const std::string& key,
                         const std::shared_ptr<PreviewImageState>& state,
                         bool preferredOnly) {
        if (!state)
            return;
        if (preferredOnly && !preferUpload.empty() && preferUpload.find(key) == preferUpload.end())
            return;

        pumpFutures(state);

        std::vector<std::uint8_t> pixels;
        int pw = 0, ph = 0;
        {
            std::lock_guard<std::mutex> lk(state->mutex);
            if (state->phase == PreviewPhase::Downloaded) {
                if (uploadsThisFrame >= uploadBudget) {
                    hasPendingWork = true;
                    return;
                }
                pixels = std::move(state->pixels);
                pw = state->pixelW;
                ph = state->pixelH;
                state->pixels.clear();
                state->bytes.clear();
            } else if (state->phase == PreviewPhase::Loading) {
                hasPendingWork = true;
            }
        }

        if (pixels.empty() || pw <= 0 || ph <= 0)
            return;

        ++uploadsThisFrame;
        nxui::Texture uploaded;
        const bool ok = uploaded.loadFromPixels(*m_gpu, *m_renderer, pixels.data(), pw, ph);
        std::lock_guard<std::mutex> lk(state->mutex);
        if (ok) {
            state->texture = std::move(uploaded);
            state->failureCount = 0;
            state->phase = PreviewPhase::Ready;
        } else {
            // Keep decoded pixels for a retry next frame instead of re-fetching.
            state->pixels = std::move(pixels);
            state->pixelW = pw;
            state->pixelH = ph;
            state->phase = PreviewPhase::Downloaded;
            hasPendingWork = true;
            DebugLog::log("[themeshop] community preview upload skipped (GPU budget)");
        }
    };

    // Pass 1: visible (preferred) covers.
    if (!preferUpload.empty()) {
        for (auto& entry : m_communityPreviewCache)
            tryUpload(entry.first, entry.second, true);
    }
    // Pass 2: everything else (neighbors / leftovers).
    for (auto& entry : m_communityPreviewCache)
        tryUpload(entry.first, entry.second, false);

    m_hasPendingCommunityPreviewWork = hasPendingWork;
}

void ThemeShopScreen::clearCommunityPreviewCache() {
    if (m_communityPreviewCache.empty())
        return;

    // Avoid device-wide waitIdle on tab hide - cancel + drop textures instead.
    for (auto& entry : m_communityPreviewCache) {
        auto& state = entry.second;
        if (!state)
            continue;

        std::lock_guard<std::mutex> lk(state->mutex);
        state->cancelled = true;
        state->bytes.clear();
        state->pixels.clear();
        state->maskPixels.clear();
        state->texture = nxui::Texture();
        state->contrastMask = nxui::Texture();
        state->phase = PreviewPhase::Idle;
    }

    m_communityPreviewCache.clear();
    m_hasPendingCommunityPreviewWork = false;
}

void ThemeShopScreen::clearInstalledPreviewCache() {
    if (m_installedPreviewCache.empty())
        return;

    for (auto& entry : m_installedPreviewCache) {
        auto& state = entry.second;
        if (!state)
            continue;

        std::lock_guard<std::mutex> lk(state->mutex);
        state->cancelled = true;
        state->bytes.clear();
        state->pixels.clear();
        state->maskPixels.clear();
        state->texture = nxui::Texture();
        state->contrastMask = nxui::Texture();
        state->phase = PreviewPhase::Idle;
    }

    m_installedPreviewCache.clear();
    m_hasPendingInstalledPreviewWork = false;
}

void ThemeShopScreen::releasePreviewCachesOnHide() {
    const std::size_t community = m_communityPreviewCache.size();
    const std::size_t installed = m_installedPreviewCache.size();
    if (community == 0 && installed == 0)
        return;

    clearCommunityPreviewCache();
    clearInstalledPreviewCache();
    DebugLog::log("[themeshop] preview caches hard-released on hide: community=%zu installed=%zu (Frame Tap headroom)",
                  community, installed);
}

bool ThemeShopScreen::dripReleasePreviewCachesOnHide(int maxEntries) {
    maxEntries = std::max(1, maxEntries);
    int released = 0;

    auto dripOne = [&](auto& cache, bool& pendingFlag) {
        if (released >= maxEntries || cache.empty())
            return;
        auto it = cache.begin();
        if (it->second) {
            std::lock_guard<std::mutex> lk(it->second->mutex);
            it->second->cancelled = true;
            it->second->bytes.clear();
            it->second->pixels.clear();
            it->second->maskPixels.clear();
            // Each Texture move/destroy may waitIdle — one entry per drip step.
            it->second->texture = nxui::Texture();
            it->second->contrastMask = nxui::Texture();
            it->second->phase = PreviewPhase::Idle;
        }
        cache.erase(it);
        if (cache.empty())
            pendingFlag = false;
        ++released;
    };

    while (released < maxEntries
           && (!m_communityPreviewCache.empty() || !m_installedPreviewCache.empty())) {
        if (!m_communityPreviewCache.empty())
            dripOne(m_communityPreviewCache, m_hasPendingCommunityPreviewWork);
        if (released < maxEntries && !m_installedPreviewCache.empty())
            dripOne(m_installedPreviewCache, m_hasPendingInstalledPreviewWork);
    }

    return m_communityPreviewCache.empty() && m_installedPreviewCache.empty();
}

void ThemeShopScreen::trimCommunityPreviewCache(bool pressure) {
    if (m_communityPreviewCache.empty())
        return;

    // Hold neighborhood covers when possible. Logs (19:24) showed max=36
    // thrashing Ready 38→36 with waitIdle destroys — next shelves got cold again
    // so first visits stayed slower than revisited pages.
    // Under pressure (shop hidden / remount room for Frame Tap): keep only the
    // current shelf neighborhood so Applet-pool free climbs back toward ~40 MB.
    const std::size_t kMaxReadyCommunityPreviews = pressure
        ? std::max<std::size_t>(12u, static_cast<std::size_t>(kCommunityPreviewGridCols) * 3u)
        : std::max<std::size_t>(
              48u,
              static_cast<std::size_t>(kCommunityPreviewEntriesPerPage) * 4u);
    // Hysteresis: only start dropping once we are meaningfully over budget.
    const std::size_t kTrimStart = pressure
        ? kMaxReadyCommunityPreviews
        : (kMaxReadyCommunityPreviews + 8u);
    // Texture::~Texture waitIdle's - drip; pressure may drop a few more/tick.
    const int kMaxDropsPerCall = pressure ? 3 : 1;

    // Cheap ready count first — callers used to rebuild a full-catalog preferred
    // set every frame even when nothing needed trimming.
    std::size_t readyCount = 0;
    for (const auto& entry : m_communityPreviewCache) {
        if (!entry.second) continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        if (entry.second->phase == PreviewPhase::Ready)
            ++readyCount;
    }
    if (readyCount <= kTrimStart)
        return;

    std::unordered_set<std::string> preferred;
    auto prefer = [&](const std::string& previewPath) {
        std::string url = resolveCommunityPreviewUrl(previewPath);
        if (!url.empty())
            preferred.insert(std::move(url));
    };

    // Pin visible + neighbor shelves (and open detail), not the whole catalog —
    // pinning everything made trim a no-op while preferred-set build stayed O(n).
    const int scroll = std::max(0, m_communityScrollRow);
    const int first = std::max(0, (scroll - 1) * kCommunityPreviewGridCols);
    const int last = (scroll + 2) * kCommunityPreviewGridCols;
    for (int i = first; i < last && i < static_cast<int>(m_communityEntries.size()); ++i)
        prefer(m_communityEntries[static_cast<std::size_t>(i)].cover);
    // Keep page 1 warm for first focus / reset.
    for (int i = 0; i < kCommunityPreviewEntriesPerPage
             && i < static_cast<int>(m_communityEntries.size()); ++i)
        prefer(m_communityEntries[static_cast<std::size_t>(i)].cover);
    if (const auto* selected = selectedCommunityThemeEntry()) {
        prefer(selected->cover);
        if (m_detailOpen)
            prefer(currentDetailCommunityPreviewPath());
    }
    // Icon Shop stores catalog covers in this same cache. Pin the visible
    // shelf so Community neighborhood warm cannot evict Atmos / Default
    // every frame (logs: ready 56↔58 soft-trim thrash + flicker).
    if (isIconsTab()) {
        const int iconScroll = std::max(0, m_iconPackScrollRow);
        const int iconFirst = std::max(0, (iconScroll - 1) * kCommunityPreviewGridCols);
        const int iconLast = (iconScroll + 2) * kCommunityPreviewGridCols;
        for (int i = iconFirst;
             i < iconLast && i < static_cast<int>(m_iconPackEntries.size()); ++i) {
            const auto& pack = m_iconPackEntries[static_cast<std::size_t>(i)];
            if (!pack.coverUrl.empty())
                prefer(pack.coverUrl);
        }
        if (const auto* selected = selectedThemeShopEntry()) {
            if (!selected->coverUrl.empty())
                prefer(selected->coverUrl);
        }
    }

    int erased = 0;
    for (auto it = m_communityPreviewCache.begin();
         it != m_communityPreviewCache.end()
             && readyCount > kMaxReadyCommunityPreviews
             && erased < kMaxDropsPerCall; ) {
        if (preferred.find(it->first) != preferred.end()) {
            ++it;
            continue;
        }
        if (!it->second) {
            it = m_communityPreviewCache.erase(it);
            continue;
        }
        bool drop = false;
        {
            std::lock_guard<std::mutex> lk(it->second->mutex);
            if (it->second->phase == PreviewPhase::Ready) {
                it->second->texture = nxui::Texture();
                it->second->phase = PreviewPhase::Idle;
                it->second->failureCount = 0;
                drop = true;
                --readyCount;
            } else if (it->second->phase == PreviewPhase::Failed) {
                drop = true;
            } else if (it->second->phase == PreviewPhase::Loading
                       || it->second->phase == PreviewPhase::Downloaded) {
                ++it;
                continue;
            }
        }
        if (drop) {
            it = m_communityPreviewCache.erase(it);
            ++erased;
        } else {
            ++it;
        }
    }

    if (erased > 0) {
        DebugLog::log("[themeshop] preview cache soft-trim%s: erased=%d size=%zu ready=%zu",
                      pressure ? " (pressure)" : "",
                      erased, m_communityPreviewCache.size(), readyCount);
    }
}

void ThemeShopScreen::pauseInstalledPreviewDecodes() {
    // Free thread-pool slots for Community cover fetches when entering that tab.
    for (auto& entry : m_installedPreviewCache) {
        if (!entry.second)
            continue;
        std::lock_guard<std::mutex> lk(entry.second->mutex);
        if (entry.second->phase != PreviewPhase::Loading
            && entry.second->phase != PreviewPhase::Downloaded)
            continue;
        entry.second->cancelled = true;
        entry.second->pixels.clear();
        entry.second->maskPixels.clear();
        entry.second->phase = entry.second->texture.valid()
            ? PreviewPhase::Ready : PreviewPhase::Idle;
    }
    m_hasPendingInstalledPreviewWork = false;
}

void ThemeShopScreen::syncCommunityCatalog(const ThemeCatalogClient::Snapshot& snapshot) {
    PerfProbe probeSync("themeshop.syncCommunityCatalog total", 10);
    m_communityTransferState = snapshot.loading;
    m_allCommunityEntries = snapshot.entries;
    m_communityRevision = snapshot.revision;
    const bool iconsChanged = m_catalogIconEntries.size() != snapshot.icons.size()
        || !std::equal(m_catalogIconEntries.begin(), m_catalogIconEntries.end(),
                       snapshot.icons.begin(),
                       [](const ThemeCatalogClient::IconEntry& lhs,
                          const ThemeCatalogClient::IconEntry& rhs) {
                           return lhs.id == rhs.id && lhs.version == rhs.version;
                       });
    m_catalogIconEntries = snapshot.icons;

    std::unordered_set<std::string> validUrls;
    for (const auto& entry : m_allCommunityEntries) {
        std::string coverUrl = resolveCommunityPreviewUrl(entry.cover);
        if (!coverUrl.empty())
            validUrls.insert(std::move(coverUrl));
        for (const auto& screenshot : entry.screenshots) {
            std::string screenshotUrl = resolveCommunityPreviewUrl(screenshot);
            if (!screenshotUrl.empty())
                validUrls.insert(std::move(screenshotUrl));
        }
    }
    for (auto it = m_communityPreviewCache.begin(); it != m_communityPreviewCache.end();) {
        if (validUrls.find(it->first) == validUrls.end())
            it = m_communityPreviewCache.erase(it);
        else
            ++it;
    }

    applySearchFilter();

    auto hasId = [&](const std::string& id) {
        return std::any_of(m_communityEntries.begin(), m_communityEntries.end(),
                           [&](const ThemeCatalogClient::Entry& entry) {
                               return entry.id == id;
                           });
    };

    if (m_communityEntries.empty()) {
        m_communitySelectedId.clear();
        return;
    }

    if (!hasId(m_communitySelectedId))
        m_communitySelectedId = m_communityEntries.front().id;

    // The Icons tab lists catalog packs too, so let the app rebuild it once the
    // icon list actually changed (install/remove/refresh).
    if (iconsChanged && m_iconCatalogUpdatedCb) {
        PerfProbe probeCb("themeshop.iconCatalogUpdatedCb", 8);
        m_iconCatalogUpdatedCb();
    }
}
