#pragma once

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

namespace switchu::folders {

inline constexpr int kFolderStyleClassic = 0;
inline constexpr int kFolderStyleSimple = 1;
inline constexpr int kFolderStyleMinimal = 2;
inline constexpr int kFolderStyleTab = 3; // Legacy; load maps this to Manila
inline constexpr int kFolderStyleRing = 4;
inline constexpr int kFolderStyleManila = 5;
inline constexpr int kFolderStyleLabel = 6;
inline constexpr int kFolderStyleNone = 7; // Draw as a regular title tile
inline constexpr int kFolderStyleStack = 8;
inline constexpr int kFolderStyleSpine = 9;
inline constexpr int kFolderStyleCount = 10;
inline constexpr int kDefaultFolderStyle = kFolderStyleClassic;

inline constexpr int normalizeFolderStyle(int styleIndex) {
    if (styleIndex == kFolderStyleTab)
        return kFolderStyleManila;
    if (styleIndex < 0 || styleIndex >= kFolderStyleCount)
        return kDefaultFolderStyle;
    return styleIndex;
}

// Folder Options lists None first, then the kept chrome styles, then Stack/Spine.
inline constexpr int kFolderStyleUiOrder[] = {
    kFolderStyleNone,
    kFolderStyleClassic,
    kFolderStyleSimple,
    kFolderStyleMinimal,
    kFolderStyleRing,
    kFolderStyleManila,
    kFolderStyleLabel,
    kFolderStyleStack,
    kFolderStyleSpine,
};
inline constexpr int kFolderStyleUiCount = 9;

inline constexpr int folderStyleToUiIndex(int styleIndex) {
    const int style = normalizeFolderStyle(styleIndex);
    for (int i = 0; i < kFolderStyleUiCount; ++i) {
        if (kFolderStyleUiOrder[i] == style)
            return i;
    }
    return 1; // Classic
}
inline constexpr int folderStyleFromUiIndex(int uiIndex) {
    if (uiIndex < 0 || uiIndex >= kFolderStyleUiCount)
        return kFolderStyleNone;
    return kFolderStyleUiOrder[uiIndex];
}
inline constexpr int kMaxFolderPages = 8;
inline constexpr int kFolderGridColumnsMin = 1;
inline constexpr int kFolderGridColumnsMax = 8;
inline constexpr int kFolderGridRowsMin = 1;
inline constexpr int kFolderGridRowsMax = 5;
inline constexpr int kDefaultFolderGridColumns = 5;
inline constexpr int kDefaultFolderGridRows = 3;

inline constexpr int clampFolderGridColumns(int columns) {
    return std::clamp(columns, kFolderGridColumnsMin, kFolderGridColumnsMax);
}

inline constexpr int clampFolderGridRows(int rows) {
    return std::clamp(rows, kFolderGridRowsMin, kFolderGridRowsMax);
}

inline constexpr void folderGridFromSizeIndex(int sizeIndex, int& columns, int& rows) {
    switch (std::clamp(sizeIndex, 0, 2)) {
        case 0: columns = 4; rows = 2; return;
        case 2: columns = 6; rows = 4; return;
        default: columns = 5; rows = 3; return;
    }
}

// Older builds still read the Small / Medium / Large preset.
inline constexpr int nearestFolderSizeIndex(int columns, int rows) {
    const int tiles = clampFolderGridColumns(columns) * clampFolderGridRows(rows);
    const int dSmall = tiles > 8 ? tiles - 8 : 8 - tiles;
    const int dMedium = tiles > 15 ? tiles - 15 : 15 - tiles;
    const int dLarge = tiles > 24 ? tiles - 24 : 24 - tiles;
    if (dSmall <= dMedium && dSmall <= dLarge)
        return 0;
    if (dMedium <= dLarge)
        return 1;
    return 2;
}

inline bool folderStyleSupportsCover(int styleIndex) {
    // Classic keeps the nine-cell schematic unless peeks/custom faces win.
    // None is a regular title tile — the face is custom folder art or the
    // first member, never a peek mosaic.
    return styleIndex != kFolderStyleClassic;
}

inline bool folderShouldShowCover(int styleIndex, bool showCover) {
    return showCover && folderStyleSupportsCover(styleIndex);
}

struct Folder {
    std::uint32_t id = 0;
    std::string name;
    std::vector<std::uint64_t> titleIds;
    int colorIndex = 0;
    // Nearest Small / Medium / Large preset, written for older builds.
    int sizeIndex = 1;
    int gridColumns = kDefaultFolderGridColumns;
    int gridRows = kDefaultFolderGridRows;
    int pageCount = 1;
    // When true and the folder has a custom hero, always use that hero while
    // the folder is open (titles keep icons/posters/logos).
    bool overrideTitleHeroes = false;

