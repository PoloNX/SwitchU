#include "FolderOptionsScreen.hpp"
#include "launcher/AppListLoader.hpp"
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>

namespace {

std::string lowerCopy(std::string text) {
    for (char& ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

int cmpName(const std::string& a, const std::string& b) {
    const std::string la = lowerCopy(a);
    const std::string lb = lowerCopy(b);
    if (la < lb) return -1;
    if (lb < la) return 1;
    return 0;
}

std::string ellipsize(nxui::Font* font, std::string text, float maxWidth) {
    if (!font || font->measure(text).x <= maxWidth)
        return text;
    while (!text.empty()) {
        text.pop_back();
        if (font->measure(text + "...").x <= maxWidth)
            return text + "...";
    }
    return "...";
}

} // namespace

void FolderOptionsScreen::setSoftwareCatalog(std::vector<SoftwareEntry> entries) {
    m_software = std::move(entries);
    m_softwarePlayStatsComplete = false;
    rebuildSoftwareView();
}

void FolderOptionsScreen::setSoftwareSortFilter(int sort, int filter, int origin) {
    m_softwareSort = std::clamp(sort, 0, 5);
    m_softwareFilter = std::clamp(filter, 0, 3);
    m_softwareOrigin = std::clamp(origin, 0, 2);
    m_softwarePlayStatsComplete = false;
    rebuildSoftwareView();
}

void FolderOptionsScreen::setSearchQuery(std::string query) {
    m_softwareSearch = std::move(query);
    m_softwareIndex = 0;
    m_softwareScrollRow = 0;
    rebuildSoftwareView();
}

void FolderOptionsScreen::refreshSoftwareMembership(
    std::uint32_t folderId, int memberCount, int capacity, bool folderFull,
    const std::function<bool(std::uint64_t)>& isMember) {
    if (folderId != 0 && m_folder.id != 0 && folderId != m_folder.id)
        return;
    m_folder.memberCount = memberCount;
    m_folder.itemCount = memberCount;
    m_folder.capacity = capacity;
    m_folder.folderFull = folderFull;
    if (isMember) {
        for (auto& entry : m_software)
            entry.member = isMember(entry.titleId);
    }
    rebuildSoftwareView();
}

void FolderOptionsScreen::applySoftwarePlayStats(
    const std::function<void(SoftwareEntry&)>& fill) {
    if (!fill)
        return;
    for (auto& entry : m_software)
        fill(entry);
    rebuildSoftwareView();
}

int FolderOptionsScreen::softwareCols() const {
    return isPortraitCanvas() ? 4 : 6;
}

namespace {

constexpr float kSoftwareGap = 6.f;
constexpr float kSoftwareRing = 2.f;
constexpr float kSoftwareCaptionH = 28.f;
constexpr int kSoftwareTargetRows = 4;

} // namespace

int FolderOptionsScreen::softwareVisibleRows() const {
    const nxui::Rect content = contentRect();
    const nxui::Rect grid = softwareGridRect(content);
    const float cell = softwareCellSize(content);
    const float stride = std::max(1.f, cell + kSoftwareGap);
    int rows = 0;
    while (true) {
        const float bottom = static_cast<float>(rows) * stride + cell + kSoftwareRing;
        if (bottom > grid.height + 0.01f)
            break;
        ++rows;
    }
    return std::max(1, rows);
}

nxui::Rect FolderOptionsScreen::softwareHeaderRect(const nxui::Rect& content) const {
    return {content.x + 12.f, content.y + 4.f, content.width - 24.f, 40.f};
}

nxui::Rect FolderOptionsScreen::softwareGridRect(const nxui::Rect& content) const {
    const nxui::Rect header = softwareHeaderRect(content);
    return {
        content.x + 12.f,
        header.bottom() + 6.f,
        content.width - 24.f,
        std::max(0.f, content.bottom() - header.bottom() - 6.f - kSoftwareCaptionH)
    };
}

float FolderOptionsScreen::softwareCellSize(const nxui::Rect& content) const {
    const nxui::Rect grid = softwareGridRect(content);
    const int cols = softwareCols();
    const float byWidth = (grid.width - kSoftwareGap * static_cast<float>(cols - 1))
        / static_cast<float>(std::max(1, cols));
    const float fourRowH = static_cast<float>(kSoftwareTargetRows) * byWidth
        + kSoftwareGap * static_cast<float>(kSoftwareTargetRows - 1) + kSoftwareRing;
    if (fourRowH <= grid.height + 0.01f)
        return std::max(1.f, byWidth);
    const float byHeight = (grid.height - kSoftwareGap * static_cast<float>(kSoftwareTargetRows - 1)
                            - kSoftwareRing)
        / static_cast<float>(kSoftwareTargetRows);
    return std::max(1.f, std::min(byWidth, byHeight));
}

nxui::Rect FolderOptionsScreen::softwareCellRect(const nxui::Rect& content,
                                                 int visibleIndex) const {
    const nxui::Rect grid = softwareGridRect(content);
    const int cols = softwareCols();
    const float cell = softwareCellSize(content);
    const float totalW = cell * static_cast<float>(cols)
        + kSoftwareGap * static_cast<float>(cols - 1);
    const float originX = grid.x + std::max(0.f, (grid.width - totalW) * 0.5f);
    const int col = visibleIndex % cols;
    const int row = visibleIndex / cols;
    return {
        originX + static_cast<float>(col) * (cell + kSoftwareGap),
        grid.y + static_cast<float>(row) * (cell + kSoftwareGap),
        cell,
        cell
    };
}

int FolderOptionsScreen::softwareHeaderButtonCount() const {
    return 4;
}

nxui::Rect FolderOptionsScreen::softwareHeaderButtonRect(const nxui::Rect& content,
                                                         int button) const {
    const nxui::Rect header = softwareHeaderRect(content);
    const int count = softwareHeaderButtonCount();
    const float gap = 8.f;
    const float w = (header.width - gap * static_cast<float>(count - 1))
        / static_cast<float>(std::max(1, count));
    return {
        header.x + static_cast<float>(button) * (w + gap),
        header.y + 2.f,
        w,
        36.f
    };
}

int FolderOptionsScreen::softwareMenuOptionCount() const {
    switch (m_softwareMenu) {
        case SoftwareMenu::Sort: return 6;
        case SoftwareMenu::Origin: return 3;
        case SoftwareMenu::Filter: return 4;
        default: return 0;
    }
}

nxui::Rect FolderOptionsScreen::softwareMenuRect(const nxui::Rect& content) const {
    if (m_softwareMenu == SoftwareMenu::None)
        return {};
    const int button = m_softwareMenu == SoftwareMenu::Sort ? 0
        : m_softwareMenu == SoftwareMenu::Origin ? 1 : 2;
    const nxui::Rect anchor = softwareHeaderButtonRect(content, button);
    constexpr float kOptH = 34.f;
    const int count = std::max(1, softwareMenuOptionCount());
    const float h = 12.f + kOptH * static_cast<float>(count);
    const float w = std::max(anchor.width, 168.f);
    float x = anchor.x;
    if (x + w > content.right() - 8.f)
        x = content.right() - 8.f - w;
    x = std::max(content.x + 8.f, x);
    float y = anchor.bottom() + 6.f;
    if (y + h > content.bottom() - 4.f)
        y = std::max(content.y + 4.f, anchor.y - 6.f - h);
    return {x, y, w, h};
}

nxui::Rect FolderOptionsScreen::softwareMenuOptionRect(const nxui::Rect& content,
                                                       int option) const {
    const nxui::Rect menu = softwareMenuRect(content);
    constexpr float kOptH = 34.f;
    return {
        menu.x + 6.f,
        menu.y + 6.f + kOptH * static_cast<float>(option),
        std::max(0.f, menu.width - 12.f),
        kOptH - 2.f
    };
}

void FolderOptionsScreen::rebuildSoftwareView() {
    ensureSoftwareMeta();
    m_softwareView.clear();
    m_softwareView.reserve(m_software.size());
    const std::string query = lowerCopy(m_softwareSearch);
    for (int i = 0; i < static_cast<int>(m_software.size()); ++i) {
        const auto& entry = m_software[static_cast<std::size_t>(i)];
        if (m_softwareOrigin == 1 && entry.homebrew)
            continue;
        if (m_softwareOrigin == 2 && !entry.homebrew)
            continue;
        if (m_softwareFilter == 1 && !entry.member)
            continue;
        if (m_softwareFilter == 2 && entry.member)
            continue;
        if (m_softwareFilter == 3 && entry.gameCard)
            continue;
        if (!query.empty()) {
            const bool nameHit = lowerCopy(entry.name).find(query) != std::string::npos;
            const bool pubHit = !entry.publisher.empty()
                && lowerCopy(entry.publisher).find(query) != std::string::npos;
            if (!nameHit && !pubHit)
                continue;
        }
        m_softwareView.push_back(i);
    }

    std::stable_sort(m_softwareView.begin(), m_softwareView.end(),
                     [this](int ia, int ib) {
        const auto& a = m_software[static_cast<std::size_t>(ia)];
        const auto& b = m_software[static_cast<std::size_t>(ib)];
        switch (m_softwareSort) {
            case 1:
                return cmpName(a.name, b.name) > 0;
            case 2:
                if (a.member != b.member)
                    return a.member > b.member;
                return cmpName(a.name, b.name) < 0;
            case 3:
                if (a.lastPlayedMinutes != b.lastPlayedMinutes)
                    return a.lastPlayedMinutes < b.lastPlayedMinutes;
                return cmpName(a.name, b.name) < 0;
            case 4:
                if (a.playtimeSeconds != b.playtimeSeconds)
                    return a.playtimeSeconds > b.playtimeSeconds;
                return cmpName(a.name, b.name) < 0;
            case 5: {
                const int pub = cmpName(a.publisher, b.publisher);
                if (pub != 0)
                    return pub < 0;
                return cmpName(a.name, b.name) < 0;
            }
            default:
                return cmpName(a.name, b.name) < 0;
        }
    });

    if (m_softwareHeaderIndex >= softwareHeaderButtonCount())
        m_softwareHeaderIndex = softwareHeaderButtonCount() - 1;
    if (m_softwareView.empty()) {
        m_softwareIndex = 0;
        m_softwareScrollRow = 0;
        return;
    }
    m_softwareIndex = std::clamp(m_softwareIndex, 0,
                                 static_cast<int>(m_softwareView.size()) - 1);
    const int cols = softwareCols();
    const int rows = softwareVisibleRows();
    const int focusRow = m_softwareIndex / cols;
    if (focusRow < m_softwareScrollRow)
        m_softwareScrollRow = focusRow;
    if (focusRow >= m_softwareScrollRow + rows)
        m_softwareScrollRow = focusRow - rows + 1;
    const int maxScroll = std::max(0,
        (static_cast<int>(m_softwareView.size()) + cols - 1) / cols - rows);
    m_softwareScrollRow = std::clamp(m_softwareScrollRow, 0, maxScroll);
}

bool FolderOptionsScreen::softwarePlayStatsPending() const {
    const bool needLastPlayed = m_softwareSort == 3;
    const bool needPlaytime = m_softwareSort == 4;
    if (!needLastPlayed && !needPlaytime)
        return false;
    for (const auto& entry : m_software) {
        if (needLastPlayed && !entry.lastPlayedLoaded)
            return true;
        if (needPlaytime && !entry.playtimeLoaded)
            return true;
    }
    return false;
}

void FolderOptionsScreen::pumpSoftwarePlayStats() {
    if (!softwarePlayStatsPending() || !m_softwareNeedPlayStatsCb) {
        m_softwarePlayStatsComplete = !softwarePlayStatsPending();
        return;
    }
    m_softwareNeedPlayStatsCb(m_softwareSort == 3, m_softwareSort == 4);
    m_softwarePlayStatsComplete = !softwarePlayStatsPending();
}

void FolderOptionsScreen::ensureSoftwareMeta() {
    const bool needPublisher = m_softwareSort == 5 || !m_softwareSearch.empty();
    if (!needPublisher || !m_softwareNeedPublisherCb)
        return;
    int loaded = 0;
    for (auto& entry : m_software) {
        if (entry.publisherLoaded)
            continue;
        m_softwareNeedPublisherCb(entry);
        if (++loaded >= 24)
            break;
    }
}

void FolderOptionsScreen::pumpSoftwareThumbs() {
    if (!m_gpu || !m_renderer)
        return;

    for (auto it = m_softwareThumbLoads.begin(); it != m_softwareThumbLoads.end();) {
        if (!it->second.done.valid()
            || it->second.done.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        try {
            it->second.done.get();
        } catch (...) {
        }
        const std::uint64_t titleId = it->first;
        std::vector<std::uint8_t> bytes = it->second.bytes ? *it->second.bytes
                                                          : std::vector<std::uint8_t>{};
        it = m_softwareThumbLoads.erase(it);
        if (bytes.empty() || m_softwareThumbs.count(titleId))
            continue;
        auto texture = std::make_unique<nxui::Texture>();
        if (!texture->loadFromMemory(*m_gpu, *m_renderer, bytes.data(), bytes.size(), 96))
            continue;
        m_softwareThumbs.emplace(titleId, std::move(texture));
    }

    if (!m_threadPool)
        return;
    if (m_softwareThumbLoads.size() >= 2)
        return;

    const int cols = softwareCols();
    const int rows = softwareVisibleRows();
    const int start = m_softwareScrollRow * cols;
    const int end = std::min(static_cast<int>(m_softwareView.size()),
                             start + (rows + 1) * cols);
    for (int view = std::max(0, start - cols); view < end; ++view) {
        if (m_softwareThumbLoads.size() >= 2)
            break;
        const auto& entry = m_software[static_cast<std::size_t>(
            m_softwareView[static_cast<std::size_t>(view)])];
        if (m_softwareThumbs.count(entry.titleId)
            || m_softwareThumbLoads.count(entry.titleId))
            continue;
        const std::uint64_t titleId = entry.titleId;
        SoftwareThumbLoad load;
        load.bytes = std::make_shared<std::vector<std::uint8_t>>();
        auto bytes = load.bytes;
        load.done = m_threadPool->submit([bytes, titleId]() {
            *bytes = AppListLoader::loadIconData(titleId, false, 1, 1);
        });
        m_softwareThumbLoads.emplace(titleId, std::move(load));
    }
}

void FolderOptionsScreen::evictSoftwareThumbs() {
    constexpr std::size_t kMaxThumbs = 48;
    if (m_softwareThumbs.size() <= kMaxThumbs)
        return;
    const int cols = softwareCols();
    const int rows = softwareVisibleRows();
    const int start = std::max(0, (m_softwareScrollRow - 1) * cols);
    const int end = std::min(static_cast<int>(m_softwareView.size()),
                             (m_softwareScrollRow + rows + 1) * cols);
    std::unordered_map<std::uint64_t, bool> keep;
    for (int view = start; view < end; ++view) {
        keep[m_software[static_cast<std::size_t>(
            m_softwareView[static_cast<std::size_t>(view)])].titleId] = true;
    }
    if (m_gpu)
        m_gpu->waitIdle();
    for (auto it = m_softwareThumbs.begin(); it != m_softwareThumbs.end();) {
        if (keep.count(it->first)) {
            ++it;
            continue;
        }
        it = m_softwareThumbs.erase(it);
        if (m_softwareThumbs.size() <= kMaxThumbs)
            break;
    }
}

void FolderOptionsScreen::enterSoftwareContent() {
    m_focusArea = FocusArea::Content;
    if (m_softwareView.empty())
        m_softwareFocus = SoftwareFocus::Header;
    else if (m_softwareFocus != SoftwareFocus::Header)
        m_softwareFocus = SoftwareFocus::Grid;
}

void FolderOptionsScreen::setSoftwareSort(int sort) {
    m_softwareSort = std::clamp(sort, 0, 5);
    m_softwarePlayStatsComplete = false;
    if (m_softwareSortCb)
        m_softwareSortCb(m_softwareSort);
    rebuildSoftwareView();
}

void FolderOptionsScreen::setSoftwareFilter(int filter) {
    m_softwareFilter = std::clamp(filter, 0, 3);
    m_softwareIndex = 0;
    m_softwareScrollRow = 0;
    if (m_softwareFilterCb)
        m_softwareFilterCb(m_softwareFilter);
    rebuildSoftwareView();
}

void FolderOptionsScreen::setSoftwareOrigin(int origin) {
    m_softwareOrigin = std::clamp(origin, 0, 2);
    m_softwareIndex = 0;
    m_softwareScrollRow = 0;
    if (m_softwareOriginCb)
        m_softwareOriginCb(m_softwareOrigin);
    rebuildSoftwareView();
}

void FolderOptionsScreen::openSoftwareMenu(SoftwareMenu menu) {
    if (m_softwareMenu == menu) {
        closeSoftwareMenu();
        return;
    }
    m_softwareMenu = menu;
    m_focusArea = FocusArea::Content;
    m_softwareFocus = SoftwareFocus::Header;
    m_softwareHeaderIndex = menu == SoftwareMenu::Sort ? 0
        : menu == SoftwareMenu::Origin ? 1 : 2;
    if (menu == SoftwareMenu::Sort)
        m_softwareMenuHover = std::clamp(m_softwareSort, 0, 5);
    else if (menu == SoftwareMenu::Origin)
        m_softwareMenuHover = std::clamp(m_softwareOrigin, 0, 2);
    else
        m_softwareMenuHover = std::clamp(m_softwareFilter, 0, 3);
}

void FolderOptionsScreen::closeSoftwareMenu() {
    m_softwareMenu = SoftwareMenu::None;
    m_softwareMenuHover = 0;
}

void FolderOptionsScreen::applySoftwareMenu() {
    const int hover = m_softwareMenuHover;
    const SoftwareMenu menu = m_softwareMenu;
    closeSoftwareMenu();
    if (menu == SoftwareMenu::Sort)
        setSoftwareSort(hover);
    else if (menu == SoftwareMenu::Origin)
        setSoftwareOrigin(hover);
    else if (menu == SoftwareMenu::Filter)
        setSoftwareFilter(hover);
}

void FolderOptionsScreen::requestSoftwareSearch() {
    auto& i18n = nxui::I18n::instance();
    requestTextEntry(i18n.tr("hint.search", "Search"),
                     i18n.tr("folder.software_search_guide", "Search software"),
                     m_softwareSearch, 64,
                     [this](const std::string& query) { setSearchQuery(query); });
}

void FolderOptionsScreen::clearSoftwareSearch() {
    if (m_softwareSearch.empty())
        return;
    setSearchQuery({});
}

bool FolderOptionsScreen::toggleFocusedSoftware() {
    if (m_softwareView.empty() || !m_softwareToggleCb)
        return false;
    const int src = m_softwareView[static_cast<std::size_t>(m_softwareIndex)];
    auto& entry = m_software[static_cast<std::size_t>(src)];
    const bool wantMember = !entry.member;
    if (wantMember && m_folder.folderFull)
        return false;
    if (!m_softwareToggleCb(entry.titleId, wantMember))
        return false;
    return true;
}

void FolderOptionsScreen::drawCustomContent(nxui::Renderer& ren, const nxui::Rect&,
                                            const nxui::Rect& content, float opacity) {
    if (!m_theme || !m_smallFont)
        return;
    auto& i18n = nxui::I18n::instance();
    const char* sortFallback[] = {
        "A - Z", "Z - A", "Selected", "Recent", "Playtime", "Publisher"
    };
    m_softwareSort = std::clamp(m_softwareSort, 0, 5);
    m_softwareFilter = std::clamp(m_softwareFilter, 0, 3);
    m_softwareOrigin = std::clamp(m_softwareOrigin, 0, 2);
    const char* sortKeys[] = {
        "folder.software_sort_az", "folder.software_sort_za",
        "folder.software_sort_selected", "folder.software_sort_last",
        "folder.software_sort_playtime", "folder.software_sort_publisher"
    };
    const char* filterFallback[] = {
        "All", "In folder", "Not in", "Downloaded"
    };
    const char* filterKeys[] = {
        "folder.software_filter_all", "folder.software_filter_in",
        "folder.software_filter_out", "folder.software_filter_downloaded"
    };
    const char* originFallback[] = { "All types", "Official", "Homebrew" };
    const char* originKeys[] = {
        "folder.software_origin_all", "folder.software_origin_official",
        "folder.software_origin_homebrew"
    };
    const std::string labels[] = {
        i18n.tr(sortKeys[m_softwareSort], sortFallback[m_softwareSort]),
        i18n.tr(originKeys[m_softwareOrigin], originFallback[m_softwareOrigin]),
        i18n.tr(filterKeys[m_softwareFilter], filterFallback[m_softwareFilter]),
        i18n.tr("hint.search", "Search"),
    };
    for (int i = 0; i < softwareHeaderButtonCount(); ++i) {
        const nxui::Rect btn = softwareHeaderButtonRect(content, i);
        const bool focused = m_focusArea == FocusArea::Content
            && m_softwareFocus == SoftwareFocus::Header
            && m_softwareHeaderIndex == i;
        const bool menuOpen = (i == 0 && m_softwareMenu == SoftwareMenu::Sort)
            || (i == 1 && m_softwareMenu == SoftwareMenu::Origin)
            || (i == 2 && m_softwareMenu == SoftwareMenu::Filter);
        ren.drawRoundedRect(btn, m_theme->panelBase.withAlpha(
            ((focused || menuOpen) ? 0.92f : 0.72f) * opacity), 10.f);
        ren.drawRoundedRectOutline(btn, m_theme->panelBorder.withAlpha(0.28f * opacity),
                                   10.f, 1.f);
        const std::string text = ellipsize(m_smallFont, labels[i], btn.width - 12.f);
        const float tw = m_smallFont->measure(text).x;
        ren.drawText(text,
                     {btn.x + (btn.width - tw) * 0.5f, btn.y + 8.f},
                     m_smallFont, m_theme->textPrimary.withAlpha(opacity), 0.78f);
    }

    const nxui::Rect grid = softwareGridRect(content);
    ren.pushClipRect(grid);
    const int cols = softwareCols();
    const int rows = softwareVisibleRows();
    const int start = m_softwareScrollRow * cols;
    const int visible = rows * cols;
    for (int local = 0; local < visible; ++local) {
        const int view = start + local;
        if (view >= static_cast<int>(m_softwareView.size()))
            break;
        const auto& entry = m_software[static_cast<std::size_t>(
            m_softwareView[static_cast<std::size_t>(view)])];
        const nxui::Rect cell = softwareCellRect(content, local);
        const bool blocked = !entry.member && m_folder.folderFull;
        const float dim = blocked ? 0.38f : (entry.member ? 0.52f : 1.f);
        auto thumbIt = m_softwareThumbs.find(entry.titleId);
        if (thumbIt != m_softwareThumbs.end() && thumbIt->second
            && thumbIt->second->valid()) {
            ren.drawTextureRounded(thumbIt->second.get(), cell.shrunk(3.f), 10.f,
                                   nxui::Color::white().withAlpha(opacity * dim));
        } else {
            ren.drawRoundedRect(cell.shrunk(3.f),
                                m_theme->panelBorder.withAlpha(0.18f * opacity), 10.f);
        }
        if (entry.member) {
            ren.drawRoundedRect(cell.shrunk(3.f),
                                nxui::Color(0.f, 0.f, 0.f, 0.28f * opacity), 10.f);
            const nxui::Rect badge{cell.right() - 24.f, cell.y + 5.f, 18.f, 18.f};
            ren.drawRoundedRect(badge, nxui::Color(0.18f, 0.72f, 0.38f, 0.96f * opacity), 9.f);
            ren.drawRoundedRect({badge.x + 4.f, badge.y + 9.f, 4.f, 2.2f},
                                nxui::Color::white().withAlpha(opacity), 1.f);
            ren.drawRoundedRect({badge.x + 6.5f, badge.y + 6.f, 7.5f, 2.2f},
                                nxui::Color::white().withAlpha(opacity), 1.f);
        }
    }
    ren.popClipRect();

    std::string caption;
    if (!m_softwareSearch.empty() && m_softwareFocus != SoftwareFocus::Grid) {
        caption = i18n.tr("hint.search", "Search") + ": " + m_softwareSearch;
    } else if (!m_softwareView.empty() && m_softwareFocus == SoftwareFocus::Grid) {
        const auto& entry = m_software[static_cast<std::size_t>(
            m_softwareView[static_cast<std::size_t>(m_softwareIndex)])];
        caption = entry.name;
        if (entry.member)
            caption += "  ·  " + i18n.tr("folder.software_in_folder", "In folder");
        else if (m_folder.folderFull)
            caption += "  ·  " + i18n.tr("game.folders.full_desc", "Folder is full.");
    } else if (m_softwareView.empty()) {
        caption = i18n.tr("folder.software_empty", "No software matches this filter.");
    }
    if (softwarePlayStatsPending()) {
        caption = i18n.tr("folder.software_loading", "Loading play history...");
    }

    char countBuf[64]{};
    std::snprintf(countBuf, sizeof(countBuf), "%d / %d",
                  m_folder.memberCount, std::max(0, m_folder.capacity));
    const float captionY = content.bottom() - 24.f;
    const float countScale = 0.78f;
    const float countW = m_smallFont->measure(countBuf).x * countScale;
    if (caption.empty() || !m_smallFont) {
        ren.drawText(countBuf,
                     {content.x + (content.width - countW) * 0.5f, captionY + 1.f},
                     m_smallFont, m_theme->textSecondary.withAlpha(opacity), countScale);
    } else {
        ren.drawText(countBuf, {content.right() - 14.f - countW, captionY + 1.f},
                     m_smallFont, m_theme->textSecondary.withAlpha(opacity), countScale);
        const float nameMax = std::max(40.f, content.width - 36.f - countW - 18.f);
        const std::string text = ellipsize(m_smallFont, caption, nameMax);
        const float tw = m_smallFont->measure(text).x * 0.86f;
        float nameX = content.x + (content.width - tw) * 0.5f;
        const float countLeft = content.right() - 14.f - countW;
        if (nameX + tw > countLeft - 10.f)
            nameX = std::max(content.x + 14.f, countLeft - 10.f - tw);
        ren.drawText(text, {nameX, captionY},
                     m_smallFont, m_theme->textPrimary.withAlpha(opacity), 0.86f);
    }

    if (m_softwareMenu != SoftwareMenu::None) {
        const nxui::Rect menu = softwareMenuRect(content);
        const nxui::Color bg = m_theme->mode == nxui::ThemeMode::Dark
            ? nxui::Color::lerp(m_theme->panelBase, nxui::Color(0.055f, 0.060f, 0.075f, 1.f), 0.36f)
                .withAlpha(0.96f * opacity)
            : nxui::Color::lerp(m_theme->panelBase, nxui::Color(0.98f, 0.985f, 1.f, 1.f), 0.30f)
                .withAlpha(0.97f * opacity);
        ren.drawRoundedRect({menu.x, menu.y + 5.f, menu.width, menu.height},
                            nxui::Color::black().withAlpha(0.14f * opacity), 14.f);
        ren.drawRoundedRect(menu, bg, 14.f);
        ren.drawRoundedRectOutline(menu, m_theme->panelBorder.withAlpha(0.70f * opacity),
                                   14.f, 1.4f);
        const int count = softwareMenuOptionCount();
        const int current = m_softwareMenu == SoftwareMenu::Sort ? m_softwareSort
            : m_softwareMenu == SoftwareMenu::Origin ? m_softwareOrigin
            : m_softwareFilter;
        for (int i = 0; i < count; ++i) {
            const nxui::Rect row = softwareMenuOptionRect(content, i);
            if (i == current) {
                ren.drawRoundedRect(row, m_theme->panelHighlight.withAlpha(0.08f * opacity), 10.f);
            }
            if (i == m_softwareMenuHover) {
                ren.drawRoundedRect(row, m_theme->cursorNormal.withAlpha(0.22f * opacity), 10.f);
                ren.drawRoundedRectOutline(row, m_theme->cursorNormal.withAlpha(0.46f * opacity),
                                           10.f, 1.2f);
            }
            std::string option;
            if (m_softwareMenu == SoftwareMenu::Sort)
                option = i18n.tr(sortKeys[i], sortFallback[i]);
            else if (m_softwareMenu == SoftwareMenu::Origin)
                option = i18n.tr(originKeys[i], originFallback[i]);
            else
                option = i18n.tr(filterKeys[i], filterFallback[i]);
            option = ellipsize(m_smallFont, option, row.width - 16.f);
            const nxui::Color tc = (i == current ? m_theme->textPrimary : m_theme->textSecondary)
                .withAlpha(opacity);
            ren.drawText(option, {row.x + 10.f, row.y + 6.f}, m_smallFont, tc, 0.80f);
        }
    }
}

void FolderOptionsScreen::updateCustomContent(float) {
    pumpSoftwarePlayStats();
    if (!usesCustomContentLayout())
        return;
    rebuildSoftwareView();
    pumpSoftwareThumbs();
    evictSoftwareThumbs();
    if (m_focusArea != FocusArea::Content && !softwareDropdownActive())
        return;
    const nxui::Rect content = contentRect();
    if (softwareDropdownActive()) {
        const int hover = std::clamp(m_softwareMenuHover, 0,
                                     std::max(0, softwareMenuOptionCount() - 1));
        m_focusCursor.moveTo(softwareMenuOptionRect(content, hover).expanded(1.f),
                             10.f, 0.08f);
        return;
    }
    if (m_softwareFocus == SoftwareFocus::Header) {
        m_softwareHeaderIndex = std::clamp(m_softwareHeaderIndex, 0,
                                           softwareHeaderButtonCount() - 1);
        m_focusCursor.moveTo(
            softwareHeaderButtonRect(content, m_softwareHeaderIndex).expanded(2.f),
            16.f, 0.08f);
        return;
    }
    if (m_softwareView.empty())
        return;
    const int cols = softwareCols();
    const int local = m_softwareIndex - m_softwareScrollRow * cols;
    if (local < 0)
        return;
    nxui::Rect cursor = softwareCellRect(content, local).expanded(2.f);
    const nxui::Rect grid = softwareGridRect(content);
    const float left = std::max(cursor.x, grid.x);
    const float top = std::max(cursor.y, grid.y);
    const float right = std::min(cursor.right(), grid.right());
    const float bottom = std::min(cursor.bottom(), grid.bottom());
    if (right > left && bottom > top)
        cursor = {left, top, right - left, bottom - top};
    m_focusCursor.moveTo(cursor, 16.f, 0.08f);
}

nxui::Rect FolderOptionsScreen::focusCursorClipRect(const nxui::Rect& panel) const {
    if (softwareDropdownActive())
        return contentRect(panel);
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content
        && m_softwareFocus == SoftwareFocus::Grid)
        return softwareGridRect(contentRect(panel));
    return TabbedOverlayScreen::focusCursorClipRect(panel);
}

bool FolderOptionsScreen::handleCustomPressX() {
    if (!usesCustomContentLayout())
        return false;
    requestSoftwareSearch();
    if (m_activateSfxCb) m_activateSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomPressY() {
    if (!usesCustomContentLayout())
        return false;
    openSoftwareMenu(SoftwareMenu::Sort);
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomPressZL() {
    if (!usesCustomContentLayout())
        return false;
    openSoftwareMenu(SoftwareMenu::Filter);
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomPressZR() {
    if (!usesCustomContentLayout())
        return false;
    openSoftwareMenu(SoftwareMenu::Origin);
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomPressPlus() {
    if (!usesCustomContentLayout() || m_softwareSearch.empty())
        return false;
    clearSoftwareSearch();
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomPressA() {
    if (!usesCustomContentLayout())
        return false;
    if (m_focusArea == FocusArea::Tabs) {
        enterSoftwareContent();
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    if (m_softwareFocus == SoftwareFocus::Header) {
        if (m_softwareHeaderIndex == 0)
            openSoftwareMenu(SoftwareMenu::Sort);
        else if (m_softwareHeaderIndex == 1)
            openSoftwareMenu(SoftwareMenu::Origin);
        else if (m_softwareHeaderIndex == 2)
            openSoftwareMenu(SoftwareMenu::Filter);
        else
            requestSoftwareSearch();
        if (m_activateSfxCb) m_activateSfxCb();
        return true;
    }
    if (toggleFocusedSoftware()) {
        if (m_toggleSfxCb) m_toggleSfxCb(true);
    }
    return true;
}

bool FolderOptionsScreen::handleCustomPressB() {
    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;
    m_focusArea = FocusArea::Tabs;
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomNavUp() {
    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;
    if (m_softwareFocus == SoftwareFocus::Header) {
        m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    const int cols = softwareCols();
    if (m_softwareIndex >= cols) {
        m_softwareIndex -= cols;
        rebuildSoftwareView();
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    m_softwareFocus = SoftwareFocus::Header;
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomNavDown() {
    if (!usesCustomContentLayout())
        return false;
    if (m_focusArea == FocusArea::Tabs) {
        if (!useTopTabRail())
            return false;
        enterSoftwareContent();
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    if (m_softwareFocus == SoftwareFocus::Header) {
        if (!m_softwareView.empty())
            m_softwareFocus = SoftwareFocus::Grid;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    const int next = m_softwareIndex + softwareCols();
    if (next < static_cast<int>(m_softwareView.size())) {
        m_softwareIndex = next;
        rebuildSoftwareView();
        if (m_navSfxCb) m_navSfxCb();
    }
    return true;
}

bool FolderOptionsScreen::handleCustomNavLeft() {
    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;
    if (m_softwareFocus == SoftwareFocus::Header) {
        if (m_softwareHeaderIndex > 0)
            --m_softwareHeaderIndex;
        else {
            m_focusArea = FocusArea::Tabs;
        }
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    if (m_softwareIndex % softwareCols() == 0) {
        if (!useTopTabRail())
            m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    --m_softwareIndex;
    rebuildSoftwareView();
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomNavRight() {
    if (!usesCustomContentLayout())
        return false;
    if (m_focusArea == FocusArea::Tabs) {
        if (useTopTabRail())
            return false;
        enterSoftwareContent();
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    if (m_softwareFocus == SoftwareFocus::Header) {
        m_softwareHeaderIndex = std::min(m_softwareHeaderIndex + 1,
                                         softwareHeaderButtonCount() - 1);
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    if (m_softwareView.empty())
        return true;
    const int cols = softwareCols();
    if (m_softwareIndex % cols != cols - 1
        && m_softwareIndex + 1 < static_cast<int>(m_softwareView.size())) {
        ++m_softwareIndex;
        rebuildSoftwareView();
        if (m_navSfxCb) m_navSfxCb();
    }
    return true;
}

void FolderOptionsScreen::handleModalButton(nxui::Button button) {
    if (!softwareDropdownActive())
        return;
    if (button == nxui::Button::A) {
        applySoftwareMenu();
        if (m_activateSfxCb) m_activateSfxCb();
        return;
    }
    if (button == nxui::Button::B) {
        closeSoftwareMenu();
        if (m_navSfxCb) m_navSfxCb();
    }
}

void FolderOptionsScreen::handleModalDirection(nxui::FocusDirection direction) {
    if (!softwareDropdownActive())
        return;
    const int count = softwareMenuOptionCount();
    if (count <= 0)
        return;
    if (direction == nxui::FocusDirection::UP)
        m_softwareMenuHover = (m_softwareMenuHover + count - 1) % count;
    else if (direction == nxui::FocusDirection::DOWN)
        m_softwareMenuHover = (m_softwareMenuHover + 1) % count;
    else
        return;
    if (m_navSfxCb) m_navSfxCb();
}

bool FolderOptionsScreen::handleModalTouch(nxui::Input& input) {
    if (!softwareDropdownActive() || !input.touchUp())
        return softwareDropdownActive();
    const nxui::Rect content = contentRect();
    const float x = input.touchX();
    const float y = input.touchY();
    const int count = softwareMenuOptionCount();
    for (int i = 0; i < count; ++i) {
        if (!softwareMenuOptionRect(content, i).contains(x, y))
            continue;
        m_softwareMenuHover = i;
        applySoftwareMenu();
        if (m_activateSfxCb) m_activateSfxCb();
        return true;
    }
    if (softwareMenuRect(content).contains(x, y))
        return true;
    closeSoftwareMenu();
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool FolderOptionsScreen::handleCustomTouch(nxui::Input& input, const nxui::Rect&,
                                            const nxui::Rect&,
                                            const nxui::Rect& content) {
    if (!usesCustomContentLayout() || !input.touchUp())
        return false;
    const float x = input.touchX();
    const float y = input.touchY();
    for (int i = 0; i < softwareHeaderButtonCount(); ++i) {
        if (!softwareHeaderButtonRect(content, i).contains(x, y))
            continue;
        m_focusArea = FocusArea::Content;
        m_softwareFocus = SoftwareFocus::Header;
        m_softwareHeaderIndex = i;
        handleCustomPressA();
        return true;
    }
    const int cols = softwareCols();
    const int rows = softwareVisibleRows();
    const int start = m_softwareScrollRow * cols;
    for (int local = 0; local < rows * cols; ++local) {
        const int view = start + local;
        if (view >= static_cast<int>(m_softwareView.size()))
            break;
        if (!softwareCellRect(content, local).contains(x, y))
            continue;
        m_focusArea = FocusArea::Content;
        m_softwareFocus = SoftwareFocus::Grid;
        m_softwareIndex = view;
        toggleFocusedSoftware();
        return true;
    }
    return content.contains(x, y);
}

std::string FolderOptionsScreen::currentAccessibilitySummary() const {
    if (softwareDropdownActive()) {
        auto& i18n = nxui::I18n::instance();
        const int hover = std::clamp(m_softwareMenuHover, 0,
                                     std::max(0, softwareMenuOptionCount() - 1));
        if (m_softwareMenu == SoftwareMenu::Sort) {
            const char* keys[] = {
                "folder.software_sort_az", "folder.software_sort_za",
                "folder.software_sort_selected", "folder.software_sort_last",
                "folder.software_sort_playtime", "folder.software_sort_publisher"
            };
            const char* fallback[] = {
                "A - Z", "Z - A", "Selected", "Recent", "Playtime", "Publisher"
            };
            return i18n.tr(keys[hover], fallback[hover]);
        }
        if (m_softwareMenu == SoftwareMenu::Origin) {
            const char* keys[] = {
                "folder.software_origin_all", "folder.software_origin_official",
                "folder.software_origin_homebrew"
            };
            const char* fallback[] = { "All types", "Official", "Homebrew" };
            return i18n.tr(keys[hover], fallback[hover]);
        }
        const char* keys[] = {
            "folder.software_filter_all", "folder.software_filter_in",
            "folder.software_filter_out", "folder.software_filter_downloaded"
        };
        const char* fallback[] = { "All", "In folder", "Not in", "Downloaded" };
        return i18n.tr(keys[hover], fallback[hover]);
    }
    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return TabbedOverlayScreen::currentAccessibilitySummary();
    auto& i18n = nxui::I18n::instance();
    if (m_softwareFocus == SoftwareFocus::Header) {
        if (m_softwareHeaderIndex == 0)
            return i18n.tr("folder.software_sort", "Sort software");
        if (m_softwareHeaderIndex == 1)
            return i18n.tr("folder.software_origin", "Official or homebrew");
        if (m_softwareHeaderIndex == 2)
            return i18n.tr("folder.software_filter", "Filter software");
        return i18n.tr("hint.search", "Search");
    }
    if (m_softwareView.empty())
        return i18n.tr("folder.software_empty", "No software matches this filter.");
    const auto& entry = m_software[static_cast<std::size_t>(
        m_softwareView[static_cast<std::size_t>(
            std::clamp(m_softwareIndex, 0, static_cast<int>(m_softwareView.size()) - 1))])];
    std::string summary = entry.name;
    summary += entry.member
        ? ". " + i18n.tr("folder.software_in_folder", "In folder")
        : ". " + i18n.tr("folder.software_not_in_folder", "Not in folder");
    return summary;
}
