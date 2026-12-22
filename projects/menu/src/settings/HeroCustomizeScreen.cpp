#include "HeroCustomizeScreen.hpp"

#include "steamgriddb/ArtworkSlots.hpp"

#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr float kPanelMargin = 32.f;
constexpr float kPanelRadius = 26.f;
constexpr float kTabWidth = 260.f;
constexpr float kTabRowHeight = 58.f;
constexpr float kTabRailInset = 14.f;
constexpr float kTabCardGap = 8.f;
constexpr float kInnerPad = 30.f;
// Keep Save/Cancel above the universal legend capsules at the screen edge.
constexpr float kLegendReserve = 52.f;
constexpr float kZoomMin = 1.f;
constexpr float kZoomMax = 2.5f;

std::string ellipsize(nxui::Font* font, const std::string& text, float maxW, float scale) {
    if (!font || text.empty() || maxW <= 1.f)
        return text;
    if (font->measure(text).x * scale <= maxW)
        return text;
    std::string out = text;
    const std::string ellipsis = "...";
    while (out.size() > 1) {
        out.pop_back();
        if (font->measure(out + ellipsis).x * scale <= maxW)
            return out + ellipsis;
    }
    return ellipsis;
}

bool hit(const nxui::Rect& r, float x, float y) {
    return x >= r.x && x <= r.right() && y >= r.y && y <= r.bottom();
}

} // namespace

