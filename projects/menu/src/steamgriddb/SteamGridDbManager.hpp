#pragma once

#include "core/GridModel.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class SteamGridDbManager {
public:
    using ProgressCallback = std::function<void(const std::string&, float)>;
    enum class ArtworkKind { None, Hero, Logo, Icon, Poster, GridWide, GridSquare, Rail };

    struct Candidate {
        long long id = 0;
        std::string url;
        std::string thumbnailUrl;
        int width = 0;
        int height = 0;
    };

    struct GameMatch {
        long long id = 0;
        std::string name;
        float score = 0.f;
    };

    struct BrowseResult {
        bool success = false;
        std::uint64_t titleId = 0;
        std::string title;
        std::string query;
        ArtworkKind kind = ArtworkKind::None;
        long long gameId = 0;
        std::string gameName;
        float matchScore = 0.f;
        std::string error;
        // When non-empty and candidates empty, the picker should let the user
        // choose a SteamGridDB game before loading artwork.
        std::vector<GameMatch> gameMatches;
        std::vector<Candidate> candidates;
    };

    struct ApplyResult {
        bool success = false;
        bool cancelled = false;
        std::uint64_t titleId = 0;
        ArtworkKind kind = ArtworkKind::None;
        std::string message;
    };

    struct Status {
        bool running = false;
        bool finished = false;
        int completed = 0;
        int total = 0;
        int matched = 0;
        int failed = 0;
        std::string currentTitle;
        std::string message;
        std::uint64_t lastCompletedTitleId = 0;
        ArtworkKind selectedKind = ArtworkKind::None;
        int selectedIndex = -1;
        int selectionCount = 0;
        float progress01 = 0.f;
        std::uint64_t revision = 0;
    };

    struct ScrapeKinds {
        bool heroes = true;
        bool logos = true;
        bool posters = true;
        bool gridWide = true;
    };

    /// Per-title hero crop for one orientation (HOME landscape vs Flip-Grip).
    struct HeroPresentation {
        bool fill = true; // true = cover, false = contain / letterbox
        float focusX = 0.5f;
        float focusY = 0.5f;
        /// Zoom remembered per crop mode (1 = normal, up to ~2.5).
        float zoomFill = 1.f;
        float zoomFit = 1.f;

        float activeZoom() const { return fill ? zoomFill : zoomFit; }
        void setActiveZoom(float z) {
            if (z < 1.f) z = 1.f;
            if (z > 2.5f) z = 2.5f;
            if (fill) zoomFill = z;
            else zoomFit = z;
        }
    };

    SteamGridDbManager() = default;
    ~SteamGridDbManager();

    bool start(const std::string& apiKey, const std::vector<AppEntry>& apps,
               ScrapeKinds kinds);
    bool startSelectNext(const std::string& apiKey, std::uint64_t titleId,
                         const std::string& title, ArtworkKind kind, int direction);
    void wait();
    void cancelAndWait();
    /// Non-blocking: scrape loop stops between titles. Prefer this from UI.
    void requestCancel();
    Status status() const;
    bool running() const { return m_running.load(); }

    static BrowseResult browse(const std::string& apiKey, std::uint64_t titleId,
                               const std::string& title, const std::string& query,
                               ArtworkKind kind);
    /// Load artwork candidates for an already-chosen SteamGridDB game id.
    static BrowseResult browseGame(const std::string& apiKey, std::uint64_t titleId,
                                   const std::string& title, const std::string& query,
                                   ArtworkKind kind, long long gameId,
                                   const std::string& gameName);
    /// Optional abort poll (e.g. progress-dialog Cancel) stops the download
    /// between curl progress ticks; prepare/decode also checks between steps.
    using AbortCheck = std::function<bool()>;
    static ApplyResult applyCandidate(const BrowseResult& browse,
                                      const Candidate& candidate,
                                      const ProgressCallback& onProgress = {},
                                      const AbortCheck& shouldAbort = {},
                                      int slotCols = 0, int slotRows = 0);
    /// Clear cached art. Pass ArtworkKind::None to clear all kinds.
    static bool clearArtwork(std::uint64_t titleId, ArtworkKind kind);
    /// Delete *.rgba-cache / *.bc7-cache under kCacheRoot (art files kept).
    static int clearDecodeCaches();
    /// Delete title folders whose id is not in keepTitleIds.
    static int clearUnusedArtwork(const std::vector<std::uint64_t>& keepTitleIds);
    /// Delete every title folder under kCacheRoot.
    static int clearAllArtwork();
    static bool hasIcon(std::uint64_t titleId);
    static bool hasPoster(std::uint64_t titleId);
    // Fill poster/icon/hero/logo presence for these titles (call off the UI thread).
    static void warmPosterPresence(const std::vector<std::uint64_t>& titleIds);
    static bool hasGridWide(std::uint64_t titleId);
    static bool hasGridSquare(std::uint64_t titleId);
    static bool hasRail(std::uint64_t titleId);
    /// Drop cached file-presence bits after external copies (empty-slot defaults).
    static void invalidateArtPresence();
    /// Rail face file: rail.img, else the 1x1 chain (gridsquare, icon). Empty if only the installed icon remains.
    static std::string railFacePath(std::uint64_t titleId);
    static HeroPresentation railPresentation(std::uint64_t titleId);
    static bool hasRailPresentation(std::uint64_t titleId);
    static void saveRailPresentation(std::uint64_t titleId,
                                     const HeroPresentation& presentation);
    static void clearRailPresentation(std::uint64_t titleId);

    /// Per-title SteamGridDB search string shared across artwork kinds.
    static std::string savedSearchQuery(std::uint64_t titleId);
    static void saveSearchQuery(std::uint64_t titleId, const std::string& query);

    /// Hero crop/pan for landscape (false) or portrait Flip-Grip (true).
    static HeroPresentation heroPresentation(std::uint64_t titleId, bool portrait);
    static void saveHeroPresentation(std::uint64_t titleId, bool portrait,
                                     const HeroPresentation& presentation);
    static bool hasHeroPresentation(std::uint64_t titleId);
    static void clearHeroPresentation(std::uint64_t titleId);
    /// Drop hero *.rgba-cache sidecars for this title (source hero.img kept).
    static int clearHeroDecodeCaches(std::uint64_t titleId);
    /// Drop every *.rgba-cache sidecar for one source file under the title dir.
    static int clearFileDecodeCaches(std::uint64_t titleId, const char* fileName);

    /// Single-row Poster crop (separate from tall-tile 2x3 slot presentation).
    static HeroPresentation posterPresentation(std::uint64_t titleId);
    static void savePosterPresentation(std::uint64_t titleId,
                                       const HeroPresentation& presentation);
    static bool hasPosterPresentation(std::uint64_t titleId);
    static void clearPosterPresentation(std::uint64_t titleId);

    /// Last art picker tab for this title: "sgdb" (default) or "local".
    static std::string lastArtSource(std::uint64_t titleId);
    static void saveLastArtSource(std::uint64_t titleId, const std::string& source);

    /// Per tile-size crop (metadata sizeSlots["CxR"].presentation). Separate from
    /// the backdrop heroPresentation above.
    static HeroPresentation slotPresentation(std::uint64_t titleId, int cols, int rows);
    static bool hasSlotPresentation(std::uint64_t titleId, int cols, int rows);
    static void saveSlotPresentation(std::uint64_t titleId, int cols, int rows,
                                     const HeroPresentation& presentation);
    static void clearSlotPresentation(std::uint64_t titleId, int cols, int rows);
    /// Override image for one tile size; empty when none is set or the file is missing.
    /// Deterministic slot_CxR.img path (may not exist).
    static std::string slotOverrideFilePath(std::uint64_t titleId, int cols, int rows);
    static std::string slotOverridePath(std::uint64_t titleId, int cols, int rows);
    static bool hasSlotOverride(std::uint64_t titleId, int cols, int rows);
    /// Removes the override file and its presentation for one tile size.
    static bool clearSlotOverride(std::uint64_t titleId, int cols, int rows);
    struct SlotInfo {
        std::string overridePath; // empty when no override file
        bool hasPresentation = false;
        HeroPresentation presentation;
    };
    /// Override path + crop for one tile size from a single metadata read.
    static SlotInfo slotInfo(std::uint64_t titleId, int cols, int rows);
    /// Override → family parent → family fallback (wide: hero). Empty when no art.
    static std::string slotSourcePath(std::uint64_t titleId, int cols, int rows);
    /// Clears the parent file and every sizeSlots child of its family.
    static bool clearParentArtwork(std::uint64_t titleId, ArtworkKind kind);

    /// Copy a validated local file into the parent kind, or into the slot override
    /// when cols/rows are > 0. WebP is stored as PNG.
    static ApplyResult applyLocalFile(std::uint64_t titleId, const std::string& localPath,
                                      ArtworkKind destKind, int cols = 0, int rows = 0,
                                      const ProgressCallback& onProgress = {},
                                      const AbortCheck& shouldAbort = {});

    static constexpr const char* kCacheRoot = "sdmc:/config/SwitchU/steamgriddb";
    static std::string heroPath(std::uint64_t titleId);
    static std::string logoPath(std::uint64_t titleId);
    static std::string iconPath(std::uint64_t titleId);
    static std::string posterPath(std::uint64_t titleId);
    static std::string gridWidePath(std::uint64_t titleId);
    static std::string gridSquarePath(std::uint64_t titleId);
    static std::string railPath(std::uint64_t titleId);
    static bool hasArtwork(std::uint64_t titleId);
    // Cached (see hasPoster): whether hero.img / logo.img exist on SD.
    static bool hasHeroFile(std::uint64_t titleId);
    static bool hasLogoFile(std::uint64_t titleId);

private:
    void scrape(std::string apiKey, std::vector<AppEntry> apps, ScrapeKinds kinds);
    void selectNext(std::string apiKey, std::uint64_t titleId,
                    std::string title, ArtworkKind kind, int direction);
    void updateStatus(const std::function<void(Status&)>& change);

    mutable std::mutex m_mutex;
    Status m_status;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_cancelRequested{false};
    std::future<void> m_task;
};
