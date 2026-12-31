#include "FolderStore.hpp"

#include "DebugLog.hpp"
#include "widgets/FolderPalette.hpp"
#include <switchu/sd_commit.hpp>
#include <switch.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <unordered_set>

namespace switchu::folders {
namespace {

std::string titleIdString(std::uint64_t titleId) {
    std::ostringstream stream;
    stream << std::uppercase << std::hex << std::setw(16) << std::setfill('0')
           << titleId;
    return stream.str();
}

bool parseTitleId(const nlohmann::json& value, std::uint64_t& titleId) {
    try {
        if (value.is_string()) {
            const std::string text = value.get<std::string>();
            std::size_t consumed = 0;
            titleId = std::stoull(text, &consumed, 16);
            return consumed == text.size() && titleId != 0;
        }
        if (value.is_number_unsigned()) {
            titleId = value.get<std::uint64_t>();
            return titleId != 0;
        }
    } catch (...) {
    }
    return false;
}

} // namespace

std::string FolderStore::normalizedName(std::string name) {
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front())))
        name.erase(name.begin());
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
        name.pop_back();
    if (name.size() > 48) {
        std::size_t cursor = 0;
        std::size_t safeEnd = 0;
        while (cursor < name.size() && cursor < 48) {
            const unsigned char lead = static_cast<unsigned char>(name[cursor]);
            std::size_t width = 1;
            if ((lead & 0xE0u) == 0xC0u) width = 2;
            else if ((lead & 0xF0u) == 0xE0u) width = 3;
            else if ((lead & 0xF8u) == 0xF0u) width = 4;
            if (cursor + width > name.size() || cursor + width > 48)
                break;
            safeEnd = cursor + width;
            cursor += width;
        }
        name.resize(safeEnd);
    }
    return name;
}

