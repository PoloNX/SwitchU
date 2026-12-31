#include "IconStreamer.hpp"
#include "widgets/GlossyIcon.hpp"
#include "core/DebugLog.hpp"
#include "launcher/AppListLoader.hpp"
#include "steamgriddb/ArtworkCache.hpp"
#include "steamgriddb/ArtworkSlots.hpp"
#include "steamgriddb/BlockCompress.hpp"
#include "steamgriddb/SteamGridDbManager.hpp"
#include <nxui/core/ImageDecode.hpp>
#include <nxui/third_party/stb/stb_image.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <future>
#include <limits>
#include <system_error>
#include <unordered_map>

namespace {

// Single-row poster card is 284x426 with an 8px face inset (268x410).
constexpr int kPosterFitMaxW = 320;
constexpr int kPosterFitMaxH = 490;

// Square HOME faces (1×1 / 2×2) store crop as presentation, not a baked file.
// Decode that crop to the live tile aspect so the shelf matches the cropper.
IconStreamer::DecodedIcon decodeSquareFace(std::uint64_t titleId, int cols, int rows) {
    IconStreamer::DecodedIcon out{};
    if (titleId == 0)
        return out;
    const bool large = cols == 2 && rows == 2;
    const int spanCols = large ? 2 : 1;
    const int spanRows = large ? 2 : 1;
    const std::string path =
        SteamGridDbManager::slotSourcePath(titleId, spanCols, spanRows);
    if (path.empty())
        return out;

    bool cropped = SteamGridDbManager::hasSlotPresentation(titleId, spanCols, spanRows);
    auto presentation = cropped
        ? SteamGridDbManager::slotPresentation(titleId, spanCols, spanRows)
        : SteamGridDbManager::HeroPresentation{};
    if (!cropped && large
        && SteamGridDbManager::hasSlotPresentation(titleId, 1, 1)) {
        cropped = true;
        presentation = SteamGridDbManager::slotPresentation(titleId, 1, 1);
    }
    // Custom 2×2 art opens in Fill. Without a saved crop the shelf still has
    // to fill the tile, or the cropper preview and HOME disagree.
    const bool customLarge = large && !path.empty();
    if (!cropped && !customLarge)
        return out;
    if (!cropped) {
        presentation.fill = true;
        presentation.focusX = 0.5f;
        presentation.focusY = 0.5f;
    }

    // 1x1 stays square (HOME contain-fits that face). 2x2 bakes to the inset card.
    const float aspect = large
        ? steamgriddb::slots::gameTileFaceAspect(spanCols, spanRows)
        : 1.f;
    const int width = large ? 320 : 256;
    const int height = std::max(64, static_cast<int>(std::lround(
        static_cast<double>(width) / static_cast<double>(std::max(0.2f, aspect)))));
    auto cached = steamgriddb::artwork::loadCompressed(
        path, width, height, presentation.fill,
        presentation.focusX, presentation.focusY, presentation.activeZoom());
    if (!cached.blocks.empty()) {
        out.blocks = std::move(cached.blocks);
        out.w = cached.width;
        out.h = cached.height;
        out.gpuW = cached.gpuWidth;
        out.gpuH = cached.gpuHeight;
        out.blockFormat = cached.format == steamgriddb::artwork::BlockFormat::Bc1
            ? nxui::Texture::BlockFormat::Bc1
            : nxui::Texture::BlockFormat::Bc7;
        out.compressed = true;
        return out;
    }
    auto decoded = steamgriddb::artwork::decode(
        path, width, height, presentation.fill,
        presentation.focusX, presentation.focusY, presentation.activeZoom(),
        /*writeCache=*/false);
    if (decoded.rgba.empty())
        return out;
    out.rgba = std::move(decoded.rgba);
    out.w = decoded.width;
    out.h = decoded.height;
    IconStreamer::compressDecodedIcon(out, titleId, large ? "square2" : "square");
    if (out.compressed) {
        steamgriddb::artwork::CompressedImage persisted;
        persisted.format = out.blockFormat == nxui::Texture::BlockFormat::Bc1
            ? steamgriddb::artwork::BlockFormat::Bc1
            : steamgriddb::artwork::BlockFormat::Bc7;
        persisted.width = out.w;
        persisted.height = out.h;
        persisted.gpuWidth = out.gpuW;
        persisted.gpuHeight = out.gpuH;
        persisted.blocks = out.blocks;
        steamgriddb::artwork::persistCompressed(
            path, width, height, presentation.fill,
            presentation.focusX, presentation.focusY, presentation.activeZoom(),
            persisted);
    }
    return out;
}

IconStreamer::DecodedIcon decodePosterFromCache(std::uint64_t titleId) {
    IconStreamer::DecodedIcon out{};
    if (titleId == 0 || !SteamGridDbManager::hasPoster(titleId))
        return out;
    const std::string path = SteamGridDbManager::posterPath(titleId);
    // Uncropped posters keep the legacy letterbox fit. Once the user saves a
    // Poster crop, bake that presentation into the single-row card.
    steamgriddb::artwork::CompressedImage cached;
    const bool cropped = SteamGridDbManager::hasPosterPresentation(titleId);
    auto presentation = cropped
        ? SteamGridDbManager::posterPresentation(titleId)
        : SteamGridDbManager::HeroPresentation{};
    if (cropped) {
        cached = steamgriddb::artwork::loadCompressed(
            path, kPosterFitMaxW, kPosterFitMaxH, presentation.fill,
            presentation.focusX, presentation.focusY, presentation.activeZoom());
    } else {
        cached = steamgriddb::artwork::loadCompressedFit(
            path, kPosterFitMaxW, kPosterFitMaxH);
    }
    if (!cached.blocks.empty()) {
        out.blocks = std::move(cached.blocks);
        out.w = cached.width;
        out.h = cached.height;
        out.gpuW = cached.gpuWidth;
        out.gpuH = cached.gpuHeight;
        out.blockFormat = cached.format == steamgriddb::artwork::BlockFormat::Bc1
            ? nxui::Texture::BlockFormat::Bc1
            : nxui::Texture::BlockFormat::Bc7;
        out.compressed = true;
        return out;
    }
    steamgriddb::artwork::DecodedImage decoded;
    if (cropped) {
        decoded = steamgriddb::artwork::decode(
            path, kPosterFitMaxW, kPosterFitMaxH, presentation.fill,
            presentation.focusX, presentation.focusY, presentation.activeZoom(),
            /*writeCache=*/false);
    } else {
        decoded = steamgriddb::artwork::decodeFit(path, kPosterFitMaxW, kPosterFitMaxH,
                                                  /*writeCache=*/false);
    }
    if (decoded.rgba.empty())
        return out;
    out.rgba = std::move(decoded.rgba);
    out.w = decoded.width;
    out.h = decoded.height;
    IconStreamer::compressDecodedIcon(out, titleId, "poster");
    if (out.compressed) {
        steamgriddb::artwork::CompressedImage persisted;
        persisted.format = out.blockFormat == nxui::Texture::BlockFormat::Bc1
            ? steamgriddb::artwork::BlockFormat::Bc1
            : steamgriddb::artwork::BlockFormat::Bc7;
        persisted.width = out.w;
        persisted.height = out.h;
        persisted.gpuWidth = out.gpuW;
        persisted.gpuHeight = out.gpuH;
        persisted.blocks = out.blocks;
        if (cropped) {
            steamgriddb::artwork::persistCompressed(
                path, kPosterFitMaxW, kPosterFitMaxH, presentation.fill,
                presentation.focusX, presentation.focusY, presentation.activeZoom(),
                persisted);
        } else {
            steamgriddb::artwork::persistCompressedFit(
                path, kPosterFitMaxW, kPosterFitMaxH, persisted);
        }
    }
    return out;
}

} // namespace

namespace {

std::string catalogIconBc7Path(std::uint64_t titleId, const char* kind) {
    char name[96];
    std::snprintf(name, sizeof(name), "%016llX.%s.bc7-cache",
                  static_cast<unsigned long long>(titleId),
                  kind && kind[0] ? kind : "icon");
    return std::string("sdmc:/config/SwitchU/icon_bc7/") + name;
}

IconStreamer::DecodedIcon decodedFromBlocks(
    steamgriddb::artwork::CompressedImage cached) {
    IconStreamer::DecodedIcon out{};
    out.blocks = std::move(cached.blocks);
    out.w = cached.width;
    out.h = cached.height;
    out.gpuW = cached.gpuWidth;
    out.gpuH = cached.gpuHeight;
    out.blockFormat = cached.format == steamgriddb::artwork::BlockFormat::Bc1
        ? nxui::Texture::BlockFormat::Bc1
        : nxui::Texture::BlockFormat::Bc7;
    out.compressed = true;
    return out;
}

} // namespace

