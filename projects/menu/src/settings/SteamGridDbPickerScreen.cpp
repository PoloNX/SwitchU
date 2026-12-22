#include "SteamGridDbPickerScreen.hpp"

#include "steamgriddb/ArtworkLocal.hpp"
#include "steamgriddb/ArtworkSlots.hpp"
#include "themeshop/ThemeHttp.hpp"
#include "widgets/ActionButtonStyle.hpp"

#include <nxui/core/I18n.hpp>
#include <nxui/core/ImageDecode.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/third_party/stb/stb_image.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

namespace {
// Landscape game list: six rows fit without overflowing the panel footer.
constexpr int kGameListVisible = 6;
constexpr int kPortraitGameListVisible = 10;

std::vector<std::string> wrapLines(nxui::Font* font, const std::string& text,
                                   float maxWidth, float scale) {
    std::vector<std::string> lines;
    if (!font || text.empty() || maxWidth <= 1.f) {
        if (!text.empty()) lines.push_back(text);
        return lines;
    }

    std::string word;
    std::string line;
    auto flushWord = [&]() {
        if (word.empty()) return;
        const std::string candidate = line.empty() ? word : (line + " " + word);
        if (font->measure(candidate).x * scale <= maxWidth || line.empty()) {
            line = candidate;
        } else {
            lines.push_back(line);
            line = word;
        }
        word.clear();
    };

    for (char ch : text) {
        if (ch == '\n') {
            flushWord();
            lines.push_back(line);
            line.clear();
            continue;
        }
        if (ch == ' ' || ch == '\t') {
            flushWord();
            continue;
        }
        word.push_back(ch);
    }
    flushWord();
    if (!line.empty() || lines.empty())
        lines.push_back(line);
    return lines;
}

bool looksLikeTransportError(const std::string& message) {
    std::string lower = message;
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower.find("https failed") != std::string::npos
        || lower.find("couldn't reach steamgriddb") != std::string::npos
        || lower.find("console clock") != std::string::npos
        || lower.find("ssl") != std::string::npos
        || lower.find("certificate") != std::string::npos;
}
}