    std::size_t titleCount() const;
};

inline std::size_t folderSlotsPerPage(const Folder& folder) {
    return static_cast<std::size_t>(clampFolderGridColumns(folder.gridColumns)
        * clampFolderGridRows(folder.gridRows));
}

inline std::size_t maxFolderSlots(const Folder& folder) {
    return folderSlotsPerPage(folder) * static_cast<std::size_t>(kMaxFolderPages);
}

inline std::size_t folderOccupiedSpan(const Folder& folder) {
    for (std::size_t i = folder.titleIds.size(); i > 0; --i) {
        if (folder.titleIds[i - 1] != 0)
            return i;
    }
    return 0;
}

inline std::uint64_t firstCoverTitleId(const Folder& folder) {
    for (const std::uint64_t titleId : folder.titleIds) {
        if (titleId != 0)
            return titleId;
    }
    return 0;
}

class FolderStore final {
public:
    enum class HomeSurface { Landscape, Portrait };

    static constexpr const char* kPath = "sdmc:/config/SwitchU/folders.json";
    static constexpr const char* kTempPath = "sdmc:/config/SwitchU/folders.tmp";
    static constexpr const char* kBackupPath = "sdmc:/config/SwitchU/folders.bak";

    bool load();
    bool save() const;

    const std::vector<Folder>& all() const { return m_folders; }
    Folder* find(std::uint32_t id);
    const Folder* find(std::uint32_t id) const;
    std::uint32_t create(std::string name);
    bool rename(std::uint32_t id, std::string name);
    bool remove(std::uint32_t id);
    bool addTitle(std::uint32_t folderId, std::uint64_t titleId);
    /// Place a title inside a folder. When moving from another folder, pass
    /// sourceFolderId so that source membership is removed (same-folder swaps
    /// in place; dropping into a folder that already contains the title dedupes).
    bool placeTitle(std::uint32_t folderId, std::uint64_t titleId,
                    std::size_t index, std::uint32_t sourceFolderId = 0);
    bool removeTitle(std::uint32_t folderId, std::uint64_t titleId);
    bool removeTitleFromAllFolders(std::uint64_t titleId);
    bool setColorIndex(std::uint32_t folderId, int colorIndex);
    bool setSizeIndex(std::uint32_t folderId, int sizeIndex);
    /// Shrink or grow the folder grid. Occupied tiles spill onto later pages.
    /// Fails only when those tiles would need more than kMaxFolderPages.
    bool setGridLayout(std::uint32_t folderId, int columns, int rows);
    bool setPageCount(std::uint32_t folderId, int pages);
    bool setOverrideTitleHeroes(std::uint32_t folderId, bool overrideTitleHeroes);
    bool containsTitle(std::uint32_t folderId, std::uint64_t titleId) const;
    bool isFolderFull(std::uint32_t folderId) const;
    std::uint32_t folderForTitle(std::uint64_t titleId) const;
    std::vector<std::uint32_t> foldersForTitle(std::uint64_t titleId) const;
    std::size_t folderCountForTitle(std::uint64_t titleId) const;

    // HOME screen membership (defaults to "on HOME iff in 0 folders", overridden
    // per orientation so titles can live on HOME + multiple folders, or on only
    // one orientation when Separate Portrait Layout is enabled).
    bool isOnHome(std::uint64_t titleId, HomeSurface surface) const;
    void setOnHome(std::uint64_t titleId, HomeSurface surface, bool onHome);
    void clearHomeOverrides(std::uint64_t titleId);
    /// Copy landscape HOME overrides to portrait for titles with no portrait
    /// override yet (used when enabling Separate Portrait Layout for the first time).
    void seedPortraitOverridesFromLandscape();
    std::size_t membershipCount(std::uint64_t titleId, bool separatePortraitLayout) const;
    bool ensureMinimumMembership(std::uint64_t titleId, bool separatePortraitLayout);
    bool ensureAllMinimumMemberships(const std::vector<std::uint64_t>& titleIds,
                                     bool separatePortraitLayout);

private:
    static std::string normalizedName(std::string name);
    std::unordered_set<std::uint64_t>& pinnedSet(HomeSurface surface);
    const std::unordered_set<std::uint64_t>& pinnedSet(HomeSurface surface) const;
    std::unordered_set<std::uint64_t>& hiddenSet(HomeSurface surface);
    const std::unordered_set<std::uint64_t>& hiddenSet(HomeSurface surface) const;

    std::vector<Folder> m_folders;
    std::uint32_t m_nextId = 1;
    std::unordered_set<std::uint64_t> m_landscapeHomePinned;
    std::unordered_set<std::uint64_t> m_landscapeHomeHidden;
    std::unordered_set<std::uint64_t> m_portraitHomePinned;
    std::unordered_set<std::uint64_t> m_portraitHomeHidden;
};

} // namespace switchu::folders