IconStreamer::DecodedIcon IconStreamer::decodeIconDataCached(
    std::uint64_t titleId, const std::vector<uint8_t>& data, const char* kind) {
    DecodedIcon out{};
    if (titleId == 0 || data.empty())
        return out;
    const std::uint32_t hash = steamgriddb::artwork::hashBytes(data.data(), data.size());
    const std::string cachePath = catalogIconBc7Path(titleId, kind);
    auto cached = steamgriddb::artwork::loadCompressedFile(
        cachePath, data.size(), hash);
    if (!cached.blocks.empty())
        return decodedFromBlocks(std::move(cached));

    out = decodeIconData(data);
    compressDecodedIcon(out, titleId, kind);
    if (out.compressed) {
        steamgriddb::artwork::CompressedImage persisted;
        persisted.format = out.blockFormat == nxui::Texture::BlockFormat::Bc1
            ? steamgriddb::artwork::BlockFormat::Bc1
            : steamgriddb::artwork::BlockFormat::Bc7;
        persisted.width = out.w;
        persisted.height = out.h;
        persisted.gpuWidth = out.gpuW;
        persisted.gpuHeight = out.gpuH;
        persisted.blocks = out.blocks;
        steamgriddb::artwork::persistCompressedFile(
            cachePath, data.size(), persisted, hash);
    }
    return out;
}

void IconStreamer::compressDecodedIcon(DecodedIcon& icon, std::uint64_t titleId,
                                       const char* kind) {
    if (icon.rgba.empty() || icon.w <= 0 || icon.h <= 0 || icon.compressed)
        return;
    auto compressed = steamgriddb::artwork::compressRgba(
        icon.rgba.data(), icon.w, icon.h);
    if (compressed.blocks.empty())
        return;
    icon.blocks = std::move(compressed.blocks);
    icon.gpuW = compressed.gpuWidth;
    icon.gpuH = compressed.gpuHeight;
    icon.blockFormat = compressed.format == steamgriddb::artwork::BlockFormat::Bc1
        ? nxui::Texture::BlockFormat::Bc1
        : nxui::Texture::BlockFormat::Bc7;
    icon.compressed = true;
    DebugLog::log("[face-bc] title=0x%016lX kind=%s format=%s %dx%d gpu=%dx%d rgba=%zu bc=%zu alpha=%d",
                  static_cast<unsigned long>(titleId),
                  kind ? kind : "face",
                  compressed.format == steamgriddb::artwork::BlockFormat::Bc1 ? "bc1" : "bc7",
                  icon.w, icon.h, icon.gpuW, icon.gpuH,
                  icon.rgba.size(), icon.blocks.size(),
                  steamgriddb::artwork::rgbaHasTransparency(
                      icon.rgba.data(), icon.w, icon.h) ? 1 : 0);
}

bool IconStreamer::uploadDecodedIcon(nxui::Texture& texture, nxui::GpuDevice& gpu,
                                     nxui::Renderer& ren, const DecodedIcon& decoded) {
    if (decoded.compressed && !decoded.blocks.empty()) {
        if (texture.loadFromCompressed(gpu, ren, decoded.blocks.data(), decoded.blocks.size(),
                                       decoded.gpuW, decoded.gpuH, decoded.blockFormat))
            return true;
        DebugLog::log("[face-bc] compressed upload failed; falling back to RGBA");
    }
    if (decoded.rgba.empty())
        return false;
    return texture.loadFromPixels(gpu, ren, decoded.rgba.data(), decoded.w, decoded.h);
}


void IconStreamer::init(int appCount) {
    clear();
    m_compressed.resize(appCount);
    m_titleIds.assign(appCount, 0);
    m_appToSlot.assign(appCount, -1);
    m_artStale.assign(static_cast<std::size_t>(appCount), 0);
}

void IconStreamer::setIconDataLoader(IconDataLoader loader) {
    m_iconLoader = std::move(loader);
}

void IconStreamer::softInvalidateArt() {
    for (auto& bytes : m_compressed)
        bytes.clear();
    cancelPending();
    m_pendingDecodes.clear();
    m_failedTitleIds.clear();
    m_artStale.assign(m_appToSlot.size(), 1);
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
}

bool IconStreamer::setPreferPosterArt(bool preferPoster) {
    // Folder / overlay close rebuilds the model often — only soft-invalidate
    // when poster vs square kind actually flips, so shelf neighbours keep RAM.
    if (m_preferPosterArt == preferPoster)
        return false;
    m_preferPosterArt = preferPoster;
    // Keep parked HOME faces: folder default-view can flip poster vs square
    // for the duration of the folder, then close restores the HOME kind.
    softInvalidateArt();
    return true;
}

bool IconStreamer::isArtStale(int appIndex) const {
    return appIndex >= 0
        && appIndex < static_cast<int>(m_artStale.size())
        && m_artStale[static_cast<std::size_t>(appIndex)] != 0;
}

bool IconStreamer::wantsPoster(uint64_t titleId) const {
    return m_preferPosterArt || (m_preferPosterQuery && m_preferPosterQuery(titleId));
}

void IconStreamer::setTitleId(int appIndex, uint64_t titleId) {
    if (appIndex >= 0 && appIndex < (int)m_titleIds.size())
        m_titleIds[appIndex] = titleId;
}

void IconStreamer::setIconData(int appIndex, std::vector<uint8_t> compressed) {
    if (appIndex >= 0 && appIndex < (int)m_compressed.size())
        m_compressed[appIndex] = std::move(compressed);
}

void IconStreamer::resize(int appCount) {
    if (appCount < 0)
        appCount = 0;

    for (auto& slot : m_pool) {
        if (slot && slot->appIndex >= appCount)
            slot->appIndex = -1;
    }

    m_compressed.resize(appCount);
    m_titleIds.resize(appCount, 0);
    m_appToSlot.resize(appCount, -1);
    m_artStale.resize(static_cast<std::size_t>(appCount), 0);
    if (m_pinnedIndex >= appCount)
        m_pinnedIndex = -1;
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
}

void IconStreamer::setPinnedIndex(int appIndex) {
    m_pinnedIndex = (appIndex >= 0 && appIndex < (int)m_appToSlot.size()) ? appIndex : -1;
}

void IconStreamer::clearPinnedIndex() {
    m_pinnedIndex = -1;
}

void IconStreamer::clear() {
    cancelShadowPrefetch();
    cancelPending();
    m_pool.clear();
    m_compressed.clear();
    m_titleIds.clear();
    m_appToSlot.clear();
    m_artStale.clear();
    m_freeSlots.clear();
    m_pendingDecodes.clear();
    m_failedTitleIds.clear();
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
    m_pinnedIndex = -1;
    m_preferPosterArt = false;
    m_parkedSlots.clear();
    m_parkedPreferPoster = false;
}

void IconStreamer::cancelPending() {
    for (auto& pending : m_pendingDecodes) {
        if (pending.state)
            pending.state->cancelled.store(true);
    }
}

void IconStreamer::cancelPendingExcept(std::uint64_t keepTitleId) {
    for (auto& pending : m_pendingDecodes) {
        if (pending.titleId == keepTitleId)
            continue;
        if (pending.state)
            pending.state->cancelled.store(true);
    }
}

bool IconStreamer::swapIndices(int a, int b) {
    if (a < 0 || b < 0 || a >= (int)m_appToSlot.size() || b >= (int)m_appToSlot.size())
        return false;
    if (a == b)
        return true;

    if (a < (int)m_compressed.size() && b < (int)m_compressed.size())
        std::swap(m_compressed[a], m_compressed[b]);
    if (a < (int)m_titleIds.size() && b < (int)m_titleIds.size())
        std::swap(m_titleIds[a], m_titleIds[b]);
    if (a < (int)m_artStale.size() && b < (int)m_artStale.size())
        std::swap(m_artStale[a], m_artStale[b]);

    if (a < (int)m_appToSlot.size() && b < (int)m_appToSlot.size()) {
        int slotA = m_appToSlot[a];
        int slotB = m_appToSlot[b];
        std::swap(m_appToSlot[a], m_appToSlot[b]);

        if (slotA >= 0 && slotA < (int)m_pool.size())
            m_pool[slotA]->appIndex = b;
        if (slotB >= 0 && slotB < (int)m_pool.size())
            m_pool[slotB]->appIndex = a;
    }

    if (m_pinnedIndex == a)
        m_pinnedIndex = b;
    else if (m_pinnedIndex == b)
        m_pinnedIndex = a;

    m_lastPage = -1;
    m_lastIconsPerPage = -1;
    return true;
}