SteamGridDbPickerScreen::SteamGridDbPickerScreen(nxui::GpuDevice& gpu,
                                                 nxui::Renderer& renderer,
                                                 nxui::ThreadPool& threadPool)
    : m_gpu(gpu), m_renderer(renderer), m_threadPool(threadPool) {
    setRect({0.f, 0.f, m_canvasW, m_canvasH});
    setVisible(false);
    setFocusable(true);
    setFrameworkTouchEnabled(false);

    auto addDirection = [this](nxui::Button button, int dx, int dy) {
        addAction(static_cast<std::uint64_t>(button), [this, dx, dy]() {
            moveSelection(dx, dy);
        });
    };
    addDirection(nxui::Button::DLeft, -1, 0);
    addDirection(nxui::Button::LStickL, -1, 0);
    addDirection(nxui::Button::DRight, 1, 0);
    addDirection(nxui::Button::LStickR, 1, 0);
    addDirection(nxui::Button::DUp, 0, -1);
    addDirection(nxui::Button::LStickU, 0, -1);
    addDirection(nxui::Button::DDown, 0, 1);
    addDirection(nxui::Button::LStickD, 0, 1);
    addAction(static_cast<std::uint64_t>(nxui::Button::A), [this]() { activateSelection(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::X), [this]() {
        if (m_source == Source::SteamGridDb && m_searchCb) m_searchCb();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::B), [this]() { goBack(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::L), [this]() {
        selectTab(activeTab() - 1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::R), [this]() {
        selectTab(activeTab() + 1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::Y), [this]() { cycleKind(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZL), [this]() { adjustZoom(-1); });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZR), [this]() { adjustZoom(+1); });
}

void SteamGridDbPickerScreen::adjustZoom(int delta) {
    // Files thumbs decode in the background — zoom must stay responsive.
    if ((m_loading && m_source != Source::Files) || m_pickingGame) return;
    const int previous = m_zoomLevel;
    m_zoomLevel = std::clamp(m_zoomLevel + delta, 0, 4);
    if (m_zoomLevel == previous) return;
    // Redecode at the new canvas size so zoom-in stays sharp.
    ++m_generation;
    if (m_source == Source::Files) {
        m_localPageStart = -1;
        return;
    }
    schedulePreviews();
}

void SteamGridDbPickerScreen::setCanvasSize(float width, float height) {
    m_canvasW = width > 1.f ? width : 1280.f;
    m_canvasH = height > 1.f ? height : 720.f;
    setRect({0.f, 0.f, m_canvasW, m_canvasH});
}

nxui::Rect SteamGridDbPickerScreen::panelRect() const {
    if (isPortraitCanvas()) {
        constexpr float kMarginX = 16.f;
        constexpr float kMarginY = 28.f;
        return {kMarginX, kMarginY,
                m_canvasW - kMarginX * 2.f,
                m_canvasH - kMarginY * 2.f};
    }
    return {70.f, 38.f, 1140.f, 644.f};
}

float SteamGridDbPickerScreen::contentTop() const {
    // Title(+type) → tabs → search → status, then gallery (extra chrome gaps).
    return isPortraitCanvas() ? panelRect().y + 268.f : panelRect().y + 224.f;
}

float SteamGridDbPickerScreen::footerY() const {
    const nxui::Rect panel = panelRect();
    return panel.bottom() - (isPortraitCanvas() ? 42.f : 31.f);
}

namespace {
constexpr float kPickerGridPadX = 28.f;
constexpr float kPickerGridBottomPad = 58.f; // leave room for footer hints
constexpr float kFilesCaptionBand = 20.f;    // filename under Files thumbs
constexpr float kGalleryFocusPad = 4.f;      // keep the focus ring inside the clip

float zoomScale(int level) {
    switch (std::clamp(level, 0, 4)) {
    case 0: return 0.72f;
    case 1: return 0.88f;
    case 2: return 1.00f;
    case 3: return 1.22f;
    default: return 1.48f;
    }
}
} // namespace

float SteamGridDbPickerScreen::destinationAspect() const {
    using Kind = SteamGridDbManager::ArtworkKind;
    if (m_slotCols > 0 && m_slotRows > 0)
        return steamgriddb::slots::gameTileAspect(m_slotCols, m_slotRows);
    switch (m_result.kind) {
    case Kind::Poster:
        return 2.f / 3.f;
    case Kind::Icon:
    case Kind::GridSquare:
    case Kind::Rail:
        return 1.f;
    case Kind::Logo:
        return 460.f / 215.f; // SGDB logo canvas is wide; cards stay short
    case Kind::Hero:
        return 16.f / 9.f;
    case Kind::GridWide:
    default:
        return steamgriddb::slots::gameTileAspect(2, 1);
    }
}

void SteamGridDbPickerScreen::previewCanvasSize(int& outW, int& outH) const {
    const float zoom = zoomScale(m_zoomLevel);
    using Kind = SteamGridDbManager::ArtworkKind;
    if (m_result.kind == Kind::Logo) {
        outW = std::max(160, (int)(280.f * zoom));
        outH = std::max(48, (int)(80.f * zoom));
        return;
    }
    const float aspect = std::max(0.2f, destinationAspect());
    const float longSide = (aspect >= 1.f ? 280.f : 270.f) * zoom;
    if (aspect >= 1.f) {
        outW = std::max(96, (int)longSide);
        outH = std::max(72, (int)(longSide / aspect));
    } else {
        outH = std::max(96, (int)longSide);
        outW = std::max(64, (int)(longSide * aspect));
    }
}

void SteamGridDbPickerScreen::cardMetrics(float& outW, float& outH, float& outGapX,
                                          float& outGapY, int& outColumns,
                                          int& outRows) const {
    const float zoom = zoomScale(m_zoomLevel);
    using Kind = SteamGridDbManager::ArtworkKind;
    outGapX = 14.f;
    outGapY = 12.f;
    const bool portrait = isPortraitCanvas();
    const float aspect = std::max(0.2f, destinationAspect());
    const bool squareish = aspect > 0.85f && aspect < 1.15f;
    const bool tall = aspect < 0.85f;

    if (tall) {
        outColumns = portrait
            ? (m_zoomLevel >= 3 ? 2 : 3)
            : (m_zoomLevel >= 4 ? 2 : (m_zoomLevel >= 3 ? 3 : 4));
        outRows = portrait
            ? (m_zoomLevel >= 3 ? 2 : 3)
            : (m_zoomLevel >= 3 ? 1 : 2);
        outH = 252.f * zoom;
        outW = outH * aspect;
    } else if (squareish || m_result.kind == Kind::Icon
               || m_result.kind == Kind::GridSquare
               || m_result.kind == Kind::Rail
               || m_destKind == Kind::Rail) {
        outColumns = portrait
            ? (m_zoomLevel >= 3 ? 2 : 3)
            : (m_zoomLevel >= 4 ? 2 : (m_zoomLevel >= 3 ? 3 : 4));
        outRows = portrait
            ? (m_zoomLevel >= 3 ? 3 : 4)
            : (m_zoomLevel >= 3 ? 2 : 3);
        outW = outH = 168.f * zoom;
    } else if (m_result.kind == Kind::Logo) {
        outColumns = portrait
            ? (m_zoomLevel >= 3 ? 1 : 2)
            : (m_zoomLevel >= 4 ? 2 : (m_zoomLevel >= 3 ? 3 : 4));
        outRows = portrait
            ? (m_zoomLevel >= 3 ? 3 : 4)
            : (m_zoomLevel >= 3 ? 2 : 3);
        outW = 250.f * zoom;
        outH = 110.f * zoom;
    } else {
        // Wide / hero / custom wide spans — match HOME tile aspect.
        outColumns = portrait
            ? (m_zoomLevel >= 3 ? 1 : 2)
            : (m_zoomLevel >= 4 ? 2 : (m_zoomLevel >= 3 ? 3 : 4));
        outRows = portrait
            ? (m_zoomLevel >= 3 ? 3 : 4)
            : (m_zoomLevel >= 3 ? 2 : 3);
        outW = 250.f * zoom;
        outH = outW / aspect;
    }

    // Files: filenames sit under the thumbnail, so reserve that band before fitting.
    const bool filesCaptions = m_source == Source::Files;
    if (filesCaptions)
        outGapY = std::max(outGapY, 8.f + kFilesCaptionBand);

    // Fit inside the panel so zoom never spills past the rounded window.
    const nxui::Rect panel = panelRect();
    const float gridTop = contentTop();
    const float availW = panel.width - kPickerGridPadX * 2.f;
    float availH = (panel.bottom() - kPickerGridBottomPad) - gridTop;
    availH -= kGalleryFocusPad;
    if (filesCaptions)
        availH -= kFilesCaptionBand;
    if (outColumns > 1)
        outW = std::min(outW, (availW - outGapX * (outColumns - 1)) / outColumns);
    else
        outW = std::min(outW, availW);
    if (outRows > 1)
        outH = std::min(outH, (availH - outGapY * (outRows - 1)) / outRows);
    else
        outH = std::min(outH, availH);

    // Lock aspect after fit (logos keep a short contain frame).
    if (m_result.kind != Kind::Logo) {
        if (outW / std::max(1.f, outH) > aspect)
            outW = outH * aspect;
        else
            outH = outW / aspect;
    }
}

int SteamGridDbPickerScreen::perPage() const {
    float w, h, gx, gy;
    int cols = 4, rows = 3;
    cardMetrics(w, h, gx, gy, cols, rows);
    return std::max(1, cols * rows);
}

void SteamGridDbPickerScreen::showLoading(std::uint64_t titleId,
                                          const std::string& title,
                                          const std::string& query,
                                          SteamGridDbManager::ArtworkKind kind,
                                          bool preserveGameMatches,
                                          std::optional<Source> initialSource,
                                          int slotCols, int slotRows,
                                          std::optional<std::string> localBrowseRoot) {
    if (localBrowseRoot.has_value()) {
        m_localBrowseRoot = localBrowseRoot->empty()
            ? steamgriddb::local::kLocalArtworkRoot
            : *localBrowseRoot;
    } else if (!preserveGameMatches) {
        m_localBrowseRoot = steamgriddb::local::kLocalArtworkRoot;
    }
    ++m_generation;
    for (auto& slot : m_slots) {
        if (slot.state) slot.state->cancelled.store(true);
        slot.ready = false;
        slot.failed = false;
    }
    for (auto& slot : m_localSlots) {
        if (slot.state) slot.state->cancelled.store(true);
        if (slot.future.valid())
            m_retiredFutures.push_back(std::move(slot.future));
        slot.state.reset();
        slot.ready = false;
        slot.failed = false;
    }
    m_localPageStart = -1;
    // Keep title/query/kind for the loading header; clear candidates so we do
    // not flash stale artwork while a new search runs. Always replace the
    // search string (even when empty) so a prior title's query cannot leak.
    const auto keptMatches = m_gameMatches;
    m_searchQuery = query;
    m_result = {};
    m_result.titleId = titleId;
    m_result.title = title;
    m_result.query = m_searchQuery;
    m_result.kind = kind;
    m_browsedKind = SteamGridDbManager::ArtworkKind::None;
    m_destKind = kind;
    m_squareMode = kind == SteamGridDbManager::ArtworkKind::Icon
        || kind == SteamGridDbManager::ArtworkKind::GridSquare
        || kind == SteamGridDbManager::ArtworkKind::Rail;
    m_tabRects = {};
    m_slotCols = slotCols;
    m_slotRows = slotRows;
    if (preserveGameMatches && !keptMatches.empty())
        m_gameMatches = keptMatches;
    else
        m_gameMatches.clear();
    m_selected = 0;
    m_pickingGame = false;

    Source source = SteamGridDbManager::lastArtSource(titleId) == "local"
        ? Source::Files : Source::SteamGridDb;
    if (initialSource) source = *initialSource;
    if (!m_sgdbAvailable) source = Source::Files;
    m_source = source;
    if (m_source == Source::Files) {
        m_loading = false;
        m_localDir = m_localBrowseRoot;
        refreshLocalFiles();
    } else {
        m_localEntries.clear();
        m_localDir = m_localBrowseRoot;
        m_loading = true;
        m_message = "Searching SteamGridDB...";
    }
    m_chromeFocus = ChromeFocus::Gallery;
    m_tabFocusIndex = activeTab();
    m_active = true;
    setVisible(true);
}

bool SteamGridDbPickerScreen::localDirIsRoot() const {
    return m_localDir.empty()
        || m_localDir == m_localBrowseRoot;
}

void SteamGridDbPickerScreen::enterLocalDirectory(const std::string& path) {
    if (path.empty()) return;
    m_localDir = path;
    refreshLocalFiles();
}

void SteamGridDbPickerScreen::leaveLocalDirectory() {
    if (localDirIsRoot()) return;
    const std::string leaving = m_localDir;
    const std::string leavingName =
        std::filesystem::path(leaving).filename().string();
    const auto parent = std::filesystem::path(leaving).parent_path().string();
    if (parent.empty() || parent == "sdmc:" || parent == "sdmc:/"
        || parent.size() < m_localBrowseRoot.size())
        m_localDir = m_localBrowseRoot;
    else
        m_localDir = parent;
    refreshLocalFiles();
    // refreshLocalFiles() lands on the first card. Restore the folder we left.
    for (std::size_t i = 0; i < m_localEntries.size(); ++i) {
        const auto& entry = m_localEntries[i];
        if (!entry.isDirectory)
            continue;
        if (entry.path == leaving
            || (!leavingName.empty() && entry.name == leavingName)) {
            m_selected = static_cast<int>(i);
            break;
        }
    }
}

void SteamGridDbPickerScreen::refreshLocalFiles() {
    steamgriddb::local::ensureLocalBrowseRoot(m_localBrowseRoot);
    if (m_localDir.empty())
        m_localDir = m_localBrowseRoot;
    m_localEntries = steamgriddb::local::listLocalArtworkEntries(m_localDir);
    m_localPageStart = -1;
    m_selected = 0;
    // Keep chrome focus (tabs/search) when switching Files — jumping to an
    // empty gallery felt like a softlock.
    int folders = 0;
    int files = 0;
    for (const auto& entry : m_localEntries) {
        if (entry.isDirectory) ++folders;
        else ++files;
    }
    auto& i18n = nxui::I18n::instance();
    if (m_localEntries.empty()) {
        m_message.clear();
    } else if (folders > 0 && files > 0) {
        m_message = std::to_string(folders) + " "
            + i18n.tr("picker.files.folders", "folders")
            + " · " + std::to_string(files) + " "
            + i18n.tr("picker.files.count", "files");
    } else if (folders > 0) {
        m_message = std::to_string(folders) + " "
            + i18n.tr("picker.files.folders", "folders");
    } else {
        m_message = std::to_string(files) + " "
            + i18n.tr("picker.files.count", "files");
    }
}

bool SteamGridDbPickerScreen::canCycleKind() const {
    using Kind = SteamGridDbManager::ArtworkKind;
    return m_result.kind == Kind::GridSquare || m_result.kind == Kind::Icon
        || m_destKind == Kind::Rail;
}

int SteamGridDbPickerScreen::activeTab() const {
    if (m_source == Source::Files) return tabCount() - 1;
    if (m_squareMode)
        if (m_result.kind == SteamGridDbManager::ArtworkKind::GridSquare)
            return 1;
        return 0;
    return 0;
}

void SteamGridDbPickerScreen::selectTab(int index) {
    index = std::clamp(index, 0, tabCount() - 1);
    // Files tab escapes an in-flight SGDB search; other tabs wait for it.
    const bool toFiles = (index == tabCount() - 1);
    if (m_loading && m_source != Source::Files && !toFiles)
        return;
    m_tabFocusIndex = index;
    using Kind = SteamGridDbManager::ArtworkKind;
    if (index == tabCount() - 1) {
        switchSource(Source::Files);
        return;
    }
    if (!m_squareMode) {
        switchSource(Source::SteamGridDb);
        return;
    }
    const Kind kind = index == 0 ? Kind::Icon : Kind::GridSquare;
    if (m_source == Source::Files) {
        m_result.kind = kind; // switchSource reloads when the browsed kind differs
        switchSource(Source::SteamGridDb);
        return;
    }
    setBrowseKind(kind);
}

void SteamGridDbPickerScreen::cycleKind() {
    if (!canCycleKind()) return;
    using Kind = SteamGridDbManager::ArtworkKind;
    setBrowseKind(m_result.kind == Kind::GridSquare ? Kind::Icon : Kind::GridSquare);
}

void SteamGridDbPickerScreen::setBrowseKind(SteamGridDbManager::ArtworkKind next) {
    if (m_loading || !canCycleKind() || next == m_result.kind) return;
    m_result.kind = next;
    m_pickingGame = false;
    m_selected = 0;
    ++m_generation;
    m_localPageStart = -1;
    if (m_source == Source::Files) return;
    for (auto& slot : m_slots)
        if (slot.state) slot.state->cancelled.store(true);
    m_result.candidates.clear();
    m_result.success = false;
    m_gameMatches.clear();
    m_loading = true;
    m_message = "Searching SteamGridDB...";
    if (m_reloadCb) m_reloadCb(next);
}

void SteamGridDbPickerScreen::switchSource(Source source) {
    if (source == m_source) return;
    // Allow escaping a stuck SGDB search into Files; other switches wait.
    if (m_loading && !(source == Source::Files && m_source == Source::SteamGridDb))
        return;
    auto& i18n = nxui::I18n::instance();
    if (source == Source::SteamGridDb && !m_sgdbAvailable) {
        m_message = i18n.tr("settings.steamgriddb.need_key", "Configure an API key first.");
        return;
    }
    ++m_generation;
    m_selected = 0;
    SteamGridDbManager::saveLastArtSource(
        m_result.titleId, source == Source::Files ? "local" : "sgdb");
    if (source == Source::Files) {
        for (auto& slot : m_slots)
            if (slot.state) slot.state->cancelled.store(true);
        m_source = Source::Files;
        m_pickingGame = false;
        m_loading = false;
        m_localDir = m_localBrowseRoot;
        refreshLocalFiles();
        return;
    }
    m_source = Source::SteamGridDb;
    m_message.clear();
    const bool stale = m_browsedKind != m_result.kind;
    if (stale || (m_result.candidates.empty() && m_gameMatches.empty())) {
        m_result.candidates.clear();
        m_result.success = false;
        m_loading = true;
        m_message = "Searching SteamGridDB...";
        if (m_reloadCb) m_reloadCb(m_result.kind);
        return;
    }
    if (m_result.candidates.empty() && !m_gameMatches.empty()) {
        showGameList(m_gameMatches);
        return;
    }
    m_message = std::to_string(m_result.candidates.size()) + " choices for " + m_result.gameName;
    schedulePreviews();
}
void SteamGridDbPickerScreen::showGameList(const std::vector<GameMatch>& matches) {
    m_gameMatches = matches;
    m_pickingGame = true;
    m_loading = false;
    m_selected = 0;
    m_result.candidates.clear();
    m_result.gameMatches = matches;
    m_result.query = m_searchQuery;
    m_result.success = !matches.empty();
    m_message = matches.empty()
        ? "No games found"
        : std::to_string(matches.size()) + " games — pick one";
}

void SteamGridDbPickerScreen::setResult(BrowseResult result) {
    // A SteamGridDB browse can finish after the user already switched to Files.
    // Drop that payload so the Files list is not replaced by remote results.
    if (m_source == Source::Files)
        return;
    const auto previousMatches = m_gameMatches;
    // Never drop the active search string when a browseGame/list payload omits it.
    if (!result.query.empty())
        m_searchQuery = result.query;
    else
        result.query = m_searchQuery;
    m_result = std::move(result);
    m_result.query = m_searchQuery;
    m_browsedKind = m_result.kind;
    m_loading = false;
    m_selected = 0;
    ++m_generation;

    if (m_result.success && !m_result.gameMatches.empty() && m_result.candidates.empty()) {
        showGameList(m_result.gameMatches);
        return;
    }

    if (!m_result.success && !previousMatches.empty() && m_result.candidates.empty()) {
        // Failed artwork load after a game pick — return to the list with the error.
        showGameList(previousMatches);
        m_message = m_result.error.empty()
            ? nxui::I18n::instance().tr(
                  "settings.steamgriddb.search_failed",
                  "Search failed. If HTTPS keeps failing, check the console clock in Settings > System.")
            : m_result.error;
        return;
    }

    m_pickingGame = false;
    if (!m_result.gameMatches.empty())
        m_gameMatches = m_result.gameMatches;
    else if (!previousMatches.empty())
        m_gameMatches = previousMatches;
    if (m_result.success) {
        m_message = std::to_string(m_result.candidates.size()) + " choices for " + m_result.gameName;
    } else if (m_result.error.empty()) {
        m_message = nxui::I18n::instance().tr(
            "settings.steamgriddb.search_failed",
            "Search failed. If HTTPS keeps failing, check the console clock in Settings > System.");
    } else {
        m_message = m_result.error;
    }
    schedulePreviews();
}

void SteamGridDbPickerScreen::setMessage(const std::string& message, bool loading) {
    m_message = message;
    m_loading = loading;
}

void SteamGridDbPickerScreen::hide() {
    if (!m_active) return;
    m_active = false;
    m_pickingGame = false;
    m_gameMatches.clear();
    m_searchQuery.clear();
    setVisible(false);
    for (auto& slot : m_slots)
        if (slot.state) slot.state->cancelled.store(true);
    for (auto& slot : m_localSlots)
        if (slot.state) slot.state->cancelled.store(true);
    m_localEntries.clear();
    m_localBrowseRoot = steamgriddb::local::kLocalArtworkRoot;
    m_localDir = m_localBrowseRoot;
    m_localPageStart = -1;
    m_chromeFocus = ChromeFocus::Gallery;
    if (m_closedCb) m_closedCb();
}

void SteamGridDbPickerScreen::goBack() {
    if (m_source == Source::Files && !localDirIsRoot()) {
        leaveLocalDirectory();
        return;
    }
    // From artwork gallery after a game pick, return to the ranked game list.
    if (m_source == Source::SteamGridDb && !m_pickingGame && !m_loading
        && !m_gameMatches.empty()) {
        for (auto& slot : m_slots)
            if (slot.state) slot.state->cancelled.store(true);
        showGameList(m_gameMatches);
        return;
    }
    hide();
}

void SteamGridDbPickerScreen::wait() {
    for (auto& slot : m_slots) {
        if (slot.state) slot.state->cancelled.store(true);
        if (slot.future.valid()) slot.future.wait();
    }
    for (auto& slot : m_localSlots) {
        if (slot.state) slot.state->cancelled.store(true);
        if (slot.future.valid()) slot.future.wait();
    }
    for (auto& future : m_retiredFutures)
        if (future.valid()) future.wait();
    m_retiredFutures.clear();
}

SteamGridDbPickerScreen::DecodedImage SteamGridDbPickerScreen::decodePreview(
    const std::vector<std::uint8_t>& bytes, int maxW, int maxH) {
    DecodedImage out;
    if (bytes.empty() || maxW <= 0 || maxH <= 0) return out;
    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                               &width, &height, &channels)
        || !nxui::image::sizeAllowed(width, height, "(sgdb preview)")) {
        return out;
    }
    nxui::image::BigDecode one(width, height);
    stbi_uc* raw = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()),
                                         &width, &height, &channels, 4);
    if (!raw || width <= 0 || height <= 0) {
        if (raw) stbi_image_free(raw);
        return out;
    }
    // Contain into a kind-sized canvas so posters stay portrait and fill the slot.
    out.width = maxW;
    out.height = maxH;
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height * 4, 0);
    const float scale = std::min(static_cast<float>(out.width) / width,
                                 static_cast<float>(out.height) / height);
    const int drawnWidth = std::max(1, static_cast<int>(width * scale));
    const int drawnHeight = std::max(1, static_cast<int>(height * scale));
    const int offsetX = (out.width - drawnWidth) / 2;
    const int offsetY = (out.height - drawnHeight) / 2;
    for (int y = 0; y < drawnHeight; ++y) {
        const int sourceY = y * height / drawnHeight;
        for (int x = 0; x < drawnWidth; ++x) {
            const int sourceX = x * width / drawnWidth;
            std::memcpy(out.rgba.data()
                            + (static_cast<std::size_t>(y + offsetY) * out.width
                               + x + offsetX) * 4,
                        raw + (static_cast<std::size_t>(sourceY) * width + sourceX) * 4,
                        4);
        }
    }
    stbi_image_free(raw);
    return out;
}

