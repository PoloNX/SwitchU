#pragma once

#include "core/AppLayoutMode.hpp"
#include "steamgriddb/BlockCompress.hpp"

#include <nxui/core/Animation.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/widgets/Widget.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <vector>

class SteamGridDbBackdrop final : public nxui::Widget {
public:
    SteamGridDbBackdrop(nxui::GpuDevice& gpu, nxui::Renderer& renderer,
                        nxui::ThreadPool* threadPool);

    void setEnabled(bool enabled);
    // Fullscreen hero GPU canvas. 0×0 skips hero decode (Off). Otherwise
    // Low 320×180, Medium 640×360, High 1280×720. Changing size drops GPU
    // textures so MemBlocks are not reused at the wrong dimensions.
    void setHeroCanvas(int width, int height);
    // Decode-time blur on the hero canvas only. 0 = off, 1–10 = stepped frost.
    void setHeroBlur(int amount);
    // Drops every artwork cache (uploaded sets, decoded images and the list of
    // titles known to have none) so the next showTitle() re-reads the card.
    // Needed whenever SteamGridDB settings change what is available.
    void invalidateArtworkCaches();
    // Destroy hero/logo MemBlocks (FT NeedHeadroom). invalidateArtworkCaches
    // alone keeps GPU textures alive for crossfade reuse.
    void releaseGpuArtwork();
    void setLayoutMode(AppLayoutMode mode) { m_layoutMode = mode; }
    // Flip-Grip / Rot90/270: decode heroes onto a tall canvas.
    void setPortraitBackdrop(bool portrait);
    bool portraitBackdrop() const { return m_portraitBackdrop; }
    // True when a hero texture is on-screen at meaningful opacity.
    bool hasDisplayedHero() const;
    // Average relative luminance of the current hero [0..1], or <0 if none.
    float displayedHeroLuminance() const;
    // Screen-space band the logo is centred in (single-row mode only).
    void setLogoArea(const nxui::Rect& area) { m_logoArea = area; }
    void setShowLogo(bool show) { m_showLogo = show; }
    void setPreloadTitles(std::vector<std::uint64_t> titleIds);
    // Pace neighbour hero/logo warm so return soft-land does not dump a burst
    // of 3.6MB SD reads the moment defer expires. 0 = as soon as free.
    void setPreloadMinInterval(float seconds);
    void setPreloadPaused(bool paused);
    bool isArtworkBusy() const;
    // Hero + logo from the same title (normal title focus).
    void showTitle(std::uint64_t titleId, bool forceReload = false);
    // Folder override/fallback: hero from one id, logo from another (0 = none).
    void showArtwork(std::uint64_t heroTitleId, std::uint64_t logoTitleId,
                     bool forceReload = false);

protected:
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& renderer) override;