bool FolderStore::load() {
    m_folders.clear();
    m_nextId = 1;
    m_landscapeHomePinned.clear();
    m_landscapeHomeHidden.clear();
    m_portraitHomePinned.clear();
    m_portraitHomeHidden.clear();
    std::ifstream file(kPath);
    if (!file.is_open()) {
        DebugLog::log("[folders] no store yet");
        return true;
    }

    nlohmann::json root;
    try {
        file >> root;
    } catch (const std::exception& error) {
        DebugLog::log("[folders] parse failed: %s", error.what());
        return false;
    }

    std::unordered_set<std::uint32_t> usedIds;
    const auto entries = root.find("folders");
    if (entries != root.end() && entries->is_array()) {
        for (const auto& item : *entries) {
            if (!item.is_object())
                continue;
            Folder folder;
            try {
                folder.id = item.value("id", 0u);
                folder.name = normalizedName(item.value("name", std::string()));
            } catch (...) {
                continue;
            }
            if (folder.id == 0 || folder.name.empty() || usedIds.count(folder.id))
                continue;
            try {
                folder.colorIndex = std::clamp(
                    item.value("color", static_cast<int>(
                        folder.id % static_cast<std::uint32_t>(kFolderColorCount))),
                    0, kFolderColorMaxIndex);
                folder.sizeIndex = std::clamp(item.value("size", 1), 0, 2);
                if (item.contains("columns") && item.contains("rows")) {
                    folder.gridColumns = clampFolderGridColumns(item.value("columns", kDefaultFolderGridColumns));
                    folder.gridRows = clampFolderGridRows(item.value("rows", kDefaultFolderGridRows));
                } else {
                    folderGridFromSizeIndex(folder.sizeIndex, folder.gridColumns, folder.gridRows);
                }
                folder.sizeIndex = nearestFolderSizeIndex(folder.gridColumns, folder.gridRows);
                folder.pageCount = std::clamp(item.value("pages", 1), 1, kMaxFolderPages);
                folder.overrideTitleHeroes = item.value("overrideTitleHeroes", false);
            } catch (...) {
                folder.colorIndex = static_cast<int>(
                    folder.id % static_cast<std::uint32_t>(kFolderColorCount));
                folder.sizeIndex = 1;
                folder.gridColumns = kDefaultFolderGridColumns;
                folder.gridRows = kDefaultFolderGridRows;
                folder.pageCount = 1;
                folder.overrideTitleHeroes = false;
            }
            usedIds.insert(folder.id);
            m_nextId = std::max(m_nextId, folder.id + 1);

            const auto titles = item.find("titles");
            if (titles != item.end() && titles->is_array()) {
                // Dedupe within each folder, while allowing multi-folder membership.
                std::unordered_set<std::uint64_t> folderSeen;
                for (const auto& value : *titles) {
                    std::uint64_t titleId = 0;
                    if (!parseTitleId(value, titleId)) {
                        folder.titleIds.push_back(0);
                    } else if (!folderSeen.count(titleId)) {
                        folderSeen.insert(titleId);
                        folder.titleIds.push_back(titleId);
                    }
                }
            }
            m_folders.push_back(std::move(folder));
        }
    }

    auto loadTitleSet = [&](const char* key, std::unordered_set<std::uint64_t>& out) {
        const auto it = root.find(key);
        if (it == root.end() || !it->is_array())
            return;
        for (const auto& value : *it) {
            std::uint64_t titleId = 0;
            if (parseTitleId(value, titleId))
                out.insert(titleId);
        }
    };
    loadTitleSet("landscapeHomePinned", m_landscapeHomePinned);
    loadTitleSet("landscapeHomeHidden", m_landscapeHomeHidden);
    loadTitleSet("portraitHomePinned", m_portraitHomePinned);
    loadTitleSet("portraitHomeHidden", m_portraitHomeHidden);
    for (std::uint64_t tid : m_landscapeHomePinned)
        m_landscapeHomeHidden.erase(tid);
    for (std::uint64_t tid : m_portraitHomePinned)
        m_portraitHomeHidden.erase(tid);

    DebugLog::log("[folders] loaded count=%d homeOverrides=L(+%zu/-%zu) P(+%zu/-%zu)",
                  static_cast<int>(m_folders.size()),
                  m_landscapeHomePinned.size(), m_landscapeHomeHidden.size(),
                  m_portraitHomePinned.size(), m_portraitHomeHidden.size());
    return true;
}