void SteamGridDbPickerScreen::schedulePreviews() {
    const std::size_t count = std::min(m_result.candidates.size(), m_slots.size());
    for (std::size_t i = 0; i < m_slots.size(); ++i) {
        auto& slot = m_slots[i];
        if (slot.state) slot.state->cancelled.store(true);
        if (slot.future.valid())
            m_retiredFutures.push_back(std::move(slot.future));
        slot.state.reset();
        slot.ready = false;
        slot.failed = i >= count;
        if (i >= count) continue;
        slot.candidate = m_result.candidates[i];
    }
}

void SteamGridDbPickerScreen::schedulePreview(std::size_t index) {
    if (index >= m_slots.size()) return;
    auto& slot = m_slots[index];
    if (slot.ready || slot.failed || slot.future.valid() || slot.state) return;
    slot.generation = m_generation;
    slot.state = std::make_shared<DecodeState>();
    auto state = slot.state;
    // Always prefer SGDB thumbs for the gallery — full art is only fetched on Apply.
    const std::string url = slot.candidate.thumbnailUrl.empty()
        ? slot.candidate.url
        : slot.candidate.thumbnailUrl;
    int canvasW = 240, canvasH = 112;
    previewCanvasSize(canvasW, canvasH);
    slot.future = m_threadPool.submit([state, url, canvasW, canvasH]() {
        try {
            if (!state->cancelled.load())
                state->image = decodePreview(themeshop::http::getBytes(url),
                                             canvasW, canvasH);
        } catch (...) {
        }
    });
}

