#pragma once

#include <chrono>
#include <nxui/core/Texture.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <vector>
#include <memory>
#include <cstdint>
#include <functional>
#include <future>
#include <atomic>
#include <unordered_map>

class GlossyIcon;

// Streams icon textures on demand based on the currently visible page.
// Loaded textures are kept for a small window around the current page, so
// nearby navigation is instant without letting GPU memory grow unbounded.
class IconStreamer {
public:
    using IconDataLoader = std::function<std::vector<uint8_t>(uint64_t titleId)>;

    struct DecodedIcon {
        std::vector<uint8_t> rgba;
        std::vector<uint8_t> blocks;
        int w = 0, h = 0;
        int gpuW = 0, gpuH = 0;
        nxui::Texture::BlockFormat blockFormat = nxui::Texture::BlockFormat::Bc1;
        bool compressed = false;
        bool empty() const { return rgba.empty() && blocks.empty(); }
    };

    // CPU-only helper. Safe on a ThreadPool worker; upload stays on the UI thread.
    static DecodedIcon decodeIconData(const std::vector<uint8_t>& data);
    // Catalog JPEG/PNG face: prefer a BC7 sidecar, else decode + compress + persist.
    static DecodedIcon decodeIconDataCached(std::uint64_t titleId,
                                            const std::vector<uint8_t>& data,
                                            const char* kind);
    // BC7-compress a decoded HOME face. Keeps RGBA for any later fallback.
    static void compressDecodedIcon(DecodedIcon& icon, std::uint64_t titleId,
                                    const char* kind);
    static bool uploadDecodedIcon(nxui::Texture& texture, nxui::GpuDevice& gpu,
                                  nxui::Renderer& ren, const DecodedIcon& decoded);

    // Prepare icon metadata for all apps after the app list has been fetched.
    void init(int appCount);
    void setIconDataLoader(IconDataLoader loader);
    /// Per-title poster preference (e.g. 2x3 grid tiles) layered on top of the
    /// global single-row poster flag. Queried during decode scheduling.
    using PreferPosterQuery = std::function<bool(std::uint64_t)>;
    void setPreferPosterQuery(PreferPosterQuery query) {
        m_preferPosterQuery = std::move(query);
    }
    // Prefer tall Poster files vs square icons. When the preference flips,
    // compressed bytes are dropped and loaded GPU textures are marked stale so
    // the next onPageChanged() can swap art in place without blanking tiles.
    // Returns true when the preference actually changed.
    bool setPreferPosterArt(bool preferPoster);
    bool preferPosterArt() const { return m_preferPosterArt; }
    void setThreadPool(nxui::ThreadPool* pool) { m_threadPool = pool; }
    void setTitleId(int appIndex, uint64_t titleId);
    void setIconData(int appIndex, std::vector<uint8_t> compressed);
    void resize(int appCount);
    void setPinnedIndex(int appIndex);
    void clearPinnedIndex();

    // Call when the visible page changes (or on first display).
    // Decodes + uploads textures for the new visible range and evicts
    // textures that are no longer needed.  Updates GlossyIcon texture
    // pointers directly.
    void onPageChanged(int currentPage, int iconsPerPage,
                       nxui::GpuDevice& gpu, nxui::Renderer& ren,
                       const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);

    // Force-reload textures for the current page (e.g. after a theme change
    // that resets the GPU pool).
    void forceReload(int currentPage, int iconsPerPage,
                     nxui::GpuDevice& gpu, nxui::Renderer& ren,
                     const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);

    // Reload one title in place (for an icon override) without destroying the
    // complete GPU pool or stalling on unrelated textures.
    void reloadTitle(uint64_t titleId, int currentPage, int iconsPerPage,
                     nxui::GpuDevice& gpu, nxui::Renderer& ren,
                     const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);

    /// Drop cached compressed bytes for one title so the next page stream
    /// re-reads via the icon data loader (e.g. 2x3 grid tiles switching to poster).
    void invalidateTitleArt(uint64_t titleId);

    // Temporarily allow more decodes and uploads per frame, e.g. right after a
    // fast HOME return so the visible page fills in at once instead of one icon
    // per frame. Reverts to the normal limits by itself.
    void startBurst(float seconds);

    // After splash handoff: keep single-row neighbor warming tight, then widen
    // gradually so radius does not jump 2→4 in one frame. Reverts by itself.
    void startSoftLanding(float tightSeconds, int tightRadius = 2,
                          float widenSeconds = 0.f, int widenRadius = 3);
    bool softLandingActive() const { return inSoftLanding(); }

    // GPU uploads performed during the last onPageChanged / pumpShadowPrefetch.
    int lastUploadsThisFrame() const { return m_lastUploadsThisFrame; }