bool FolderStore::save() const {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);

    nlohmann::json root;
    root["version"] = 3;
    root["folders"] = nlohmann::json::array();
    for (const auto& folder : m_folders) {
        nlohmann::json item;
        item["id"] = folder.id;
        item["name"] = folder.name;
        item["color"] = folder.colorIndex;
        item["size"] = nearestFolderSizeIndex(folder.gridColumns, folder.gridRows);
        item["columns"] = clampFolderGridColumns(folder.gridColumns);
        item["rows"] = clampFolderGridRows(folder.gridRows);
        item["pages"] = folder.pageCount;
        if (folder.overrideTitleHeroes)
            item["overrideTitleHeroes"] = true;
        item["titles"] = nlohmann::json::array();
        for (std::uint64_t titleId : folder.titleIds)
            item["titles"].push_back(titleIdString(titleId));
        root["folders"].push_back(std::move(item));
    }

    auto writeTitleSet = [&](const char* key, const std::unordered_set<std::uint64_t>& set) {
        if (set.empty())
            return;
        std::vector<std::uint64_t> sorted(set.begin(), set.end());
        std::sort(sorted.begin(), sorted.end());
        nlohmann::json arr = nlohmann::json::array();
        for (std::uint64_t tid : sorted)
            arr.push_back(titleIdString(tid));
        root[key] = std::move(arr);
    };
    writeTitleSet("landscapeHomePinned", m_landscapeHomePinned);
    writeTitleSet("landscapeHomeHidden", m_landscapeHomeHidden);
    writeTitleSet("portraitHomePinned", m_portraitHomePinned);
    writeTitleSet("portraitHomeHidden", m_portraitHomeHidden);

    {
        std::ofstream file(kTempPath, std::ios::trunc);
        if (!file.is_open()) {
            DebugLog::log("[folders] save open temp failed");
            return false;
        }
        file << root.dump(2) << '\n';
        file.flush();
        if (!file.good()) {
            DebugLog::log("[folders] save write temp failed");
            return false;
        }
    }
    if (!switchu::commitSdCard("folders temp")) {
        DebugLog::log("[folders] temp commit failed");
        return false;
    }

    const bool hadOriginal = std::filesystem::is_regular_file(kPath, ec) && !ec;
    ec.clear();
    if (hadOriginal) {
        std::filesystem::remove(kBackupPath, ec);
        ec.clear();
        std::filesystem::rename(kPath, kBackupPath, ec);
        if (ec) {
            DebugLog::log("[folders] backup rename failed ec=%d", ec.value());
            return false;
        }
    }

    ec.clear();
    std::filesystem::rename(kTempPath, kPath, ec);
    if (ec) {
        DebugLog::log("[folders] commit rename failed ec=%d", ec.value());
        if (hadOriginal) {
            std::error_code restoreError;
            std::filesystem::rename(kBackupPath, kPath, restoreError);
        }
        fsdevCommitDevice("sdmc");
        return false;
    }

    if (!switchu::commitSdCard("folders final")) {
        DebugLog::log("[folders] final commit failed");
        std::filesystem::remove(kPath, ec);
        if (hadOriginal) {
            ec.clear();
            std::filesystem::rename(kBackupPath, kPath, ec);
        }
        fsdevCommitDevice("sdmc");
        return false;
    }

    if (hadOriginal) {
        std::filesystem::remove(kBackupPath, ec);
        fsdevCommitDevice("sdmc");
    }
    DebugLog::log("[folders] saved count=%d", static_cast<int>(m_folders.size()));
    return true;
}

Folder* FolderStore::find(std::uint32_t id) {
    auto it = std::find_if(m_folders.begin(), m_folders.end(),
                           [id](const Folder& folder) { return folder.id == id; });
    return it == m_folders.end() ? nullptr : &*it;
}

const Folder* FolderStore::find(std::uint32_t id) const {
    auto it = std::find_if(m_folders.begin(), m_folders.end(),
                           [id](const Folder& folder) { return folder.id == id; });
    return it == m_folders.end() ? nullptr : &*it;
}

std::uint32_t FolderStore::create(std::string name) {
    name = normalizedName(std::move(name));
    if (name.empty() || m_folders.size() >= 64)
        return 0;
    const std::uint32_t id = m_nextId++;
    Folder folder;
    folder.id = id;
    folder.name = std::move(name);
    folder.colorIndex = static_cast<int>(
        id % static_cast<std::uint32_t>(kFolderColorCount));
    folder.sizeIndex = 1;
    folder.gridColumns = kDefaultFolderGridColumns;
    folder.gridRows = kDefaultFolderGridRows;
    m_folders.push_back(std::move(folder));
    return id;
}

bool FolderStore::rename(std::uint32_t id, std::string name) {
    Folder* folder = find(id);
    name = normalizedName(std::move(name));
    if (!folder || name.empty())
        return false;
    folder->name = std::move(name);
    return true;
}

bool FolderStore::remove(std::uint32_t id) {
    auto it = std::find_if(m_folders.begin(), m_folders.end(),
                           [id](const Folder& folder) { return folder.id == id; });
    if (it == m_folders.end())
        return false;
    m_folders.erase(it);
    return true;
}

std::size_t Folder::titleCount() const {
    return static_cast<std::size_t>(
        std::count_if(titleIds.begin(), titleIds.end(),
                      [](std::uint64_t id) { return id != 0; }));
}

namespace {
void trimTrailingHoles(std::vector<std::uint64_t>& slots) {
    while (!slots.empty() && slots.back() == 0)
        slots.pop_back();
}
}