void SteamGridDbPickerScreen::syncLocalPage() {
    const int count = static_cast<int>(m_localEntries.size());
    const int pageSize = perPage();
    const int start = count > 0 ? (m_selected / pageSize) * pageSize : 0;
    if (start == m_localPageStart) return;
    m_localPageStart = start;
    ++m_generation;
    for (std::size_t i = 0; i < m_localSlots.size(); ++i) {
        auto& slot = m_localSlots[i];
        if (slot.state) slot.state->cancelled.store(true);
        if (slot.future.valid())
            m_retiredFutures.push_back(std::move(slot.future));
        slot.state.reset();
        slot.ready = false;
        const int index = start + static_cast<int>(i);
        slot.failed = static_cast<int>(i) >= pageSize || index >= count;
        if (slot.failed) continue;
        slot.candidate = {};
        const auto& entry = m_localEntries[static_cast<std::size_t>(index)];
        slot.candidate.url = entry.path;
        // Folders skip decode — rendered as a labelled plate.
        if (entry.isDirectory) {
            slot.ready = true;
            slot.failed = false;
        }
    }
}

void SteamGridDbPickerScreen::scheduleLocalThumb(std::size_t index) {
    if (index >= m_localSlots.size()) return;
    auto& slot = m_localSlots[index];
    if (slot.ready || slot.failed || slot.future.valid() || slot.state) return;
    const int absolute = m_localPageStart + static_cast<int>(index);
    if (absolute >= 0 && absolute < static_cast<int>(m_localEntries.size())
        && m_localEntries[static_cast<std::size_t>(absolute)].isDirectory) {
        slot.ready = true;
        return;
    }
    slot.generation = m_generation;
    slot.state = std::make_shared<DecodeState>();
    auto state = slot.state;
    const std::string path = slot.candidate.url;
    slot.future = m_threadPool.submit([state, path]() {
        try {
            if (state->cancelled.load()) return;
            int w = 0, h = 0;
            if (steamgriddb::local::decodeLocalThumbnail(path, 180, state->image.rgba, w, h)) {
                state->image.width = w;
                state->image.height = h;
            } else {
                state->image.rgba.clear();
            }
        } catch (...) {
        }
    });
}