    // Cap neighbor page radius while Frame Tap viewer light path is active.
    // Pass <0 to clear the cap (restore normal kPageCacheRadius behavior).
    void setPageCacheRadiusCap(int radius);
    int pageCacheRadiusCap() const { return m_pageCacheRadiusCap; }

    // When infinite scroll wraps last↔first, treat the page window as circular
    // so the outgoing page is not evicted mid-slide (and the opposite end stays
    // warm for the next wrap).
    void setPageWrap(bool wrap) { m_pageWrap = wrap; }
    bool pageWrap() const { return m_pageWrap; }

    // Keep one extra grid page resident while it is still sliding off-screen.
    // A ZL/ZR jump lands more than one page away, so the ±1 window would
    // otherwise blank those 1×1 tiles mid-slide. Pass -1 when the slide ends.
    void setRetainedPage(int page) { m_retainedPage = page; }

    // Single-row carousel: keep the visible ~5-up shelf (±2) warm even when
    // soft-landing / light-path caps would otherwise shrink radius.
    void setCarouselWarmFloor(bool enabled) { m_carouselWarmFloor = enabled; }

    // Destroy GPU textures on free pool slots. onPageChanged normally keeps
    // them for reuse; Frame Tap needs the bytes returned to process free.
    void releaseUnusedGpuMemory();
    // Retire at most maxCount free-slot MemBlocks (1/frame idle drip).
    int releaseUnusedGpuMemoryDrip(int maxCount = 1);

    // Hard reclaim: destroy every pool texture except keepAppIndex (−1 = none).
    // Launch/resume path — soft eviction left ~25 MiB bound (soak 2026-10-27).
    void releaseAllGpuExcept(int keepAppIndex);

    // Off-screen art prefetch for layout transitions: decode destination art
    // (poster or icon) by titleId without touching textures already shown on
    // tiles. pumpShadowPrefetch() uploads a few GPU textures per frame so the
    // loader animation keeps running; installShadowPrefetch() only attaches.
    void cancelShadowPrefetch();
    void startShadowPrefetch(bool preferPoster,
                             const std::vector<std::uint64_t>& titleIds,
                             IconDataLoader loader);
    void pumpShadowPrefetch(nxui::GpuDevice& gpu, nxui::Renderer& ren);
    bool shadowPrefetchReady() const;
    void installShadowPrefetch(
        const std::vector<std::shared_ptr<GlossyIcon>>& allIcons);

    // Release everything (textures + compressed data).
    void clear();
    void cancelPending();
    // Drop in-flight decodes except one title (keep focused art during morph).
    void cancelPendingExcept(std::uint64_t keepTitleId);

    // Keep internal compressed data and loaded-slot mappings aligned when
    // app entries are swapped in the grid model.
    bool swapIndices(int a, int b);

    // Update indices after a catalogue refresh while retaining textures for
    // titles that still exist. This avoids tearing down the complete GPU icon
    // cache just because one application was installed or removed.
    void reconcileTitleIds(const std::vector<uint64_t>& titleIds);

    // Folder open rebuilds the streamer onto folder titles and used to drop
    // every HOME GPU face. Park those slots so close can restore them without
    // a blank page while icons re-upload.
    void parkBoundTextures();
    void clearParkedTextures();
    bool hasParkedTextures() const { return !m_parkedSlots.empty(); }
    void reconcileCatalog(IconStreamer&& catalog);

    int  iconCount()         const { return (int)m_appToSlot.size(); }
    bool hasData(int index)  const;
    bool needsVisibleLoads(int currentPage, int iconsPerPage) const;

    // Soak inventory: bound slots vs free-with-MemBlock vs empty free.
    struct PoolInventory {
        int slots = 0;
        int bound = 0;
        int freeWithTex = 0;
        int freeEmpty = 0;
        std::size_t compressedBytes = 0;
        int pendingDecodes = 0;
    };
    PoolInventory poolInventory() const;

private:
    struct DecodeState {
        DecodedIcon decoded;
        bool failed = false;
        bool poster = false;
        bool largeSquare = false;
        std::atomic<bool> cancelled{false};
    };

    struct PendingDecode {
        uint64_t titleId = 0;
        std::shared_ptr<DecodeState> state;
        std::future<void> future;
    };

