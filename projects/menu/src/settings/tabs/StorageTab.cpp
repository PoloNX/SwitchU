#include "TabBuilders.hpp"
#include "core/DebugLog.hpp"
#include <nxui/core/I18n.hpp>
#include <switch.h>
#ifdef SWITCHU_MENU
#include <switchu/control_cache.hpp>
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <fmt/format.h>

namespace {

std::string formatBytes(uint64_t bytes) {
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        double value = bytes / (1024.0 * 1024.0 * 1024.0);
        return fmt::format("{:.2f} GB", value);
    }
    if (bytes >= 1024ull * 1024ull) {
        double value = bytes / (1024.0 * 1024.0);
        return fmt::format("{:.1f} MB", value);
    }
    if (bytes >= 1024ull) {
        double value = bytes / 1024.0;
        return fmt::format("{:.1f} KB", value);
    }
    return fmt::format("{} B", bytes);
}

bool queryStorageSize(NcmStorageId storageId, uint64_t& total, uint64_t& freeSpace) {
#ifdef SWITCHU_HOMEBREW
    (void)storageId;
    total = 0;
    freeSpace = 0;
    return false;
#else
    s64 totalSize = 0;
    s64 freeSize  = 0;
    if (R_FAILED(nsGetStorageSize(storageId, &totalSize, &freeSize)))
        return false;
    if (totalSize < 0 || freeSize < 0)
        return false;
    total = static_cast<uint64_t>(totalSize);
    freeSpace = static_cast<uint64_t>(freeSize);
    return true;
#endif
}

uint64_t queryApplicationSize(uint64_t titleId) {
#ifdef SWITCHU_HOMEBREW
    (void)titleId;
    return 0;
#else
    if (titleId == 0)
        return 0;

    NsApplicationOccupiedSize occ{};
    if (R_FAILED(nsCalculateApplicationOccupiedSize(titleId, &occ)))
        return 0;

    uint64_t bestSize = 0;
    for (size_t offset = 0; offset + sizeof(uint64_t) <= sizeof(occ.unk_x0); offset += sizeof(uint64_t)) {
        uint64_t candidate = 0;
        std::memcpy(&candidate, &occ.unk_x0[offset], sizeof(candidate));
        if (candidate > bestSize && candidate < (1ull << 40)) {
            bestSize = candidate;
        }
    }

    return bestSize;
#endif
}

std::string storageLocationLabel(const nxui::I18n& i18n, u8 storageId);
std::string formatAppDetails(const std::string& location,
                             const std::string& sizeText,
                             const std::string& status);

std::string applicationStorageLocation(uint64_t titleId, const nxui::I18n& i18n) {
#ifdef SWITCHU_HOMEBREW
    (void)titleId;
    (void)i18n;
    return std::string();
#else
    if (titleId == 0)
        return std::string();

    NsApplicationContentMetaStatus statuses[64] = {};
    s32 count = 0;
    if (R_FAILED(nsListApplicationContentMetaStatus(titleId, 0, statuses, 64, &count)) || count <= 0)
        return std::string();

    for (int i = 0; i < count; ++i) {
        switch (static_cast<NcmStorageId>(statuses[i].storageID)) {
            case NcmStorageId_SdCard:
                return storageLocationLabel(i18n, statuses[i].storageID);
            case NcmStorageId_BuiltInUser:
                return storageLocationLabel(i18n, statuses[i].storageID);
            case NcmStorageId_BuiltInSystem:
                return storageLocationLabel(i18n, statuses[i].storageID);
            default:
                break;
        }
    }

    return std::string();
#endif
}

std::string formatAppOption(const std::string& title,
                            const std::string& location,
                            const std::string& sizeText,
                            const std::string& status) {
    std::string result = title;
    std::string detail = formatAppDetails(location, sizeText, status);
    if (!detail.empty())
        result += "  -  " + detail;
    return result;
}

std::string formatMessageWithTitle(const std::string& pattern, const std::string& title) {
    size_t pos = pattern.find("%s");
    if (pos == std::string::npos)
        return pattern;

    std::string fmtPattern = pattern;
    fmtPattern.replace(pos, 2, "{}");
    return fmt::format(fmt::runtime(fmtPattern), title);
}