void IconStreamer::parkBoundTextures() {
    clearParkedTextures();
    m_parkedPreferPoster = m_preferPosterArt;
    int parked = 0;
    for (int slotIndex = 0; slotIndex < (int)m_pool.size(); ++slotIndex) {
        auto& slot = m_pool[(size_t)slotIndex];
        if (!slot || slot->appIndex < 0 || slot->appIndex >= (int)m_titleIds.size())
            continue;
        const int appIndex = slot->appIndex;
        const uint64_t titleId = m_titleIds[(size_t)appIndex];
        if (titleId == 0 || !slot->texture.valid())
            continue;
        ParkedSlot parkedSlot;
        parkedSlot.slot = std::move(slot);
        parkedSlot.slot->appIndex = -1;
        parkedSlot.stale = isArtStale(appIndex);
        if (!parkedSlot.stale && appIndex < (int)m_compressed.size())
            parkedSlot.compressed = m_compressed[(size_t)appIndex];
        m_parkedSlots[titleId] = std::move(parkedSlot);
        m_pool[(size_t)slotIndex] = std::make_unique<TexSlot>();
        ++parked;
    }
    m_freeSlots.clear();
    for (int i = 0; i < (int)m_pool.size(); ++i)
        m_freeSlots.push_back(i);
    std::fill(m_appToSlot.begin(), m_appToSlot.end(), -1);
    if (parked > 0)
        DebugLog::log("[streamer] parked HOME faces count=%d poster=%d",
                      parked, m_parkedPreferPoster ? 1 : 0);
}

void IconStreamer::clearParkedTextures() {
    m_parkedSlots.clear();
    m_parkedPreferPoster = false;
}

void IconStreamer::reconcileTitleIds(const std::vector<uint64_t>& titleIds) {
    const std::vector<uint64_t> oldTitleIds = m_titleIds;
    const int oldPinnedIndex = m_pinnedIndex;
    const uint64_t pinnedTitle = oldPinnedIndex >= 0 && oldPinnedIndex < (int)oldTitleIds.size()
        ? oldTitleIds[(size_t)oldPinnedIndex] : 0;

    std::unordered_map<uint64_t, int> newIndexByTitle;
    newIndexByTitle.reserve(titleIds.size());
    for (int i = 0; i < (int)titleIds.size(); ++i) {
        if (titleIds[(size_t)i] != 0)
            newIndexByTitle.emplace(titleIds[(size_t)i], i);
    }

    std::vector<int> newAppToSlot(titleIds.size(), -1);
    std::vector<uint8_t> newArtStale(titleIds.size(), 0);
    m_freeSlots.clear();
    for (int slotIndex = 0; slotIndex < (int)m_pool.size(); ++slotIndex) {
        auto& slot = m_pool[(size_t)slotIndex];
        if (!slot || slot->appIndex < 0 || slot->appIndex >= (int)oldTitleIds.size()) {
            if (slot)
                slot->appIndex = -1;
            m_freeSlots.push_back(slotIndex);
            continue;
        }

        const uint64_t titleId = oldTitleIds[(size_t)slot->appIndex];
        auto next = newIndexByTitle.find(titleId);
        if (titleId == 0 || next == newIndexByTitle.end() ||
            newAppToSlot[(size_t)next->second] >= 0) {
            slot->appIndex = -1;
            m_freeSlots.push_back(slotIndex);
            continue;
        }

        // Callers flip the art kind before reconciling; keep that swap pending.
        if (isArtStale(slot->appIndex) || slot->poster != wantsPoster(titleId))
            newArtStale[(size_t)next->second] = 1;
        slot->appIndex = next->second;
        newAppToSlot[(size_t)next->second] = slotIndex;
    }

    std::vector<std::vector<uint8_t>> newCompressed(titleIds.size());
    for (int oldIndex = 0; oldIndex < (int)oldTitleIds.size(); ++oldIndex) {
        auto next = newIndexByTitle.find(oldTitleIds[(size_t)oldIndex]);
        if (next != newIndexByTitle.end() && oldIndex < (int)m_compressed.size())
            newCompressed[(size_t)next->second] = std::move(m_compressed[(size_t)oldIndex]);
    }

    int restored = 0;
    if (!m_parkedSlots.empty() && m_parkedPreferPoster == m_preferPosterArt) {
        for (int i = 0; i < (int)titleIds.size(); ++i) {
            const uint64_t titleId = titleIds[(size_t)i];
            if (titleId == 0 || newAppToSlot[(size_t)i] >= 0)
                continue;
            auto parked = m_parkedSlots.find(titleId);
            if (parked == m_parkedSlots.end() || !parked->second.slot
                || !parked->second.slot->texture.valid())
                continue;
            int slotIndex = -1;
            if (!m_freeSlots.empty()) {
                slotIndex = m_freeSlots.back();
                m_freeSlots.pop_back();
            } else {
                slotIndex = (int)m_pool.size();
                m_pool.push_back(std::make_unique<TexSlot>());
            }
            parked->second.slot->appIndex = i;
            if (parked->second.stale || parked->second.slot->poster != wantsPoster(titleId))
                newArtStale[(size_t)i] = 1;
            m_pool[(size_t)slotIndex] = std::move(parked->second.slot);
            newAppToSlot[(size_t)i] = slotIndex;
            if (!newArtStale[(size_t)i] && newCompressed[(size_t)i].empty()
                && !parked->second.compressed.empty())
                newCompressed[(size_t)i] = std::move(parked->second.compressed);
            m_parkedSlots.erase(parked);
            ++restored;
        }
        if (m_parkedSlots.empty())
            m_parkedPreferPoster = false;
        if (restored > 0)
            DebugLog::log("[streamer] restored parked HOME faces count=%d", restored);
    }

    m_titleIds = titleIds;
    m_compressed = std::move(newCompressed);
    m_appToSlot = std::move(newAppToSlot);
    m_artStale = std::move(newArtStale);
    m_pinnedIndex = -1;
    if (pinnedTitle != 0) {
        auto next = newIndexByTitle.find(pinnedTitle);
        if (next != newIndexByTitle.end())
            m_pinnedIndex = next->second;
    }

    m_failedTitleIds.clear();
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
}

void IconStreamer::reconcileCatalog(IconStreamer&& catalog) {
    reconcileTitleIds(catalog.m_titleIds);
    const size_t count = std::min(m_compressed.size(), catalog.m_compressed.size());
    for (size_t i = 0; i < count; ++i) {
        if (m_compressed[i].empty() && !catalog.m_compressed[i].empty())
            m_compressed[i] = std::move(catalog.m_compressed[i]);
    }
}

bool IconStreamer::hasData(int index) const {
    if (index < 0 || index >= (int)m_appToSlot.size())
        return false;
    if (index < (int)m_compressed.size() && !m_compressed[index].empty())
        return true;
    return index < (int)m_titleIds.size() && m_titleIds[index] != 0 && (bool)m_iconLoader;
}