void SteamGridDbPickerScreen::onUpdate(float dt) {
    if (!m_active) return;
    m_spinner += dt;
    if (m_pickingGame) return;

    for (std::size_t i = 0; i < m_retiredFutures.size();) {
        if (m_retiredFutures[i].wait_for(std::chrono::seconds(0))
            != std::future_status::ready) {
            ++i;
            continue;
        }
        try { m_retiredFutures[i].get(); } catch (...) {}
        m_retiredFutures[i] = std::move(m_retiredFutures.back());
        m_retiredFutures.pop_back();
    }

    const bool local = m_source == Source::Files;
    if (local) syncLocalPage();
    auto& slotArray = local ? m_localSlots : m_slots;

    int uploads = 0;
    for (auto& slot : slotArray) {
        if (uploads >= 1 || slot.ready || slot.failed || !slot.future.valid()) continue;
        if (slot.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) continue;
        try { slot.future.get(); } catch (...) {}
        if (!slot.state || slot.state->cancelled.load() || slot.generation != m_generation) {
            slot.failed = true;
            continue;
        }
        auto& image = slot.state->image;
        slot.ready = !image.rgba.empty()
            && slot.texture.loadFromPixels(m_gpu, m_renderer, image.rgba.data(),
                                           image.width, image.height);
        slot.failed = !slot.ready;
        image.rgba.clear();
        ++uploads;
    }

    // Network/decode work is intentionally limited. Launching all eighteen
    // previews at once saturated the shared worker pool and caused audible
    // underruns while navigating the gallery.
    int activeJobs = 0;
    for (const auto& slot : slotArray)
        if (slot.future.valid()) ++activeJobs;
    const int count = artworkCount();
    const int pageSize = perPage();
    const int pageStart = count > 0 ? (m_selected / pageSize) * pageSize : 0;
    for (int offset = 0; offset < pageSize && activeJobs < 2; ++offset) {
        const int index = pageStart + offset;
        if (index >= count) break;
        const std::size_t slotIndex = local ? (std::size_t)offset : (std::size_t)index;
        auto& slot = slotArray[slotIndex];
        if (!slot.ready && !slot.failed && !slot.future.valid() && !slot.state) {
            if (local) scheduleLocalThumb(slotIndex);
            else schedulePreview(slotIndex);
            ++activeJobs;
        }
    }
}

nxui::Rect SteamGridDbPickerScreen::containRect(const nxui::Texture& texture,
                                                const nxui::Rect& area) {
    if (!texture.valid()) return area;
    const float scale = std::min(area.width / texture.width(), area.height / texture.height());
    const float width = texture.width() * scale;
    const float height = texture.height() * scale;
    return {area.x + (area.width - width) * 0.5f,
            area.y + (area.height - height) * 0.5f, width, height};
}

nxui::Rect SteamGridDbPickerScreen::coverSrcRect(const nxui::Texture& texture,
                                                 const nxui::Rect& area) {
    if (!texture.valid() || area.width <= 1.f || area.height <= 1.f)
        return {0.f, 0.f, texture.valid() ? texture.width() : 0.f,
                texture.valid() ? texture.height() : 0.f};
    const float tw = texture.width();
    const float th = texture.height();
    const float destAspect = area.width / area.height;
    const float srcAspect = tw / std::max(1.f, th);
    if (srcAspect > destAspect) {
        const float srcW = th * destAspect;
        return {(tw - srcW) * 0.5f, 0.f, srcW, th};
    }
    const float srcH = tw / destAspect;
    return {0.f, (th - srcH) * 0.5f, tw, srcH};
}

std::string SteamGridDbPickerScreen::kindLabel() const {
    std::string label = m_result.kind == SteamGridDbManager::ArtworkKind::Hero ? "Hero"
         : m_result.kind == SteamGridDbManager::ArtworkKind::Logo ? "Logo"
         : m_result.kind == SteamGridDbManager::ArtworkKind::Poster ? "Poster"
         : m_result.kind == SteamGridDbManager::ArtworkKind::GridWide ? "Wide Poster"
         : m_result.kind == SteamGridDbManager::ArtworkKind::GridSquare ? "Square cover"
         : m_destKind == SteamGridDbManager::ArtworkKind::Rail ? "Side rail"
         : "Icon";
    if (m_slotCols > 0 && m_slotRows > 0)
        label += " (" + steamgriddb::slots::spanKey(m_slotCols, m_slotRows) + ")";
    return label;
}

int SteamGridDbPickerScreen::gameListCount() const {
    return static_cast<int>(m_gameMatches.size());
}

int SteamGridDbPickerScreen::artworkCount() const {
    if (m_source == Source::Files)
        return static_cast<int>(m_localEntries.size());
    return static_cast<int>(std::min(m_result.candidates.size(), m_slots.size()));
}