bool FolderStore::addTitle(std::uint32_t folderId, std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    if (containsTitle(folderId, titleId))
        return true;
    auto hole = std::find(folder->titleIds.begin(), folder->titleIds.end(), 0ULL);
    if (hole == folder->titleIds.end() &&
        folder->titleIds.size() >= maxFolderSlots(*folder))
        return false;
    if (hole != folder->titleIds.end())
        *hole = titleId;
    else
        folder->titleIds.push_back(titleId);
    return true;
}

bool FolderStore::placeTitle(std::uint32_t folderId, std::uint64_t titleId,
                             std::size_t index, std::uint32_t sourceFolderId) {
    if (titleId == 0)
        return false;
    Folder* target = find(folderId);
    if (!target)
        return false;

    const std::size_t maximum = maxFolderSlots(*target);
    if (index >= maximum)
        return false;

    const bool alreadyInTarget = containsTitle(folderId, titleId);

    // Reordering inside the same folder swaps (or relocates into a hole),
    // matching the HOME menu.
    if (sourceFolderId == folderId && alreadyInTarget) {
        auto it = std::find(target->titleIds.begin(), target->titleIds.end(), titleId);
        if (it == target->titleIds.end())
            return false;
        const std::size_t sourceIndex =
            static_cast<std::size_t>(it - target->titleIds.begin());
        if (index == sourceIndex)
            return true;
        if (index >= target->titleIds.size())
            target->titleIds.resize(index + 1, 0);
        std::swap(target->titleIds[sourceIndex], target->titleIds[index]);
        trimTrailingHoles(target->titleIds);
        return true;
    }

    // Inbound drop into a folder that already contains this title: dedupe
    // (remove from source folder if moved from another folder, keep existing
    // entry in target folder without duplicating).
    if (alreadyInTarget) {
        if (sourceFolderId != 0 && sourceFolderId != folderId)
            removeTitle(sourceFolderId, titleId);
        return true;
    }

    // Inbound drops (HOME or another folder): place at the target index; if
    // occupied, relocate the displaced title into the first hole or append.
    const bool targetOccupied = index < target->titleIds.size() &&
                                target->titleIds[index] != 0;
    const auto existingHole = std::find(target->titleIds.begin(),
                                        target->titleIds.end(), 0ULL);
    if (targetOccupied && existingHole == target->titleIds.end() &&
        target->titleIds.size() >= maximum)
        return false;

    if (sourceFolderId != 0 && sourceFolderId != folderId) {
        Folder* source = find(sourceFolderId);
        if (source) {
            auto it = std::find(source->titleIds.begin(), source->titleIds.end(), titleId);
            if (it != source->titleIds.end()) {
                *it = 0;
                trimTrailingHoles(source->titleIds);
            }
        }
    }

    target = find(folderId);
    if (!target)
        return false;

    if (index >= target->titleIds.size())
        target->titleIds.resize(index + 1, 0);

    const std::uint64_t displaced = target->titleIds[index];
    target->titleIds[index] = titleId;
    if (displaced != 0) {
        auto hole = std::find(target->titleIds.begin(), target->titleIds.end(), 0ULL);
        if (hole != target->titleIds.end()) {
            *hole = displaced;
        } else if (target->titleIds.size() < maximum) {
            target->titleIds.push_back(displaced);
        } else {
            target->titleIds[index] = displaced;
            return false;
        }
    }
    trimTrailingHoles(target->titleIds);
    return true;
}

bool FolderStore::removeTitle(std::uint32_t folderId, std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    auto it = std::find(folder->titleIds.begin(), folder->titleIds.end(), titleId);
    if (it == folder->titleIds.end())
        return false;
    *it = 0;
    trimTrailingHoles(folder->titleIds);
    return true;
}

bool FolderStore::removeTitleFromAllFolders(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    bool removed = false;
    for (auto& folder : m_folders) {
        auto it = std::find(folder.titleIds.begin(), folder.titleIds.end(), titleId);
        if (it != folder.titleIds.end()) {
            *it = 0;
            trimTrailingHoles(folder.titleIds);
            removed = true;
        }
    }
    return removed;
}