bool IconStreamer::needsVisibleLoads(int currentPage, int iconsPerPage) const {
    if (iconsPerPage <= 0 || m_appToSlot.empty())
        return false;
    const int totalApps = static_cast<int>(m_appToSlot.size());
    const int totalPages = (totalApps + iconsPerPage - 1) / iconsPerPage;
    currentPage = std::clamp(currentPage, 0, std::max(0, totalPages - 1));
    int begin = currentPage * iconsPerPage;
    int end = std::min(totalApps, begin + iconsPerPage);
    // In single-row mode callers use one icon per logical page. Keep nearby
    // icons hot (radius shrinks during soft-landing after HOME return).
    // Grid keeps the same ±1 window it already retains, so the next ZL/ZR
    // page is warm before the slide starts.
    if (iconsPerPage == 1) {
        const int radius = pageCacheRadius();
        begin = std::max(0, currentPage - radius);
        end = std::min(totalApps, currentPage + radius + 1);
    } else if (!(m_pageWrap && totalPages > 1)) {
        const int radius = kGridPageCacheRadius;
        const int startPage = std::max(0, currentPage - radius);
        const int endPage = std::min(totalPages - 1, currentPage + radius);
        begin = startPage * iconsPerPage;
        end = std::min(totalApps, (endPage + 1) * iconsPerPage);
    } else {
        begin = 0;
        end = 0;
    }
    auto slotNeedsLoad = [&](int i) {
        if (i < 0 || i >= totalApps)
            return false;
        const uint64_t titleId = i < (int)m_titleIds.size() ? m_titleIds[(size_t)i] : 0;
        const bool failed = std::find(m_failedTitleIds.begin(), m_failedTitleIds.end(), titleId)
            != m_failedTitleIds.end();
        const bool pending = std::any_of(
            m_pendingDecodes.begin(), m_pendingDecodes.end(),
            [titleId](const PendingDecode& decode) { return decode.titleId == titleId; });
        const bool needsSlot = m_appToSlot[i] < 0 || isArtStale(i);
        return needsSlot && !failed && (pending || hasData(i));
    };
    for (int i = begin; i < end; ++i) {
        if (slotNeedsLoad(i))
            return true;
    }
    if (iconsPerPage > 1 && m_pageWrap && totalPages > 1) {
        for (int page = 0; page < totalPages; ++page) {
            const int dist = std::abs(page - currentPage);
            if (std::min(dist, totalPages - dist) > kGridPageCacheRadius)
                continue;
            const int pageBegin = page * iconsPerPage;
            const int pageEnd = std::min(totalApps, pageBegin + iconsPerPage);
            for (int i = pageBegin; i < pageEnd; ++i) {
                if (slotNeedsLoad(i))
                    return true;
            }
        }
    }
    if (iconsPerPage > 1 && m_retainedPage >= 0 && m_retainedPage < totalPages
        && m_retainedPage != currentPage) {
        const int retainedBegin = m_retainedPage * iconsPerPage;
        const int retainedEnd = std::min(totalApps, retainedBegin + iconsPerPage);
        for (int i = retainedBegin; i < retainedEnd; ++i) {
            if (slotNeedsLoad(i))
                return true;
        }
    }
    const int gridRadius = (m_pageCacheRadiusCap >= 0)
        ? std::min(kGridPageCacheRadius, m_pageCacheRadiusCap)
        : kGridPageCacheRadius;
    if (iconsPerPage > 1 && gridRadius > 0 && totalPages > 2) {
        for (const int page : {0, totalPages - 1}) {
            const int pageBegin = page * iconsPerPage;
            const int pageEnd = std::min(totalApps, pageBegin + iconsPerPage);
            for (int i = pageBegin; i < pageEnd; ++i) {
                if (slotNeedsLoad(i))
                    return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Decode a single compressed icon to RGBA, downscaling to kIconSize if needed.
// ---------------------------------------------------------------------------
IconStreamer::DecodedIcon IconStreamer::decodeIconData(const std::vector<uint8_t>& data) {
    DecodedIcon out{};
    if (data.empty()) return out;

    int w = 0, h = 0, ch = 0;
    if (!nxui::image::checkSize(data.data(), data.size(), w, h))
        return out;
    nxui::image::BigDecode one(w, h);
    uint8_t* raw = stbi_load_from_memory(data.data(), (int)data.size(),
                                         &w, &h, &ch, 4);
    if (!raw) return out;
    std::unique_ptr<uint8_t, decltype(&stbi_image_free)> full(raw, &stbi_image_free);

    // Preserve aspect. Room for ~2× single-row Posters (300×450 focused).
    constexpr int kMaxW = kIconSize * 2;       // 320
    constexpr int kMaxH = kIconSize * 3;       // 480
    if (w > kMaxW || h > kMaxH) {
        const float scale = std::min((float)kMaxW / (float)w, (float)kMaxH / (float)h);
        const int dstW = std::max(1, (int)((float)w * scale + 0.5f));
        const int dstH = std::max(1, (int)((float)h * scale + 0.5f));
        std::vector<uint8_t> scaled((size_t)dstW * dstH * 4);
        if (!scaled.empty()) {
            float scaleX = (float)w / dstW;
            float scaleY = (float)h / dstH;
            for (int y = 0; y < dstH; ++y) {
                float srcYf = (y + 0.5f) * scaleY - 0.5f;
                int y0 = (int)srcYf; if (y0 < 0) y0 = 0;
                int y1 = y0 + 1;     if (y1 >= h) y1 = h - 1;
                float fy = srcYf - y0;
                for (int x = 0; x < dstW; ++x) {
                    float srcXf = (x + 0.5f) * scaleX - 0.5f;
                    int x0 = (int)srcXf; if (x0 < 0) x0 = 0;
                    int x1 = x0 + 1;     if (x1 >= w) x1 = w - 1;
                    float fx = srcXf - x0;
                    const uint8_t* p00 = full.get() + ((size_t)y0 * w + x0) * 4;
                    const uint8_t* p10 = full.get() + ((size_t)y0 * w + x1) * 4;
                    const uint8_t* p01 = full.get() + ((size_t)y1 * w + x0) * 4;
                    const uint8_t* p11 = full.get() + ((size_t)y1 * w + x1) * 4;
                    uint8_t* dst = scaled.data() + ((size_t)y * dstW + x) * 4;
                    for (int c = 0; c < 4; ++c) {
                        dst[c] = (uint8_t)(
                            p00[c] * (1 - fx) * (1 - fy) +
                            p10[c] * fx       * (1 - fy) +
                            p01[c] * (1 - fx) * fy       +
                            p11[c] * fx       * fy       + 0.5f);
                    }
                }
            }
            out.rgba = std::move(scaled);
            out.w = dstW;
            out.h = dstH;
        }
    } else {
        out.rgba.assign(full.get(), full.get() + (size_t)w * h * 4);
        out.w = w;
        out.h = h;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Core streaming logic.
// ---------------------------------------------------------------------------
void IconStreamer::startBurst(float seconds) {
    m_burstUntil = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(static_cast<int>(seconds * 1000.f));
}

int IconStreamer::uploadsPerFrame() const {
    // Soft-land never exceeds its calm caps even if a burst window is open.
    if (inSoftLanding())
        return kSoftLandingUploadsPerFrame;
    if (inBurst())
        return kBurstUploadsPerFrame;
    return kUploadsPerFrame;
}

int IconStreamer::maxPendingDecodes() const {
    if (inSoftLanding())
        return kSoftLandingMaxPendingDecodes;
    if (inBurst())
        return kBurstMaxPendingDecodes;
    return kMaxPendingDecodes;
}

void IconStreamer::setPageCacheRadiusCap(int radius) {
    m_pageCacheRadiusCap = radius;
    DebugLog::log("[streamer] page-cache radius cap=%d", radius);
}

IconStreamer::PoolInventory IconStreamer::poolInventory() const {
    PoolInventory inv;
    inv.slots = (int)m_pool.size();
    inv.pendingDecodes = (int)m_pendingDecodes.size();
    for (const auto& slot : m_pool) {
        if (!slot)
            continue;
        if (slot->appIndex >= 0)
            ++inv.bound;
        else if (slot->texture.valid())
            ++inv.freeWithTex;
        else
            ++inv.freeEmpty;
    }
    for (const auto& bytes : m_compressed)
        inv.compressedBytes += bytes.size();
    return inv;
}

void IconStreamer::releaseUnusedGpuMemory() {
    const int released = releaseUnusedGpuMemoryDrip(std::numeric_limits<int>::max());
    if (released > 0)
        DebugLog::log("[streamer] released %d unused GPU textures for FT headroom", released);
}

int IconStreamer::releaseUnusedGpuMemoryDrip(int maxCount) {
    if (maxCount <= 0)
        return 0;
    int released = 0;
    for (auto& slot : m_pool) {
        if (released >= maxCount)
            break;
        if (!slot || slot->appIndex >= 0 || !slot->texture.valid())
            continue;
        // Move-assign empty Texture → retireGpuResources() (waitIdle + free).
        slot->texture = nxui::Texture{};
        ++released;
    }
    return released;
}

void IconStreamer::releaseAllGpuExcept(int keepAppIndex) {
    clearPinnedIndex();
    int released = 0;
    m_freeSlots.clear();
    for (int i = 0; i < (int)m_pool.size(); ++i) {
        auto& slot = m_pool[(size_t)i];
        if (!slot)
            continue;
        const int app = slot->appIndex;
        if (app >= 0 && app == keepAppIndex) {
            if (app < (int)m_appToSlot.size())
                m_appToSlot[(size_t)app] = i;
            continue;
        }
        if (app >= 0 && app < (int)m_appToSlot.size())
            m_appToSlot[(size_t)app] = -1;
        slot->appIndex = -1;
        if (slot->texture.valid()) {
            slot->texture = nxui::Texture{};
            ++released;
        }
        m_freeSlots.push_back(i);
    }
    cancelPending();
    DebugLog::log("[streamer] hard-released %d GPU textures (kept app=%d) for FT",
                  released, keepAppIndex);
}

void IconStreamer::startSoftLanding(float tightSeconds, int tightRadius,
                                    float widenSeconds, int widenRadius) {
    const auto now = std::chrono::steady_clock::now();
    m_softLandingRadius = std::max(0, tightRadius);
    m_softLandingWidenRadius = std::max(0, widenRadius);
    m_softLandingUntil = now + std::chrono::milliseconds(
        static_cast<int>(std::max(0.f, tightSeconds) * 1000.f));
    m_softLandingWidenUntil = m_softLandingUntil + std::chrono::milliseconds(
        static_cast<int>(std::max(0.f, widenSeconds) * 1000.f));
    DebugLog::log("[streamer] soft-landing radius=%d for %.2fs then %d for %.2fs",
                  m_softLandingRadius, tightSeconds,
                  m_softLandingWidenRadius, widenSeconds);
}

void IconStreamer::onPageChanged(int currentPage, int iconsPerPage,
                                 nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                 const std::vector<std::shared_ptr<GlossyIcon>>& allIcons)
{
    int totalApps  = (int)m_appToSlot.size();
    if (totalApps == 0 || iconsPerPage <= 0) {
        m_lastPage = currentPage;
        m_lastIconsPerPage = iconsPerPage;
        return;
    }

    int totalPages = (totalApps + iconsPerPage - 1) / iconsPerPage;
    currentPage = std::clamp(currentPage, 0, totalPages - 1);

    m_lastPage = currentPage;
    m_lastIconsPerPage = iconsPerPage;

    int visibleStartApp = currentPage * iconsPerPage;
    int visibleEndApp   = std::min(totalApps, visibleStartApp + iconsPerPage);
    // Soft-landing can temporarily shrink the single-row radius so post-HOME
    // SD work does not stack on the first interactive seconds. Grid stays ±1.
    // Single-row uses soft-landing / light-path caps. Grid stays ±1 unless a
    // light/launch cap shrinks it further (cap 0 = focused page only).
    int cacheRadius = iconsPerPage == 1 ? pageCacheRadius() : kGridPageCacheRadius;
    if (m_pageCacheRadiusCap >= 0 && cacheRadius > m_pageCacheRadiusCap)
        cacheRadius = m_pageCacheRadiusCap;
    int cacheStartPage  = std::max(0, currentPage - cacheRadius);
    int cacheEndPage    = std::min(totalPages - 1, currentPage + cacheRadius);
    int cacheStartApp   = cacheStartPage * iconsPerPage;
    int cacheEndApp     = std::min(totalApps, (cacheEndPage + 1) * iconsPerPage);
    const bool wrapPages = m_pageWrap && totalPages > 1;
    auto circularPageDist = [](int a, int b, int total) {
        const int d = std::abs(a - b);
        return std::min(d, total - d);
    };
    auto appInCacheWindow = [&](int app) {
        if (app < 0 || app >= totalApps)
            return false;
        if (app == m_pinnedIndex)
            return true;
        const int page = app / iconsPerPage;
        if (page == m_retainedPage)
            return true;
        // Hold ZL/ZR jumps to the first or last page. Those pages sit outside
        // the ±1 window, so keep them resident or the jump lands on blank 1×1s.
        if (iconsPerPage > 1 && cacheRadius > 0 && totalPages > 2
            && (page == 0 || page == totalPages - 1))
            return true;
        if (!wrapPages)
            return app >= cacheStartApp && app < cacheEndApp;
        return circularPageDist(page, currentPage, totalPages) <= cacheRadius;
    };

    // 1. Evict textures outside the local page window. This keeps GPU memory
    //    bounded while preserving quick navigation to nearby pages. With page
    //    wrap, the window is circular so last↔first slides keep both ends.
    for (int i = 0; i < (int)m_pool.size(); ++i) {
        if (!m_pool[i])
            continue;

        int app = m_pool[i]->appIndex;
        if (app < 0 || app == m_pinnedIndex)
            continue;

        if (!appInCacheWindow(app)) {
            if (app < (int)allIcons.size())
                allIcons[app]->setTexture(nullptr);
            if (app < (int)m_appToSlot.size())
                m_appToSlot[app] = -1;
            m_pool[i]->appIndex = -1;
            m_freeSlots.push_back(i);
        }
    }

    // 2. Re-attach already-loaded slots across the cache window. After a
    //    folder/model rebuild GlossyIcons are new widgets; only rebinding the
    //    focused tile left neighbours blank until they gained focus. Cover the
    //    whole hot window so single-row neighbours keep their art.
    auto reattachApp = [&](int i) {
        if (i < 0 || i >= (int)m_appToSlot.size())
            return;
        int slotIdx = m_appToSlot[i];
        if (slotIdx < 0)
            return;

        bool validSlot = slotIdx < (int)m_pool.size() &&
                         m_pool[slotIdx] &&
                         m_pool[slotIdx]->appIndex == i &&
                         m_pool[slotIdx]->texture.valid();
        if (validSlot) {
            if (i < (int)allIcons.size()) {
                allIcons[i]->setTexture(&m_pool[slotIdx]->texture);
                // A 2x2 override must not follow the title into a 1x1 cell.
                const auto& slot = *m_pool[slotIdx];
                const bool largeSquare = !slot.poster && allIcons[i]
                    && allIcons[i]->gridSpanColumns() == 2
                    && allIcons[i]->gridSpanRows() == 2;
                if (slot.largeSquare != largeSquare && i < (int)m_artStale.size())
                    m_artStale[(size_t)i] = 1;
            }
        } else {
            m_appToSlot[i] = -1;
            if (i < (int)allIcons.size())
                allIcons[i]->setTexture(nullptr);
        }
    };
    if (!wrapPages) {
        for (int i = cacheStartApp; i < cacheEndApp; ++i)
            reattachApp(i);
    } else {
        for (int page = 0; page < totalPages; ++page) {
            if (circularPageDist(page, currentPage, totalPages) > cacheRadius)
                continue;
            const int start = page * iconsPerPage;
            const int end = std::min(totalApps, start + iconsPerPage);
            for (int i = start; i < end; ++i)
                reattachApp(i);
        }
    }
    if (iconsPerPage > 1 && cacheRadius > 0 && totalPages > 2) {
        for (const int page : {0, totalPages - 1, m_retainedPage}) {
            if (page < 0 || page >= totalPages)
                continue;
            const int start = page * iconsPerPage;
            const int end = std::min(totalApps, start + iconsPerPage);
            for (int i = start; i < end; ++i)
                reattachApp(i);
        }
    }

    // 3. Consume completed background decodes without ever waiting for them.
    // GPU uploads remain on this thread and are budgeted per frame. Prefer the
    // single-row shelf (focus ±2) so flicking never waits on far-page work.
    int uploads = 0;
    const int uploadBudget = uploadsPerFrame();
    m_lastUploadsThisFrame = 0;
    const int shelfRadius = (iconsPerPage == 1 && m_carouselWarmFloor) ? 2 : -1;
    auto appOnShelf = [&](int appIndex) {
        if (shelfRadius < 0 || appIndex < 0)
            return false;
        return std::abs(appIndex - visibleStartApp) <= shelfRadius;
    };

    auto tryUploadPendingAt = [&](size_t pendingIndex) -> bool {
        if (pendingIndex >= m_pendingDecodes.size() || uploads >= uploadBudget)
            return false;
        auto& pending = m_pendingDecodes[pendingIndex];
        if (pending.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return false;

        // Text uses the same image-memory pool. Leave this completed decode
        // queued until enough room exists instead of triggering Font's
        // emergency cache eviction and making every label disappear.
        const bool hasReusableTexture = std::any_of(
            m_freeSlots.begin(), m_freeSlots.end(),
            [this](int slotIndex) {
                return slotIndex >= 0 && slotIndex < static_cast<int>(m_pool.size()) &&
                       m_pool[static_cast<std::size_t>(slotIndex)] &&
                       m_pool[static_cast<std::size_t>(slotIndex)]->texture.valid();
            });
        if (!hasReusableTexture &&
            gpu.imageMemoryAvailable() <= kGpuImageReserve +
                                              (kIconSize * 2) * (kIconSize * 3) * 4u) {
            return false;
        }

        try {
            pending.future.get();
        } catch (...) {
            pending.state->failed = true;
        }

        const uint64_t titleId = pending.titleId;
        auto titleIt = std::find(m_titleIds.begin(), m_titleIds.end(), titleId);
        const int appIndex = titleIt == m_titleIds.end()
            ? -1 : static_cast<int>(titleIt - m_titleIds.begin());
        const bool stillWanted = appInCacheWindow(appIndex);
        auto state = std::move(pending.state);
        m_pendingDecodes[pendingIndex] = std::move(m_pendingDecodes.back());
        m_pendingDecodes.pop_back();

        if (state->cancelled.load())
            return true;
        if (state->failed || state->decoded.empty()) {
            m_failedTitleIds.push_back(titleId);
            DebugLog::log("[streamer] decode failed title=0x%016lX",
                          static_cast<unsigned long>(titleId));
            return true;
        }
        const bool stale = isArtStale(appIndex);
        // Keep showing the previous art kind until a swap-in upload lands.
        if (!stillWanted || (m_appToSlot[(size_t)appIndex] >= 0 && !stale))
            return true;

        int poolIdx = m_appToSlot[(size_t)appIndex];
        if (poolIdx < 0 || poolIdx >= (int)m_pool.size() || !m_pool[(size_t)poolIdx]) {
            if (!m_freeSlots.empty()) {
                poolIdx = m_freeSlots.back();
                m_freeSlots.pop_back();
            } else {
                poolIdx = static_cast<int>(m_pool.size());
                m_pool.emplace_back(std::make_unique<TexSlot>());
            }
        }

        auto& slot = *m_pool[(size_t)poolIdx];
        auto& decoded = state->decoded;
        // In-place swap-in keeps the icon pointer on this texture so the morph
        // never blanks. Only detach foreign consumers of a recycled slot.
        if (slot.appIndex != appIndex) {
            for (const auto& icon : allIcons) {
                if (icon && icon->texture() == &slot.texture)
                    icon->setTexture(nullptr);
            }
        }
        if (uploadDecodedIcon(slot.texture, gpu, ren, decoded)) {
            slot.appIndex = appIndex;
            slot.poster = state->poster;
            slot.largeSquare = state->largeSquare;
            m_appToSlot[(size_t)appIndex] = poolIdx;
            if (appIndex < (int)m_artStale.size())
                m_artStale[(size_t)appIndex] = 0;
            if (appIndex < (int)allIcons.size())
                allIcons[(size_t)appIndex]->setTexture(&slot.texture);
        } else {
            slot.appIndex = -1;
            m_appToSlot[(size_t)appIndex] = -1;
            m_freeSlots.push_back(poolIdx);
            m_failedTitleIds.push_back(titleId);
            DebugLog::log("[streamer] upload failed title=0x%016lX app=%d",
                          static_cast<unsigned long>(titleId), appIndex);
        }
        ++uploads;
        return true;
    };

    // Pass 1: shelf (focus ±2). Pass 2: remainder of the cache window.
    for (int pass = 0; pass < 2 && uploads < uploadBudget; ++pass) {
        for (size_t pendingIndex = 0;
             pendingIndex < m_pendingDecodes.size() && uploads < uploadBudget;) {
            const uint64_t titleId = m_pendingDecodes[pendingIndex].titleId;
            auto titleIt = std::find(m_titleIds.begin(), m_titleIds.end(), titleId);
            const int appIndex = titleIt == m_titleIds.end()
                ? -1 : static_cast<int>(titleIt - m_titleIds.begin());
            const bool onShelf = appOnShelf(appIndex);
            if (pass == 0 && shelfRadius >= 0 && !onShelf) {
                ++pendingIndex;
                continue;
            }
            if (pass == 1 && shelfRadius >= 0 && onShelf) {
                // Already considered in pass 0 (or still not ready).
                ++pendingIndex;
                continue;
            }
            if (!tryUploadPendingAt(pendingIndex))
                ++pendingIndex;
            // On success the slot was swap-removed; do not advance pendingIndex.
        }
    }
    m_lastUploadsThisFrame = uploads;

    // 4. Fill the bounded decode queue for visible icons. In single-row mode,
    // include the nearest neighbours in cursor-distance order. Both the SD read and
    // image conversion happen on a worker; this call returns immediately.
    std::vector<int> loadOrder;
    if (iconsPerPage == 1) {
        loadOrder.push_back(visibleStartApp);
        for (int distance = 1; distance <= cacheRadius; ++distance) {
            if (wrapPages) {
                const int hi = (visibleStartApp + distance) % totalApps;
                const int lo = (visibleStartApp - distance % totalApps + totalApps) % totalApps;
                loadOrder.push_back(hi);
                if (lo != hi)
                    loadOrder.push_back(lo);
            } else {
                if (visibleStartApp + distance < cacheEndApp)
                    loadOrder.push_back(visibleStartApp + distance);
                if (visibleStartApp - distance >= cacheStartApp)
                    loadOrder.push_back(visibleStartApp - distance);
            }
        }
    } else if (wrapPages) {
        // Visible page first, then circular neighbours so wrap ends stay warm.
        for (int appIndex = visibleStartApp; appIndex < visibleEndApp; ++appIndex)
            loadOrder.push_back(appIndex);
        for (int distance = 1; distance <= cacheRadius; ++distance) {
            for (const int page : {
                     (currentPage + distance) % totalPages,
                     (currentPage - distance % totalPages + totalPages) % totalPages }) {
                if (circularPageDist(page, currentPage, totalPages) != distance)
                    continue;
                const int start = page * iconsPerPage;
                const int end = std::min(totalApps, start + iconsPerPage);
                for (int appIndex = start; appIndex < end; ++appIndex)
                    loadOrder.push_back(appIndex);
            }
        }
    } else {
        // Visible page first, then the ±1 neighbours already inside the cache
        // window. Without this, ZL/ZR landed on a cold page and 1×1 art blinked
        // in one icon per frame.
        for (int appIndex = visibleStartApp; appIndex < visibleEndApp; ++appIndex)
            loadOrder.push_back(appIndex);
        for (int distance = 1; distance <= cacheRadius; ++distance) {
            for (const int page : {currentPage + distance, currentPage - distance}) {
                if (page < 0 || page >= totalPages)
                    continue;
                const int start = page * iconsPerPage;
                const int end = std::min(totalApps, start + iconsPerPage);
                for (int appIndex = start; appIndex < end; ++appIndex)
                    loadOrder.push_back(appIndex);
            }
        }
        if (m_retainedPage >= 0 && m_retainedPage < totalPages
            && std::abs(m_retainedPage - currentPage) > cacheRadius) {
            const int start = m_retainedPage * iconsPerPage;
            const int end = std::min(totalApps, start + iconsPerPage);
            for (int appIndex = start; appIndex < end; ++appIndex)
                loadOrder.push_back(appIndex);
        }
    }
    if (iconsPerPage > 1 && cacheRadius > 0 && totalPages > 2) {
        for (const int page : {0, totalPages - 1}) {
            const int start = page * iconsPerPage;
            const int end = std::min(totalApps, start + iconsPerPage);
            for (int appIndex = start; appIndex < end; ++appIndex)
                loadOrder.push_back(appIndex);
        }
    }
    for (int appIndex : loadOrder) {
        if ((int)m_pendingDecodes.size() >= maxPendingDecodes())
            break;
        const bool stale = isArtStale(appIndex);
        if ((m_appToSlot[(size_t)appIndex] >= 0 && !stale) || !hasData(appIndex))
            continue;

        const uint64_t titleId = m_titleIds[(size_t)appIndex];
        const bool failed = std::find(m_failedTitleIds.begin(), m_failedTitleIds.end(), titleId)
            != m_failedTitleIds.end();
        const bool pending = std::any_of(
            m_pendingDecodes.begin(), m_pendingDecodes.end(),
            [titleId](const PendingDecode& decode) { return decode.titleId == titleId; });
        if (titleId == 0 || failed || pending)
            continue;

        // Stale art must re-read from the loader; cached bytes are the wrong kind.
        std::vector<uint8_t> compressed;
        if (!stale && appIndex < (int)m_compressed.size())
            compressed = std::move(m_compressed[(size_t)appIndex]);

        auto state = std::make_shared<DecodeState>();
        const bool hasLoader = static_cast<bool>(m_iconLoader);
        const bool preferPoster = wantsPoster(titleId);
        // 2x2 tiles honour the optional 2x2 override; every other span (and the
        // lock screen) keeps the shared 1x1 face.
        const bool largeSquare = !preferPoster && appIndex < (int)allIcons.size()
            && allIcons[(size_t)appIndex]
            && allIcons[(size_t)appIndex]->gridSpanColumns() == 2
            && allIcons[(size_t)appIndex]->gridSpanRows() == 2;
        const int spanCols = largeSquare ? 2 : 1;
        const int spanRows = largeSquare ? 2 : 1;
        state->poster = preferPoster;
        state->largeSquare = largeSquare;
        auto work = [state, titleId, hasLoader, preferPoster, largeSquare,
                     spanCols, spanRows,
                     compressed = std::move(compressed)]() mutable {
            if (state->cancelled.load())
                return;
            if (!preferPoster) {
                state->decoded = decodeSquareFace(titleId, spanCols, spanRows);
                if (!state->decoded.empty())
                    return;
            }
            if (largeSquare) {
                compressed = AppListLoader::loadIconData(titleId, false, 2, 2);
                if (!compressed.empty()) {
                    state->decoded = IconStreamer::decodeIconDataCached(
                        titleId, compressed, "icon2");
                    state->failed = state->decoded.empty();
                    return;
                }
            }
            if (preferPoster) {
                state->decoded = decodePosterFromCache(titleId);
                if (!state->decoded.empty())
                    return;
                // Wrong-kind square bytes must not win over a missing poster
                // fallback — reload via the loader (which may still prefer poster).
                compressed.clear();
            }
            // Use the kind chosen at schedule time; the loader may observe a
            // layout flip that has not been committed to the streamer yet.
            if (compressed.empty() && hasLoader)
                compressed = AppListLoader::loadIconData(titleId, preferPoster);
            if (state->cancelled.load())
                return;
            if (compressed.empty()) {
                state->failed = true;
                return;
            }
            state->decoded = IconStreamer::decodeIconDataCached(
                titleId, compressed, "icon");
            state->failed = state->decoded.empty();
        };

        PendingDecode decode;
        decode.titleId = titleId;
        decode.state = state;
        if (m_threadPool) {
            decode.future = m_threadPool->submit(std::move(work));
        } else {
            std::promise<void> completed;
            decode.future = completed.get_future();
            try {
                work();
                completed.set_value();
            } catch (...) {
                completed.set_exception(std::current_exception());
            }
        }
        m_pendingDecodes.push_back(std::move(decode));
        // Hot-path schedule logs hitch morph / soft-land frames — keep failures only.
    }
}

void IconStreamer::forceReload(int currentPage, int iconsPerPage,
                                nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                const std::vector<std::shared_ptr<GlossyIcon>>& allIcons)
{
    // Widgets keep non-owning pointers into m_pool. Detach every pointer before
    // destroying the pool; otherwise the next frame can submit a descriptor
    // backed by a freed MemBlock and put deko3d into a permanent page-fault
    // state. This is especially visible when an overridden icon is applied
    // while edit/move mode still owns a ghost of the focused application.
    for (const auto& icon : allIcons) {
        if (icon)
            icon->setTexture(nullptr);
    }

    // Throw away all loaded state so onPageChanged re-does everything.
    for (auto& slot : m_pool) slot->appIndex = -1;
    m_freeSlots.clear();
    for (int i = 0; i < (int)m_pool.size(); ++i) m_freeSlots.push_back(i);
    std::fill(m_appToSlot.begin(), m_appToSlot.end(), -1);

    // Clear the Texture objects themselves (GPU memory + descriptor slots)
    // because a forceReload typically follows a full GPU reset.
    m_pool.clear();
    m_freeSlots.clear();
    clearParkedTextures();
    cancelPending();
    m_pendingDecodes.clear();
    m_failedTitleIds.clear();
    // Drop cached JPEG/PNG bytes too — otherwise a Poster loaded for single-row
    // would keep showing after switching back to the square grid.
    for (auto& bytes : m_compressed)
        bytes.clear();
    m_artStale.assign(m_appToSlot.size(), 0);

    m_lastPage = -1;
    m_lastIconsPerPage = -1;
    onPageChanged(currentPage, iconsPerPage, gpu, ren, allIcons);
}

void IconStreamer::cancelShadowPrefetch() {
    for (auto& entry : m_shadowPrefetch) {
        if (entry.state)
            entry.state->cancelled.store(true);
    }
    m_shadowPrefetch.clear();
}

void IconStreamer::startShadowPrefetch(bool preferPoster,
                                       const std::vector<std::uint64_t>& titleIds,
                                       IconDataLoader loader) {
    cancelShadowPrefetch();
    m_shadowPreferPoster = preferPoster;
    if (!loader)
        return;

    PreferPosterQuery preferQuery = m_preferPosterQuery;
    std::unordered_map<std::uint64_t, bool> seen;
    m_shadowPrefetch.reserve(titleIds.size());
    for (const std::uint64_t titleId : titleIds) {
        if (titleId == 0 || seen[titleId])
            continue;
        seen[titleId] = true;

        ShadowPrefetchEntry entry;
        entry.titleId = titleId;
        entry.state = std::make_shared<DecodeState>();
        auto state = entry.state;
        const bool titlePreferPoster = preferPoster
            || (preferQuery && preferQuery(titleId));
        entry.poster = titlePreferPoster;
        auto work = [state, titleId, titlePreferPoster]() {
            const auto started = std::chrono::steady_clock::now();
            if (state->cancelled.load())
                return;
            const char* source = "jpeg";
            if (!titlePreferPoster) {
                state->decoded = decodeSquareFace(titleId, 1, 1);
                if (!state->decoded.empty()) {
                    DebugLog::log("[layout-prefetch] shadow decode title=%016lX "
                                  "source=square-crop %dx%d in %ldms",
                                  static_cast<unsigned long>(titleId),
                                  state->decoded.w, state->decoded.h,
                                  static_cast<long>(std::chrono::duration_cast<
                                      std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - started)
                                                        .count()));
                    return;
                }
            }
            if (titlePreferPoster) {
                state->decoded = decodePosterFromCache(titleId);
                if (!state->decoded.empty()) {
                    source = SteamGridDbManager::hasPosterPresentation(titleId)
                        ? "poster-crop" : "fit-cache";
                    DebugLog::log("[layout-prefetch] shadow decode title=%016lX "
                                  "source=%s %dx%d in %ldms",
                                  static_cast<unsigned long>(titleId), source,
                                  state->decoded.w, state->decoded.h,
                                  static_cast<long>(std::chrono::duration_cast<
                                      std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now() - started)
                                                        .count()));
                    return;
                }
            }
            auto compressed = AppListLoader::loadIconData(titleId, titlePreferPoster);
            if (state->cancelled.load())
                return;
            if (compressed.empty()) {
                state->failed = true;
                DebugLog::log("[layout-prefetch] shadow decode title=%016lX FAILED empty",
                              static_cast<unsigned long>(titleId));
                return;
            }
            state->decoded = IconStreamer::decodeIconDataCached(
                titleId, compressed, "icon");
            state->failed = state->decoded.empty();
            DebugLog::log("[layout-prefetch] shadow decode title=%016lX source=%s "
                          "%dx%d failed=%d in %ldms",
                          static_cast<unsigned long>(titleId), source,
                          state->decoded.w, state->decoded.h,
                          state->failed ? 1 : 0,
                          static_cast<long>(std::chrono::duration_cast<
                              std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - started).count()));
        };
        if (m_threadPool) {
            entry.future = m_threadPool->submit(std::move(work));
        } else {
            std::promise<void> completed;
            entry.future = completed.get_future();
            try {
                work();
                completed.set_value();
            } catch (...) {
                completed.set_exception(std::current_exception());
            }
        }
        m_shadowPrefetch.push_back(std::move(entry));
    }
}

void IconStreamer::pumpShadowPrefetch(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    for (auto& entry : m_shadowPrefetch) {
        if (entry.decodedReady || !entry.future.valid())
            continue;
        if (entry.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            continue;
        try {
            entry.future.get();
        } catch (...) {
            if (entry.state)
                entry.state->failed = true;
        }
        if (!entry.state || entry.state->cancelled.load()) {
            entry.failed = true;
            entry.decodedReady = true;
            entry.uploaded = true;
            continue;
        }
        entry.failed = entry.state->failed || entry.state->decoded.empty();
        if (!entry.failed)
            entry.decoded = std::move(entry.state->decoded);
        entry.decodedReady = true;
        if (entry.failed)
            entry.uploaded = true;
        entry.state.reset();
    }

    // Layout morph waits on shadowPrefetchReady() — never starve these uploads
    // for frame-pace / neighbor-upload amortization (that caused Change View lag).
    const int shadowBudget = kShadowUploadsPerPump;

    int uploads = 0;
    for (auto& entry : m_shadowPrefetch) {
        if (uploads >= shadowBudget)
            break;
        if (!entry.decodedReady || entry.failed || entry.uploaded)
            continue;
        if (entry.decoded.empty()) {
            entry.failed = true;
            entry.uploaded = true;
            continue;
        }
        auto tex = std::make_unique<nxui::Texture>();
        if (!uploadDecodedIcon(*tex, gpu, ren, entry.decoded)) {
            entry.failed = true;
            entry.uploaded = true;
            continue;
        }
        entry.decoded.rgba.clear();
        entry.decoded.rgba.shrink_to_fit();
        entry.decoded.blocks.clear();
        entry.decoded.blocks.shrink_to_fit();
        entry.texture = std::move(tex);
        entry.uploaded = true;
        DebugLog::log("[layout-prefetch] shadow upload title=%016lX ok",
                      static_cast<unsigned long>(entry.titleId));
        ++uploads;
    }
}

bool IconStreamer::shadowPrefetchReady() const {
    if (m_shadowPrefetch.empty())
        return true;
    for (const auto& entry : m_shadowPrefetch) {
        if (!entry.decodedReady || !entry.uploaded)
            return false;
    }
    return true;
}

void IconStreamer::installShadowPrefetch(
    const std::vector<std::shared_ptr<GlossyIcon>>& allIcons) {
    if (m_shadowPrefetch.empty())
        return;

    std::unordered_map<std::uint64_t, ShadowPrefetchEntry*> byTitle;
    byTitle.reserve(m_shadowPrefetch.size());
    for (auto& entry : m_shadowPrefetch) {
        if (entry.uploaded && !entry.failed && entry.texture && entry.texture->valid())
            byTitle.emplace(entry.titleId, &entry);
    }

    // Destination preference is now live; drop stale bytes so we never re-bind
    // the previous art kind for these titles.
    if (m_preferPosterArt != m_shadowPreferPoster) {
        cancelShadowPrefetch();
        return;
    }
    for (auto& bytes : m_compressed)
        bytes.clear();

    for (int appIndex = 0; appIndex < (int)allIcons.size(); ++appIndex) {
        if (!allIcons[(size_t)appIndex])
            continue;
        const uint64_t titleId = appIndex < (int)m_titleIds.size()
            ? m_titleIds[(size_t)appIndex] : 0;
        if (titleId == 0)
            continue;
        auto found = byTitle.find(titleId);
        if (found == byTitle.end() || !found->second->texture)
            continue;

        int poolIdx = appIndex < (int)m_appToSlot.size() ? m_appToSlot[(size_t)appIndex] : -1;
        if (poolIdx < 0 || poolIdx >= (int)m_pool.size() || !m_pool[(size_t)poolIdx]) {
            if (!m_freeSlots.empty()) {
                poolIdx = m_freeSlots.back();
                m_freeSlots.pop_back();
            } else {
                poolIdx = static_cast<int>(m_pool.size());
                m_pool.emplace_back(std::make_unique<TexSlot>());
            }
        }

        auto& slot = *m_pool[(size_t)poolIdx];
        if (slot.appIndex != appIndex) {
            for (const auto& icon : allIcons) {
                if (icon && icon->texture() == &slot.texture)
                    icon->setTexture(nullptr);
            }
        }
        // Steal the already-uploaded texture — no GPU stall on the morph frame.
        slot.texture = std::move(*found->second->texture);
        found->second->texture.reset();
        slot.appIndex = appIndex;
        slot.poster = found->second->poster;
        slot.largeSquare = false;
        if (appIndex < (int)m_appToSlot.size())
            m_appToSlot[(size_t)appIndex] = poolIdx;
        if (appIndex < (int)m_artStale.size()) {
            const auto& icon = allIcons[(size_t)appIndex];
            const bool needsLarge = !slot.poster && icon->gridSpanColumns() == 2
                && icon->gridSpanRows() == 2;
            m_artStale[(size_t)appIndex] = needsLarge ? 1 : 0;
        }
        allIcons[(size_t)appIndex]->setTexture(&slot.texture);
    }

    // Hand an unfinished shadow decode to the normal queue instead of
    // decoding and compressing the same face a second time.
    for (auto& entry : m_shadowPrefetch) {
        if (entry.failed || entry.uploaded || entry.poster != m_preferPosterArt)
            continue;
        const auto found = std::find(m_titleIds.begin(), m_titleIds.end(), entry.titleId);
        if (found == m_titleIds.end())
            continue;
        const int appIndex = static_cast<int>(found - m_titleIds.begin());
        if (appIndex >= (int)allIcons.size() || !allIcons[(size_t)appIndex])
            continue;
        const auto& icon = allIcons[(size_t)appIndex];
        if (!entry.poster && icon->gridSpanColumns() == 2 && icon->gridSpanRows() == 2)
            continue;
        if (appIndex < (int)m_appToSlot.size() && m_appToSlot[(size_t)appIndex] >= 0
            && !isArtStale(appIndex))
            continue;

        PendingDecode decode;
        decode.titleId = entry.titleId;
        if (entry.decodedReady) {
            if (entry.decoded.empty())
                continue;
            decode.state = std::make_shared<DecodeState>();
            decode.state->decoded = std::move(entry.decoded);
            std::promise<void> completed;
            decode.future = completed.get_future();
            completed.set_value();
        } else if (entry.state && entry.future.valid()) {
            decode.state = std::move(entry.state);
            decode.future = std::move(entry.future);
        } else {
            continue;
        }
        decode.state->poster = entry.poster;
        decode.state->largeSquare = false;
        m_pendingDecodes.erase(
            std::remove_if(m_pendingDecodes.begin(), m_pendingDecodes.end(),
                [&decode](const PendingDecode& pending) {
                    if (pending.titleId != decode.titleId)
                        return false;
                    if (pending.state)
                        pending.state->cancelled.store(true);
                    return true;
                }),
            m_pendingDecodes.end());
        m_pendingDecodes.push_back(std::move(decode));
    }

    cancelShadowPrefetch();
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
}

void IconStreamer::invalidateTitleArt(uint64_t titleId) {
    if (titleId == 0)
        return;
    if (auto parked = m_parkedSlots.find(titleId); parked != m_parkedSlots.end()) {
        parked->second.stale = true;
        parked->second.compressed.clear();
    }
    const auto found = std::find(m_titleIds.begin(), m_titleIds.end(), titleId);
    if (found == m_titleIds.end())
        return;
    const int appIndex = static_cast<int>(found - m_titleIds.begin());
    for (auto& pending : m_pendingDecodes) {
        if (pending.titleId == titleId && pending.state)
            pending.state->cancelled.store(true);
    }
    if (appIndex < static_cast<int>(m_compressed.size()))
        m_compressed[static_cast<std::size_t>(appIndex)].clear();
    if (appIndex < static_cast<int>(m_artStale.size()))
        m_artStale[static_cast<std::size_t>(appIndex)] = 1;
    m_failedTitleIds.erase(
        std::remove(m_failedTitleIds.begin(), m_failedTitleIds.end(), titleId),
        m_failedTitleIds.end());
    m_lastPage = -1;
    m_lastIconsPerPage = -1;
}

void IconStreamer::reloadTitle(
    uint64_t titleId, int currentPage, int iconsPerPage,
    nxui::GpuDevice& gpu, nxui::Renderer& ren,
    const std::vector<std::shared_ptr<GlossyIcon>>& allIcons) {
    if (auto parked = m_parkedSlots.find(titleId); parked != m_parkedSlots.end()) {
        parked->second.stale = true;
        parked->second.compressed.clear();
    }
    const auto found = std::find(m_titleIds.begin(), m_titleIds.end(), titleId);
    if (found == m_titleIds.end()) return;
    const int appIndex = static_cast<int>(found - m_titleIds.begin());

    for (auto& pending : m_pendingDecodes) {
        if (pending.titleId == titleId && pending.state)
            pending.state->cancelled.store(true);
    }
    m_failedTitleIds.erase(
        std::remove(m_failedTitleIds.begin(), m_failedTitleIds.end(), titleId),
        m_failedTitleIds.end());
    if (appIndex < static_cast<int>(m_compressed.size()))
        m_compressed[(size_t)appIndex].clear();
    if (appIndex < static_cast<int>(m_artStale.size()))
        m_artStale[(size_t)appIndex] = 1;

    const int slotIndex = appIndex < static_cast<int>(m_appToSlot.size())
        ? m_appToSlot[(size_t)appIndex] : -1;
    if (appIndex < static_cast<int>(allIcons.size()) && allIcons[(size_t)appIndex])
        allIcons[(size_t)appIndex]->setTexture(nullptr);
    if (slotIndex >= 0 && slotIndex < static_cast<int>(m_pool.size()) && m_pool[(size_t)slotIndex]) {
        m_pool[(size_t)slotIndex]->appIndex = -1;
        m_appToSlot[(size_t)appIndex] = -1;
        if (std::find(m_freeSlots.begin(), m_freeSlots.end(), slotIndex) == m_freeSlots.end())
            m_freeSlots.push_back(slotIndex);
    }

    m_lastPage = -1;
    m_lastIconsPerPage = -1;
    onPageChanged(currentPage, iconsPerPage, gpu, ren, allIcons);
}
