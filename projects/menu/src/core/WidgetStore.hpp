#pragma once

#include "AppLayoutMode.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace switchu::widgets {

enum class WidgetType : std::uint8_t {
    Clock,
    RecentlyPlayed,
    RecentPlaytime,
    RandomScreenshot,
    ImagePin,
    Batteries,
    Achievements,
};

struct WidgetSize {
    int columns = 1;
    int rows = 1;

    bool operator==(const WidgetSize&) const = default;
};

/// Wide game faces: 2×1, 4×2 (2:1), plus non-standard 4×1 and 3×2.
inline constexpr bool isLandscapeWideGameTile(int columns, int rows) {
    // Keep in sync with steamgriddb::slots::familyForSpan → ArtFamily::Wide.
    return (columns == 2 && rows == 1) || (columns == 4 && rows == 2) ||
           (columns == 4 && rows == 1) || (columns == 3 && rows == 2) ||
           (columns == 3 && rows == 1);
}

inline constexpr bool isLandscapeWideGameTile(WidgetSize size) {
    return isLandscapeWideGameTile(size.columns, size.rows);
}

/// Tall Poster faces: 2×3, plus non-standard 1×2 and 1×3.
inline constexpr bool isTallPosterGameTile(int columns, int rows) {
    return (columns == 2 && rows == 3) || (columns == 1 && rows == 2) ||
           (columns == 1 && rows == 3);
}

inline constexpr bool isTallPosterGameTile(WidgetSize size) {
    return isTallPosterGameTile(size.columns, size.rows);
}

/// Square faces (GridSquare → Icon parent chain).
inline constexpr bool isSquareGameTile(int columns, int rows) {
    return (columns == 1 && rows == 1) || (columns == 2 && rows == 2);
}

inline constexpr bool isSquareGameTile(WidgetSize size) {
    return isSquareGameTile(size.columns, size.rows);
}

/// 4×1, 1×2, 1×3, 3×2 — need crop/adjust more often than standard sizes.
inline constexpr bool isNonStandardGameTile(int columns, int rows) {
    return (columns == 4 && rows == 1) || (columns == 1 && rows == 2) ||
           (columns == 1 && rows == 3) || (columns == 3 && rows == 2);
}

inline constexpr bool isNonStandardGameTile(WidgetSize size) {
    return isNonStandardGameTile(size.columns, size.rows);
}

struct Widget {
    std::uint32_t id = 0;
    WidgetType type = WidgetType::Clock;
    WidgetSize size;
    std::string assetRef;
    int refreshSeconds = 60;
};

struct RecentActivity {
    std::uint64_t titleId = 0;
    std::string title;
    std::int64_t launchedAt = 0;
    std::int64_t sessionMeasuredAt = 0;
    std::uint64_t recentSeconds = 0;
    std::uint64_t totalSeconds = 0;
};

inline constexpr std::uint64_t kWidgetTitleIdPrefix = 0xF200000000000000ULL;

inline constexpr std::uint64_t widgetTitleId(std::uint32_t widgetId) {
    return kWidgetTitleIdPrefix | static_cast<std::uint64_t>(widgetId);
}

inline constexpr bool isWidgetTitleId(std::uint64_t value) {
    return (value & 0xFFFFFFFF00000000ULL) == kWidgetTitleIdPrefix;
}

inline constexpr std::uint32_t widgetIdFromTitleId(std::uint64_t value) {
    return isWidgetTitleId(value) ? static_cast<std::uint32_t>(value) : 0;
}

/// What an achievements widget follows, kept in its `assetRef`: empty is the last game
/// played, "all" is every game, and "game:<TITLE_ID>" is always that one.
inline constexpr const char* kAllGamesRef = "all";
std::string gameRef(std::uint64_t titleId);
/// The title of a "game:" reference; 0 for anything else.
std::uint64_t gameFromRef(const std::string& ref);

const char* typeKey(WidgetType type);
const char* fallbackName(WidgetType type);
bool parseType(const std::string& value, WidgetType& type);
std::vector<WidgetSize> supportedSizes(WidgetType type, AppLayoutMode layout);
WidgetSize validatedSize(WidgetType type, WidgetSize requested, AppLayoutMode layout);

/// Preferred game/folder tile sizes in demotion order (largest → 1×1).
/// Starts at `preferred`, then steps down the ladder so a 4×2 can become
/// 2×2 / 2×1 before 1×1. Never writes storage.
std::vector<WidgetSize> gameTileDemotionChain(WidgetSize preferred);

/// Largest size in the demotion chain that fits inside gridCols×gridRows.
WidgetSize demoteGameTileToFit(WidgetSize preferred, int gridColumns, int gridRows);

/// Largest supported widget size that fits the grid, preferring `requested`
/// when it already fits (validated first). Session-only — does not persist.
WidgetSize demoteWidgetTileToFit(WidgetType type, WidgetSize requested,
                                 AppLayoutMode layout,
                                 int gridColumns, int gridRows);

class WidgetStore final {
public:
    static constexpr const char* kPath = "sdmc:/config/SwitchU/widgets/widgets.json";
    static constexpr const char* kTempPath = "sdmc:/config/SwitchU/widgets/widgets.tmp";
    static constexpr const char* kBackupPath = "sdmc:/config/SwitchU/widgets/widgets.bak";
    static constexpr const char* kAssetRoot = "sdmc:/config/SwitchU/widgets/assets";

    bool load();
    bool save() const;

    const std::vector<Widget>& all() const { return m_widgets; }
    Widget* find(std::uint32_t id);
    const Widget* find(std::uint32_t id) const;
    std::uint32_t create(WidgetType type, WidgetSize size,
                         std::string assetRef = {});
    bool remove(std::uint32_t id);
    bool setSize(std::uint32_t id, WidgetSize size);
    bool setAssetRef(std::uint32_t id, std::string assetRef);

    const RecentActivity& recentActivity() const { return m_recent; }
    void recordLaunch(std::uint64_t titleId, std::string title,
                      std::int64_t launchedAt);
    void updateRecentDuration(std::int64_t now);
    void setTotalSeconds(std::uint64_t seconds) { m_recent.totalSeconds = seconds; }

private:
    std::vector<Widget> m_widgets;
    RecentActivity m_recent;
    std::uint32_t m_nextId = 1;
};

} // namespace switchu::widgets