std::string formatAppPreview(const std::string& title,
                             const std::string& location,
                             const std::string& sizeText) 
{
    std::string result = title;

    if (!location.empty())
        result += " — " + location;

    if (!sizeText.empty())
        result += " — " + sizeText;

    return result;
}


std::string formatAppDetails(const std::string& location,
                             const std::string& sizeText,
                             const std::string& status) {
    std::string result;
    if (!location.empty())
        result += location;
    if (!sizeText.empty()) {
        if (!result.empty()) result += " • ";
        result += sizeText;
    }
    if (!status.empty()) {
        if (!result.empty()) result += " • ";
        result += status;
    }
    return result;
}

enum class AppState {
    Installed,
    Corrupt,
    Unknown,
};

struct AppControlInfo {
    std::string title;
    AppState state;
};

AppControlInfo queryApplicationControlInfo(uint64_t titleId) {
    AppControlInfo info;

    if (titleId == 0) {
        info.title = "0000000000000000";
        info.state = AppState::Unknown;
        return info;
    }

#ifdef SWITCHU_HOMEBREW
    return info;
#endif

#ifdef SWITCHU_MENU
    switchu::control_cache::Meta meta{};
    if (switchu::control_cache::readMeta(titleId, meta)) {
        if (meta.name[0] != '\0')
            info.title = meta.name;
        info.state = AppState::Installed;
        if (!info.title.empty())
            return info;
    }
#endif

    info.title = fmt::format("{:016X}", titleId);
    info.state = AppState::Unknown;
    return info;
}

std::string titleForApplication(uint64_t titleId) {
    return queryApplicationControlInfo(titleId).title;
}

AppState queryApplicationState(uint64_t titleId) {
    return queryApplicationControlInfo(titleId).state;
}

std::string appStateLabel(const nxui::I18n& i18n, AppState state) {
    switch (state) {
        case AppState::Installed:
            return i18n.tr("settings.storage.state_installed", "Installed");
        case AppState::Corrupt:
            return i18n.tr("settings.storage.state_corrupt", "Corrupt");
        default:
            return i18n.tr("settings.storage.state_unknown", "Unknown");
    }
}

std::string storageLocationLabel(const nxui::I18n& i18n, u8 storageId) {
    switch (static_cast<NcmStorageId>(storageId)) {
        case NcmStorageId_BuiltInUser:
            return i18n.tr("settings.storage.location_internal", "Internal");
        case NcmStorageId_SdCard:
            return i18n.tr("settings.storage.location_sd", "microSD");
        case NcmStorageId_BuiltInSystem:
            return i18n.tr("settings.storage.location_system", "System");
        default:
            return i18n.tr("common.na", "N/A");
    }
}

}