HeroCustomizeScreen::HeroCustomizeScreen(nxui::GpuDevice& gpu, nxui::Renderer& renderer)
    : m_gpu(gpu), m_renderer(renderer) {
    setRect({0.f, 0.f, m_canvasW, m_canvasH});
    setVisible(false);
    setFocusable(true);
    setFrameworkTouchEnabled(false);
    setLiquidGlassEnabled(false);
    setBlurEnabled(false);
    setBaseColor({0.f, 0.f, 0.f, 0.f});
    setBorderColor({0.f, 0.f, 0.f, 0.f});

    auto addNav = [this](nxui::Button button, int dx, int dy) {
        addAction(static_cast<std::uint64_t>(button), [this, dx, dy]() {
            if (m_adjusting) return;
            moveFocus(dx, dy);
        });
    };
    addNav(nxui::Button::DLeft, -1, 0);
    addNav(nxui::Button::LStickL, -1, 0);
    addNav(nxui::Button::DRight, 1, 0);
    addNav(nxui::Button::LStickR, 1, 0);
    addNav(nxui::Button::DUp, 0, -1);
    addNav(nxui::Button::LStickU, 0, -1);
    addNav(nxui::Button::DDown, 0, 1);
    addNav(nxui::Button::LStickD, 0, 1);

    addAction(static_cast<std::uint64_t>(nxui::Button::L), [this]() {
        if (m_adjusting) return;
        if (m_mode == Mode::Wallpaper)
            cycleWallpaperSlot(-1);
        else if (m_mode == Mode::Art)
            cycleArtSlot(-1);
        else
            setPortraitSlot(false);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::R), [this]() {
        if (m_adjusting) return;
        if (m_mode == Mode::Wallpaper)
            cycleWallpaperSlot(1);
        else if (m_mode == Mode::Art)
            cycleArtSlot(1);
        else
            setPortraitSlot(true);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZL), [this]() {
        if (m_adjusting) return;
        if (m_mode == Mode::Wallpaper)
            cycleWallpaperSlot(-1);
        else if (m_mode == Mode::Art)
            cycleArtSlot(-1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZR), [this]() {
        if (m_adjusting) return;
        if (m_mode == Mode::Wallpaper)
            cycleWallpaperSlot(1);
        else if (m_mode == Mode::Art)
            cycleArtSlot(1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::A), [this]() { activateFocused(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::B), [this]() {
        if (m_adjusting)
            endAdjustKeep(); // keep crop changes; leave adjust mode
        else
            cancelAndClose();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::Y), [this]() {
        if (m_adjusting)
            resetActiveSlot();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::X), [this]() {
        if (m_adjusting)
            toggleFit();
    });
}

void HeroCustomizeScreen::setCanvasSize(float width, float height) {
    m_canvasW = std::max(1.f, width);
    m_canvasH = std::max(1.f, height);
    setRect({0.f, 0.f, m_canvasW, m_canvasH});
}

void HeroCustomizeScreen::setHomeTileMetrics(float cellW, float cellH,
                                             float padX, float padY) {
    m_homeCellW = std::max(1.f, cellW);
    m_homeCellH = std::max(1.f, cellH);
    m_homePadX = std::max(0.f, padX);
    m_homePadY = std::max(0.f, padY);
}

void HeroCustomizeScreen::show(std::uint64_t titleId, const std::string& title) {
    m_mode = Mode::Hero;
    m_slotCols = m_slotRows = 0;
    m_slotLabel.clear();
    m_savePosterPresentation = false;
    m_sourcePath = SteamGridDbManager::heroPath(titleId);
    m_titleId = titleId;
    m_title = title;
    m_portraitSlot = m_canvasH > m_canvasW + 0.5f;
    m_landscape = SteamGridDbManager::heroPresentation(titleId, false);
    m_portrait = SteamGridDbManager::heroPresentation(titleId, true);
    m_adjusting = false;
    m_focus = FocusItem::Tabs; // start on Landscape / Portrait rail
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
    m_active = true;
    setVisible(true);
}

bool HeroCustomizeScreen::showForSlot(std::uint64_t titleId, const std::string& title,
                                    int cols, int rows) {
    const std::string source = SteamGridDbManager::slotSourcePath(titleId, cols, rows);
    if (titleId == 0 || source.empty()) return false;
    m_mode = Mode::Slot;
    m_slotCols = cols;
    m_slotRows = rows;
    m_slotLabel.clear();
    m_savePosterPresentation = false;
    m_sourcePath = source;
    m_titleId = titleId;
    m_title = title;
    m_portraitSlot = false;
    // Prefer this span's crop; seed from the family shared key so Edit opens
    // near what HOME already shows (e.g. 1x2 inherits 2x3 until customized).
    m_landscape = SteamGridDbManager::slotPresentation(titleId, cols, rows);
    if (!SteamGridDbManager::hasSlotPresentation(titleId, cols, rows)) {
        using namespace steamgriddb::slots;
        const TileSpan shared = familyCropSpan(familyForSpan(cols, rows));
        if (shared.cols != cols || shared.rows != rows) {
            if (SteamGridDbManager::hasSlotPresentation(titleId, shared.cols, shared.rows))
                m_landscape = SteamGridDbManager::slotPresentation(
                    titleId, shared.cols, shared.rows);
            else if (familyForSpan(cols, rows) == ArtFamily::Tall
                     && SteamGridDbManager::hasPosterPresentation(titleId))
                m_landscape = SteamGridDbManager::posterPresentation(titleId);
        }
        // Uncropped 1x1 is contain-fit on HOME. Don't open the square as Fill.
        if (cols == 1 && rows == 1)
            m_landscape.fill = false;
    }
    m_portrait = m_landscape;
    m_adjusting = false;
    m_focus = FocusItem::Preview;
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
    m_active = true;
    setVisible(true);
    return true;
}

bool HeroCustomizeScreen::showForParent(std::uint64_t titleId, const std::string& title,
                                        SteamGridDbManager::ArtworkKind kind) {
    if (titleId == 0) return false;
    namespace slots = steamgriddb::slots;
    std::string source;
    int cols = 1;
    int rows = 1;
    std::string label;
    bool savePoster = false;
    SteamGridDbManager::HeroPresentation presentation{};
    using Kind = SteamGridDbManager::ArtworkKind;
    switch (kind) {
    case Kind::Poster:
        // Single-row Poster crop — 2:3 frame, own metadata (not the tall 2x3 slot).
        if (!SteamGridDbManager::hasPoster(titleId)) return false;
        source = SteamGridDbManager::posterPath(titleId);
        cols = 2;
        rows = 3;
        label = "Poster";
        savePoster = true;
        presentation = SteamGridDbManager::posterPresentation(titleId);
        // HOME letterboxes uncapped posters (decodeFit + contain). Open Adjust
        // in Fit so short art shows empty margins until the user zooms / Fill.
        if (!SteamGridDbManager::hasPosterPresentation(titleId))
            presentation.fill = false;
        break;
    case Kind::GridWide:
        if (!SteamGridDbManager::hasGridWide(titleId)) return false;
        source = SteamGridDbManager::gridWidePath(titleId);
        cols = slots::kWideCropCols;
        rows = slots::kWideCropRows;
        presentation = SteamGridDbManager::slotPresentation(titleId, cols, rows);
        break;
    case Kind::Icon:
    case Kind::GridSquare:
        if (SteamGridDbManager::hasGridSquare(titleId))
            source = SteamGridDbManager::gridSquarePath(titleId);
        else if (SteamGridDbManager::hasIcon(titleId))
            source = SteamGridDbManager::iconPath(titleId);
        else
            return false;
        cols = slots::kSquareSmallCols;
        rows = slots::kSquareSmallRows;
        presentation = SteamGridDbManager::slotPresentation(titleId, cols, rows);
        if (!SteamGridDbManager::hasSlotPresentation(titleId, cols, rows))
            presentation.fill = false;
        break;
    default:
        return false;
    }
    if (source.empty()) return false;
    m_mode = Mode::Slot;
    m_slotCols = cols;
    m_slotRows = rows;
    m_slotLabel = std::move(label);
    m_savePosterPresentation = savePoster;
    m_wallpaperPortrait = false;
    m_sourcePath = std::move(source);
    m_titleId = titleId;
    m_title = title;
    m_portraitSlot = false;
    m_landscape = presentation;
    m_portrait = m_landscape;
    m_adjusting = false;
    m_focus = FocusItem::Preview;
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
    m_active = true;
    setVisible(true);
    return true;
}

bool HeroCustomizeScreen::showForWallpapers(
    const std::array<WallpaperSlotInfo, kWallpaperSlotCount>& slots,
    int initialSlot) {
    m_wallpaperSlots = slots;
    m_wallpaperDirty = {};
    for (int i = 0; i < kWallpaperSlotCount; ++i)
        m_wallpaperDrafts[(size_t)i] = slots[(size_t)i].presentation;

    initialSlot = std::clamp(initialSlot, 0, kWallpaperSlotCount - 1);
    // Prefer the requested slot when it has art; otherwise first slot with art.
    if (m_wallpaperSlots[(size_t)initialSlot].path.empty()) {
        int fallback = -1;
        for (int i = 0; i < kWallpaperSlotCount; ++i) {
            if (!m_wallpaperSlots[(size_t)i].path.empty()) {
                fallback = i;
                break;
            }
        }
        if (fallback < 0)
            return false;
        initialSlot = fallback;
    }

    m_mode = Mode::Wallpaper;
    m_slotCols = 0;
    m_slotRows = 0;
    m_savePosterPresentation = false;
    m_titleId = 0;
    m_title.clear();
    m_portraitSlot = false;
    m_adjusting = false;
    m_focus = FocusItem::Preview;
    m_wallpaperSlotIndex = initialSlot;
    const auto& cur = m_wallpaperSlots[(size_t)initialSlot];
    m_slotLabel = cur.label;
    m_wallpaperPortrait = cur.portraitAspect;
    m_sourcePath = cur.path;
    m_landscape = m_wallpaperDrafts[(size_t)initialSlot];
    m_portrait = m_landscape;
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
    m_active = true;
    setVisible(true);
    return true;
}

bool HeroCustomizeScreen::showForArtBundle(std::uint64_t titleId,
                                           const std::string& title,
                                           const std::vector<ArtSlotInfo>& slots,
                                           int initialSlot) {
    if (titleId == 0 || slots.empty())
        return false;
    m_artSlots.clear();
    m_artDrafts.clear();
    m_artHeroPortraitDrafts.clear();
    m_artDirty.clear();
    for (const auto& slot : slots) {
        if (slot.path.empty() || (int)m_artSlots.size() >= kArtSlotMax)
            continue;
        m_artSlots.push_back(slot);
        m_artDrafts.push_back(slot.presentation);
        m_artHeroPortraitDrafts.push_back(slot.heroPortrait);
        m_artDirty.push_back(false);
    }
    if (m_artSlots.empty())
        return false;

    initialSlot = std::clamp(initialSlot, 0, (int)m_artSlots.size() - 1);
    m_mode = Mode::Art;
    m_titleId = titleId;
    m_title = title;
    m_savePosterPresentation = false;
    m_wallpaperPortrait = false;
    m_portraitSlot = false;
    m_adjusting = false;
    m_focus = FocusItem::Preview;
    m_artSlotIndex = initialSlot;
    setArtSlot(initialSlot);
    m_active = true;
    setVisible(true);
    return true;
}

void HeroCustomizeScreen::hide() {
    m_active = false;
    m_adjusting = false;
    setVisible(false);
    m_source = nxui::Texture{};
    m_sourceReady = false;
}

int HeroCustomizeScreen::multiTabCount() const {
    if (m_mode == Mode::Wallpaper)
        return kWallpaperSlotCount;
    if (m_mode == Mode::Art)
        return (int)m_artSlots.size();
    return 0;
}

HeroCustomizeScreen::Presentation& HeroCustomizeScreen::activeSlot() {
    if (m_mode == Mode::Wallpaper)
        return m_wallpaperDrafts[(size_t)std::clamp(m_wallpaperSlotIndex, 0,
                                                    kWallpaperSlotCount - 1)];
    if (m_mode == Mode::Art) {
        const int i = std::clamp(m_artSlotIndex, 0, std::max(0, (int)m_artSlots.size() - 1));
        if (!m_artSlots.empty() && m_artSlots[(size_t)i].hero && isPortraitCanvas())
            return m_artHeroPortraitDrafts[(size_t)i];
        return m_artDrafts[(size_t)i];
    }
    return m_portraitSlot ? m_portrait : m_landscape;
}

const HeroCustomizeScreen::Presentation& HeroCustomizeScreen::activeSlot() const {
    if (m_mode == Mode::Wallpaper)
        return m_wallpaperDrafts[(size_t)std::clamp(m_wallpaperSlotIndex, 0,
                                                    kWallpaperSlotCount - 1)];
    if (m_mode == Mode::Art) {
        const int i = std::clamp(m_artSlotIndex, 0, std::max(0, (int)m_artSlots.size() - 1));
        if (!m_artSlots.empty() && m_artSlots[(size_t)i].hero && isPortraitCanvas())
            return m_artHeroPortraitDrafts[(size_t)i];
        return m_artDrafts[(size_t)i];
    }
    return m_portraitSlot ? m_portrait : m_landscape;
}

void HeroCustomizeScreen::loadSourceTexture() {
    m_sourceReady = false;
    m_source = nxui::Texture{};
    // Hero/slot modes require a title; wallpaper mode uses a free path (titleId 0).
    if (m_mode != Mode::Wallpaper && m_titleId == 0)
        return;
    if (m_sourcePath.empty())
        return;
    m_sourceReady = m_source.loadFromFile(m_gpu, m_renderer, m_sourcePath, 960);
}

void HeroCustomizeScreen::setPortraitSlot(bool portrait) {
    if (m_mode == Mode::Slot || m_mode == Mode::Wallpaper || m_mode == Mode::Art)
        return;
    if (m_portraitSlot == portrait) return;
    if (m_adjusting)
        endAdjustKeep();
    m_portraitSlot = portrait;
}

void HeroCustomizeScreen::setWallpaperSlot(int index) {
    if (m_mode != Mode::Wallpaper)
        return;
    index = std::clamp(index, 0, kWallpaperSlotCount - 1);
    if (index == m_wallpaperSlotIndex)
        return;
    if (m_adjusting)
        endAdjustKeep();
    m_wallpaperSlotIndex = index;
    const auto& slot = m_wallpaperSlots[(size_t)index];
    m_slotLabel = slot.label;
    m_wallpaperPortrait = slot.portraitAspect;
    m_sourcePath = slot.path;
    m_landscape = m_wallpaperDrafts[(size_t)index];
    m_portrait = m_landscape;
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
}

void HeroCustomizeScreen::cycleWallpaperSlot(int delta) {
    if (m_mode != Mode::Wallpaper || delta == 0)
        return;
    int next = m_wallpaperSlotIndex;
    for (int step = 0; step < kWallpaperSlotCount; ++step) {
        next = (next + delta + kWallpaperSlotCount) % kWallpaperSlotCount;
        // Skip slots with no resolvable image (custom or inherited).
        if (!m_wallpaperSlots[(size_t)next].path.empty()) {
            setWallpaperSlot(next);
            return;
        }
    }
}

void HeroCustomizeScreen::setArtSlot(int index) {
    if (m_mode != Mode::Art || m_artSlots.empty())
        return;
    index = std::clamp(index, 0, (int)m_artSlots.size() - 1);
    if (m_adjusting)
        endAdjustKeep();
    m_artSlotIndex = index;
    const auto& slot = m_artSlots[(size_t)index];
    m_slotLabel = slot.label;
    m_slotCols = slot.cols;
    m_slotRows = slot.rows;
    m_savePosterPresentation = slot.posterPresentation;
    m_sourcePath = slot.path;
    // Hero crops follow the live canvas orientation (no Land/Port sub-tabs).
    m_portraitSlot = false;
    m_wallpaperPortrait = slot.hero && isPortraitCanvas();
    m_landscape = m_artDrafts[(size_t)index];
    m_portrait = slot.hero ? m_artHeroPortraitDrafts[(size_t)index] : m_landscape;
    m_sourceReady = false;
    m_source = nxui::Texture{};
    loadSourceTexture();
}

void HeroCustomizeScreen::cycleArtSlot(int delta) {
    if (m_mode != Mode::Art || delta == 0 || m_artSlots.empty())
        return;
    const int n = (int)m_artSlots.size();
    int next = m_artSlotIndex;
    for (int step = 0; step < n; ++step) {
        next = (next + delta + n) % n;
        if (!m_artSlots[(size_t)next].path.empty()) {
            setArtSlot(next);
            return;
        }
    }
}

void HeroCustomizeScreen::markMultiDirty() {
    if (m_mode == Mode::Wallpaper) {
        const int i = std::clamp(m_wallpaperSlotIndex, 0, kWallpaperSlotCount - 1);
        if (!m_wallpaperSlots[(size_t)i].path.empty())
            m_wallpaperDirty[(size_t)i] = true;
        return;
    }
    if (m_mode == Mode::Art && !m_artSlots.empty()) {
        const int i = std::clamp(m_artSlotIndex, 0, (int)m_artSlots.size() - 1);
        if (!m_artSlots[(size_t)i].path.empty())
            m_artDirty[(size_t)i] = true;
    }
}

void HeroCustomizeScreen::enterAdjust() {
    if (m_mode == Mode::Wallpaper) {
        const int i = std::clamp(m_wallpaperSlotIndex, 0, kWallpaperSlotCount - 1);
        if (m_wallpaperSlots[(size_t)i].path.empty() || !m_sourceReady)
            return;
    } else if (m_mode == Mode::Art) {
        if (m_artSlots.empty() || !m_sourceReady)
            return;
        const int i = std::clamp(m_artSlotIndex, 0, (int)m_artSlots.size() - 1);
        if (m_artSlots[(size_t)i].path.empty())
            return;
    }
    m_adjusting = true;
    m_focus = FocusItem::Preview;
    m_touchPanActive = false;
    m_pinchActive = false;
}

void HeroCustomizeScreen::endAdjustKeep() {
    m_adjusting = false;
    m_touchPanActive = false;
    m_pinchActive = false;
    m_focus = FocusItem::Preview;
}

void HeroCustomizeScreen::toggleFit() {
    activeSlot().fill = !activeSlot().fill;
    markMultiDirty();
}

void HeroCustomizeScreen::resetActiveSlot() {
    activeSlot() = Presentation{};
    // Poster and uncropped 1x1 return to HOME's contain, not Cover.
    if (m_savePosterPresentation
        || (m_slotCols == 1 && m_slotRows == 1 && m_mode != Mode::Wallpaper))
        activeSlot().fill = false;
    markMultiDirty();
}

void HeroCustomizeScreen::activateFocused() {
    if (m_adjusting) {
        endAdjustKeep();
        return;
    }
    switch (m_focus) {
        case FocusItem::Tabs:
            // Enter the pane (same idea as Theme Shop), don't flip Landscape/Portrait.
            m_focus = FocusItem::Preview;
            break;
        case FocusItem::Preview:
            enterAdjust();
            break;
        case FocusItem::Save:
            saveAndClose();
            break;
        case FocusItem::Cancel:
            cancelAndClose();
            break;
    }
}

void HeroCustomizeScreen::moveFocus(int dx, int dy) {
    if (m_adjusting) return;

    const bool topRail = isPortraitCanvas();

    // Landscape left rail: Up/Down switch tabs; Right → pane; Left from pane → tabs.
    if (!topRail) {
        if (m_focus == FocusItem::Tabs) {
            if (dx > 0) {
                m_focus = FocusItem::Preview;
                return;
            }
            if (m_mode == Mode::Wallpaper) {
                if (dy < 0) cycleWallpaperSlot(-1);
                if (dy > 0) cycleWallpaperSlot(1);
            } else if (m_mode == Mode::Art) {
                if (dy < 0) cycleArtSlot(-1);
                if (dy > 0) cycleArtSlot(1);
            } else {
                if (dy < 0) setPortraitSlot(false); // Up → Landscape
                if (dy > 0) setPortraitSlot(true);  // Down → Portrait
            }
            return;
        }

        if (dx < 0) {
            // Only the leftmost pane controls jump back to tabs.
            if (m_focus == FocusItem::Preview || m_focus == FocusItem::Save)
                m_focus = FocusItem::Tabs;
            else if (m_focus == FocusItem::Cancel)
                m_focus = FocusItem::Save;
            return;
        }
        if (dx > 0) {
            if (m_focus == FocusItem::Preview)
                m_focus = FocusItem::Save;
            else if (m_focus == FocusItem::Save)
                m_focus = FocusItem::Cancel;
            return;
        }
        if (dy > 0) {
            if (m_focus == FocusItem::Preview)
                m_focus = FocusItem::Save;
            else if (m_focus == FocusItem::Save)
                m_focus = FocusItem::Cancel;
            return;
        }
        if (dy < 0) {
            if (m_focus == FocusItem::Cancel)
                m_focus = FocusItem::Save;
            else if (m_focus == FocusItem::Save)
                m_focus = FocusItem::Preview;
            return;
        }
        return;
    }

    // Portrait top rail (rough; polish later when testing Flip-Grip).
    if (m_focus == FocusItem::Tabs) {
        if (m_mode == Mode::Wallpaper) {
            if (dx < 0) { cycleWallpaperSlot(-1); return; }
            if (dx > 0) { cycleWallpaperSlot(1); return; }
        } else if (m_mode == Mode::Art) {
            if (dx < 0) { cycleArtSlot(-1); return; }
            if (dx > 0) { cycleArtSlot(1); return; }
        } else {
            if (dx < 0) { setPortraitSlot(false); return; }
            if (dx > 0) { setPortraitSlot(true); return; }
        }
        if (dy > 0) { m_focus = FocusItem::Preview; return; }
        return;
    }
    if (dx != 0) {
        if (m_focus == FocusItem::Preview) {
            m_focus = dx < 0 ? FocusItem::Tabs : FocusItem::Save;
            return;
        }
        if (m_focus == FocusItem::Save) {
            m_focus = dx < 0 ? FocusItem::Preview : FocusItem::Cancel;
            return;
        }
        if (m_focus == FocusItem::Cancel) {
            if (dx < 0) m_focus = FocusItem::Save;
            return;
        }
    }
    if (dy < 0) {
        if (m_focus == FocusItem::Preview)
            m_focus = FocusItem::Tabs;
        else
            m_focus = FocusItem::Preview;
    } else if (dy > 0) {
        if (m_focus == FocusItem::Tabs)
            m_focus = FocusItem::Preview;
        else if (m_focus == FocusItem::Preview)
            m_focus = FocusItem::Save;
        else if (m_focus == FocusItem::Save)
            m_focus = FocusItem::Cancel;
    }
}

void HeroCustomizeScreen::saveAndClose() {
    if (m_adjusting)
        endAdjustKeep();
    if (m_mode == Mode::Wallpaper) {
        // Current slot counts as dirty if it has art (user may have opened and
        // left defaults after Adjust without an explicit mark).
        const int cur = std::clamp(m_wallpaperSlotIndex, 0, kWallpaperSlotCount - 1);
        if (!m_wallpaperSlots[(size_t)cur].path.empty())
            m_wallpaperDirty[(size_t)cur] = true;
        if (m_wallpaperSlotsSavedCb)
            m_wallpaperSlotsSavedCb(m_wallpaperDrafts, m_wallpaperDirty);
        hide();
        if (m_closedCb) m_closedCb();
        return;
    }
    if (m_mode == Mode::Art) {
        if (!m_artSlots.empty()) {
            const int cur = std::clamp(m_artSlotIndex, 0, (int)m_artSlots.size() - 1);
            if (!m_artSlots[(size_t)cur].path.empty())
                m_artDirty[(size_t)cur] = true;
        }
        if (m_artSlotsSavedCb)
            m_artSlotsSavedCb(m_artSlots, m_artDrafts, m_artHeroPortraitDrafts, m_artDirty);
        hide();
        if (m_closedCb) m_closedCb();
        return;
    }
    if (m_titleId != 0) {
        if (m_mode == Mode::Slot) {
            if (m_savePosterPresentation) {
                // New presentation uses a distinct cache key — do not wipe the
                // tall 400x600 sidecars (that made crop-save stall on SD writes).
                SteamGridDbManager::savePosterPresentation(m_titleId, m_landscape);
                steamgriddb::artwork::removeFit(
                    SteamGridDbManager::posterPath(m_titleId), 320, 480);
                steamgriddb::artwork::removeFit(
                    SteamGridDbManager::posterPath(m_titleId), 320, 490);
            } else {
                SteamGridDbManager::saveSlotPresentation(m_titleId, m_slotCols, m_slotRows,
                                                         m_landscape);
                if (m_slotCols > 0 && m_slotRows > 0) {
                    const std::string overrideName =
                        "slot_" + steamgriddb::slots::spanKey(m_slotCols, m_slotRows) + ".img";
                    SteamGridDbManager::clearFileDecodeCaches(m_titleId, overrideName.c_str());
                    // Tall inherit re-bakes poster.img into the slot canvas.
                    if (steamgriddb::slots::familyForSpan(m_slotCols, m_slotRows)
                        == steamgriddb::slots::ArtFamily::Tall)
                        SteamGridDbManager::clearFileDecodeCaches(m_titleId, "poster.img");
                    else if (steamgriddb::slots::familyForSpan(m_slotCols, m_slotRows)
                             == steamgriddb::slots::ArtFamily::Wide)
                        SteamGridDbManager::clearFileDecodeCaches(m_titleId, "gridwide.img");
                }
            }
        } else {
            SteamGridDbManager::saveHeroPresentation(m_titleId, false, m_landscape);
            SteamGridDbManager::saveHeroPresentation(m_titleId, true, m_portrait);
            SteamGridDbManager::clearHeroDecodeCaches(m_titleId);
        }
        if (m_savedCb)
            m_savedCb(m_titleId, m_savePosterPresentation);
    }
    hide();
    if (m_closedCb)
        m_closedCb();
}

void HeroCustomizeScreen::cancelAndClose() {
    // Discard unsaved edits (reload from disk next open).
    m_adjusting = false;
    hide();
    if (m_closedCb)
        m_closedCb();
}

nxui::Rect HeroCustomizeScreen::panelRect() const {
    // Match Theme Shop / Settings landscape panel (margin 32 all around).
    const bool portrait = m_canvasH > m_canvasW + 0.5f;
    if (portrait) {
        constexpr float kMarginX = 16.f;
        constexpr float kMarginY = 28.f;
        return {kMarginX, kMarginY,
                m_canvasW - 2.f * kMarginX,
                m_canvasH - 2.f * kMarginY};
    }
    return {kPanelMargin, kPanelMargin,
            m_canvasW - 2.f * kPanelMargin,
            m_canvasH - 2.f * kPanelMargin};
}

nxui::Rect HeroCustomizeScreen::tabsRect(const nxui::Rect& panel) const {
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float headerH = 86.f;
    if (topRail) {
        return {panel.x + kInnerPad * 0.4f,
                panel.y + headerH,
                panel.width - kInnerPad * 0.8f,
                kTabRowHeight + kTabRailInset};
    }
    return {panel.x + 18.f,
            panel.y + headerH,
            kTabWidth,
            panel.height - headerH - 24.f - kLegendReserve};
}

nxui::Rect HeroCustomizeScreen::contentRect(const nxui::Rect& panel) const {
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float headerH = 86.f;
    const nxui::Rect tabs = tabsRect(panel);
    if (topRail) {
        const float top = tabs.bottom() + 12.f;
        return {panel.x + kInnerPad,
                top,
                panel.width - kInnerPad * 2.f,
                panel.bottom() - 24.f - kLegendReserve - top};
    }
    return {tabs.right() + 18.f,
            panel.y + headerH,
            panel.right() - 24.f - (tabs.right() + 18.f),
            panel.height - headerH - 24.f - kLegendReserve};
}

nxui::Rect HeroCustomizeScreen::legendFooterRect() const {
    const nxui::Rect content = contentRect(panelRect());
    // Strip under the content pane (same reserve as contentRect's bottom pad).
    return {content.x, content.bottom(), content.width, kLegendReserve};
}

nxui::Rect HeroCustomizeScreen::previewFrame(const nxui::Rect& content) const {
    // Save/Cancel band under the preview; Fit/Fill is X in the legend (no pill).
    const float buttonBand = 72.f;
    const float adjustBand = 28.f;
    const float availH = std::max(120.f, content.height - buttonBand - adjustBand);
    const float availW = content.width;

    float w = 0.f;
    float h = 0.f;
    const bool artHero = m_mode == Mode::Art && !m_artSlots.empty()
        && m_artSlots[(size_t)std::clamp(m_artSlotIndex, 0,
                                         (int)m_artSlots.size() - 1)].hero;
    if (m_mode == Mode::Wallpaper || artHero) {
        const float aspect = (m_mode == Mode::Wallpaper ? m_wallpaperPortrait
                                                        : isPortraitCanvas())
            ? (9.f / 16.f) : (16.f / 9.f);
        w = availW;
        h = w / aspect;
        if (h > availH) {
            h = availH;
            w = h * aspect;
        }
    } else if (m_savePosterPresentation) {
        // Single-row Poster carousel is exact 2:3 (IconGrid kPosterBaseW × 1.5).
        // Preview the inset face HOME paints so art reaches the preview edge.
        constexpr float kPosterBaseW = 284.f;
        constexpr float kPosterAspect = 2.f / 3.f;
        constexpr float kPosterInset = 8.f;
        w = kPosterBaseW - 2.f * kPosterInset;
        h = kPosterBaseW / kPosterAspect - 2.f * kPosterInset;
        if (w > availW || h > availH) {
            const float scale = std::min(availW / std::max(1.f, w),
                                         availH / std::max(1.f, h));
            w *= scale;
            h *= scale;
        }
    } else if ((m_mode == Mode::Slot || m_mode == Mode::Art)
               && m_slotCols > 0 && m_slotRows > 0) {
        // Match the HOME face (span minus the card inset) so 3x2 / 4x2 keep
        // the shelf aspect and the art fills the preview instead of sitting
        // inside a black ring.
        const float inset = steamgriddb::slots::homeTileFaceInset(m_slotCols, m_slotRows);
        w = m_homeCellW * static_cast<float>(m_slotCols)
            + m_homePadX * static_cast<float>(m_slotCols - 1)
            - 2.f * inset;
        h = m_homeCellH * static_cast<float>(m_slotRows)
            + m_homePadY * static_cast<float>(m_slotRows - 1)
            - 2.f * inset;
        if (w > availW || h > availH) {
            const float scale = std::min(availW / std::max(1.f, w),
                                         availH / std::max(1.f, h));
            w *= scale;
            h *= scale;
        }
    } else {
        const float aspect = m_portraitSlot ? (9.f / 16.f) : (16.f / 9.f);
        w = availW;
        h = w / aspect;
        if (h > availH) {
            h = availH;
            w = h * aspect;
        }
    }

    const float x = content.x + (content.width - w) * 0.5f;
    // Center in the preview band so a true-size tile isn't stuck to the top.
    const float y = content.y + (availH - h) * 0.5f;
    return {x, y, w, h};
}

nxui::Rect HeroCustomizeScreen::previewArtRect(const nxui::Rect& frame) const {
    // previewFrame is already the HOME face, so crop and pan use the full preview.
    return frame;
}

nxui::Rect HeroCustomizeScreen::saveButtonRect(const nxui::Rect& content) const {
    const float btnW = 150.f;
    const float btnH = 48.f;
    const float y = content.bottom() - btnH;
    return {content.right() - btnW * 2.f - 12.f, y, btnW, btnH};
}

nxui::Rect HeroCustomizeScreen::cancelButtonRect(const nxui::Rect& content) const {
    const float btnW = 150.f;
    const float btnH = 48.f;
    const float y = content.bottom() - btnH;
    return {content.right() - btnW, y, btnW, btnH};
}

nxui::Rect HeroCustomizeScreen::multiTabRect(const nxui::Rect& tabs, int index,
                                             bool topRail) const {
    const int n = std::max(1, multiTabCount());
    index = std::clamp(index, 0, n - 1);
    const float tabH = kTabRowHeight - kTabCardGap;
    if (topRail) {
        const float gap = 6.f;
        const float tabW = (tabs.width - kTabRailInset * 2.f - gap * (float)(n - 1))
            / (float)n;
        return {tabs.x + kTabRailInset + (float)index * (tabW + gap),
                tabs.y + kTabRailInset, tabW, tabH};
    }
    return {tabs.x + kTabRailInset,
            tabs.y + kTabRailInset + (float)index * (tabH + kTabCardGap),
            tabs.width - kTabRailInset * 2.f, tabH};
}

nxui::Rect HeroCustomizeScreen::focusRectFor(FocusItem item) const {
    const nxui::Rect panel = panelRect();
    const nxui::Rect tabs = tabsRect(panel);
    const nxui::Rect content = contentRect(panel);
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float tabH = kTabRowHeight - kTabCardGap;
    switch (item) {
        case FocusItem::Tabs: {
            if (isMultiTabMode()) {
                const int idx = m_mode == Mode::Wallpaper
                    ? m_wallpaperSlotIndex : m_artSlotIndex;
                return multiTabRect(tabs, idx, topRail);
            }
            if (topRail) {
                const float gap = 8.f;
                const float tabW = (tabs.width - kTabRailInset * 2.f - gap) * 0.5f;
                const float x = tabs.x + kTabRailInset
                    + (m_portraitSlot ? (tabW + gap) : 0.f);
                return {x, tabs.y + kTabRailInset, tabW, tabH};
            }
            const float y = tabs.y + kTabRailInset
                + (m_portraitSlot ? (tabH + kTabCardGap) : 0.f);
            return {tabs.x + kTabRailInset, y,
                    tabs.width - kTabRailInset * 2.f, tabH};
        }
        case FocusItem::Preview:
            return previewFrame(content).expanded(4.f);
        case FocusItem::Save:
            return saveButtonRect(content).expanded(2.f);
        case FocusItem::Cancel:
            return cancelButtonRect(content).expanded(2.f);
    }
    return content;
}

nxui::Rect HeroCustomizeScreen::mappedRect(const nxui::Texture& texture,
                                           const nxui::Rect& area,
                                           bool fill, float focusX, float focusY,
                                           float zoom) {
    if (!texture.valid()) return area;
    focusX = std::clamp(focusX, 0.f, 1.f);
    focusY = std::clamp(focusY, 0.f, 1.f);
    zoom = std::clamp(zoom, kZoomMin, kZoomMax);
    const float scaleX = area.width / texture.width();
    const float scaleY = area.height / texture.height();
    const float scale = (fill ? std::max(scaleX, scaleY) : std::min(scaleX, scaleY)) * zoom;
    const float w = texture.width() * scale;
    const float h = texture.height() * scale;
    return {area.x + (area.width - w) * focusX, area.y + (area.height - h) * focusY, w, h};
}

void HeroCustomizeScreen::drawTab(nxui::Renderer& ren, const nxui::Rect& r,
                                  const std::string& label, bool selected,
                                  bool focused, bool enabled) const {
    if (!m_theme) return;
    const float a = enabled ? 1.f : 0.45f;
    const auto bg = selected
        ? m_theme->panelBase.withAlpha(0.98f * a)
        : m_theme->panelBorder.withAlpha(0.18f * a);
    ren.drawRoundedRect(r, bg, 16.f);
    ren.drawRoundedRectOutline(r, m_theme->panelBorder.withAlpha((selected ? 0.40f : 0.22f) * a),
                               16.f, 1.f);
    if (selected && enabled) {
        ren.drawRoundedRect({r.x + 8.f, r.y + 10.f, 4.f, r.height - 20.f},
                            m_theme->cursorNormal.withAlpha(0.95f), 2.f);
    }
    if (focused && enabled) {
        ren.drawRoundedRectOutline(r.expanded(2.f), m_theme->cursorNormal, 18.f, 2.2f);
    }
    if (m_font) {
        const float scale = label.size() > 10 ? 0.70f : 0.82f;
        const float tw = m_font->measure(label).x * scale;
        ren.drawText(label,
                     {r.x + (r.width - tw) * 0.5f + (selected ? 4.f : 0.f),
                      r.y + (r.height - 18.f) * 0.5f},
                     m_font, m_theme->textPrimary.withAlpha(a), scale);
    }
}

void HeroCustomizeScreen::drawActionButton(nxui::Renderer& ren, const nxui::Rect& r,
                                           const std::string& label, bool focused,
                                           bool primary) const {
    if (!m_theme) return;
    const auto bg = primary
        ? m_theme->cursorNormal.withAlpha(focused ? 0.95f : 0.78f)
        : m_theme->panelBorder.withAlpha(focused ? 0.42f : 0.24f);
    ren.drawRoundedRect(r, bg, 14.f);
    if (focused)
        ren.drawRoundedRectOutline(r.expanded(2.f), m_theme->cursorNormal, 16.f, 2.f);
    if (m_font) {
        const float scale = 0.8f;
        const float tw = m_font->measure(label).x * scale;
        ren.drawText(label,
                     {r.x + (r.width - tw) * 0.5f, r.y + (r.height - 18.f) * 0.5f},
                     m_font, m_theme->textPrimary, scale);
    }
}

void HeroCustomizeScreen::handleFrame(nxui::Input& input) {
    if (!m_active) return;

    const nxui::Rect panel = panelRect();
    const nxui::Rect tabs = tabsRect(panel);
    const nxui::Rect content = contentRect(panel);
    const nxui::Rect frame = previewFrame(content);

    if (m_adjusting) {
        if (m_mode == Mode::Wallpaper
            && m_wallpaperSlots[(size_t)std::clamp(m_wallpaperSlotIndex, 0,
                                                   kWallpaperSlotCount - 1)].path.empty()) {
            endAdjustKeep();
            return;
        }
        if (m_mode == Mode::Art
            && (m_artSlots.empty()
                || m_artSlots[(size_t)std::clamp(m_artSlotIndex, 0,
                                                 (int)m_artSlots.size() - 1)].path.empty())) {
            endAdjustKeep();
            return;
        }
        bool moved = false;
        constexpr float kDead = 0.22f;
        const float lx = input.leftStickX();
        const float ly = input.leftStickY();
        if (std::abs(lx) > kDead || std::abs(ly) > kDead) {
            auto& slot = activeSlot();
            // ~1.4 focus units/sec at full stick (was 0.55 — felt sluggish).
            const float speed = 1.4f * (1.f / 60.f);
            slot.focusX = std::clamp(slot.focusX + lx * speed, 0.f, 1.f);
            slot.focusY = std::clamp(slot.focusY - ly * speed, 0.f, 1.f);
            moved = true;
        }
        // Right stick Y zooms (up = in).
        const float ry = input.rightStickY();
        if (std::abs(ry) > kDead) {
            auto& slot = activeSlot();
            // ~2.2 zoom units/sec at full stick (was 0.9).
            const float zoomSpeed = 2.2f * (1.f / 60.f);
            slot.setActiveZoom(slot.activeZoom() + ry * zoomSpeed);
            moved = true;
        }
        // D-pad nudges while adjusting (held for continuous crawl).
        auto& slot = activeSlot();
        constexpr float n = 0.028f;
        if (input.isHeld(nxui::Button::DLeft))  { slot.focusX = std::clamp(slot.focusX - n, 0.f, 1.f); moved = true; }
        if (input.isHeld(nxui::Button::DRight)) { slot.focusX = std::clamp(slot.focusX + n, 0.f, 1.f); moved = true; }
        if (input.isHeld(nxui::Button::DUp))    { slot.focusY = std::clamp(slot.focusY - n, 0.f, 1.f); moved = true; }
        if (input.isHeld(nxui::Button::DDown))  { slot.focusY = std::clamp(slot.focusY + n, 0.f, 1.f); moved = true; }
        if (moved)
            markMultiDirty();

        // Touch: pinch zoom (2 fingers) or drag pan (1 finger on the preview).
        const int touchCount = input.touchCount();
        if (touchCount >= 2) {
            const float x0 = input.touchPointX(0);
            const float y0 = input.touchPointY(0);
            const float x1 = input.touchPointX(1);
            const float y1 = input.touchPointY(1);
            const float dist = std::hypot(x1 - x0, y1 - y0);
            m_touchPanActive = false;
            if (!m_pinchActive || m_pinchLastDist < 1.f) {
                m_pinchActive = true;
                m_pinchLastDist = dist;
            } else if (dist > 1.f) {
                slot.setActiveZoom(slot.activeZoom() * (dist / m_pinchLastDist));
                m_pinchLastDist = dist;
                markMultiDirty();
            }
        } else {
            m_pinchActive = false;
            m_pinchLastDist = 0.f;
            if (touchCount == 1 && input.isTouching()) {
                const float tx = input.touchX();
                const float ty = input.touchY();
                if (input.touchDown()) {
                    if (hit(frame, tx, ty)) {
                        m_touchPanActive = true;
                        m_touchLastX = tx;
                        m_touchLastY = ty;
                    } else {
                        m_touchPanActive = false;
                    }
                } else if (m_touchPanActive) {
                    const nxui::Rect art = previewArtRect(frame);
                    const float dx = (tx - m_touchLastX) / std::max(1.f, art.width);
                    const float dy = (ty - m_touchLastY) / std::max(1.f, art.height);
                    // Drag the image with the finger (focus moves opposite).
                    slot.focusX = std::clamp(slot.focusX - dx, 0.f, 1.f);
                    slot.focusY = std::clamp(slot.focusY - dy, 0.f, 1.f);
                    m_touchLastX = tx;
                    m_touchLastY = ty;
                    markMultiDirty();
                }
            } else {
                m_touchPanActive = false;
            }
        }
    } else {
        m_touchPanActive = false;
        m_pinchActive = false;
    }

    if (!input.touchDown()) return;
    // Don't steal UI taps while a pan/pinch gesture owns the contact.
    if (m_touchPanActive || m_pinchActive) return;

    const float tx = input.touchX();
    const float ty = input.touchY();
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float tabH = kTabRowHeight - kTabCardGap;

    if (isMultiTabMode()) {
        const int n = multiTabCount();
        for (int i = 0; i < n; ++i) {
            if (!hit(multiTabRect(tabs, i, topRail), tx, ty))
                continue;
            if (m_mode == Mode::Wallpaper)
                setWallpaperSlot(i);
            else
                setArtSlot(i);
            m_focus = FocusItem::Tabs;
            return;
        }
    } else if (topRail) {
        const float gap = 8.f;
        const float tabW = (tabs.width - kTabRailInset * 2.f - gap) * 0.5f;
        const nxui::Rect land{tabs.x + kTabRailInset, tabs.y + kTabRailInset, tabW, tabH};
        const nxui::Rect port{land.right() + gap, land.y, tabW, tabH};
        if (hit(land, tx, ty)) { setPortraitSlot(false); m_focus = FocusItem::Tabs; return; }
        if (hit(port, tx, ty)) { setPortraitSlot(true); m_focus = FocusItem::Tabs; return; }
    } else {
        const nxui::Rect land{tabs.x + kTabRailInset, tabs.y + kTabRailInset,
                              tabs.width - kTabRailInset * 2.f, tabH};
        const nxui::Rect port{land.x, land.bottom() + kTabCardGap, land.width, tabH};
        if (hit(land, tx, ty)) { setPortraitSlot(false); m_focus = FocusItem::Tabs; return; }
        if (hit(port, tx, ty)) { setPortraitSlot(true); m_focus = FocusItem::Tabs; return; }
    }

    if (hit(saveButtonRect(content), tx, ty)) {
        if (!m_adjusting) saveAndClose();
        return;
    }
    if (hit(cancelButtonRect(content), tx, ty)) {
        cancelAndClose(); // discards unsaved edits
        return;
    }

    if (!m_adjusting && hit(frame, tx, ty)) {
        m_focus = FocusItem::Preview;
        enterAdjust();
    }
}

void HeroCustomizeScreen::onUpdate(float dt) {
    if (!m_active) return;
    m_uiTime += dt;
}

void HeroCustomizeScreen::onRender(nxui::Renderer& renderer) {
    if (!m_active || !m_theme) return;
    auto& i18n = nxui::I18n::instance();

    renderer.drawRect(rect(), nxui::Color(0.f, 0.f, 0.f, 0.55f));

    const nxui::Rect panel = panelRect();
    renderer.drawRoundedRect({panel.x, panel.y + 7.f, panel.width, panel.height},
                             nxui::Color(0.f, 0.f, 0.f, 0.20f), kPanelRadius);
    renderer.drawRoundedRect(panel, m_theme->panelBase.withAlpha(0.98f), kPanelRadius);
    renderer.drawRoundedRectOutline(panel.shrunk(1.f),
                                    m_theme->panelBorder.withAlpha(0.34f),
                                    kPanelRadius - 1.f, 1.4f);

    if (m_font) {
        const std::string heading = m_mode == Mode::Wallpaper
            ? i18n.tr("themeshop.customize.wallpaper_adjust_title", "Customize Wallpaper")
            : (m_mode == Mode::Art || m_mode == Mode::Slot
                   ? i18n.tr("game.artwork.adjust_title", "Adjust Artwork")
                   : i18n.tr("game.steamgriddb.customize_hero", "Customize Hero"));
        renderer.drawText(heading, {panel.x + kInnerPad, panel.y + 28.f}, m_font,
                          m_theme->textPrimary, 1.0f);
        std::string subtitle;
        if (m_mode == Mode::Wallpaper) {
            const int idx = std::clamp(m_wallpaperSlotIndex, 0, kWallpaperSlotCount - 1);
            subtitle = m_wallpaperSlots[(size_t)idx].detail.empty()
                ? m_wallpaperSlots[(size_t)idx].label
                : m_wallpaperSlots[(size_t)idx].detail;
        } else if (m_mode == Mode::Art && !m_artSlots.empty()) {
            const int idx = std::clamp(m_artSlotIndex, 0, (int)m_artSlots.size() - 1);
            const auto& slot = m_artSlots[(size_t)idx];
            const std::string kind = slot.detail.empty() ? slot.label : slot.detail;
            subtitle = m_title.empty() ? kind : (m_title + " · " + kind);
        } else if (!m_title.empty()) {
            const std::string slotTag = !m_slotLabel.empty()
                ? m_slotLabel
                : steamgriddb::slots::spanKey(m_slotCols, m_slotRows);
            subtitle = m_mode == Mode::Slot
                ? m_title + " · " + slotTag
                : m_title;
        }
        if (!subtitle.empty()) {
            const std::string title = ellipsize(m_font, subtitle, panel.width - kInnerPad * 2.f, 0.72f);
            renderer.drawText(title, {panel.x + kInnerPad, panel.y + 58.f}, m_font,
                              m_theme->textSecondary, 0.72f);
        }
    }

    const nxui::Rect tabs = tabsRect(panel);
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float tabH = kTabRowHeight - kTabCardGap;
    // Tab rail card backdrop (Theme Shop style).
    renderer.drawRoundedRect(tabs, m_theme->panelBase.withAlpha(
        m_theme->mode == nxui::ThemeMode::Dark ? 0.94f : 0.96f), topRail ? 20.f : 24.f);
    renderer.drawRoundedRectOutline(tabs, m_theme->panelBorder.withAlpha(0.30f),
                                    topRail ? 20.f : 24.f, 1.f);

    if (isMultiTabMode()) {
        const int n = multiTabCount();
        const int cur = m_mode == Mode::Wallpaper ? m_wallpaperSlotIndex : m_artSlotIndex;
        for (int i = 0; i < n; ++i) {
            const nxui::Rect r = multiTabRect(tabs, i, topRail);
            std::string label;
            bool hasArt = false;
            if (m_mode == Mode::Wallpaper) {
                label = m_wallpaperSlots[(size_t)i].label;
                hasArt = !m_wallpaperSlots[(size_t)i].path.empty();
            } else {
                label = m_artSlots[(size_t)i].label;
                hasArt = !m_artSlots[(size_t)i].path.empty();
            }
            drawTab(renderer, r, label, cur == i,
                    m_focus == FocusItem::Tabs && cur == i && !m_adjusting, hasArt);
        }
    } else {
        const bool slotMode = m_mode == Mode::Slot;
        const std::string landLabel = slotMode
            ? (!m_slotLabel.empty()
                   ? m_slotLabel
                   : steamgriddb::slots::spanKey(m_slotCols, m_slotRows))
            : i18n.tr("game.steamgriddb.hero_slot_landscape", "Landscape");
        const std::string portLabel = i18n.tr("game.steamgriddb.hero_slot_portrait", "Portrait");
        if (topRail) {
            const float gap = 8.f;
            const float tabW = (tabs.width - kTabRailInset * 2.f - gap) * 0.5f;
            const nxui::Rect land{tabs.x + kTabRailInset, tabs.y + kTabRailInset, tabW, tabH};
            const nxui::Rect port{land.right() + gap, land.y, tabW, tabH};
            drawTab(renderer, land, landLabel, !m_portraitSlot,
                    m_focus == FocusItem::Tabs && !m_portraitSlot && !m_adjusting);
            if (!slotMode)
                drawTab(renderer, port, portLabel, m_portraitSlot,
                        m_focus == FocusItem::Tabs && m_portraitSlot && !m_adjusting);
        } else {
            const nxui::Rect land{tabs.x + kTabRailInset, tabs.y + kTabRailInset,
                                  tabs.width - kTabRailInset * 2.f, tabH};
            const nxui::Rect port{land.x, land.bottom() + kTabCardGap, land.width, tabH};
            drawTab(renderer, land, landLabel, !m_portraitSlot,
                    m_focus == FocusItem::Tabs && !m_portraitSlot && !m_adjusting);
            if (!slotMode)
                drawTab(renderer, port, portLabel, m_portraitSlot,
                        m_focus == FocusItem::Tabs && m_portraitSlot && !m_adjusting);
        }
    }

    const nxui::Rect content = contentRect(panel);
    const nxui::Rect frame = previewFrame(content);
    renderer.drawRoundedRect(frame, nxui::Color(0.f, 0.f, 0.f, 0.55f), 12.f);
    const nxui::Rect art = previewArtRect(frame);
    const auto& slot = activeSlot();
    if (m_sourceReady && m_source.valid()) {
        const nxui::Rect mapped = mappedRect(m_source, art, slot.fill, slot.focusX,
                                             slot.focusY, slot.activeZoom());
        const float x0 = std::max(art.x, mapped.x);
        const float y0 = std::max(art.y, mapped.y);
        const float x1 = std::min(art.right(), mapped.right());
        const float y1 = std::min(art.bottom(), mapped.bottom());
        if (x1 > x0 + 0.5f && y1 > y0 + 0.5f
            && mapped.width > 0.5f && mapped.height > 0.5f) {
            const float sx = static_cast<float>(m_source.width()) / mapped.width;
            const float sy = static_cast<float>(m_source.height()) / mapped.height;
            const nxui::Rect src{
                (x0 - mapped.x) * sx,
                (y0 - mapped.y) * sy,
                (x1 - x0) * sx,
                (y1 - y0) * sy};
            const nxui::Rect dest{x0, y0, x1 - x0, y1 - y0};
            const bool fills = dest.width >= art.width - 0.75f
                && dest.height >= art.height - 0.75f;
            if (fills) {
                renderer.drawTextureSubRounded(&m_source, src, art, 12.f,
                                               nxui::Color::white());
            } else {
                renderer.drawTextureSub(&m_source, src, dest, nxui::Color::white());
            }
        }
    } else if (m_smallFont) {
        const std::string missing = m_mode == Mode::Wallpaper
            ? i18n.tr("themeshop.customize.wallpaper_missing", "No wallpaper yet")
            : i18n.tr("game.artwork.no_source", "No artwork to adjust.");
        const float tw = m_smallFont->measure(missing).x * 0.85f;
        renderer.drawText(missing,
                          {frame.x + (frame.width - tw) * 0.5f, frame.y + frame.height * 0.5f - 8.f},
                          m_smallFont, m_theme->textSecondary, 0.85f);
    }

    const bool previewFocused = (m_focus == FocusItem::Preview && !m_adjusting)
        || m_adjusting;
    if (previewFocused) {
        const float pulse = m_adjusting
            ? (0.75f + 0.25f * std::sin(m_uiTime * 5.f))
            : 1.f;
        renderer.drawRoundedRectOutline(frame.expanded(3.f),
                                        m_theme->cursorNormal.withAlpha(pulse), 14.f, 2.4f);
    } else {
        renderer.drawRoundedRectOutline(frame, m_theme->panelBorder.withAlpha(0.55f), 12.f, 1.5f);
    }

    // Fit/Fill: X in the universal legend while adjusting (no on-canvas pill).

    drawActionButton(renderer, saveButtonRect(content),
                     i18n.tr("button.save", "Save"),
                     m_focus == FocusItem::Save && !m_adjusting, true);
    drawActionButton(renderer, cancelButtonRect(content),
                     i18n.tr("button.cancel", "Cancel"),
                     m_focus == FocusItem::Cancel && !m_adjusting, false);
}