private:
    struct ArtworkSet {
        nxui::Texture hero;
        nxui::Texture logo;
        std::uint64_t titleId = 0; // hero source id (cache / presentation key)
        std::uint64_t logoTitleId = 0;
        bool portrait = false; // which Customize Hero slot this texture was baked for
        bool hasHero = false;
        bool hasLogo = false;
        float heroLuminance = -1.f;
    };

    struct DecodedImage {
        std::vector<std::uint8_t> rgba;
        int width = 0;
        int height = 0;
    };

    struct DecodedArtwork {
        DecodedImage hero;
        DecodedImage logo;
        steamgriddb::artwork::CompressedImage heroCompressed;
        steamgriddb::artwork::CompressedImage logoCompressed;
        std::uint64_t titleId = 0; // hero source id
        std::uint64_t logoTitleId = 0;
        std::uint64_t generation = 0;
        long decodeMilliseconds = 0;
        float heroLuminance = -1.f;
        bool portrait = false;
        bool logoOnly = false; // keep on-screen hero; replace logo only
    };

    struct DecodeState {
        DecodedArtwork artwork;
        std::atomic<bool> cancelled{false};
    };

    struct PendingDecode {
        std::shared_ptr<DecodeState> state;
        std::future<void> future;
    };

    static DecodedImage decodeImage(const std::string& path, int outputWidth,
                                    int outputHeight, bool fill,
                                    float focusX = 0.5f, float focusY = 0.5f,
                                    float zoom = 1.f);
    static void blurHero(DecodedImage& image, int amount);
    static float sampleLuminance(const DecodedImage& image);
    static nxui::Rect fillRect(const nxui::Texture& texture, const nxui::Rect& area,
                               float focusX = 0.5f, float focusY = 0.5f);
    static nxui::Rect containRect(const nxui::Texture& texture, const nxui::Rect& area);
    bool useFullHeroOpacity() const;
    void drawSet(nxui::Renderer& renderer, const ArtworkSet& set, float alpha) const;
    void startPendingDecode(std::uint64_t heroTitleId, std::uint64_t logoTitleId,
                            bool portrait, bool logoOnly = false);
    void beginCrossfade(int nextSet, std::uint64_t titleId);
    bool hasGpuArtwork(std::uint64_t titleId) const;
    bool hasGpuArtwork(std::uint64_t titleId, bool portrait) const;
    bool hasDecodedArtwork(std::uint64_t titleId, bool portrait) const;
    // Try to apply the new orientation from warm GPU/CPU caches. Returns true
    // when the visible hero already matches (or is uploading) so the caller
    // does not need a forced showTitle reload.
    bool tryApplyOrientationCaches(std::uint64_t titleId);

    nxui::GpuDevice& m_gpu;
    nxui::Renderer& m_renderer;
    nxui::ThreadPool* m_threadPool = nullptr;
    std::array<ArtworkSet, 2> m_sets;
    int m_current = 0;
    bool m_enabled = true;
    std::uint64_t m_requestedTitleId = 0; // hero source
    std::uint64_t m_requestedLogoTitleId = 0;
    std::uint64_t m_requestGeneration = 0;
    std::uint64_t m_appliedGeneration = 0;
    float m_decodeDebounce = 0.f;
    std::optional<PendingDecode> m_pendingDecode;
    std::optional<DecodedArtwork> m_readyArtwork;
    std::vector<std::uint64_t> m_preloadTitleIds;
    std::vector<std::uint64_t> m_missingArtworkTitleIds;
    std::vector<DecodedArtwork> m_decodedCache;
    int m_uploadStage = 0;
    bool m_waitForGpuBeforeUpload = false;
    // Cruise neighbour warm (~0.9 MiB hero reads). 0 = as soon as free (too
    // aggressive on SD while browsing single-row with heroes).
    float m_preloadMinInterval = 0.35f;
    float m_preloadGapSec = 0.f;
    // The opposite-orientation warm check reads two metadata.json files from
    // SD. Its answer only changes with a new request, so remember it per
    // generation + orientation instead of re-asking every idle frame.
    std::uint64_t m_oppositeWarmCheckedGen = ~std::uint64_t{0};
    bool m_oppositeWarmCheckedPortrait = false;
    bool m_preloadPaused = false;
    AppLayoutMode m_layoutMode = AppLayoutMode::Grid;
    bool m_portraitBackdrop = false;
    // Band the logo is centred in while single-row mode is active. The app
    // raises it above the folder title bubble when a folder is open.
    nxui::Rect m_logoArea{370.f, 149.f, 540.f, 150.f};
    bool m_showLogo = true;
    bool m_showPreviousDuringCrossfade = false;
    // After Flip-Grip / canvas aspect change: keep the last hero on screen
    // until the new-size decode uploads (avoids a theme-background hole).
    bool m_holdDisplayedHero = false;
    int m_heroW = 640;
    int m_heroH = 360;
    int m_heroBlur = 0;
    nxui::AnimatedFloat m_fade{1.f};
    nxui::AnimatedFloat m_artworkOpacity{1.f};
    // Room for opposite-orientation warm of the focused title + a neighbour.
    static constexpr std::size_t kDecodedCacheLimit = 3;
    static constexpr std::size_t kMissingCacheLimit = 64;
};