void SteamGridDbPickerScreen::onRender(nxui::Renderer& renderer) {
    if (!m_active || !m_theme) return;
    renderer.drawRect(rect(), nxui::Color(0.f, 0.f, 0.f, 0.62f));
    const nxui::Rect panel = panelRect();
    const float textX = panel.x + 38.f;
    const float titleY = panel.y + 22.f;
    const float gridTop = contentTop();
    const float footY = footerY();
    renderer.drawRoundedRect(panel, m_theme->panelBase.withAlpha(0.98f), 28.f);
    renderer.drawRoundedRectOutline(panel, m_theme->panelBorder.withAlpha(0.45f), 28.f, 1.5f);

    nxui::Font* titleFont = m_font ? m_font : m_smallFont;
    nxui::Font* bodyFont = m_smallFont ? m_smallFont : m_font;
    auto& i18n = nxui::I18n::instance();
    const bool filesMode = m_source == Source::Files;
    const bool portrait = isPortraitCanvas();

    // Title + type on one row; tabs under; search under tabs.
    const float titleScale = portrait ? 0.90f : 1.f;
    float titleBottom = titleY + 36.f;
    if (titleFont) {
        const std::string heading = !m_result.title.empty()
            ? m_result.title
            : i18n.tr("picker.title.artwork", "Artwork");
        renderer.drawText(heading, {textX, titleY}, titleFont,
                          m_theme->textPrimary, titleScale);
        const std::string badge = kindLabel();
        const float titleW = titleFont->measure(heading).x * titleScale;
        const float badgeScale = 0.72f;
        const float badgeW = titleFont->measure(badge).x * badgeScale;
        float badgeX = textX + titleW + 18.f;
        const float badgeMaxR = panel.right() - 38.f;
        if (badgeX + badgeW > badgeMaxR)
            badgeX = std::max(textX, badgeMaxR - badgeW);
        const float titleH = titleFont->measure(heading).y * titleScale;
        const float badgeH = titleFont->measure(badge).y * badgeScale;
        renderer.drawText(badge,
                          {badgeX, titleY + (titleH - badgeH) * 0.55f},
                          titleFont, m_theme->textSecondary, badgeScale);
        titleBottom = titleY + titleH + 18.f;
    }
    m_tabRects = {};
    m_searchFieldRect = {};
    float tabsBottom = titleBottom;
    float fieldBottom = titleBottom;
    if (bodyFont) {
        // Match Theme Shop header chips (Refresh / Newest / Search).
        constexpr float kTabScale = 0.78f;
        constexpr float kTabH = 36.f;
        constexpr float kTabRadius = 18.f;
        const int tabs = tabCount();
        std::string tabLabels[3];
        if (m_squareMode) {
            tabLabels[0] = i18n.tr("picker.tab.icon", "Icon");
            tabLabels[1] = i18n.tr("picker.tab.square", "1×1");
            tabLabels[2] = i18n.tr("picker.source.files", "Files");
        } else {
            tabLabels[0] = i18n.tr("picker.source.sgdb", "SteamGridDB");
            tabLabels[1] = i18n.tr("picker.source.files", "Files");
        }
        float tabW[3] = {0.f, 0.f, 0.f};
        constexpr float tabGap = 10.f;
        for (int i = 0; i < tabs; ++i)
            tabW[i] = bodyFont->measure(tabLabels[i]).x * kTabScale + 32.f;
        const float tabsY = titleBottom;
        float cursorX = textX;
        const int active = activeTab();
        const bool tabsFocused = m_chromeFocus == ChromeFocus::Tabs;
        for (int i = 0; i < tabs; ++i) {
            const bool selected = i == active;
            const bool chipFocus = tabsFocused && i == m_tabFocusIndex;
            const bool disabled = !m_sgdbAvailable && i < tabs - 1;
            const nxui::Rect chip{cursorX, tabsY, tabW[i], kTabH};
            m_tabRects[(size_t)i] = chip;
            const float emphasis = chipFocus ? 1.f : 0.f;
            const float accentMix = chipFocus ? 1.f : (selected ? 0.72f : 0.f);
            auto style = switchu::ui::resolveActionButtonStyle(
                m_theme, disabled ? 0.55f : 1.f, emphasis, accentMix);
            switchu::ui::drawActionButtonChrome(renderer, chip, kTabRadius, style);
            const float tw = bodyFont->measure(tabLabels[i]).x * kTabScale;
            const float th = bodyFont->measure(tabLabels[i]).y * kTabScale;
            renderer.drawText(tabLabels[i],
                              {chip.x + (chip.width - tw) * 0.5f,
                               chip.y + (chip.height - th) * 0.5f},
                              bodyFont,
                              disabled ? m_theme->textSecondary.withAlpha(0.5f)
                                       : m_theme->textPrimary,
                              kTabScale);
            cursorX += tabW[i] + tabGap;
        }
        tabsBottom = tabsY + kTabH + 18.f;

        constexpr float kFieldH = 40.f;
        const float fieldY = tabsBottom;
        const float fieldW = panel.width - 76.f;
        const nxui::Rect field{textX, fieldY, fieldW, kFieldH};
        m_searchFieldRect = field;
        renderer.drawFrostedInset(field,
                                  m_theme->panelHighlight.withAlpha(0.10f),
                                  m_theme->panelBorder.withAlpha(0.35f),
                                  m_theme->panelHighlight.withAlpha(0.18f),
                                  12.f, 1.f);
        if (m_chromeFocus == ChromeFocus::Search)
            renderer.drawRoundedRectOutline(field.expanded(2.f), m_theme->cursorNormal,
                                            14.f, 2.5f);
        const std::string fieldText = filesMode
            ? m_localDir
            : (m_searchQuery.empty()
                   ? i18n.tr("picker.search.placeholder", "Search SteamGridDB…")
                   : m_searchQuery);
        const float fieldScale = 0.95f;
        std::string shown = fieldText;
        const float maxTextW = field.width - 24.f - (filesMode ? 0.f : 110.f);
        if (bodyFont->measure(shown).x * fieldScale > maxTextW) {
            while (shown.size() > 1
                   && bodyFont->measure(shown + "…").x * fieldScale > maxTextW)
                shown.pop_back();
            shown += "…";
        }
        const float textH = bodyFont->measure(shown).y * fieldScale;
        renderer.drawText(shown,
                          {field.x + 14.f, field.y + (kFieldH - textH) * 0.5f},
                          bodyFont,
                          m_searchQuery.empty() && !filesMode
                              ? m_theme->textSecondary
                              : m_theme->textPrimary,
                          fieldScale);
        if (!filesMode) {
            const std::string changeHint = i18n.tr("picker.search.change", "X  Rename");
            const float hintScale = 0.88f;
            const float hintW = bodyFont->measure(changeHint).x * hintScale;
            renderer.drawText(changeHint,
                              {field.right() - hintW - 14.f,
                               field.y + (kFieldH - bodyFont->measure(changeHint).y * hintScale) * 0.5f},
                              bodyFont, m_theme->cursorNormal, hintScale);
        }
        fieldBottom = fieldY + kFieldH + 14.f;
    }
    const bool showStatusPanel = !filesMode && !m_loading && !m_pickingGame
        && !m_result.success
        && m_result.candidates.empty() && m_gameMatches.empty() && !m_message.empty();
    const float messageY = fieldBottom;
    if (!showStatusPanel && bodyFont && !m_message.empty() && !m_loading) {
        renderer.drawText(m_message, {textX, messageY}, bodyFont,
                          m_theme->textSecondary, 0.92f);
    }

    if (m_loading) {
        const float pulse = 0.45f + 0.35f * std::sin(m_spinner * 5.f);
        renderer.drawRoundedRect({panel.x + (panel.width - 140.f) * 0.5f,
                                  panel.y + panel.height * 0.45f, 140.f, 12.f},
                                 m_theme->cursorNormal.withAlpha(pulse), 6.f);
        if (bodyFont && !m_message.empty())
            renderer.drawText(m_message, {textX, messageY}, bodyFont,
                              m_theme->textSecondary, 0.95f);
        return;
    }

    if (showStatusPanel) {
        const nxui::Rect status{
            panel.x + (isPortraitCanvas() ? 24.f : 100.f),
            panel.y + (isPortraitCanvas() ? 240.f : 212.f),
            panel.width - (isPortraitCanvas() ? 48.f : 200.f),
            isPortraitCanvas() ? 360.f : 300.f};
        const bool transport = looksLikeTransportError(m_message);
        const nxui::Color fill = transport
            ? nxui::Color(0.42f, 0.18f, 0.14f, 0.55f)
            : m_theme->panelBorder.withAlpha(0.28f);
        const nxui::Color outline = transport
            ? nxui::Color(0.92f, 0.55f, 0.42f, 0.70f)
            : m_theme->panelBorder.withAlpha(0.45f);
        renderer.drawRoundedRect(status, fill, 22.f);
        renderer.drawRoundedRectOutline(status, outline, 22.f, 2.f);

        const std::string headline = transport
            ? nxui::I18n::instance().tr("settings.steamgriddb.https_clock_title",
                                        "Couldn't reach SteamGridDB")
            : "Search failed";
        float textY = status.y + 36.f;
        if (titleFont) {
            renderer.drawText(headline, {status.x + 40.f, textY}, titleFont,
                              m_theme->textPrimary, 0.95f);
            textY += 52.f;
        }
        if (bodyFont) {
            const auto lines = wrapLines(bodyFont, m_message, status.width - 80.f, 1.05f);
            for (const auto& line : lines) {
                renderer.drawText(line, {status.x + 40.f, textY}, bodyFont,
                                  m_theme->textPrimary, 1.05f);
                textY += 34.f;
            }
        }
        return;
    }

    if (m_pickingGame) {
        const int count = gameListCount();
        const int visible = isPortraitCanvas() ? kPortraitGameListVisible : kGameListVisible;
        const int windowStart = std::max(0, std::min(m_selected - visible / 2,
                                                     std::max(0, count - visible)));
        constexpr float rowH = 62.f;
        constexpr float rowGap = 10.f;
        const float listTop = gridTop;
        const float listBottom = footY - 16.f;
        const nxui::Rect listClip{
            panel.x + 12.f,
            listTop - 4.f,
            panel.width - 24.f,
            std::max(0.f, listBottom - (listTop - 4.f))};
        renderer.pushClipRect(listClip);
        for (int local = 0; local < visible; ++local) {
            const int index = windowStart + local;
            const nxui::Rect row{panel.x + 35.f, listTop + local * (rowH + rowGap),
                                 panel.width - 70.f, rowH};
            if (local < (int)m_visibleRects.size())
                m_visibleRects[(size_t)local] = row;
            if (index >= count) continue;
            const bool focused = m_chromeFocus == ChromeFocus::Gallery
                && index == m_selected;
            renderer.drawRoundedRect(row,
                m_theme->panelBorder.withAlpha(focused ? 0.34f : 0.18f), 14.f);
            if (focused)
                renderer.drawRoundedRectOutline(row.expanded(3.f), m_theme->cursorNormal,
                                                16.f, 3.5f);
            if (bodyFont) {
                const auto& match = m_gameMatches[(size_t)index];
                constexpr float nameScale = 1.08f;
                const float nameH = bodyFont->measure(match.name).y * nameScale;
                renderer.drawText(match.name,
                                  {row.x + 23.f, row.y + (rowH - nameH) * 0.5f},
                                  bodyFont, m_theme->textPrimary, nameScale);
            }
        }
        renderer.popClipRect();
        return;
    }

    const int count = artworkCount();
    float cardW = 250.f, cardH = 130.f, gapX = 20.f, gapY = 18.f;
    int columns = 4, rows = 3;
    cardMetrics(cardW, cardH, gapX, gapY, columns, rows);
    const int pageSize = std::max(1, columns * rows);
    const int page = count > 0 ? m_selected / pageSize : 0;
    const int pageCount = count > 0 ? (count + pageSize - 1) / pageSize : 1;
    const int start = page * pageSize;
    const float gridW = columns * cardW + (columns - 1) * gapX;
    const float gridLeft = panel.x + kPickerGridPadX;
    const float gridAvailW = panel.width - kPickerGridPadX * 2.f;
    const float originX = gridLeft + std::max(0.f, (gridAvailW - gridW) * 0.5f);
    const float originY = gridTop;
    const bool coverFill = m_result.kind != SteamGridDbManager::ArtworkKind::Logo;
    // Mask the gallery to the panel interior (focus ring included).
    const nxui::Rect clip{
        panel.x + 12.f,
        gridTop - 8.f,
        panel.width - 24.f,
        (panel.bottom() - kPickerGridBottomPad) - (gridTop - 8.f)};
    renderer.pushClipRect(clip);
    for (int local = 0; local < pageSize; ++local) {
        const int index = start + local;
        const nxui::Rect card{originX + (local % columns) * (cardW + gapX),
                              originY + (local / columns) * (cardH + gapY), cardW, cardH};
        if (local < (int)m_visibleRects.size())
            m_visibleRects[(size_t)local] = card;
        if (index >= count) continue;
        constexpr float kCardRadius = 14.f;
        renderer.drawRoundedRect(card, m_theme->panelBorder.withAlpha(0.20f), kCardRadius);
        const bool isFolderCard = filesMode
            && index < static_cast<int>(m_localEntries.size())
            && m_localEntries[static_cast<std::size_t>(index)].isDirectory;
        const PreviewSlot* slotPtr = nullptr;
        if (filesMode) {
            if (m_localPageStart == start && local < (int)m_localSlots.size())
                slotPtr = &m_localSlots[(size_t)local];
        } else {
            slotPtr = &m_slots[(size_t)index];
        }
        if (isFolderCard) {
            const nxui::Rect plate = card.shrunk(8.f);
            renderer.drawRoundedRect(plate, m_theme->cursorNormal.withAlpha(0.22f), 12.f);
            renderer.drawRoundedRectOutline(plate, m_theme->cursorNormal.withAlpha(0.45f),
                                            12.f, 1.5f);
            if (bodyFont) {
                const std::string folderHint =
                    i18n.tr("picker.files.folder", "Folder");
                const float hs = 0.78f;
                const float hw = bodyFont->measure(folderHint).x * hs;
                const float hh = bodyFont->measure(folderHint).y * hs;
                renderer.drawText(folderHint,
                                  {plate.x + (plate.width - hw) * 0.5f,
                                   plate.y + (plate.height - hh) * 0.5f},
                                  bodyFont, m_theme->textSecondary, hs);
            }
        } else if (slotPtr && slotPtr->ready && slotPtr->texture.valid()) {
            const nxui::Rect imageArea = card.shrunk(4.f);
            if (coverFill) {
                renderer.drawTextureSubRounded(
                    &slotPtr->texture, coverSrcRect(slotPtr->texture, imageArea),
                    imageArea, kCardRadius - 2.f, nxui::Color::white());
            } else {
                renderer.drawTextureRounded(
                    &slotPtr->texture, containRect(slotPtr->texture, imageArea),
                    kCardRadius - 2.f, nxui::Color::white());
            }
        } else {
            renderer.drawRoundedRect(card.shrunk(10.f),
                                     m_theme->panelHighlight.withAlpha(0.10f), 10.f);
        }
        // Files: filename sits under the thumbnail. SGDB: dimensions overlay the focused card.
        const bool focused = m_chromeFocus == ChromeFocus::Gallery && index == m_selected;
        if (bodyFont && (focused || filesMode)) {
            std::string caption;
            if (filesMode && index < static_cast<int>(m_localEntries.size())) {
                caption = m_localEntries[static_cast<std::size_t>(index)].name;
            } else if (!filesMode && slotPtr) {
                const auto& c = slotPtr->candidate;
                if (c.width > 0 && c.height > 0)
                    caption = std::to_string(c.width) + "×" + std::to_string(c.height);
            }
            if (!caption.empty()) {
                constexpr float kNameScale = 0.62f;
                const float maxW = card.width - 8.f;
                if (bodyFont->measure(caption).x * kNameScale > maxW) {
                    while (caption.size() > 1
                           && bodyFont->measure(caption + "…").x * kNameScale > maxW)
                        caption.pop_back();
                    caption += "…";
                }
                const float tw = bodyFont->measure(caption).x * kNameScale;
                const float th = bodyFont->measure(caption).y * kNameScale;
                if (filesMode) {
                    renderer.drawText(
                        caption,
                        {card.x + (card.width - tw) * 0.5f, card.bottom() + 4.f},
                        bodyFont,
                        focused ? m_theme->textPrimary : m_theme->textSecondary,
                        kNameScale);
                } else {
                    const nxui::Rect strip{card.x + 5.f, card.bottom() - th - 10.f,
                                           card.width - 10.f, th + 7.f};
                    renderer.drawRoundedRect(strip, nxui::Color(0.f, 0.f, 0.f, 0.58f), 7.f);
                    renderer.drawText(caption, {strip.x + 6.f, strip.y + 3.5f}, bodyFont,
                                      nxui::Color::white(), kNameScale);
                }
            }
        }
        if (focused)
            renderer.drawRoundedRectOutline(card.expanded(3.f), m_theme->cursorNormal,
                                            kCardRadius + 2.f, 3.5f);
    }
    renderer.popClipRect();

    if (bodyFont && count > 0) {
        const std::string meta = std::to_string(count)
            + i18n.tr("picker.meta.results", " results")
            + "  ·  "
            + i18n.tr("picker.meta.page", "Page ")
            + std::to_string(page + 1) + "/" + std::to_string(pageCount);
        renderer.drawText(meta, {textX, footY - 6.f}, bodyFont,
                          m_theme->textSecondary, 0.82f);
    }
    if (filesMode && count == 0 && bodyFont) {
        const std::string emptyMsg =
            i18n.tr("picker.files.empty_prefix", "No images found in ")
            + m_localBrowseRoot;
        renderer.drawText(
            emptyMsg,
            {textX, gridTop + 8.f}, bodyFont, m_theme->textPrimary, 0.95f);
        renderer.drawText(
            i18n.tr("picker.files.formats",
                    "Copy JPG, PNG, WebP or ICO files there (max 12 MiB, 3840x2160). Folders work too."),
            {textX, gridTop + 44.f}, bodyFont, m_theme->textSecondary, 0.85f);
    }
}