SettingsScreen::Tab settings::tabs::StorageTab::build(SettingsScreen& screen) {
    using Tab = SettingsScreen::Tab;
    using SettingItem = SettingsScreen::SettingItem;
    using ItemType = SettingsScreen::ItemType;
    auto& i18n = nxui::I18n::instance();
    const auto buildStart = std::chrono::steady_clock::now();

    Tab t;
    t.name = i18n.tr("settings.tabs.storage", "Storage");

    uint64_t internalTotal = 0;
    uint64_t internalFree  = 0;
    bool internalOk = queryStorageSize(NcmStorageId_BuiltInUser, internalTotal, internalFree);
    uint64_t internalUsed = internalOk ? (internalTotal - internalFree) : 0;

    uint64_t sdTotal = 0;
    uint64_t sdFree  = 0;
    bool sdOk = queryStorageSize(NcmStorageId_SdCard, sdTotal, sdFree);
    uint64_t sdUsed = sdOk ? (sdTotal - sdFree) : 0;

    {
        // Side-by-side columns: System Memory | microSD, each with Cap/Used/Available.
        SettingItem deck;
        deck.label = i18n.tr("settings.storage.summary", "Storage");
        deck.type = ItemType::InfoDeck;
        deck.deckColumns = 3;
        deck.deckSideBySide = true;
        deck.deckEntries.reserve(8);

        {
            SettingsScreen::InfoDeckEntry h;
            h.label = i18n.tr("settings.storage.internal", "System Memory");
            h.header = true;
            h.progress = (internalOk && internalTotal > 0)
                ? float((double)internalUsed / (double)internalTotal) : -1.f;
            deck.deckEntries.push_back(std::move(h));
        }
        if (internalOk) {
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.capacity", "Capacity"), formatBytes(internalTotal)});
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.used", "Used"), formatBytes(internalUsed)});
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.available", "Available"), formatBytes(internalFree)});
        } else {
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.summary", "Summary"),
                i18n.tr("settings.storage.internal_unavailable",
                        "Unable to query internal storage.")});
        }

        {
            SettingsScreen::InfoDeckEntry h;
            h.label = i18n.tr("settings.storage.sd", "microSD Card");
            h.header = true;
            h.progress = (sdOk && sdTotal > 0)
                ? float((double)sdUsed / (double)sdTotal) : -1.f;
            deck.deckEntries.push_back(std::move(h));
        }
        if (sdOk) {
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.capacity", "Capacity"), formatBytes(sdTotal)});
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.used", "Used"), formatBytes(sdUsed)});
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.available", "Available"), formatBytes(sdFree)});
        } else {
            deck.deckEntries.push_back({
                i18n.tr("settings.storage.summary", "Summary"),
                i18n.tr("settings.storage.sd_unavailable",
                        "No microSD card detected or access denied.")});
        }
        t.items.push_back(std::move(deck));
    }

    struct AppEntry {
        uint64_t titleId = 0;
        std::string title;
        std::string location;
        std::string sizeText;
        AppState state = AppState::Unknown;
        bool detailsLoaded = false;
    };

    // Per-title nsCalculateApplicationOccupiedSize / content-meta walks are slow
    // at library scale (hundreds of titles). Build a fast shell from records,
    // then resolve name/location/size only for the selected title.
    auto ensureAppDetails = [&i18n](AppEntry& app) {
        if (app.detailsLoaded)
            return;
#ifndef SWITCHU_HOMEBREW
        auto controlInfo = queryApplicationControlInfo(app.titleId);
        if (!controlInfo.title.empty())
            app.title = std::move(controlInfo.title);
        app.state = controlInfo.state;
        app.location = applicationStorageLocation(app.titleId, i18n);
        const uint64_t sizeBytes = queryApplicationSize(app.titleId);
        if (sizeBytes > 0)
            app.sizeText = formatBytes(sizeBytes);
        else
            app.sizeText = i18n.tr("settings.storage.size_unknown", "Unknown size");
#else
        app.sizeText = i18n.tr("settings.storage.size_unknown", "Unknown size");
#endif
        app.detailsLoaded = true;
    };

    std::vector<AppEntry> apps;
#ifndef SWITCHU_HOMEBREW
    NsApplicationRecord records[1024] = {};
    s32 recordCount = 0;
    if (R_SUCCEEDED(nsListApplicationRecord(records, 1024, 0, &recordCount)) && recordCount > 0) {
        apps.reserve(static_cast<std::size_t>(recordCount));
        for (int i = 0; i < recordCount; ++i) {
            uint64_t titleId = records[i].application_id;
            if (titleId == 0)
                continue;

            // Shell only — 611× control_cache::readMeta was 3–4.5s on open
            // (Beruchan #251). Names resolve for the selected title below.
            AppEntry app;
            app.titleId = titleId;
            app.title = fmt::format("{:016X}", titleId);
            app.state = AppState::Installed;
            apps.push_back(std::move(app));
        }
    }