bool FolderStore::setColorIndex(std::uint32_t folderId, int colorIndex) {
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    folder->colorIndex = std::clamp(colorIndex, 0, kFolderColorMaxIndex);
    return true;
}

bool FolderStore::setSizeIndex(std::uint32_t folderId, int sizeIndex) {
    int columns = kDefaultFolderGridColumns;
    int rows = kDefaultFolderGridRows;
    folderGridFromSizeIndex(sizeIndex, columns, rows);
    return setGridLayout(folderId, columns, rows);
}

bool FolderStore::setGridLayout(std::uint32_t folderId, int columns, int rows) {
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    const int nextColumns = clampFolderGridColumns(columns);
    const int nextRows = clampFolderGridRows(rows);
    Folder preview = *folder;
    preview.gridColumns = nextColumns;
    preview.gridRows = nextRows;
    // A full page is allowed to shrink: leftover slots reflow onto later pages.
    // Refuse only when the last occupied slot would fall past the 8-page cap.
    if (folderOccupiedSpan(*folder) > maxFolderSlots(preview))
        return false;

    folder->gridColumns = nextColumns;
    folder->gridRows = nextRows;
    folder->sizeIndex = nearestFolderSizeIndex(nextColumns, nextRows);

    const std::size_t maxSlots = maxFolderSlots(*folder);
    if (folder->titleIds.size() > maxSlots)
        folder->titleIds.resize(maxSlots);

    const std::size_t newPerPage = folderSlotsPerPage(*folder);
    const std::size_t spannedSlots = std::max(folder->titleIds.size(),
                                              folderOccupiedSpan(*folder));
    int pages = 1;
    if (newPerPage > 0) {
        pages = static_cast<int>((std::min(spannedSlots, maxSlots) + newPerPage - 1) / newPerPage);
    }
    folder->pageCount = std::clamp(std::max(pages, 1), 1, kMaxFolderPages);
    return true;
}

bool FolderStore::setPageCount(std::uint32_t folderId, int pages) {
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    const int clamped = std::clamp(pages, 1, kMaxFolderPages);
    if (clamped == folder->pageCount)
        return false;
    folder->pageCount = clamped;
    return true;
}

bool FolderStore::setOverrideTitleHeroes(std::uint32_t folderId, bool overrideTitleHeroes) {
    Folder* folder = find(folderId);
    if (!folder)
        return false;
    folder->overrideTitleHeroes = overrideTitleHeroes;
    return true;
}

bool FolderStore::containsTitle(std::uint32_t folderId, std::uint64_t titleId) const {
    if (titleId == 0)
        return false;
    const Folder* folder = find(folderId);
    if (!folder)
        return false;
    return std::find(folder->titleIds.begin(), folder->titleIds.end(), titleId)
           != folder->titleIds.end();
}

bool FolderStore::isFolderFull(std::uint32_t folderId) const {
    const Folder* folder = find(folderId);
    if (!folder)
        return true;
    const auto hole = std::find(folder->titleIds.begin(), folder->titleIds.end(), 0ULL);
    return hole == folder->titleIds.end() &&
           folder->titleIds.size() >= maxFolderSlots(*folder);
}

std::uint32_t FolderStore::folderForTitle(std::uint64_t titleId) const {
    if (titleId == 0)
        return 0;
    for (const auto& folder : m_folders) {
        if (std::find(folder.titleIds.begin(), folder.titleIds.end(), titleId)
                != folder.titleIds.end())
            return folder.id;
    }
    return 0;
}

std::vector<std::uint32_t> FolderStore::foldersForTitle(std::uint64_t titleId) const {
    std::vector<std::uint32_t> out;
    if (titleId == 0)
        return out;
    for (const auto& folder : m_folders) {
        if (std::find(folder.titleIds.begin(), folder.titleIds.end(), titleId)
                != folder.titleIds.end())
            out.push_back(folder.id);
    }
    return out;
}