void SteamGridDbPickerScreen::moveSelection(int dx, int dy) {
    // Allow gallery / chrome movement while thumbs decode. Only block during a
    // full-panel search/apply wait (spinner covers the grid anyway).
    if (m_loading && m_source != Source::Files) return;

    if (m_chromeFocus == ChromeFocus::Tabs) {
        if (dy > 0) {
            m_chromeFocus = ChromeFocus::Search;
            return;
        }
        if (dx != 0) {
            const int tabs = tabCount();
            m_tabFocusIndex = std::clamp(m_tabFocusIndex + dx, 0, tabs - 1);
            return;
        }
        return;
    }
    if (m_chromeFocus == ChromeFocus::Search) {
        if (dy < 0) {
            m_chromeFocus = ChromeFocus::Tabs;
            m_tabFocusIndex = activeTab();
            return;
        }
        if (dy > 0) {
            m_chromeFocus = ChromeFocus::Gallery;
            return;
        }
        return;
    }

    if (m_pickingGame) {
        const int count = gameListCount();
        if (count <= 0) {
            if (dy < 0) {
                m_chromeFocus = ChromeFocus::Search;
            }
            return;
        }
        if (dy < 0 && m_selected <= 0) {
            m_chromeFocus = ChromeFocus::Search;
            return;
        }
        int target = m_selected + dy;
        if (dx != 0) target = m_selected + dx;
        if (target >= 0 && target < count) m_selected = target;
        return;
    }
    const int count = artworkCount();
    if (count <= 0) {
        if (dy < 0)
            m_chromeFocus = ChromeFocus::Search;
        return;
    }
    float cardW, cardH, gapX, gapY;
    int columns = 4, rows = 3;
    cardMetrics(cardW, cardH, gapX, gapY, columns, rows);
    if (dy < 0 && m_selected < columns) {
        m_chromeFocus = ChromeFocus::Search;
        return;
    }
    int target = m_selected + dx + dy * columns;
    if (target >= 0 && target < count) m_selected = target;
}