    // Transient compressed JPEG/PNG bytes, normally only used for prefetched
    // data. App icons are otherwise fetched on demand and released after upload.
    std::vector<std::vector<uint8_t>> m_compressed;
    std::vector<uint64_t> m_titleIds;
    // Per-app: GPU slot still shows the previous art kind and needs a swap-in.
    std::vector<uint8_t> m_artStale;
    bool m_preferPosterArt = false;
    PreferPosterQuery m_preferPosterQuery;
    IconDataLoader m_iconLoader;
    nxui::ThreadPool* m_threadPool = nullptr;
    std::vector<PendingDecode> m_pendingDecodes;
    std::vector<uint64_t> m_failedTitleIds;

    struct ShadowPrefetchEntry {
        std::uint64_t titleId = 0;
        bool poster = false;
        DecodedIcon decoded;
        std::unique_ptr<nxui::Texture> texture;
        bool failed = false;
        bool decodedReady = false;
        bool uploaded = false;
        std::shared_ptr<DecodeState> state;
        std::future<void> future;
    };
    std::vector<ShadowPrefetchEntry> m_shadowPrefetch;
    bool m_shadowPreferPoster = false;
    static constexpr int kShadowUploadsPerPump = 1;

    void softInvalidateArt();
    bool isArtStale(int appIndex) const;
    bool wantsPoster(uint64_t titleId) const;

    // Pool of reusable GPU textures.
    struct TexSlot {
        nxui::Texture texture;
        int appIndex = -1;   // which app currently occupies this slot (-1 = free)
        // Art kind actually held by texture, so a model rebuild cannot keep a
        // single-row poster inside a square grid cell.
        bool poster = false;
        bool largeSquare = false;
    };
    std::vector<std::unique_ptr<TexSlot>> m_pool;
    struct ParkedSlot {
        std::unique_ptr<TexSlot> slot;
        std::vector<std::uint8_t> compressed;
        bool stale = false;
    };
    std::unordered_map<std::uint64_t, ParkedSlot> m_parkedSlots;
    bool m_parkedPreferPoster = false;

    // Maps app index → pool slot index (-1 = not loaded).
    std::vector<int> m_appToSlot;

    // Indices of free pool slots.
    std::vector<int> m_freeSlots;

    int m_lastPage = -1;
    int m_lastIconsPerPage = -1;
    int m_pinnedIndex = -1;

    static constexpr int kPageCacheRadius = 4;
    static constexpr int kGridPageCacheRadius = 1;
    // Base decode cap per side; portraits may use up to 2× / 3× (see decodeIconData).
    static constexpr int kIconSize        = 160;
    static constexpr int kUploadsPerFrame = 1;
    static constexpr int kMaxPendingDecodes = 4;
    static constexpr int kBurstUploadsPerFrame = 4;
    static constexpr int kBurstMaxPendingDecodes = 8;
    // Soft-land keeps a calm GPU cadence even if a burst window is open.
    static constexpr int kSoftLandingUploadsPerFrame = 2;
    static constexpr int kSoftLandingMaxPendingDecodes = 4;
    std::chrono::steady_clock::time_point m_burstUntil{};
    bool inBurst() const { return std::chrono::steady_clock::now() < m_burstUntil; }
    int steadyPageCacheRadius() const { return kPageCacheRadius; }
    int uploadsPerFrame() const;
    int maxPendingDecodes() const;
    bool m_carouselWarmFloor = false;
    mutable int m_lastUploadsThisFrame = 0;
    std::chrono::steady_clock::time_point m_softLandingUntil{};
    std::chrono::steady_clock::time_point m_softLandingWidenUntil{};
    int m_softLandingRadius = kPageCacheRadius;
    int m_softLandingWidenRadius = kPageCacheRadius;
    bool inSoftLanding() const {
        const auto now = std::chrono::steady_clock::now();
        return now < m_softLandingUntil || now < m_softLandingWidenUntil;
    }
    int pageCacheRadius() const {
        const auto now = std::chrono::steady_clock::now();
        const int steady = steadyPageCacheRadius();
        auto clampRadius = [this, steady](int radius) {
            if (radius <= 0)
                return 0;
            int capped = radius < steady ? radius : steady;
            // Shelf-protected: never drop below the visible ~5-up (±2).
            if (m_carouselWarmFloor)
                capped = std::max(capped, 2);
            if (m_pageCacheRadiusCap >= 0 && capped > m_pageCacheRadiusCap)
                capped = m_pageCacheRadiusCap;
            return capped;
        };
        if (now < m_softLandingUntil)
            return clampRadius(m_softLandingRadius);
        if (now < m_softLandingWidenUntil)
            return clampRadius(m_softLandingWidenRadius);
        return clampRadius(steady);
    }
    int m_pageCacheRadiusCap = -1;
    bool m_pageWrap = false;
    int m_retainedPage = -1;
    static constexpr std::uint64_t kGpuImageReserve = 4u * 1024u * 1024u;
};