std::size_t FolderStore::folderCountForTitle(std::uint64_t titleId) const {
    if (titleId == 0)
        return 0;
    std::size_t count = 0;
    for (const auto& folder : m_folders) {
        if (std::find(folder.titleIds.begin(), folder.titleIds.end(), titleId)
                != folder.titleIds.end())
            ++count;
    }
    return count;
}

std::unordered_set<std::uint64_t>& FolderStore::pinnedSet(HomeSurface surface) {
    return surface == HomeSurface::Portrait ? m_portraitHomePinned : m_landscapeHomePinned;
}

const std::unordered_set<std::uint64_t>& FolderStore::pinnedSet(HomeSurface surface) const {
    return surface == HomeSurface::Portrait ? m_portraitHomePinned : m_landscapeHomePinned;
}

std::unordered_set<std::uint64_t>& FolderStore::hiddenSet(HomeSurface surface) {
    return surface == HomeSurface::Portrait ? m_portraitHomeHidden : m_landscapeHomeHidden;
}

const std::unordered_set<std::uint64_t>& FolderStore::hiddenSet(HomeSurface surface) const {
    return surface == HomeSurface::Portrait ? m_portraitHomeHidden : m_landscapeHomeHidden;
}

bool FolderStore::isOnHome(std::uint64_t titleId, HomeSurface surface) const {
    if (titleId == 0)
        return false;
    if (pinnedSet(surface).count(titleId))
        return true;
    if (hiddenSet(surface).count(titleId))
        return false;
    return folderCountForTitle(titleId) == 0;
}

void FolderStore::setOnHome(std::uint64_t titleId, HomeSurface surface, bool onHome) {
    if (titleId == 0)
        return;
    auto& pinned = pinnedSet(surface);
    auto& hidden = hiddenSet(surface);
    const bool defaultOnHome = (folderCountForTitle(titleId) == 0);
    if (onHome == defaultOnHome) {
        pinned.erase(titleId);
        hidden.erase(titleId);
    } else if (onHome) {
        pinned.insert(titleId);
        hidden.erase(titleId);
    } else {
        hidden.insert(titleId);
        pinned.erase(titleId);
    }
}

void FolderStore::clearHomeOverrides(std::uint64_t titleId) {
    if (titleId == 0)
        return;
    m_landscapeHomePinned.erase(titleId);
    m_landscapeHomeHidden.erase(titleId);
    m_portraitHomePinned.erase(titleId);
    m_portraitHomeHidden.erase(titleId);
}

void FolderStore::seedPortraitOverridesFromLandscape() {
    for (std::uint64_t tid : m_landscapeHomePinned) {
        if (!m_portraitHomePinned.count(tid) && !m_portraitHomeHidden.count(tid))
            m_portraitHomePinned.insert(tid);
    }
    for (std::uint64_t tid : m_landscapeHomeHidden) {
        if (!m_portraitHomePinned.count(tid) && !m_portraitHomeHidden.count(tid))
            m_portraitHomeHidden.insert(tid);
    }
}

std::size_t FolderStore::membershipCount(std::uint64_t titleId,
                                         bool separatePortraitLayout) const {
    if (titleId == 0)
        return 0;
    std::size_t count = folderCountForTitle(titleId);
    if (isOnHome(titleId, HomeSurface::Landscape))
        ++count;
    if (separatePortraitLayout && isOnHome(titleId, HomeSurface::Portrait))
        ++count;
    return count;
}

bool FolderStore::ensureMinimumMembership(std::uint64_t titleId,
                                          bool separatePortraitLayout) {
    if (titleId == 0)
        return false;
    if (membershipCount(titleId, separatePortraitLayout) > 0)
        return false;
    setOnHome(titleId, HomeSurface::Landscape, true);
    return true;
}

bool FolderStore::ensureAllMinimumMemberships(
    const std::vector<std::uint64_t>& titleIds,
    bool separatePortraitLayout) {
    bool changed = false;
    for (std::uint64_t tid : titleIds) {
        if (ensureMinimumMembership(tid, separatePortraitLayout))
            changed = true;
    }
    return changed;
}

} // namespace switchu::folders