void SteamGridDbPickerScreen::activateSelection() {
    if (m_loading) return;
    if (m_chromeFocus == ChromeFocus::Tabs) {
        selectTab(m_tabFocusIndex);
        // Stay on the tab chip — jumping into the gallery (especially empty
        // Files) felt jarring / softlocked.
        m_chromeFocus = ChromeFocus::Tabs;
        m_tabFocusIndex = activeTab();
        return;
    }
    if (m_chromeFocus == ChromeFocus::Search) {
        if (m_source == Source::SteamGridDb && m_searchCb)
            m_searchCb();
        return;
    }
    if (m_pickingGame) {
        const int count = gameListCount();
        if (m_selected < 0 || m_selected >= count) return;
        const GameMatch match = m_gameMatches[(size_t)m_selected];
        m_loading = true;
        m_message = "Loading artwork for " + match.name + "...";
        if (m_pickGameCb) m_pickGameCb(m_result, match);
        return;
    }
    const int count = artworkCount();
    if (m_selected < 0 || m_selected >= count) return;
    if (m_source == Source::Files) {
        const auto& entry = m_localEntries[static_cast<std::size_t>(m_selected)];
        if (entry.isDirectory) {
            enterLocalDirectory(entry.path);
            return;
        }
        m_loading = true;
        m_message = "Applying selection...";
        if (m_applyLocalCb) m_applyLocalCb(entry.path);
        return;
    }
    m_loading = true;
    m_message = "Applying selection...";
    if (m_applyCb) m_applyCb(m_result, m_result.candidates[(size_t)m_selected]);
}

void SteamGridDbPickerScreen::handleTouch(nxui::Input& input) {
    if (!m_active || !input.touchUp()) return;
    // Files stays interactive while thumbs decode; SGDB search still blocks.
    if (m_loading && m_source != Source::Files) return;

    for (int i = 0; i < tabCount(); ++i) {
        if (m_tabRects[(size_t)i].contains(input.touchX(), input.touchY())) {
            m_chromeFocus = ChromeFocus::Tabs;
            selectTab(i);
            m_tabFocusIndex = activeTab();
            return;
        }
    }
    if (m_searchFieldRect.width > 1.f
        && m_searchFieldRect.contains(input.touchX(), input.touchY())) {
        m_chromeFocus = ChromeFocus::Search;
        if (m_source == Source::SteamGridDb && m_searchCb)
            m_searchCb();
        return;
    }

    if (m_pickingGame) {
        m_chromeFocus = ChromeFocus::Gallery;
        const int count = gameListCount();
        const int windowStart = std::max(0, std::min(m_selected - kGameListVisible / 2,
                                                     std::max(0, count - kGameListVisible)));
        for (int local = 0; local < kGameListVisible; ++local) {
            const int index = windowStart + local;
            if (index >= count
                || !m_visibleRects[(size_t)local].contains(input.touchX(), input.touchY()))
                continue;
            if (m_selected == index) activateSelection();
            else m_selected = index;
            return;
        }
        return;
    }

    m_chromeFocus = ChromeFocus::Gallery;
    const int count = artworkCount();
    const int pageSize = perPage();
    const int page = count > 0 ? m_selected / pageSize : 0;
    for (int local = 0; local < pageSize; ++local) {
        const int index = page * pageSize + local;
        nxui::Rect hit = local < (int)m_visibleRects.size()
            ? m_visibleRects[(size_t)local] : nxui::Rect{};
        if (m_source == Source::Files)
            hit.height += kFilesCaptionBand;
        if (index >= count || hit.width <= 0.f
            || !hit.contains(input.touchX(), input.touchY()))
            continue;
        if (m_selected == index) activateSelection();
        else m_selected = index;
        return;
    }
}