#endif

    std::sort(apps.begin(), apps.end(), [](const AppEntry& a, const AppEntry& b) {
        return a.titleId < b.titleId;
    });

    if (apps.empty()) {
        SettingItem it;
        it.label = i18n.tr("settings.storage.empty_library", "No installed games found");
        it.type = ItemType::Info;
#ifdef SWITCHU_HOMEBREW
        it.infoText = i18n.tr("settings.storage.homebrew_library_unavailable",
                              "Installed software management is unavailable in homebrew mode.");
#else
        it.infoText = "";
#endif
        t.items.push_back(std::move(it));
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - buildStart).count();
        DebugLog::log("[storage] shell built in %lldms titles=0",
                      static_cast<long long>(ms));
        return t;
    }

    auto selectedIndex = std::make_shared<int>(0);
    auto appsPtr = std::make_shared<std::vector<AppEntry>>(std::move(apps));
    ensureAppDetails((*appsPtr)[0]);
    t.items.reserve(t.items.size() + 7);

    auto& chooserSection = t.items.emplace_back();
    chooserSection.label = i18n.tr("settings.storage.manage_title", "Manage Software");
    chooserSection.type = ItemType::Section;

    auto& selector = t.items.emplace_back();
    selector.label = i18n.tr("settings.storage.select_game", "Installed Game");
    selector.type = ItemType::Selector;
    selector.description = formatAppDetails((*appsPtr)[0].location,
                                           (*appsPtr)[0].sizeText,
                                           appStateLabel(i18n, (*appsPtr)[0].state));
    selector.intVal = 0;
    selector.options.reserve(appsPtr->size());
    for (auto& app : *appsPtr) {
        // Unresolved titles stay as Title ID until selected (details load).
        selector.options.push_back(app.title);
    }

    auto& selectedDeck = t.items.emplace_back();
    selectedDeck.label = i18n.tr("settings.storage.details", "Details");
    selectedDeck.type = ItemType::InfoDeck;
    selectedDeck.deckEntries = {
        {
            i18n.tr("settings.storage.title_id", "Title ID"),
            fmt::format("{:016X}", (*appsPtr)[0].titleId)
        },
        {
            i18n.tr("settings.storage.details", "Details"),
            formatAppDetails((*appsPtr)[0].location,
                             (*appsPtr)[0].sizeText,
                             appStateLabel(i18n, (*appsPtr)[0].state))
        }
    };

    selector.onChange = [selectedIndex, appsPtr, ensureAppDetails, &i18n, &selector, &selectedDeck](SettingItem& self) {
        int newIndex = std::clamp(self.intVal, 0, (int)self.options.size() - 1);
        *selectedIndex = newIndex;
        auto& app = (*appsPtr)[newIndex];
        ensureAppDetails(app);
        if (newIndex >= 0 && newIndex < static_cast<int>(selector.options.size()))
            selector.options[static_cast<std::size_t>(newIndex)] = app.title;
        std::string details = formatAppDetails(app.location,
                                               app.sizeText,
                                               appStateLabel(i18n, app.state));
        selector.description = details;
        if (selectedDeck.deckEntries.size() >= 2) {
            selectedDeck.deckEntries[0].value = fmt::format("{:016X}", app.titleId);
            selectedDeck.deckEntries[1].value = details;
        }
    };

    auto& uninstall = t.items.emplace_back();
    uninstall.label = i18n.tr("settings.storage.uninstall_game", "Uninstall Selected Game");
    uninstall.buttonLabel = i18n.tr("button.uninstall", "Uninstall");
    uninstall.type = ItemType::Action;
    uninstall.destructive = true;
    uninstall.description = i18n.tr("settings.storage.uninstall_game_desc", "Permanently delete the selected title from the system.");
    uninstall.onChange = [&screen, appsPtr, selectedIndex, &i18n](SettingItem& /* self */) {
        int index = std::clamp(*selectedIndex, 0, (int)appsPtr->size() - 1);
        const auto app = (*appsPtr)[index];
        auto message = formatMessageWithTitle(
            i18n.tr("settings.storage.uninstall_confirm_msg", "Delete %s from the system?"),
            app.title);

        screen.requestDialog(
            i18n.tr("settings.storage.uninstall_confirm_title", "Uninstall Game"),
            message,
            {
                { i18n.tr("button.delete", "Delete"), [app, &screen]() {
                    if (screen.m_softwareDeleteCb)
                        screen.m_softwareDeleteCb(app.titleId, app.title);
                } },
                { i18n.tr("button.cancel", "Cancel"), []() {} }
            });
    };

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - buildStart).count();
    DebugLog::log("[storage] shell built in %lldms titles=%d",
                  static_cast<long long>(ms), (int)appsPtr->size());
    return t;
}
