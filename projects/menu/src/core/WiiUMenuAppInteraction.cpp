#include "WiiUMenuApp.hpp"
#include "steamgriddb/FaceUpload.hpp"
#include "widgets/GlossyIcon.hpp"
#include "widgets/FolderPalette.hpp"
#include "DebugLog.hpp"
#include "screen_fit.hpp"
#ifdef SWITCHU_MENU
#include <switchu/control_cache.hpp>
#include <switchu/pctl_honor.hpp>
#include <switch/services/pdm.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <limits>
#include <unordered_set>
#include <utility>
#include <vector>
#include <nxui/core/I18n.hpp>

namespace {
constexpr float kEditGhostMoveDuration = 0.20f;
// How long a dragged game must rest on a folder tile before it opens.
constexpr float kEditDragFolderHoldDelay = 0.55f;

// True when another meaningful button is down/held with a HOME shortcut —
// overlays like Ultrahand use L+R (+ face / D-pad) chords that should not
// fire Quick Settings / sort / move / launch / page / Plus / Minus taps.
bool homeChordHasCompanions(const nxui::Input& input, nxui::Button self,
                            nxui::Button alsoIgnore) {
    static constexpr nxui::Button kCompanions[] = {
        nxui::Button::A, nxui::Button::B, nxui::Button::X, nxui::Button::Y,
        nxui::Button::Plus, nxui::Button::Minus,
        nxui::Button::L, nxui::Button::R, nxui::Button::ZL, nxui::Button::ZR,
        nxui::Button::DLeft, nxui::Button::DRight, nxui::Button::DUp, nxui::Button::DDown,
        nxui::Button::LStick, nxui::Button::RStick,
    };
    for (nxui::Button b : kCompanions) {
        if (b == self || b == alsoIgnore)
            continue;
        if (input.isHeld(b) || input.isDown(b))
            return true;
    }
    return false;
}

bool homeChordHasCompanions(const nxui::Input& input, nxui::Button self) {
    return homeChordHasCompanions(input, self, self);
}

// Face / shoulder modifiers used by Ultrahand-style chords. Excludes D-pad so
// diagonals and solo browsing stay responsive; HOME spatial D-pad is gated when
// any of these are held.
bool homeChordHasOverlayModifiers(const nxui::Input& input) {
    static constexpr nxui::Button kModifiers[] = {
        nxui::Button::A, nxui::Button::B, nxui::Button::X, nxui::Button::Y,
        nxui::Button::Plus, nxui::Button::Minus,
        nxui::Button::L, nxui::Button::R, nxui::Button::ZL, nxui::Button::ZR,
        nxui::Button::LStick, nxui::Button::RStick,
    };
    for (nxui::Button b : kModifiers) {
        if (input.isHeld(b) || input.isDown(b))
            return true;
    }
    return false;
}

}

bool WiiUMenuApp::isEditableIcon(nxui::Widget* w) const {
    if (!w || w->tag() != "glossy_icon")
        return false;
    auto* icon = static_cast<GlossyIcon*>(w);
    const int index = findTitleIndex(icon->titleId());
    if (index < 0)
        return false;
    return m_openFolderId != 0
        ? m_model.at(index).isApplication()
        : (m_model.at(index).isApplication() || m_model.at(index).isFolder() ||
           m_model.at(index).isWidget());
}

std::string WiiUMenuApp::accessibilityContextFor(nxui::Widget* w) const {
    auto& i18n = nxui::I18n::instance();
    if (!w)
        return {};
    if (m_dialog && m_dialog->isActive() && w == m_dialog.get())
        return i18n.tr("accessibility.context.dialog", "Dialog");
    if (m_contextMenu && m_contextMenu->isActive() && w == m_contextMenu.get())
        return i18n.tr("accessibility.context.menu", "Context menu");
    if (m_userSelect && m_userSelect->isActive() && w == m_userSelect.get())
        return i18n.tr("accessibility.context.profile_selection", "Profile selection");
    if (m_settings && m_settings->isActive() && w == m_settings.get())
        return i18n.tr("accessibility.context.settings", "Settings");
    if (m_themeShop && m_themeShop->isActive() && w == m_themeShop.get())
        return i18n.tr("accessibility.context.themes", "Themes");
    if (w->tag() == "glossy_icon" && m_grid) {
        if (m_appLayoutMode == AppLayoutMode::DynamicLine)
            return i18n.tr("accessibility.context.main_menu", "Main menu")
                 + ", " + i18n.tr("accessibility.context.dynamic_line", "Center line");
        return i18n.tr("accessibility.context.main_menu", "Main menu")
             + ", " + i18n.tr("accessibility.context.page", "page") + " "
             + std::to_string(m_grid->currentPage() + 1)
             + " " + i18n.tr("accessibility.context.of", "of") + " "
             + std::to_string(m_grid->totalPages());
    }
    for (const auto& btn : m_sidebar.leftButtons())
        if (btn.get() == w) return i18n.tr("accessibility.context.left_sidebar", "Left sidebar");
    for (const auto& btn : m_sidebar.rightButtons())
        if (btn.get() == w) return i18n.tr("accessibility.context.right_sidebar", "Right sidebar");
    if (m_profileLock && m_profileLock.get() == w)
        return i18n.tr("accessibility.context.user_profiles", "User profiles");
    if (m_layoutFlip && m_layoutFlip.get() == w)
        return i18n.tr("accessibility.context.main_menu", "Main menu");
    if (m_orientationBtn && m_orientationBtn.get() == w)
        return i18n.tr("accessibility.context.main_menu", "Main menu");
    if (m_battery && m_battery.get() == w)
        return i18n.tr("accessibility.context.main_menu", "Main menu");
    return {};
}

std::string WiiUMenuApp::accessibilityActionsFor(nxui::Widget* w) const {
    auto& i18n = nxui::I18n::instance();
    if (!w)
        return {};
    if (m_editMode && w->tag() == "glossy_icon")
        return m_openFolderId != 0
            ? i18n.tr("accessibility.actions.edit_mode_folder", "Directional pad to choose the position. A to place. B to leave the folder while keeping the software selected.")
            : i18n.tr("accessibility.actions.edit_mode", "Directional pad to choose the new position. A to place or enter a folder. B to cancel.");
    if (w->tag() == "glossy_icon") {
        auto* icon = static_cast<GlossyIcon*>(w);
        if (icon->titleId() == 0)
            return i18n.tr("accessibility.actions.empty_slot", "Directional pad to navigate. Plus for options. Minus to change view.");
        const int index = findTitleIndex(icon->titleId());
        if (index >= 0 && m_model.at(index).isFolder())
            return i18n.tr("folder.open_hint", "A to open. Plus for folder options. Y to move. Minus to change view.");
        if (index >= 0 && m_model.at(index).isWidget() &&
            m_model.at(index).widgetType == switchu::widgets::WidgetType::RecentlyPlayed &&
            m_widgetStore.recentActivity().titleId != 0)
            return i18n.tr("accessibility.hints.recently_played_widget",
                           "A to launch the recently played game. Plus for widget options. Y to move.");
        if (index >= 0 && m_model.at(index).isWidget())
            return i18n.tr("accessibility.hints.widget",
                           "Plus for widget options. Y to move. Minus to change view.");
        if (icon->isNotLaunchable()) {
            return i18n.tr("accessibility.actions.game_blocked",
                           "A to show the reason. Plus for options. Y to move. Minus to change view.");
        }
        return m_config.giftWrapNewInstalls
            ? i18n.tr("accessibility.actions.game_launchable_rewrap",
                      "A to launch. Plus for options. Hold Plus for actions. Hold Minus to rewrap as a gift. Y to move. Minus to change view.")
            : i18n.tr("accessibility.actions.game_launchable",
                      "A to launch. Plus for options. Y to move. Minus to change view.");
    }
    if (m_settings && w == m_settings.get())
        return i18n.tr("accessibility.actions.settings", "Up and down to choose a category. A or right to enter. B to close.");
    if (m_themeShop && w == m_themeShop.get())
        return i18n.tr("accessibility.actions.themes", "Up and down to navigate. A to choose. B to close.");
    if ((m_dialog && w == m_dialog.get()) || (m_userSelect && w == m_userSelect.get()))
        return i18n.tr("accessibility.actions.dialog", "Left and right to change choice. A to confirm. B to cancel.");
    if (m_contextMenu && w == m_contextMenu.get())
        return i18n.tr("accessibility.actions.context_menu", "Up and down to choose. A to confirm. B to close.");
    return {};
}

std::string WiiUMenuApp::accessibilityPositionFor(nxui::Widget* w) const {
    if (!w || !m_config.accessibilitySpeakPosition)
        return {};

    auto& i18n = nxui::I18n::instance();
    if (w->tag() == "glossy_icon" && m_grid) {
        const int global = m_grid->focusedGlobalIndex();
        if (global >= 0) {
            if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
                const int total = (int)m_grid->allIcons().size();
                return i18n.tr("accessibility.context.dynamic_line", "Center line") + ", "
                     + i18n.tr("accessibility.position.item", "item") + " " + std::to_string(global + 1)
                     + " " + i18n.tr("accessibility.context.of", "of") + " " + std::to_string(total);
            }
            const int cols = std::max(1, m_grid->columns());
            const int rows = std::max(1, m_grid->rowsPerPage());
            const int local = global % std::max(1, m_grid->iconsPerPage());
            const int row = local / cols + 1;
            const int col = local % cols + 1;
            return i18n.tr("accessibility.position.row", "row") + " " + std::to_string(row)
                 + " " + i18n.tr("accessibility.context.of", "of") + " " + std::to_string(rows)
                 + ". " + i18n.tr("accessibility.position.column", "column") + " " + std::to_string(col)
                 + " " + i18n.tr("accessibility.context.of", "of") + " " + std::to_string(cols);
        }
    }

    auto describeLinear = [&](const auto& buttons) -> std::string {
        for (int i = 0; i < (int)buttons.size(); ++i) {
            if (buttons[(size_t)i].get() == w) {
                return std::to_string(i + 1) + " "
                     + i18n.tr("accessibility.context.of", "of") + " "
                     + std::to_string((int)buttons.size());
            }
        }
        return {};
    };

    if (auto text = describeLinear(m_sidebar.leftButtons()); !text.empty())
        return text;
    if (auto text = describeLinear(m_sidebar.rightButtons()); !text.empty())
        return text;

    return {};
}

void WiiUMenuApp::announceFocusedWidget(nxui::Widget* w) {
    if (!w)
        return;

    std::string hint = accessibilityActionsFor(w);
    std::string position = accessibilityPositionFor(w);

    std::string originalHint = w->accessibilityHint();
    if (m_accessibility.speakHints()) {
        if (!hint.empty())
            w->setAccessibilityHint(hint);
    } else {
        w->setAccessibilityHint({});
    }
    const bool forceRepeat = w->tag() == "glossy_icon";
    std::string summary = w->accessibilitySummary();
    if (summary.empty())
        summary = w->tag();
    m_accessibility.announceStructuredFocus(accessibilityContextFor(w),
                                            position,
                                            summary,
                                            forceRepeat);
    if ((m_accessibility.speakHints() && !hint.empty()) || !m_accessibility.speakHints())
        w->setAccessibilityHint(originalHint);
}

nxui::Texture* WiiUMenuApp::adoptEditGhostTexture(GlossyIcon* sourceIcon) {
    m_editGhostTexture.reset();
    if (!sourceIcon)
        return nullptr;

    // The held tile crosses between two unrelated streamer models when it
    // enters or leaves a folder. A borrowed pool texture can be detached or
    // recycled at that point, replacing the carried icon with a spinner (or,
    // worse, another game's icon). Give the ghost one stable texture for the
    // complete edit operation. The source bytes include custom SGDB icons.
    // Match on-tile art: grid 2x3 / 4x2 dedicated faces, else streamer poster.
    if (sourceIcon->entryKind() == GridEntryKind::Application) {
        const int cols = sourceIcon->gridSpanColumns();
        const int rows = sourceIcon->gridSpanRows();
        auto owned = std::make_unique<nxui::Texture>();
        if (switchu::widgets::isTallPosterGameTile(cols, rows)
            || switchu::widgets::isLandscapeWideGameTile(cols, rows)) {
            const auto face = steamgriddb::slots::resolveSlotFace(
                sourceIcon->titleId(), cols, rows);
            if (!face.path.empty()) {
                const auto& p = face.presentation;
                auto compressed = steamgriddb::artwork::loadCompressed(
                    face.path, face.width, face.height, p.fill, p.focusX,
                    p.focusY, p.activeZoom());
                if (!compressed.blocks.empty()
                    && steamgriddb::artwork::uploadCompressedFace(
                           *owned, app().gpu(), app().renderer(), compressed)) {
                    m_editGhostTexture = std::move(owned);
                    return m_editGhostTexture.get();
                }
                auto decoded = steamgriddb::slots::decodeSlotFace(face);
                if (!decoded.rgba.empty()) {
                    compressed = steamgriddb::artwork::compressRgba(
                        decoded.rgba.data(), decoded.width, decoded.height);
                    if (!compressed.blocks.empty()) {
                        steamgriddb::artwork::persistCompressed(
                            face.path, face.width, face.height, p.fill, p.focusX,
                            p.focusY, p.activeZoom(), compressed);
                    }
                    if (steamgriddb::artwork::uploadFacePreferCompressed(
                            *owned, app().gpu(), app().renderer(),
                            decoded.rgba.data(), decoded.width, decoded.height,
                            compressed, "ghost", sourceIcon->titleId())) {
                        m_editGhostTexture = std::move(owned);
                        return m_editGhostTexture.get();
                    }
                }
            }
        }
    }
    const bool preferPoster = sourceIcon->entryKind() == GridEntryKind::Application
        && preferPosterIconData(sourceIcon->titleId());
    std::string ghostPath;
    if (preferPoster)
        ghostPath = SteamGridDbManager::posterPath(sourceIcon->titleId());
    if (ghostPath.empty())
        ghostPath = SteamGridDbManager::slotSourcePath(
            sourceIcon->titleId(),
            sourceIcon->gridSpanColumns(),
            sourceIcon->gridSpanRows());
    if (!ghostPath.empty()) {
        auto owned = std::make_unique<nxui::Texture>();
        auto cached = steamgriddb::artwork::loadCompressedFit(ghostPath, 192, 192);
        if (!cached.blocks.empty()
            && steamgriddb::artwork::uploadCompressedFace(
                   *owned, app().gpu(), app().renderer(), cached)) {
            m_editGhostTexture = std::move(owned);
            return m_editGhostTexture.get();
        }
        auto decoded = steamgriddb::artwork::decodeFit(ghostPath, 192, 192);
        if (!decoded.rgba.empty()) {
            auto compressed = steamgriddb::artwork::compressRgba(
                decoded.rgba.data(), decoded.width, decoded.height);
            if (!compressed.blocks.empty())
                steamgriddb::artwork::persistCompressedFit(
                    ghostPath, 192, 192, compressed);
            if (steamgriddb::artwork::uploadFacePreferCompressed(
                    *owned, app().gpu(), app().renderer(),
                    decoded.rgba.data(), decoded.width, decoded.height,
                    compressed, "ghost", sourceIcon->titleId())) {
                m_editGhostTexture = std::move(owned);
                return m_editGhostTexture.get();
            }
        }
    }
    const auto bytes = AppListLoader::loadIconData(
        sourceIcon->titleId(), preferPoster,
        sourceIcon->gridSpanColumns(), sourceIcon->gridSpanRows());
    if (!bytes.empty()) {
        auto owned = std::make_unique<nxui::Texture>();
        if (steamgriddb::artwork::uploadMemoryBc7(
                *owned, app().gpu(), app().renderer(),
                bytes.data(), bytes.size(), 192, "ghost",
                sourceIcon->titleId())) {
            m_editGhostTexture = std::move(owned);
            return m_editGhostTexture.get();
        }
    }
    return sourceIcon->texture();
}

void WiiUMenuApp::startEditGhost(GlossyIcon* sourceIcon) {
    stopEditGhost();
    if (!sourceIcon)
        return;

    if (m_editSourceIndex >= 0)
        m_iconStreamer.setPinnedIndex(m_editSourceIndex);

    m_editSourceIcon = sourceIcon;
    m_editSourceIcon->setOpacity(0.10f);

    auto ghost = std::make_shared<GlossyIcon>();
    ghost->setTag("edit_ghost");
    ghost->setFocusable(false);
    ghost->setTitle(sourceIcon->title());
    ghost->setTitleId(sourceIcon->titleId());
    ghost->copyWidgetPresentationFrom(*sourceIcon);
    // copyWidgetPresentationFrom also copies the source's borrowed streamer
    // pointer. Install the owned texture afterwards so leaving a folder cannot
    // make the ghost inherit the first remaining game's recycled pool slot.
    // Wrapped gifts keep the gift face while dragging — never flash real art.
    if (sourceIcon->isGifted()) {
        ghost->setGiftTexture(sourceIcon->giftTexture()
                                  ? sourceIcon->giftTexture()
                                  : &m_giftTex);
        ghost->setGifted(true);
        ghost->setTexture(nullptr);
        ghost->setGridSpan(1, 1);
        ghost->setWideGameTextures(nullptr, nullptr);
        ghost->setTallGamePoster(nullptr);
        ghost->setPosterFrame(false);
    } else {
        ghost->setGifted(false);
        ghost->setTexture(adoptEditGhostTexture(sourceIcon));
    }
    ghost->setIsGameCard(sourceIcon->isGameCard());
    ghost->setGameCardTexture(sourceIcon->gameCardTexture());
    ghost->setNotLaunchable(sourceIcon->isNotLaunchable());
    // Empty unified slot is not launchable. Without the slot flag the ghost
    // takes the uninserted-cart grayscale while the tile is being moved.
    ghost->setCartridgeSlot(sourceIcon->isCartridgeSlot());
    ghost->setCartridgeEmpty(sourceIcon->isCartridgeEmpty());
    ghost->setCornerRadius(sourceIcon->cornerRadius());
    ghost->setBlurEnabled(false);
    ghost->setPanelOpacity(0.84f);
    ghost->setOpacity(0.84f);
    ghost->setScale(1.06f);
    ghost->forceVisible();

    m_editGhostTargetRect = m_grid
        ? m_grid->gridSpanRect(m_editSourceIndex,
                               ghost->gridSpanColumns(), ghost->gridSpanRows())
        : sourceIcon->focusRect();
    ghost->setRect(m_editGhostTargetRect);
    m_editGhostRect.setImmediate(m_editGhostTargetRect);
    m_editGhostRectInit = true;
    m_editGhostPulse = 0.f;

    m_editGhostIcon = ghost;
    DebugLog::log("[edit] ghost started index=%d title=0x%016lX ownedTexture=%d",
                  m_editSourceIndex,
                  static_cast<unsigned long>(sourceIcon->titleId()),
                  m_editGhostTexture ? 1 : 0);
}

void WiiUMenuApp::stopEditGhost() {
    if (m_editGhostIcon || m_editGhostTexture) {
        DebugLog::log("[edit] ghost stopping index=%d ownedTexture=%d",
                      m_editSourceIndex, m_editGhostTexture ? 1 : 0);
    }
    detachEditSourceIcon();

    m_editGhostIcon.reset();
    m_editGhostTexture.reset();
    m_editGhostRectInit = false;
    m_editGhostPulse = 0.f;
    m_editGhostTouchFollow = false;
    m_editDragEdgeDir = 0;
    m_editDragEdgeHold = 0.f;
    m_editDragFolderHold = 0.f;
    m_editDragFolderOpenWait = 0.f;
}

void WiiUMenuApp::detachEditSourceIcon() {
    m_iconStreamer.clearPinnedIndex();
    if (m_editSourceIcon)
        m_editSourceIcon->setOpacity(1.f);
    m_editSourceIcon = nullptr;
    if (m_editGhostIcon && !m_editGhostTexture)
        m_editGhostIcon->setTexture(nullptr);
    syncEditJiggle();
}

void WiiUMenuApp::syncEditJiggle() {
    float seed = 0.f;
    if (m_grid) {
        const auto& icons = m_grid->allIcons();
        for (std::size_t i = 0; i < icons.size(); ++i) {
            if (!icons[i])
                continue;
            const bool on = m_editMode && icons[i].get() != m_editSourceIcon;
            icons[i]->setJiggle(on, seed);
            seed += 1.7f;
        }
    }
    // Rails wobble in the same move mode (source face stays dim, no jiggle).
    auto jiggleRail = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons) {
        for (const auto& btn : buttons) {
            if (!btn)
                continue;
            const bool isSource = btn.get() == m_editSourceRailButton;
            const bool on = m_editMode && !isSource;
            btn->setJiggle(on, seed);
            seed += 1.7f;
        }
    };
    jiggleRail(m_sidebar.leftButtons());
    jiggleRail(m_sidebar.rightButtons());
}

void WiiUMenuApp::reattachEditSourceIcon() {
    if (!m_editMode || !m_grid || m_editHeldTitleId == 0)
        return;
    const int index = findTitleIndex(m_editHeldTitleId);
    if (index < 0 || index >= static_cast<int>(m_grid->allIcons().size())) {
        m_editSourceIndex = -1;
        return;
    }
    auto& icon = m_grid->allIcons()[static_cast<std::size_t>(index)];
    if (!icon)
        return;
    m_editSourceIndex = index;
    m_editSourceIcon = icon.get();
    m_editSourceIcon->setOpacity(0.10f);
    syncEditJiggle();
    m_iconStreamer.setPinnedIndex(index);
    if (m_editGhostIcon && !m_editGhostTexture) {
        if (m_editSourceIcon->isGifted()) {
            m_editGhostIcon->setGiftTexture(m_editSourceIcon->giftTexture()
                                                ? m_editSourceIcon->giftTexture()
                                                : &m_giftTex);
            m_editGhostIcon->setGifted(true);
            m_editGhostIcon->setTexture(nullptr);
        } else {
            m_editGhostIcon->setGifted(false);
            m_editGhostIcon->setTexture(m_editSourceIcon->texture());
        }
    }
}

void WiiUMenuApp::syncEditPlacementAfterModelChange(bool preferEmptySlot) {
    if (!m_editMode || !m_grid || m_model.count() <= 0)
        return;

    const int count = m_model.count();
    int target = m_editTargetIndex;
    const bool stale = target < 0 || target >= count;

    if (preferEmptySlot || stale) {
        target = 0;
        if (preferEmptySlot) {
            // Stay on the page the user is looking at. Scanning the whole
            // model yanked full folders onto a later blank page (jarring).
            const int perPage = std::max(1, m_grid->iconsPerPage());
            const int page = m_grid->currentPage();
            const int pageStart = page * perPage;
            const int pageEnd = std::min(pageStart + perPage, count);
            bool foundEmpty = false;
            for (int i = pageStart; i < pageEnd; ++i) {
                const auto& entry = m_model.at(i);
                if (entry.kind == GridEntryKind::Empty ||
                    (entry.titleId == 0 &&
                     entry.kind != GridEntryKind::WidgetContinuation)) {
                    target = i;
                    foundEmpty = true;
                    break;
                }
            }
            if (!foundEmpty) {
                target = pageStart;
                const auto& icons = m_grid->allIcons();
                for (int i = pageStart; i < pageEnd && i < static_cast<int>(icons.size()); ++i) {
                    if (icons[static_cast<std::size_t>(i)]
                        && icons[static_cast<std::size_t>(i)]->isFocusable()) {
                        target = i;
                        break;
                    }
                }
            }
        } else {
            const int focused = m_grid->focusedGlobalIndex();
            if (focused >= 0 && focused < count)
                target = focused;
        }
    }

    m_editTargetIndex = std::clamp(target, 0, count - 1);
    if (m_grid->focusGlobalIndex(m_editTargetIndex)) {
        if (auto* focused = m_grid->focusManager().current()) {
            focusManager().setFocus(focused);
            if (focused->tag() == "glossy_icon")
                bindEditActions(static_cast<GlossyIcon*>(focused));
        }
    }

    // Prefer-empty (and other retargets) can setPage onto a slot whose page
    // never received startAppear — GlossyIcons default to opacity 0, so a
    // reopen-while-moving folder looks empty. Snap the landing page visible.
    for (GlossyIcon* icon : m_grid->pageIcons()) {
        if (icon)
            icon->forceVisible();
    }

    const int spanColumns = m_editGhostIcon
        ? std::max(1, m_editGhostIcon->gridSpanColumns()) : 1;
    const int spanRows = m_editGhostIcon
        ? std::max(1, m_editGhostIcon->gridSpanRows()) : 1;
    m_editGhostTargetRect = m_grid->gridSpanRect(
        m_editTargetIndex, spanColumns, spanRows);
    if (m_editGhostIcon)
        m_editGhostIcon->setRect(m_editGhostTargetRect);
    updateCursor();
    DebugLog::log("[edit] sync placement target=%d preferEmpty=%d stale=%d page=%d",
                  m_editTargetIndex, preferEmptySlot ? 1 : 0, stale ? 1 : 0,
                  m_grid->currentPage());
}

void WiiUMenuApp::updateEditGhost(float dt) {
    if (!m_editMode || !m_editGhostIcon)
        return;

    if (m_editGhostTouchFollow) {
        // Free touch drag: keep the tile under the finger instead of snapping it
        // to the grid slots (the tracked slot still drives the drop target and
        // the cursor). Dragging past the grid's side edge flips pages, and
        // holding there keeps flipping.
        float w = m_editGhostTargetRect.width;
        float h = m_editGhostTargetRect.height;
        if (w <= 1.f || h <= 1.f) {
            const nxui::Rect cur = m_editGhostIcon->rect();
            w = cur.width;
            h = cur.height;
        }
        const nxui::Rect r{m_editGhostTouchPos.x - w * 0.5f,
                           m_editGhostTouchPos.y - h * 0.5f, w, h};
        m_editGhostRect.setImmediate(r);
        m_editGhostRectInit = true;
        m_editGhostPulse += dt;
        const float pulse = 0.80f + 0.08f * std::sin(m_editGhostPulse * 8.f);
        m_editGhostIcon->setOpacity(pulse);
        m_editGhostIcon->setPanelOpacity(std::min(1.f, pulse + 0.12f));
        m_editGhostIcon->setScale(1.07f + 0.025f * std::sin(m_editGhostPulse * 7.f));
        m_editGhostIcon->setRect(r);

        if (m_grid && m_appLayoutMode != AppLayoutMode::DynamicLine) {
            const nxui::Rect content = m_grid->contentRect();
            constexpr float kEdgeZone = 48.f;
            int dir = 0;
            if (content.width > 0.f) {
                if (m_editGhostTouchPos.x < content.x + kEdgeZone)
                    dir = -1;
                else if (m_editGhostTouchPos.x > content.x + content.width - kEdgeZone)
                    dir = +1;
            }
            if (dir == 0) {
                m_editDragEdgeDir = 0;
                m_editDragEdgeHold = 0.f;
            } else {
                if (dir != m_editDragEdgeDir) {
                    m_editDragEdgeDir = dir;
                    m_editDragEdgeHold = 0.f;
                }
                m_editDragEdgeHold += dt;
                constexpr float kEdgeHoldDelay = 0.45f;
                if (m_editDragEdgeHold >= kEdgeHoldDelay) {
                    m_editDragEdgeHold = 0.f;
                    flipPage(dir);
                }
            }
        }

        // Resting a dragged *game* on a folder tile opens it for slot pick.
        // Dragging a folder onto a folder must not open — nesting finishes on
        // drop without entering the destination.
        if (m_editDragFolderOpenWait > 0.f) {
            m_editDragFolderOpenWait -= dt;
            if (m_openFolderId != 0)
                m_editDragFolderOpenWait = 0.f;
        }
        const bool folderOpening = m_editDragFolderOpenWait > 0.f;
        const bool heldIsNestableTitle =
            m_editHeldTitleId != 0
            && !isFolderTitleId(m_editHeldTitleId)
            && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId);
        const bool canHoverOpen =
            m_openFolderId == 0 && !folderOpening && !m_folderCaptureRequested &&
            heldIsNestableTitle &&
            m_editTargetIndex >= 0 && m_editTargetIndex < m_model.count();
        if (canHoverOpen) {
            const int folderAnchor = resolveEditFolderDropAnchor(m_editTargetIndex);
            const AppEntry& hovered = m_model.at(
                folderAnchor >= 0 ? folderAnchor : m_editTargetIndex);
            if (hovered.isFolder()) {
                m_editDragFolderHold += dt;
                if (m_editDragFolderHold >= kEditDragFolderHoldDelay) {
                    m_editDragFolderHold = 0.f;
                    m_editDragFolderOpenWait = 0.75f;
                    // The slot index belongs to the root model that is about to
                    // be replaced; clearing it lets the folder's rebuild pick
                    // the first free slot for the carried ghost.
                    m_editTargetIndex = -1;
                    detachEditSourceIcon();
                    unbindEditActions();
                    requestOpenFolder(hovered.folderId);
                }
            } else {
                m_editDragFolderHold = 0.f;
            }
        } else {
            m_editDragFolderHold = 0.f;
        }
        return;
    }

    bool discreteTarget = false;
    if (m_editTargetRailSide >= 0) {
        const nxui::Rect r = m_sidebar.slotScreenRect(
            m_editTargetRailSide, m_editTargetRailSlot);
        if (r.width > 1.f && r.height > 1.f)
            m_editGhostTargetRect = r;
        discreteTarget = true;
    } else if (m_grid && m_editTargetIndex >= 0) {
        const int target = m_editTargetIndex;
        m_editGhostTargetRect = m_grid->gridSpanRect(
            target, m_editGhostIcon->gridSpanColumns(),
            m_editGhostIcon->gridSpanRows());
        discreteTarget = !m_grid->isLayoutMorphing();
    } else if (m_cursor && m_cursor->isVisible()) {
        m_editGhostTargetRect = m_cursor->currentRect();
    } else if (auto* cur = focusManager().current()) {
        if (cur->tag() == "glossy_icon")
            m_editGhostTargetRect = cur->focusRect().expanded(4.f);
        else if (isRailButton(cur))
            m_editGhostTargetRect = cur->focusRect();
    }

    m_editGhostPulse += dt;
    float pulse = 0.80f + 0.08f * std::sin(m_editGhostPulse * 8.f);
    m_editGhostIcon->setOpacity(pulse);
    m_editGhostIcon->setPanelOpacity(std::min(1.f, pulse + 0.12f));
    m_editGhostIcon->setScale(1.07f + 0.025f * std::sin(m_editGhostPulse * 7.f));

    if (!m_editGhostRectInit) {
        m_editGhostRect.setImmediate(m_editGhostTargetRect);
        m_editGhostRectInit = true;
    } else if (!discreteTarget) {
        m_editGhostRect.setImmediate(m_editGhostTargetRect);
    } else {
        const nxui::Rect cur = m_editGhostRect.target();
        constexpr float eps = 0.5f;
        if (std::abs(cur.x - m_editGhostTargetRect.x) >= eps ||
            std::abs(cur.y - m_editGhostTargetRect.y) >= eps ||
            std::abs(cur.width - m_editGhostTargetRect.width) >= eps ||
            std::abs(cur.height - m_editGhostTargetRect.height) >= eps) {
            const nxui::Vec2 from = m_editGhostRect.value().center();
            const nxui::Vec2 to = m_editGhostTargetRect.center();
            const float dist = (to - from).length();
            const float dur = kEditGhostMoveDuration
                            * (1.f + std::clamp(dist / 320.f, 0.f, 2.4f) * 0.50f);
            m_editGhostRect.set(m_editGhostTargetRect, dur, nxui::Easing::outCubic);
        }
    }

    m_editGhostIcon->setRect(m_editGhostRect.value());
}

void WiiUMenuApp::unbindEditActions() {
    unbindEditRailActions();
    if (!m_editBoundIcon)
        return;
    m_editBoundIcon->clearActions();
    m_editBoundIcon = nullptr;
}

void WiiUMenuApp::unbindEditRailActions() {
    if (!m_editBoundRailButton)
        return;
    m_editBoundRailButton->clearActions();
    m_editBoundRailButton = nullptr;
}

void WiiUMenuApp::bindEditActions(GlossyIcon* icon) {
    if (!icon)
        return;
    if (m_editBoundIcon == icon)
        return;

    unbindEditActions();
    m_editBoundIcon = icon;

    icon->addAction(static_cast<uint64_t>(nxui::Button::A), [this]() {
        // Placement exits edit mode before bubbled root A runs in the same
        // dispatch. Mark this press consumed so root does not arm Activate
        // (which would open the folder / launch the game we just placed).
        activateEditModeTarget();
        m_editPlacementConsumedA = true;
        cancelHomeChordShortcuts();
    });
    icon->addAction(static_cast<uint64_t>(nxui::Button::B), [this]() {
        // closeFolder rebuilds the grid; bubbled root B must not treat the
        // still-held title as a cancel after we have already left the folder.
        m_editConsumedB = true;
        if (m_openFolderId != 0) {
            closeFolder(true);
        } else {
            exitEditMode();
            m_audio.playSfx(Sfx::ModalHide);
        }
    });
    icon->addDirectionAction(nxui::FocusDirection::LEFT, [this]() {
        moveFocusedIcon(nxui::FocusDirection::LEFT);
    });
    icon->addDirectionAction(nxui::FocusDirection::RIGHT, [this]() {
        moveFocusedIcon(nxui::FocusDirection::RIGHT);
    });
    icon->addDirectionAction(nxui::FocusDirection::UP, [this]() {
        moveFocusedIcon(nxui::FocusDirection::UP);
    });
    icon->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        moveFocusedIcon(nxui::FocusDirection::DOWN);
    });
}

void WiiUMenuApp::followSingleRowEditFocus(int index) {
    if (!m_editMode || !m_grid || index < 0 || index >= m_model.count())
        return;
    m_editTargetRailSide = -1;
    m_editTargetRailSlot = -1;
    m_editTargetIndex = index;
    const auto& icons = m_grid->allIcons();
    if (index < static_cast<int>(icons.size()) && icons[static_cast<std::size_t>(index)]
        && icons[static_cast<std::size_t>(index)]->tag() == "glossy_icon") {
        bindEditActions(icons[static_cast<std::size_t>(index)].get());
    }
    if (m_editGhostIcon) {
        m_editGhostTargetRect = m_grid->gridSpanRect(
            m_editTargetIndex,
            m_editGhostIcon->gridSpanColumns(),
            m_editGhostIcon->gridSpanRows());
    }
    updateCursor();
    DebugLog::log("[edit] single-row carry target=%d", m_editTargetIndex);
}

void WiiUMenuApp::setEditRailSlotsVisible(bool show) {
    if (!sideRailsShown())
        show = false;
    // Idle: pack + center occupied. Move: empties sit under occupied (compacted).
    // Remount only when safe — rail edit keeps its source button pointer alive.
    if (show && !m_editSourceRailButton) {
        if (switchu::siderail::compactState(m_sideRail)) {
            m_sidebar.setState(m_sideRail);
            remountSidebarButtons();
            syncSideRailTitleIcons();
        }
    }
    m_sidebar.setShowEmptySlots(show);
    applySideRailVisibility();
}

void WiiUMenuApp::enterEditMode() {
    auto* cur = focusManager().current();
    if (isRailButton(cur)) {
        enterEditModeFromRail();
        return;
    }
    if (!isEditableIcon(cur))
        return;

    auto* icon = static_cast<GlossyIcon*>(cur);
    // A sorted grid (A-Z / Recent) only shows a projection of the personal
    // layout: drops resolved against the wrong slots and were re-sorted away.
    // Adopt the order on screen as "My order" first; nothing visibly moves.
    if (m_openFolderId == 0 && m_appLayoutMode == AppLayoutMode::Grid
        && m_config.sortMode != 0) {
        if (!m_lastProjectedSlots.empty())
            mutableLayoutSlots() = m_lastProjectedSlots;
        DebugLog::log("[edit] sort %d -> My order (adopted the on-screen order, %zu slots)",
                      m_config.sortMode, mutableLayoutSlots().size());
        m_config.sortMode = 0;
        m_config.save();
        m_layoutDirty = true;
    }
    m_editMode = true;
    m_editFromRail = false;
    m_editOriginRailSide = -1;
    m_editOriginRailSlot = -1;
    m_editTargetRailSide = -1;
    m_editTargetRailSlot = -1;
    m_editHeldRailSlot = {};
    m_editSourceIndex = m_grid ? m_grid->focusedGlobalIndex() : -1;
    m_editTargetIndex = m_editSourceIndex;
    m_editHeldTitleId = icon->titleId();
    m_editOriginFolderId = m_openFolderId;
    m_editOriginFolderIndex = m_openFolderId != 0 ? m_editSourceIndex : -1;
    m_editOriginRootSlot = m_openFolderId == 0 ? m_editSourceIndex : -1;
    m_editHeldTitle = icon->title();
    setEditRailSlotsVisible(m_openFolderId == 0);
    startEditGhost(icon);
    bindEditActions(icon);
    syncEditJiggle();
    m_titlePill->setText(nxui::I18n::instance().tr("game.move_prefix", "Move: ") + m_editHeldTitle);
    m_titlePill->setVisible(true);
    m_accessibility.announce(nxui::I18n::instance().tr(
        "accessibility.move_mode.enter",
        "Moving game: ") + m_editHeldTitle, true, true);
}

void WiiUMenuApp::exitEditMode() {
    if (!m_editMode)
        return;

    // Cancel only restores when enter vacated the origin (legacy path). Unified
    // rail move keeps the source slot occupied and dims the face instead.
    if (m_editFromRail && m_editOriginRailSide >= 0 && m_editOriginRailSlot >= 0
        && !m_editHeldRailSlot.empty()) {
        auto& side = m_editOriginRailSide == 0 ? m_sideRail.left : m_sideRail.right;
        auto& origin = side[static_cast<std::size_t>(m_editOriginRailSlot)];
        if (origin.empty())
            origin = m_editHeldRailSlot;
    }

    if (m_editSourceRailButton) {
        m_editSourceRailButton->setOpacity(1.f);
        m_editSourceRailButton->setPanelOpacity(1.f);
        m_editSourceRailButton->setJiggle(false);
        m_editSourceRailButton = nullptr;
    }

    const bool restoreRailFocus = m_editFromRail;
    const int restoreRailSide = m_editOriginRailSide;
    const int restoreRailSlot = m_editOriginRailSlot;
    const int restoreRootSlot = m_editOriginRootSlot;
    const int restoreFolderIndex = m_editOriginFolderIndex;
    const std::uint32_t restoreFolderId = m_editOriginFolderId;

    m_editMode = false;
    m_editConsumedB = false;
    unbindEditActions();
    m_editSourceIndex = -1;
    m_editTargetIndex = -1;
    m_editOriginRootSlot = -1;
    m_editOriginFolderIndex = -1;
    m_editOriginFolderId = 0;
    m_editHeldTitleId = 0;
    m_editHeldTitle.clear();
    m_editFromRail = false;
    m_editOriginRailSide = -1;
    m_editOriginRailSlot = -1;
    m_editTargetRailSide = -1;
    m_editTargetRailSlot = -1;
    m_editHeldRailSlot = {};
    stopEditGhost();
    setEditRailSlotsVisible(false);
    syncEditJiggle();

    // Cancel packs empty rail holes away. The cursor was following the carry
    // target, so put it back on the item that just returned home.
    if (restoreRailFocus && restoreRailSide >= 0 && restoreRailSlot >= 0) {
        if (AppletButton* btn = m_sidebar.findButtonForSlot(restoreRailSide, restoreRailSlot)) {
            m_suppressNextNavigateSfx = true;
            focusManager().setFocus(btn);
        }
    } else if (!isCurrentFocusableWidget(focusManager().current()) && m_grid) {
        const int restoreIndex = restoreFolderId != 0 ? restoreFolderIndex : restoreRootSlot;
        if (restoreIndex >= 0)
            m_grid->focusGlobalIndex(restoreIndex, true);
        if (auto* tile = m_grid->focusManager().current())
            focusManager().setFocus(tile);
    }
    snapCursorToFocus();

    auto* cur = focusManager().current();
    if (isEditableIcon(cur)) {
        auto* icon = static_cast<GlossyIcon*>(cur);
        m_titlePill->setText(icon->title());
        m_titlePill->setVisible(true);
    } else if (isRailButton(cur)) {
        // Keep focus on the rail; title pill hides for chrome.
        m_titlePill->hideAnimated();
    } else {
        m_titlePill->hideAnimated();
    }

    if (m_layoutDirty)
        saveMenuLayout();
}

bool WiiUMenuApp::commitEditModePlacement() {
    if (!m_editMode || !m_grid)
        return false;

    int from = m_editSourceIndex;
    int target = m_editTargetIndex;
    if (from < 0 || target < 0 || from >= m_model.count() || target >= m_model.count()) {
        DebugLog::log("[edit] commit failed: from=%d target=%d count=%d",
                      from, target, m_model.count());
        return false;
    }
    if (m_model.at(from).titleId == 0) {
        DebugLog::log("[edit] commit failed: source slot %d is empty", from);
        return false;
    }

    int oldPage = m_grid->currentPage();
    bool changed = (from != target);
    DebugLog::log("[edit] commit from=%d target=%d changed=%d", from, target,
                  changed ? 1 : 0);
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        if (!changed)
            return true;

        std::vector<std::uint64_t> visibleOrder;
        visibleOrder.reserve(static_cast<std::size_t>(m_model.count()));
        for (const auto& entry : m_model.entries()) {
            if (entry.titleId != 0 && entry.kind != GridEntryKind::WidgetContinuation)
                visibleOrder.push_back(entry.titleId);
        }
        auto sourceIt = std::find(visibleOrder.begin(), visibleOrder.end(),
                                  m_editHeldTitleId);
        if (sourceIt == visibleOrder.end()) {
            DebugLog::log("[edit] commit failed: held title %016lX not in the row",
                          static_cast<unsigned long>(m_editHeldTitleId));
            return false;
        }
        const std::size_t sourceOrder = static_cast<std::size_t>(
            std::distance(visibleOrder.begin(), sourceIt));
        const std::uint64_t targetTitleId = m_model.at(target).titleId;
        // A single row moves the held title to the drop position and shifts the
        // titles in between. (A swap sent the displaced title back to where the
        // held one came from, and an empty slot sent the held title to the end.)
        // The packed row index is the drop slot. Searching by title id sent the
        // tile to the first matching entry, which put it at the front when that
        // lookup missed the slot the user was actually on.
        std::size_t destinationOrder = 0;
        if (targetTitleId != 0) {
            if (target < 0 || target >= static_cast<int>(visibleOrder.size())
                || visibleOrder[static_cast<std::size_t>(target)] != targetTitleId) {
                const auto destinationIt = std::find(visibleOrder.begin(), visibleOrder.end(),
                                                     targetTitleId);
                if (destinationIt == visibleOrder.end()) {
                    DebugLog::log("[edit] commit failed: target title %016lX not in the row",
                                  static_cast<unsigned long>(targetTitleId));
                    return false;
                }
                destinationOrder = static_cast<std::size_t>(
                    std::distance(visibleOrder.begin(), destinationIt));
            } else {
                destinationOrder = static_cast<std::size_t>(target);
            }
        } else {
            // Empty slot: land after the titles that come before it.
            for (int i = 0; i < target; ++i) {
                const auto& entry = m_model.at(i);
                if (entry.titleId != 0 && entry.kind != GridEntryKind::WidgetContinuation
                    && entry.titleId != m_editHeldTitleId)
                    ++destinationOrder;
            }
        }
        const auto held = visibleOrder[sourceOrder];
        visibleOrder.erase(visibleOrder.begin() + static_cast<std::ptrdiff_t>(sourceOrder));
        destinationOrder = std::min(destinationOrder, visibleOrder.size());
        visibleOrder.insert(visibleOrder.begin() + static_cast<std::ptrdiff_t>(destinationOrder),
                            held);

        std::vector<std::size_t> visibleSlots;
        if (m_openFolderId != 0) {
            auto* folder = m_folderStore.find(m_openFolderId);
            if (!folder) {
                DebugLog::log("[edit] commit failed: folder %u not found", m_openFolderId);
                return false;
            }
            folder->titleIds = visibleOrder;
            if (!saveFoldersOrReport("move_single_row"))
                return false;
            refreshFolderPeekComposite(m_openFolderId);
        } else {
            const std::unordered_set<std::uint64_t> visibleIds(
                visibleOrder.begin(), visibleOrder.end());
            visibleSlots.reserve(visibleOrder.size());
            for (std::size_t index = 0; index < mutableLayoutSlots().size(); ++index) {
                if (visibleIds.count(mutableLayoutSlots()[index]))
                    visibleSlots.push_back(index);
            }
            if (visibleSlots.size() != visibleOrder.size()) {
                DebugLog::log("[edit] commit failed: layout has %zu of the row's %zu titles",
                              visibleSlots.size(), visibleOrder.size());
                return false;
            }
        }

        detachEditSourceIcon();
        unbindEditActions();
        if (m_openFolderId != 0) {
            m_editSourceIndex = static_cast<int>(destinationOrder);
            m_editTargetIndex = m_editSourceIndex;
            applyDisplayModel(buildOpenFolderModel(m_openFolderId),
                              m_editHeldTitleId, false);
        } else {
            for (std::size_t index = 0; index < visibleOrder.size(); ++index)
                mutableLayoutSlots()[visibleSlots[index]] = visibleOrder[index];
            m_editSourceIndex = static_cast<int>(destinationOrder);
            m_editTargetIndex = m_editSourceIndex;
            m_editOriginRootSlot = m_editSourceIndex;
            m_layoutDirty = true;
            applyDisplayModel(buildRootFolderModel(), m_editHeldTitleId, false);
            DebugLog::log("[edit] single-row landed title=%016lX dest=%zu index=%d",
                          static_cast<unsigned long>(m_editHeldTitleId),
                          destinationOrder, findTitleIndex(m_editHeldTitleId));
        }
        reattachEditSourceIcon();
        if (auto* focused = m_grid->focusManager().current()) {
            focusManager().setFocus(focused);
            if (focused->tag() == "glossy_icon")
                bindEditActions(static_cast<GlossyIcon*>(focused));
        }
        return true;
    }

    if (m_openFolderId == 0) {
        // Dropping out of a folder is handled earlier and only accepts a free
        // cell; anything else must not slip into the root layout, which would
        // leave the title in the folder as well.
        if (m_editOriginFolderId != 0)
            return false;

        const auto heldSize = layoutSlotSpan(m_editHeldTitleId);
        const int columns = std::max(1, m_grid->columns());
        const int rowsPerPage = std::max(1, m_grid->rowsPerPage());
        const int perPage = std::max(1, columns * rowsPerPage);

        // Resolve on a copy so a refused placement leaves the layout untouched.
        // Clear the held tile first so its old cells can host a displacee
        // (4x2 ↔ 2x1).
        std::vector<std::uint64_t> slots = mutableLayoutSlots();
        std::replace(slots.begin(), slots.end(), m_editHeldTitleId, std::uint64_t{0});

        auto collectOverlappingAnchors = [&](int footprintAnchor) {
            std::vector<int> out;
            if (footprintAnchor < 0)
                return out;
            for (int dy = 0; dy < std::max(1, heldSize.rows); ++dy) {
                for (int dx = 0; dx < std::max(1, heldSize.columns); ++dx) {
                    const int cellAnchor = layoutSpanAnchorFor(
                        slots, footprintAnchor + dy * columns + dx);
                    if (cellAnchor < 0 || cellAnchor == from)
                        continue;
                    if (std::find(out.begin(), out.end(), cellAnchor) == out.end())
                        out.push_back(cellAnchor);
                }
            }
            return out;
        };

        // Anchors that any held-size footprint covering `target` could hit —
        // used when the drop cell is blocked and we must clear neighbours first.
        auto collectBlockingAnchors = [&]() {
            std::vector<int> out;
            const int under = layoutSpanAnchorFor(slots, target);
            if (under >= 0 && under != from)
                out.push_back(under);
            const int page0 = (target / perPage) * perPage;
            const int dropLocal = target % perPage;
            const int dropCol = dropLocal % columns;
            const int dropRow = dropLocal / columns;
            for (int dy = 0; dy < std::max(1, heldSize.rows); ++dy) {
                for (int dx = 0; dx < std::max(1, heldSize.columns); ++dx) {
                    const int anchorCol = dropCol - dx;
                    const int anchorRow = dropRow - dy;
                    if (anchorCol < 0 || anchorRow < 0)
                        continue;
                    if (anchorCol + heldSize.columns > columns ||
                        anchorRow + heldSize.rows > rowsPerPage)
                        continue;
                    const int cand = page0 + anchorRow * columns + anchorCol;
                    for (int hit : collectOverlappingAnchors(cand)) {
                        if (std::find(out.begin(), out.end(), hit) == out.end())
                            out.push_back(hit);
                    }
                }
            }
            return out;
        };

        std::vector<std::pair<std::uint64_t, int>> displaced;
        auto clearAnchors = [&](const std::vector<int>& anchors) {
            for (int anchor : anchors) {
                if (anchor < 0 || anchor >= static_cast<int>(slots.size()))
                    continue;
                const std::uint64_t titleId = slots[static_cast<std::size_t>(anchor)];
                if (titleId == 0)
                    continue;
                if (std::any_of(displaced.begin(), displaced.end(),
                        [titleId](const auto& e) { return e.first == titleId; }))
                    continue;
                std::replace(slots.begin(), slots.end(), titleId, std::uint64_t{0});
                displaced.emplace_back(titleId, anchor);
            }
        };

        auto resolvePlaceAt = [&]() {
            int resolved = layoutDropAnchorFor(slots, target, heldSize);
            if (resolved == from && target != from) {
                slots[static_cast<std::size_t>(from)] = m_editHeldTitleId;
                const int shifted = layoutDropAnchorFor(slots, target, heldSize);
                slots[static_cast<std::size_t>(from)] = 0;
                if (shifted >= 0)
                    resolved = shifted;
            }
            return resolved;
        };

        // Prefer a seat that already fits. Clearing every origin that *could*
        // cover the drop cell evicted neighbours (2×3 beside a 2×2) even when
        // the empty cell beside them was a legal landing.
        int placeAt = resolvePlaceAt();
        if (placeAt >= 0 && placeAt != from) {
            slots[static_cast<std::size_t>(placeAt)] = m_editHeldTitleId;
            detachEditSourceIcon();
            unbindEditActions();
            mutableLayoutSlots() = std::move(slots);
            m_editSourceIndex = placeAt;
            m_editOriginRootSlot = placeAt;
            m_layoutDirty = true;
            DebugLog::log("[edit] place from=%d target=%d placeAt=%d displaced=0 held=%016lX",
                          from, target, placeAt,
                          static_cast<unsigned long>(m_editHeldTitleId));
            applyDisplayModel(buildRootFolderModel(), m_editHeldTitleId, false);
            reattachEditSourceIcon();
            if (auto* focused = m_grid->focusManager().current()) {
                focusManager().setFocus(focused);
                if (focused->tag() == "glossy_icon")
                    bindEditActions(static_cast<GlossyIcon*>(focused));
            }
            return true;
        }

        // Same-tile nudge (4x2 down one row): only then clear occupants of
        // covering footprints so the drop is not a silent snap-back.
        clearAnchors(collectBlockingAnchors());
        placeAt = resolvePlaceAt();
        if (placeAt < 0)
            return false;

        clearAnchors(collectOverlappingAnchors(placeAt));
        // Clearing may open a tighter snap — re-evaluate, still avoiding no-op.
        {
            int refined = layoutDropAnchorFor(slots, target, heldSize);
            if (refined == from && target != from) {
                slots[static_cast<std::size_t>(from)] = m_editHeldTitleId;
                const int shifted = layoutDropAnchorFor(slots, target, heldSize);
                slots[static_cast<std::size_t>(from)] = 0;
                if (shifted >= 0)
                    refined = shifted;
            }
            if (refined >= 0)
                placeAt = refined;
        }
        if (!layoutFitsAt(slots, placeAt, heldSize))
            return false;
        if (placeAt == from && displaced.empty())
            return false;

        const int fromPage = from >= 0 ? (from / perPage) * perPage : -1;
        const int placePage = placeAt >= 0 ? (placeAt / perPage) * perPage : -1;
        const bool crossPageMove =
            fromPage >= 0 && placePage >= 0 && fromPage != placePage;
        DebugLog::log("[edit] place from=%d(page%d) placeAt=%d(page%d) cross=%d displaced=%zu held=%016lX",
                      from, from >= 0 ? from / perPage : -1,
                      placeAt, placeAt >= 0 ? placeAt / perPage : -1,
                      crossPageMove ? 1 : 0, displaced.size(),
                      static_cast<unsigned long>(m_editHeldTitleId));
        for (const auto& [tid, anchor] : displaced) {
            DebugLog::log("[edit] displace tid=%016lX from=%d",
                          static_cast<unsigned long>(tid), anchor);
        }

        // Prefer a clean trade: held → placeAt, single displacee → from.
        // Avoids shoving tiles into corners / other pages when a swap works.
        // Cross-page: never trade onto the vacated anchor — demoted spans
        // (2×3→2×2) fit in the hole and evict the shelf tile to the old page.
        if (displaced.size() == 1 && from >= 0 && from != placeAt && !crossPageMove) {
            const auto otherSize = layoutSlotSpan(displaced.front().first);
            // Tentatively occupy placeAt so the trade target cannot overlap it.
            slots[static_cast<std::size_t>(placeAt)] = m_editHeldTitleId;
            if (layoutFitsAt(slots, from, otherSize)) {
                slots[static_cast<std::size_t>(from)] = displaced.front().first;
                const std::vector<std::pair<int, int>> tradeMoves{
                    {displaced.front().second, from}};
                detachEditSourceIcon();
                unbindEditActions();
                mutableLayoutSlots() = std::move(slots);
                m_editSourceIndex = placeAt;
                m_editOriginRootSlot = placeAt;
                m_layoutDirty = true;
                applyDisplayModel(buildRootFolderModel(), m_editHeldTitleId, false);
                reattachEditSourceIcon();
                for (const auto& [previous, current] : tradeMoves)
                    m_grid->animateDisplacedTile(previous, current);
                if (auto* focused = m_grid->focusManager().current()) {
                    focusManager().setFocus(focused);
                    if (focused->tag() == "glossy_icon")
                        bindEditActions(static_cast<GlossyIcon*>(focused));
                }
                return true;
            }
            // Trade failed — clear placeAt and fall through to parking.
            slots[static_cast<std::size_t>(placeAt)] = 0;
        }

        slots[static_cast<std::size_t>(placeAt)] = m_editHeldTitleId;

        // Keep relative reading order so a 2x1+1x1 shelf above a 4x2 stays a
        // shelf when packed into the vacated hole (not largest-wins → sideways).
        std::sort(displaced.begin(), displaced.end(),
            [](const auto& a, const auto& b) { return a.second < b.second; });

        // layoutSlots only stores the anchor id; continuation cells stay 0.
        std::vector<std::pair<int, switchu::widgets::WidgetSize>> reserved;
        reserved.emplace_back(placeAt, heldSize);
        auto spansOverlap = [&](int a, switchu::widgets::WidgetSize sa,
                                int b, switchu::widgets::WidgetSize sb) {
            sa.columns = std::max(1, sa.columns);
            sa.rows = std::max(1, sa.rows);
            sb.columns = std::max(1, sb.columns);
            sb.rows = std::max(1, sb.rows);
            for (int dy = 0; dy < sa.rows; ++dy) {
                for (int dx = 0; dx < sa.columns; ++dx) {
                    const int cell = a + dy * columns + dx;
                    for (int ey = 0; ey < sb.rows; ++ey) {
                        for (int ex = 0; ex < sb.columns; ++ex) {
                            if (cell == b + ey * columns + ex)
                                return true;
                        }
                    }
                }
            }
            return false;
        };
        auto fitsPark = [&](int cand, switchu::widgets::WidgetSize size) {
            if (!layoutFitsAt(slots, cand, size))
                return false;
            for (const auto& [anchor, span] : reserved) {
                if (spansOverlap(cand, size, anchor, span))
                    return false;
            }
            return true;
        };

        // Vacated held footprint — pack displacees here before scanning the page.
        const int vacPage = from >= 0 ? (from / perPage) * perPage : -1;
        const int vacLocal = from >= 0 ? from % perPage : 0;
        const int vacCol = vacLocal % columns;
        const int vacRow = vacLocal / columns;
        const int vacCols = std::max(1, heldSize.columns);
        const int vacRows = std::max(1, heldSize.rows);
        auto containedInVacated = [&](int cand, switchu::widgets::WidgetSize size) {
            if (from < 0 || cand < 0 || (cand / perPage) * perPage != vacPage)
                return false;
            size.columns = std::max(1, size.columns);
            size.rows = std::max(1, size.rows);
            const int local = cand % perPage;
            const int col = local % columns;
            const int row = local / columns;
            return col >= vacCol && row >= vacRow
                && col + size.columns <= vacCol + vacCols
                && row + size.rows <= vacRow + vacRows;
        };

        std::vector<std::pair<int, int>> displacedMoves;
        displacedMoves.reserve(displaced.size());

        // Phase A: shelf-pack everyone into the vacated hole (row-major first-fit).
        bool packedVacated = from >= 0 && !displaced.empty();
        if (packedVacated) {
            std::vector<std::uint64_t> trial = slots;
            std::vector<std::pair<int, switchu::widgets::WidgetSize>> trialReserved = reserved;
            std::vector<std::pair<int, int>> trialMoves;
            auto trialFits = [&](int cand, switchu::widgets::WidgetSize size) {
                if (!layoutFitsAt(trial, cand, size))
                    return false;
                for (const auto& [anchor, span] : trialReserved) {
                    if (spansOverlap(cand, size, anchor, span))
                        return false;
                }
                return containedInVacated(cand, size);
            };
            for (const auto& [titleId, previous] : displaced) {
                const auto size = layoutSlotSpan(titleId);
                int seat = -1;
                for (int dy = 0; dy < vacRows && seat < 0; ++dy) {
                    for (int dx = 0; dx < vacCols; ++dx) {
                        const int cand = vacPage + (vacRow + dy) * columns
                            + (vacCol + dx);
                        if (!trialFits(cand, size))
                            continue;
                        seat = cand;
                        break;
                    }
                }
                if (seat < 0) {
                    packedVacated = false;
                    break;
                }
                trial[static_cast<std::size_t>(seat)] = titleId;
                trialReserved.emplace_back(seat, size);
                trialMoves.emplace_back(previous, seat);
            }
            if (packedVacated) {
                slots = std::move(trial);
                reserved = std::move(trialReserved);
                displacedMoves = std::move(trialMoves);
            }
        }

        // Phase B: same-page park for anything not packed (refuse > other page).
        if (!packedVacated) {
            displacedMoves.clear();
            // Reset reservations to held only; slots still has placeAt occupied.
            reserved.clear();
            reserved.emplace_back(placeAt, heldSize);
            // Clear any partial trial ids if we aborted mid-pack (slots unchanged
            // on failed trial — trial was a copy). Re-clear displacee ids just
            // in case, then re-seat.
            for (const auto& [titleId, previous] : displaced) {
                (void)previous;
                std::replace(slots.begin(), slots.end(), titleId, std::uint64_t{0});
            }
            slots[static_cast<std::size_t>(placeAt)] = m_editHeldTitleId;

            for (const auto& [titleId, previous] : displaced) {
                const auto size = layoutSlotSpan(titleId);
                int best = -1;
                int bestScore = std::numeric_limits<int>::max();
                const int homePage = (previous / perPage) * perPage;
                auto scanParkPage = [&](int pageStart, int pageBias) {
                    const int pageEnd = std::min(pageStart + perPage,
                                                 static_cast<int>(slots.size()));
                    for (int candidate = pageStart; candidate < pageEnd;
                         ++candidate) {
                        if (!fitsPark(candidate, size))
                            continue;
                        const int score =
                            pageBias
                            + (containedInVacated(candidate, size) ? 0 : 1000)
                            + std::abs(candidate - previous);
                        if (score < bestScore) {
                            bestScore = score;
                            best = candidate;
                        }
                    }
                };
                scanParkPage(homePage, 0);
                if (best < 0 && vacPage >= 0 && vacPage != homePage)
                    scanParkPage(vacPage, 20000);
                if (best < 0) {
                    const int pageCount =
                        std::max(1, (static_cast<int>(slots.size()) + perPage - 1)
                                      / perPage);
                    for (int pi = 0; pi < pageCount && best < 0; ++pi) {
                        const int pageStart = pi * perPage;
                        if (pageStart == vacPage || pageStart == homePage)
                            continue;
                        scanParkPage(pageStart, 50000);
                    }
                }
                if (best < 0)
                    return false;
                slots[static_cast<std::size_t>(best)] = titleId;
                reserved.emplace_back(best, size);
                displacedMoves.emplace_back(previous, best);
            }
        }

        if (from != placeAt || !displacedMoves.empty()) {
            detachEditSourceIcon();
            unbindEditActions();
            mutableLayoutSlots() = std::move(slots);
            m_editSourceIndex = placeAt;
            m_editOriginRootSlot = placeAt;
            m_layoutDirty = true;
            applyDisplayModel(buildRootFolderModel(), m_editHeldTitleId, false);
            reattachEditSourceIcon();
            // Only pushed-out tiles travel; the held tile already sits at placeAt.
            for (const auto& [previous, current] : displacedMoves)
                m_grid->animateDisplacedTile(previous, current);
            if (auto* focused = m_grid->focusManager().current()) {
                focusManager().setFocus(focused);
                if (focused->tag() == "glossy_icon")
                    bindEditActions(static_cast<GlossyIcon*>(focused));
            }
        }
        return true;
    }
    if (changed) {
        // Keep the three index-based stores atomic. A catalogue refresh can
        // resize the streamer between entering move mode and committing it;
        // partially swapping the model used to leave texture/index pointers
        // inconsistent for the next render.
        if (!m_iconStreamer.swapIndices(from, target)) {
            DebugLog::log("[edit] rejected stale streamer swap from=%d target=%d", from, target);
            return false;
        }
        if (!m_model.swapEntries(from, target)) {
            m_iconStreamer.swapIndices(from, target);
            return false;
        }
        if (!m_grid->swapSlots(from, target)) {
            m_model.swapEntries(from, target);
            m_iconStreamer.swapIndices(from, target);
            return false;
        }
        if (!mutableLayoutSlots().empty() && from < (int)mutableLayoutSlots().size() && target < (int)mutableLayoutSlots().size())
            std::swap(mutableLayoutSlots()[from], mutableLayoutSlots()[target]);

        m_editSourceIndex = target;
        m_iconStreamer.setPinnedIndex(m_editSourceIndex);
        m_layoutDirty = true;
    }

    m_grid->focusGlobalIndex(target);

    int newPage = m_grid->currentPage();
    if (changed || newPage != oldPage) {
        streamerOnPageChanged(newPage, m_grid->iconsPerPage(),
                                     app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }
    for (auto* icon : m_grid->pageIcons()) {
        if (icon)
            icon->forceVisible();
    }
    // Same-page swap inside a folder: the tile that was pushed out glides into
    // the slot the held one left. The held tile itself is already drawn at its
    // destination (the ghost sits on it), so it must not glide from its origin.
    if (changed)
        m_grid->animateDisplacedTile(target, from);

    if (auto* cur = m_grid->focusManager().current())
        focusManager().setFocus(cur);

    if (m_editGhostIcon) {
        if (auto* focused = m_grid->focusManager().current())
            m_editGhostTargetRect = focused->focusRect().expanded(4.f);
    }

    updateCursor();
    return true;
}

int WiiUMenuApp::resolveEditFolderDropAnchor(int cell) const {
    if (cell < 0 || cell >= m_model.count() || m_openFolderId != 0)
        return -1;
    const AppEntry& direct = m_model.at(cell);
    if (direct.isFolder())
        return cell;
    if (!m_grid)
        return -1;

    const int cols = std::max(1, m_grid->columns());
    const int rows = std::max(1, m_grid->rowsPerPage());
    const int perPage = cols * rows;
    if (perPage <= 0)
        return -1;
    const int pageStart = (cell / perPage) * perPage;
    const int pageEnd = std::min(m_model.count(), pageStart + perPage);
    const int cellCol = (cell - pageStart) % cols;
    const int cellRow = (cell - pageStart) / cols;

    for (int anchor = pageStart; anchor < pageEnd; ++anchor) {
        const AppEntry& entry = m_model.at(anchor);
        if (!entry.isFolder())
            continue;
        const int fCols = std::max(1, entry.widgetColumns);
        const int fRows = std::max(1, entry.widgetRows);
        if (fCols <= 1 && fRows <= 1)
            continue;
        const int aCol = (anchor - pageStart) % cols;
        const int aRow = (anchor - pageStart) / cols;
        if (cellCol >= aCol && cellCol < aCol + fCols
            && cellRow >= aRow && cellRow < aRow + fRows)
            return anchor;
    }
    return -1;
}

bool WiiUMenuApp::activateEditModeTarget() {
    if (!m_editMode)
        return false;

    if (m_editTargetRailSide >= 0)
        return commitEditToRailTarget();

    // Systems cannot be dropped on the grid.
    if (m_editHeldRailSlot.isSystem()
        || switchu::siderail::isSystemTitleId(m_editHeldTitleId)) {
        m_audio.playSfx(Sfx::ModalHide);
        return false;
    }

    if (m_editHeldTitleId == 0)
        return false;

    if (!m_grid)
        return false;

    // Dropping a rail title onto the grid.
    if (m_editFromRail && m_editTargetRailSide < 0) {
        const std::uint64_t tid = m_editHeldTitleId;
        if (tid == 0)
            return false;
        int target = m_editTargetIndex;
        if (target < 0 || target >= m_model.count())
            return false;
        switchu::siderail::clearTitle(m_sideRail, tid);
        auto& slots = mutableLayoutSlots();
        while (static_cast<int>(slots.size()) <= target)
            slots.push_back(0);
        const std::uint64_t displaced = slots[static_cast<std::size_t>(target)];
        slots[static_cast<std::size_t>(target)] = tid;
        if (displaced != 0 && displaced != tid) {
            auto empty = std::find(slots.begin(), slots.end(), 0ULL);
            if (empty != slots.end())
                *empty = displaced;
            else
                slots.push_back(displaced);
        }
        if (!isFolderTitleId(tid)) {
            m_folderStore.setOnHome(
                tid, switchu::folders::FolderStore::HomeSurface::Landscape, true);
            if (!m_config.separatePortraitLayout)
                m_folderStore.setOnHome(
                    tid, switchu::folders::FolderStore::HomeSurface::Portrait, true);
        }
        m_editHeldRailSlot = {};
        m_editFromRail = false;
        m_editOriginRailSide = -1;
        m_editOriginRailSlot = -1;
        exitEditMode();
        applySideRailState(true);
        saveMenuLayout();
        m_folderStore.save();
        applyDisplayModel(buildRootFolderModel(), tid, false);
        m_audio.playSfx(Sfx::ConfirmPositive);
        return true;
    }

    int target = m_editTargetIndex;
    if (target < 0 || target >= m_model.count()) {
        // A touch release can arrive before the rebuilt model has claimed a slot
        // for the carried ghost. Fall back to the first free slot so the gesture
        // ends with a placement instead of stranding the move.
        if (!m_touchEditDragActive && !m_editGhostTouchFollow)
            return false;
        // While the hover-opened folder is still swapping in, the model in hand
        // is the old root one: any index read from it would be the wrong
        // destination, so let the caller put the tile back instead.
        if (m_editDragFolderOpenWait > 0.f)
            return false;
        target = -1;
        for (int i = 0; i < m_model.count(); ++i) {
            const auto& entry = m_model.at(i);
            if (entry.kind == GridEntryKind::Empty ||
                (entry.titleId == 0 &&
                 entry.kind != GridEntryKind::WidgetContinuation)) {
                target = i;
                break;
            }
        }
        if (target < 0)
            return false;
        m_editTargetIndex = target;
    }

    // Multi-cell folders: drop on any spanned cell, not only the top-left.
    const int folderAnchor = resolveEditFolderDropAnchor(target);
    const AppEntry targetEntry = m_model.at(folderAnchor >= 0 ? folderAnchor : target);
    // Games dropped on a folder open it for slot pick. Folders dropped on a
    // folder fall through to commitEditModePlacement and swap like any tile.
    if (m_openFolderId == 0 && targetEntry.isFolder()
        && m_editHeldTitleId != 0
        && !isFolderTitleId(m_editHeldTitleId)
        && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)) {
        // Drop the root-grid index before the folder model loads. Leaving it
        // intact made page-2+ folders keep an out-of-range target, which pinned
        // the edit ghost at (0,0) and blocked further movement (#95).
        m_editTargetIndex = -1;
        // Open the folder and keep Move mode — placement is chosen inside
        // (same as hover-open). Auto-placing at slot 0 was a regression.
        detachEditSourceIcon();
        unbindEditActions();
        requestOpenFolder(targetEntry.folderId);
        return true;
    }

    if (m_openFolderId != 0 && !isFolderTitleId(m_editHeldTitleId)
        && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)
        && m_editHeldTitleId != 0) {
        // Folder order lives in folders.json, not the HOME layoutSlots swap.
        // Same-folder drops swap; inbound drops place without insert-shifting
        // (and dedupe if the title is already in targetFolderId).
        const std::uint32_t targetFolderId = m_openFolderId;
        const std::uint64_t titleId = m_editHeldTitleId;
        const auto landSurface = switchu::folders::FolderStore::HomeSurface::Landscape;
        const auto portSurface = switchu::folders::FolderStore::HomeSurface::Portrait;
        const bool wasOnLand = m_folderStore.isOnHome(titleId, landSurface);
        const bool wasOnPort = m_folderStore.isOnHome(titleId, portSurface);

        if (!m_folderStore.placeTitle(targetFolderId, titleId,
                                      static_cast<std::size_t>(target),
                                      m_editOriginFolderId))
            return false;

        if (m_editOriginFolderId == 0) {
            // Dragged from HOME into a folder: remove from the active HOME
            // surface only (preserve the other orientation when separate).
            if (m_config.separatePortraitLayout) {
                if (m_homeLayout.isPortrait()) {
                    m_folderStore.setOnHome(titleId, landSurface, wasOnLand);
                    m_folderStore.setOnHome(titleId, portSurface, false);
                } else {
                    m_folderStore.setOnHome(titleId, landSurface, false);
                    m_folderStore.setOnHome(titleId, portSurface, wasOnPort);
                }
            } else {
                m_folderStore.setOnHome(titleId, landSurface, false);
                m_folderStore.setOnHome(titleId, portSurface, false);
            }
        } else {
            // Moved within or between folders: keep HOME memberships unchanged.
            m_folderStore.setOnHome(titleId, landSurface, wasOnLand);
            m_folderStore.setOnHome(titleId, portSurface, wasOnPort);
        }

        if (!saveFoldersOrReport("place_in_folder"))
            return false;
        refreshFolderPeekComposite(targetFolderId);
        if (m_editOriginFolderId != 0 && m_editOriginFolderId != targetFolderId)
            refreshFolderPeekComposite(m_editOriginFolderId);

        if (m_editOriginFolderId == 0 && m_editOriginRootSlot >= 0 &&
            m_editOriginRootSlot < static_cast<int>(mutableLayoutSlots().size())) {
            mutableLayoutSlots()[static_cast<std::size_t>(m_editOriginRootSlot)] = 0;
            m_layoutDirty = true;
        }
        exitEditMode();
        applyDisplayModel(buildOpenFolderModel(targetFolderId), titleId, false);
        m_audio.playSfx(Sfx::ConfirmPositive);
        return true;
    }

    // Dropping a game carried out of a folder back onto HOME takes it out of
    // that folder. If the title already lives on the active HOME, dedupe (just
    // drop the folder membership); otherwise place it at the target HOME slot.
    const bool dropIntoRootSlot =
        targetEntry.kind == GridEntryKind::Empty
        && target < static_cast<int>(mutableLayoutSlots().size());
    const bool dropAtRootRow = m_appLayoutMode == AppLayoutMode::DynamicLine;
    if (m_openFolderId == 0 && m_editOriginFolderId != 0 &&
        m_editHeldTitleId < kFolderTitleIdPrefix &&
        (dropIntoRootSlot || dropAtRootRow)) {
        const std::uint64_t titleId = m_editHeldTitleId;
        const auto landSurface = switchu::folders::FolderStore::HomeSurface::Landscape;
        const auto portSurface = switchu::folders::FolderStore::HomeSurface::Portrait;
        const bool wasOnLand = m_folderStore.isOnHome(titleId, landSurface);
        const bool wasOnPort = m_folderStore.isOnHome(titleId, portSurface);
        const bool alreadyOnActiveHome = isTitleOnActiveHome(titleId);

        if (!m_folderStore.removeTitle(m_editOriginFolderId, titleId))
            return false;

        if (m_config.separatePortraitLayout) {
            if (m_homeLayout.isPortrait()) {
                m_folderStore.setOnHome(titleId, landSurface, wasOnLand);
                m_folderStore.setOnHome(titleId, portSurface, true);
            } else {
                m_folderStore.setOnHome(titleId, landSurface, true);
                m_folderStore.setOnHome(titleId, portSurface, wasOnPort);
            }
        } else {
            m_folderStore.setOnHome(titleId, landSurface, true);
            m_folderStore.setOnHome(titleId, portSurface, true);
        }

        if (!saveFoldersOrReport("move_out_of_folder"))
            return false;
        refreshFolderPeekComposite(m_editOriginFolderId);
        if (dropIntoRootSlot && !alreadyOnActiveHome)
            mutableLayoutSlots()[static_cast<std::size_t>(target)] = titleId;
        // Single-row (and deduped drops) rely on buildRootFolderModel().
        m_layoutDirty = true;
        exitEditMode();
        applyDisplayModel(buildRootFolderModel(), titleId, false);
        m_audio.playSfx(Sfx::ConfirmPositive);
        return true;
    }

    if (m_editSourceIndex < 0)
        return false;
    if (!commitEditModePlacement())
        return false;
    exitEditMode();
    m_audio.playSfx(Sfx::ConfirmPositive);
    return true;
}

bool WiiUMenuApp::moveFocusedIcon(nxui::FocusDirection dir) {
    if (!m_editMode)
        return false;

    // Already targeting a rail slot: move within/across rails, or back to grid.
    if (m_editTargetRailSide >= 0) {
        // Single-row rails are a top strip. Walk them left/right and drop back
        // onto the title row with Down. Grid keeps vertical slot walking.
        if (singleRowSideRailEdit()) {
            if (dir == nxui::FocusDirection::LEFT)
                return moveEditAlongSingleRowRail(-1);
            if (dir == nxui::FocusDirection::RIGHT)
                return moveEditAlongSingleRowRail(1);
            if (dir == nxui::FocusDirection::DOWN)
                return leaveSingleRowRailToTitles();
            return false;
        }
        if (dir == nxui::FocusDirection::UP || dir == nxui::FocusDirection::DOWN) {
            const int delta = dir == nxui::FocusDirection::UP ? -1 : 1;
            const auto& side = m_editTargetRailSide == 0 ? m_sideRail.left
                                                        : m_sideRail.right;
            int next = m_editTargetRailSlot + delta;
            while (next >= 0 && next < switchu::siderail::kSlotsPerSide) {
                // With empty slots shown every index is a valid hole.
                if (m_sidebar.showEmptySlots()
                    || !side[static_cast<std::size_t>(next)].empty()
                    || next == m_editOriginRailSlot) {
                    return setEditTargetRail(m_editTargetRailSide, next);
                }
                next += delta;
            }
            return false;
        }
        // Inward (toward screen center): systems hop rail→rail; titles enter
        // the grid and must cross it to reach the other rail.
        if ((dir == nxui::FocusDirection::RIGHT && m_editTargetRailSide == 0)
            || (dir == nxui::FocusDirection::LEFT && m_editTargetRailSide == 1)) {
            const bool isSystem = m_editHeldRailSlot.isSystem()
                || switchu::siderail::isSystemTitleId(m_editHeldTitleId);
            if (isSystem)
                return moveEditTowardRail(dir == nxui::FocusDirection::LEFT);

            m_editTargetRailSide = -1;
            m_editTargetRailSlot = -1;
            if (!m_grid)
                return false;
            const int perPage = std::max(1, m_grid->iconsPerPage());
            const int cols = std::max(1, m_grid->columns());
            const int page = m_grid->currentPage();
            int land = page * perPage;
            if (dir == nxui::FocusDirection::LEFT)
                land = page * perPage + cols - 1;
            land = std::clamp(land, 0, std::max(0, m_model.count() - 1));
            m_editTargetIndex = land;
            if (m_grid->focusGlobalIndex(land)) {
                if (auto* focused = m_grid->focusManager().current()) {
                    focusManager().setFocus(focused);
                    if (focused->tag() == "glossy_icon")
                        bindEditActions(static_cast<GlossyIcon*>(focused));
                }
            }
            m_editGhostTargetRect = m_grid->gridSpanRect(land, 1, 1);
            if (m_editGhostIcon) {
                m_editGhostRect.set(m_editGhostTargetRect, kEditGhostMoveDuration,
                                    nxui::Easing::outCubic);
                m_editGhostRectInit = true;
            }
            updateCursor();
            m_audio.playSfx(Sfx::Navigate);
            return true;
        }
        return false;
    }

    if (!m_grid)
        return false;

    const int from = m_editTargetIndex;
    if (from < 0 || from >= m_model.count())
        return false;

    if (m_grid->isDynamicLine()) {
        // Top strip sits above the row: Up/Down lifts the held title onto the
        // nearest rail slot. Left/Right stay on the row and stop at the ends.
        if (dir == nxui::FocusDirection::UP || dir == nxui::FocusDirection::DOWN) {
            if (!singleRowSideRailEdit())
                return false;
            return moveEditTowardNearestRail();
        }
        int target = from;
        if (dir == nxui::FocusDirection::LEFT)
            --target;
        else if (dir == nxui::FocusDirection::RIGHT)
            ++target;
        else
            return false;
        if (target < 0 || target >= m_model.count())
            return false;
        if (!m_grid->focusGlobalIndex(target))
            return false;
        m_editTargetRailSide = -1;
        m_editTargetRailSlot = -1;
        m_editTargetIndex = target;
        if (auto* focused = m_grid->focusManager().current()) {
            focusManager().setFocus(focused);
            if (focused->tag() == "glossy_icon")
                bindEditActions(static_cast<GlossyIcon*>(focused));
        }
        m_editGhostTargetRect = m_grid->gridSpanRect(target, 1, 1);
        updateCursor();
        return true;
    }

    const int cols = std::max(1, m_grid->columns());
    const int rows = std::max(1, m_grid->rowsPerPage());
    const int perPage = std::max(1, m_grid->iconsPerPage());
    const int totalPages = std::max(1, m_grid->totalPages());

    const int page = from / perPage;
    const int local = from % perPage;
    const int col = local % cols;
    const int row = local / cols;
    const int spanColumns = m_editGhostIcon
        ? std::max(1, m_editGhostIcon->gridSpanColumns()) : 1;
    const int spanRows = m_editGhostIcon
        ? std::max(1, m_editGhostIcon->gridSpanRows()) : 1;

    int target = from;
    switch (dir) {
        case nxui::FocusDirection::LEFT:
            if (col > 0)
                target = from - 1;
            else {
                // Folders hide the rails. A short edge press pages; placement
                // onto a rail waits until the title has left the folder.
                if (m_openFolderId != 0) {
                    flipPage(-1);
                    return true;
                }
                // Edge: navigate onto the left rail (no auto-commit). Long hold pages.
                m_editEdgeHoldArmed = true;
                if (m_editEdgeHoldDir != -1) {
                    m_editEdgeHoldDir = -1;
                    m_editEdgeHoldSec = 0.f;
                    m_editEdgeHoldPaged = false;
                }
                if (m_editEdgeHoldSec < kHomeChordTapMaxSec)
                    moveEditTowardRail(true);
                return false;
            }
            break;
        case nxui::FocusDirection::RIGHT:
            if (col + spanColumns < cols)
                target = from + 1;
            else {
                if (m_openFolderId != 0) {
                    flipPage(+1);
                    return true;
                }
                m_editEdgeHoldArmed = true;
                if (m_editEdgeHoldDir != 1) {
                    m_editEdgeHoldDir = 1;
                    m_editEdgeHoldSec = 0.f;
                    m_editEdgeHoldPaged = false;
                }
                if (m_editEdgeHoldSec < kHomeChordTapMaxSec)
                    moveEditTowardRail(false);
                return false;
            }
            break;
        case nxui::FocusDirection::UP:
            if (row > 0)
                target = from - cols;
            else
                return false;
            break;
        case nxui::FocusDirection::DOWN:
            if (row + spanRows < rows)
                target = from + cols;
            else
                return false;
            break;
    }

    if (target < 0 || target >= m_model.count() || target == from)
        return false;

    m_editEdgeHoldArmed = false;
    m_editEdgeHoldDir = 0;
    m_editEdgeHoldSec = 0.f;
    m_editEdgeHoldPaged = false;
    m_editTargetRailSide = -1;
    m_editTargetRailSlot = -1;
    m_editTargetIndex = target;
    const int targetPage = target / perPage;
    if (targetPage != m_grid->currentPage()) {
        m_grid->startPageTransition(targetPage);
        streamerOnPageChanged(targetPage, perPage,
                                     app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }
    // Focus the underlying selectable item when possible, but the edit anchor
    // remains valid even over an invisible continuation cell.
    if (m_grid->focusGlobalIndex(target)) {
        if (auto* focused = m_grid->focusManager().current())
            focusManager().setFocus(focused);
    } else if (const int folderAnchor = resolveEditFolderDropAnchor(target);
               folderAnchor >= 0 && m_grid->focusGlobalIndex(folderAnchor)) {
        if (auto* focused = m_grid->focusManager().current())
            focusManager().setFocus(focused);
    }
    m_editGhostTargetRect = m_grid->gridSpanRect(
        m_editTargetIndex, spanColumns, spanRows);
    updateCursor();
    return true;
}

void WiiUMenuApp::wireFocusCallback() {
    focusManager().onFocusChanged([this](nxui::Widget*, nxui::Widget* cur) {
        updateCursor();
        announceFocusedWidget(cur);

        if ((m_contextMenu && m_contextMenu->isActive()) ||
            (m_dialog && m_dialog->isActive()) ||
            (m_themeShop && m_themeShop->isActive()) ||
            (m_settings && m_settings->isActive()) ||
            (m_steamGridDbPicker && m_steamGridDbPicker->isActive()) ||
            (m_userSelect && m_userSelect->isActive()))
            return;

        bool suppressSfx = m_suppressNextNavigateSfx;
        m_suppressNextNavigateSfx = false;
        if (!suppressSfx)
            m_audio.playSfx(Sfx::Navigate);

        if (m_homeLayoutMenu && m_homeLayoutMenu->isActive()
            && cur == m_homeLayoutMenu.get()) {
            syncHomeLayoutMenuTitlePill();
            return;
        }

        if (cur && cur->tag() == "glossy_icon") {
            m_grid->focusManager().setFocus(cur);
            auto* icon = static_cast<GlossyIcon*>(cur);
            if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
                const int focusedIndex = m_grid->focusedGlobalIndex();
                if (focusedIndex >= 0) {
                    streamerOnPageChanged(focusedIndex, 1,
                                                 app().gpu(), app().renderer(),
                                                 m_grid->allIcons());
                    // Blank albums: fill peeks as soon as the user lands on a
                    // folder (focus first; ±1 once soft-land gates are open).
                    if (preferSingleRowPosters()
                        && focusedIndex < m_model.count()
                        && m_model.at(focusedIndex).isFolder()) {
                        m_lastFolderPeekWarmFocus = focusedIndex;
                        warmFolderPeeksAroundFocus(1);
                    }
                }
            }
            // While carrying a title, never flash the hovered tile's hero —
            // pin the held title before any showTitle(hover) path.
            if (m_steamGridDbBackdrop) {
                if (m_editMode && isCatalogArtworkTitleId(m_editHeldTitleId)
                    && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)) {
                    m_steamGridDbBackdrop->showTitle(
                        cartridgeHomeArtworkTitleId(m_editHeldTitleId));
                } else if (isCatalogArtworkTitleId(icon->titleId())) {
                    m_steamGridDbBackdrop->showTitle(
                        cartridgeHomeArtworkTitleId(icon->titleId()));
                }
            }
            auto& i18n = nxui::I18n::instance();
            if (m_editMode) {
                bindEditActions(icon);
                if (m_editGhostIcon)
                    m_editGhostTargetRect = m_grid->gridSpanRect(
                        m_editTargetIndex,
                        m_editGhostIcon->gridSpanColumns(),
                        m_editGhostIcon->gridSpanRows());
                else
                    m_editGhostTargetRect = icon->focusRect();
                if (!m_editHeldTitle.empty())
                    m_titlePill->setText(i18n.tr("game.move_prefix", "Move: ") + m_editHeldTitle);
                else if (icon->titleId() != 0)
                    m_titlePill->setText(i18n.tr("game.move_prefix", "Move: ") + icon->title());
                else
                    m_titlePill->setText(i18n.tr("game.move", "Move"));
                m_titlePill->setVisible(true);
                return;
            }
            if (icon->titleId() == 0) {
                m_titlePill->hideAnimated();
                return;
            }
#ifdef SWITCHU_MENU
            if (m_launcher.isAppSuspended(icon->titleId())) {
                m_titlePill->setText(icon->title());
            } else
#endif
            m_titlePill->setText(icon->title());
            m_titlePill->setVisible(true);
        } else if (cur) {
            // Rail faces are valid move targets — do NOT cancel edit when the
            // ghost crosses grid ↔ rail (that was aborting every rail drop).
            if (m_editMode && isRailButton(cur)) {
                int side = -1, slot = -1;
                if (resolveFocusedRailSlot(side, slot)) {
                    m_editTargetRailSide = side;
                    m_editTargetRailSlot = slot;
                    m_editTargetIndex = -1;
                    bindEditRailActions(static_cast<AppletButton*>(cur));
                    const nxui::Rect slotRect = m_sidebar.slotScreenRect(side, slot);
                    if (slotRect.width > 1.f && slotRect.height > 1.f) {
                        m_editGhostTargetRect = slotRect;
                        if (m_editGhostIcon) {
                            m_editGhostRect.set(slotRect, kEditGhostMoveDuration,
                                                nxui::Easing::outCubic);
                            m_editGhostRectInit = true;
                        }
                    }
                }
                auto& i18n = nxui::I18n::instance();
                if (!m_editHeldTitle.empty()) {
                    m_titlePill->setText(i18n.tr("game.move_prefix", "Move: ")
                                         + m_editHeldTitle);
                    m_titlePill->setVisible(true);
                }
                updateCursor();
                return;
            }
            // Grid rebuilds park focus on the live grid for a frame. Keep the
            // grab so leaving a folder with B does not cancel move mode.
            if (m_editMode && m_grid && cur == m_grid.get())
                return;
            if (m_editMode) {
                // Left the grid/rail move surface (HUD chrome, etc.) — cancel.
                exitEditMode();
            }
            for (auto& btn : m_sidebar.leftButtons()) {
                if (btn.get() == cur) { m_titlePill->setText(btn->label()); m_titlePill->setVisible(true); return; }
            }
            for (auto& btn : m_sidebar.rightButtons()) {
                if (btn.get() == cur) { m_titlePill->setText(btn->label()); m_titlePill->setVisible(true); return; }
            }
            if (m_profileLock && m_profileLock.get() == cur) {
                m_titlePill->setText(m_profileLock->statusText());
                m_titlePill->setVisible(true);
                return;
            }
            if (m_layoutFlip && m_layoutFlip.get() == cur) {
                m_titlePill->setText(nxui::I18n::instance().tr(
                    "hint.switch_layout", "Switch view"));
                m_titlePill->setVisible(true);
                return;
            }
            if (m_orientationBtn && m_orientationBtn.get() == cur) {
                m_titlePill->setText(nxui::I18n::instance().tr(
                    "hint.switch_orientation", "Switch orientation"));
                m_titlePill->setVisible(true);
                return;
            }
            if (m_battery && m_battery.get() == cur) {
                m_titlePill->setText(nxui::I18n::instance().tr(
                    "quick_settings.title", "Quick Settings"));
                m_titlePill->setVisible(true);
                return;
            }
            m_titlePill->hideAnimated();
        } else {
            m_titlePill->hideAnimated();
        }
    });
    updateCursor();
    if (auto* cur = focusManager().current()) {
        if (cur->tag() == "glossy_icon") {
            auto* icon = static_cast<GlossyIcon*>(cur);
            if (icon->titleId() != 0)
                m_titlePill->setText(icon->title());
        }
    }
}

bool WiiUMenuApp::isCurrentFocusableWidget(nxui::Widget* w) const {
    if (!w) return false;
    if (m_steamGridDbPicker && m_steamGridDbPicker.get() == w) return w->isFocusable();
    if (m_textEntry && m_textEntry.get() == w) return w->isFocusable();
    if (m_quickSettings && m_quickSettings.get() == w) return w->isFocusable();
    if (m_themeShop && m_themeShop.get() == w) return w->isFocusable();
    if (m_settings && m_settings.get() == w) return w->isFocusable();
    for (const auto& btn : m_sidebar.leftButtons())
        if (btn.get() == w) return w->isFocusable();
    for (const auto& btn : m_sidebar.rightButtons())
        if (btn.get() == w) return w->isFocusable();
    if (m_profileLock && m_profileLock.get() == w) return w->isFocusable();
    if (m_clock && m_clock.get() == w) return w->isFocusable();
    if (m_layoutFlip && m_layoutFlip.get() == w) return w->isFocusable();
    if (m_orientationBtn && m_orientationBtn.get() == w) return w->isFocusable();
    if (m_battery && m_battery.get() == w) return w->isFocusable();
    if (m_grid)
        for (const auto& icon : m_grid->allIcons())
            if (icon.get() == w) return w->isFocusable();
    return false;
}

int WiiUMenuApp::findTitleIndex(uint64_t titleId) const {
    if (titleId == 0)
        return -1;
    for (int i = 0; i < m_model.count(); ++i) {
        if (m_model.at(i).titleId == titleId)
            return i;
    }
    const std::uint64_t focused = cartridgeFocusTitleId(titleId);
    if (focused != titleId) {
        for (int i = 0; i < m_model.count(); ++i) {
            if (m_model.at(i).titleId == focused)
                return i;
        }
    }
    return -1;
}

bool WiiUMenuApp::focusTitle(uint64_t titleId, bool instantFocus) {
    if (!m_grid)
        return false;

    int idx = findTitleIndex(titleId);
    if (idx < 0 && titleId != 0) {
        // Rail pins are exclusive of the HOME grid. Opening the first folder
        // that also contains the title would yank a rail launch into that
        // folder on HOME return. Stay on the rail instead.
        if (m_openFolderId == 0
            && switchu::siderail::holdsTitle(m_sideRail, titleId)) {
            return focusSideRailTitle(titleId);
        }
        const std::uint32_t folderId = m_folderStore.folderForTitle(titleId);
        if (folderId == 0 || folderId == m_openFolderId)
            return false;
        requestOpenFolder(folderId, titleId);
        idx = findTitleIndex(folderTitleId(folderId));
        if (idx < 0)
            return true;
    }

    int oldPage = m_grid->currentPage();
    if (!m_grid->focusGlobalIndex(idx, instantFocus))
        return false;

    if (m_grid->currentPage() != oldPage || titleId != 0) {
        // iconsPerPage() stays cols×rows even in single-row — use pageSize=1
        // so we only warm the focused tile ± neighbours, not a whole grid page.
        int page = m_grid->currentPage();
        int pageSize = std::max(1, m_grid->iconsPerPage());
        if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
            page = std::max(0, m_grid->focusedGlobalIndex());
            pageSize = 1;
        }
        streamerOnPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }

    if (auto* cur = m_grid->focusManager().current())
        focusManager().setFocus(cur);
    updateCursor();
    return true;
}

bool WiiUMenuApp::focusSideRailTitle(std::uint64_t titleId) {
    if (titleId == 0 || m_openFolderId != 0)
        return false;
    AppletButton* btn = m_sidebar.findButtonForTitle(titleId);
    if (!btn || !btn->isVisible() || !btn->isFocusable())
        return false;
    focusManager().setFocus(btn);
    if (m_titlePill)
        m_titlePill->hideAnimated();
    updateCursor();
    return true;
}

void WiiUMenuApp::markSuspendedIcon(uint64_t titleId) {
    setSuspendedIconVisuals(titleId);
    if (titleId != 0)
        focusTitle(titleId);

    auto* cur = focusManager().current();
    if (cur && cur->tag() == "glossy_icon") {
        auto* icon = static_cast<GlossyIcon*>(cur);
        m_titlePill->setText(icon->title());
    }
}

void WiiUMenuApp::beginCloseSoftwareBusy() {
    // Paint "Closing Software…" for a couple of frames before terminate —
    // otherwise the UI freezes on the still-visible Close confirmation buttons.
    auto& loc = nxui::I18n::instance();
    if (m_dialog) {
        m_dialog->showBusy(
            loc.tr("game.closing_software", "Closing Software…"),
            {});
        focusManager().setFocus(m_dialog.get());
    }
    if (m_grid)
        m_iconStreamer.startSoftLanding(3.0f, 1, 2.0f, 2);
    m_pendingCloseSoftwareTerminateFrames = 2;
}

void WiiUMenuApp::tickPendingCloseSoftwareTerminate() {
    if (m_pendingCloseSoftwareTerminateFrames <= 0)
        return;
    --m_pendingCloseSoftwareTerminateFrames;
    if (m_pendingCloseSoftwareTerminateFrames > 0)
        return;
    m_launcher.terminateApplication(m_config.fastCloseSoftware);
}

void WiiUMenuApp::closeActiveOverlays(bool closeFolders) {
    // Transfer input ownership before starting any exit animation. An overlay
    // that is still visually fading out must never win focusRoot().
    m_navigator.resetToHome();
    if (m_editMode)
        exitEditMode();
    if (m_userSelect && m_userSelect->isActive())
        m_userSelect->hide();
    if (m_contextMenu && m_contextMenu->isActive())
        m_contextMenu->hide();
    if (m_homeLayoutMenu && m_homeLayoutMenu->isActive())
        m_homeLayoutMenu->hide();
    if (m_dialog && m_dialog->isActive())
        m_dialog->hide();
    if (m_quickSettings && m_quickSettings->isActive())
        m_quickSettings->hide();
    if (m_textEntry && m_textEntry->isActive())
        m_textEntry->hide(false);
    if (m_settings && m_settings->isActive())
        m_settings->hide();
    if (m_themeShop && m_themeShop->isActive())
        m_themeShop->hide();
    if (m_gameOptions && m_gameOptions->isActive())
        m_gameOptions->hide();
    if (m_folderOptions && m_folderOptions->isActive())
        m_folderOptions->hide();
    if (m_controllerTest && m_controllerTest->isActive())
        m_controllerTest->hide();
    if (m_profileCarousel && m_profileCarousel->isActive())
        m_profileCarousel->hide();
    if (m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        m_steamGridDbPicker->hide();
    if (m_heroCustomize && m_heroCustomize->isActive())
        m_heroCustomize->hide();
    if (m_paletteCustomize && m_paletteCustomize->isActive())
        m_paletteCustomize->hide();
    // Returning from a suspended title must keep the open folder — closing then
    // focusTitle(game) reopens it and re-captures a dimmed frosted backdrop.
    if (closeFolders && m_openFolderId != 0)
        closeFolder();
}

bool WiiUMenuApp::allowDpadFocusNavigation(nxui::Button button) {
    // Stick browsing and overlay focus roots keep framework steps. Widget
    // D-pad actions (edit-mode move, chrome) still fire before this gate.
    if (m_navigator.route() != switchu::navigation::Route::Home ||
        focusRoot() != &rootBox())
        return true;

    HomeChordShortcut which = HomeChordShortcut::Count;
    switch (button) {
        case nxui::Button::DLeft:  which = HomeChordShortcut::NavLeft; break;
        case nxui::Button::DRight: which = HomeChordShortcut::NavRight; break;
        case nxui::Button::DUp:    which = HomeChordShortcut::NavUp; break;
        case nxui::Button::DDown:  which = HomeChordShortcut::NavDown; break;
        default: return true;
    }

    const auto& input = app().input();
    const auto idx = static_cast<std::size_t>(which);

    // Ultrahand-style L+R (+ face) + D-pad: swallow spatial steps.
    if (homeChordHasOverlayModifiers(input)) {
        m_pendingHomeChordSec[idx] = -1.f;
        return false;
    }

    // Same grace as other HOME shortcuts: arm on press, fire after settle.
    if (input.isDown(button)) {
        armHomeChordShortcut(which);
        return false;
    }
    if (m_pendingHomeChordSec[idx] >= 0.f)
        return false;

    // Held after grace already stepped — allow Application repeat.
    return true;
}

nxui::Widget* WiiUMenuApp::focusRoot() {
    if (m_leaveCaptureDeferred) return nullptr;
    if (m_leaveCapturePending) return nullptr;
    if (leaveSplashActive()) return nullptr;
    if (m_launchAnim && m_launchAnim->isPlaying()) return nullptr;
    if (m_folderCaptureRequested || m_folderClosing) return nullptr;
    // Sign-in must beat Lock and Theme Shop so D-pad/A never leak behind the pad.
    if (m_lockAuthOverlay && m_lockAuthOverlay->isActive())
        return m_lockAuthOverlay.get();
    if (m_lockViewActive && m_lockScreen) return m_lockScreen.get();
    if (m_progressDialog && m_progressDialog->isActive()) return m_progressDialog.get();
    if (m_textEntry && m_textEntry->isActive()) return m_textEntry.get();
    if (m_dialog && m_dialog->isActive()) return m_dialog.get();
    if (m_contextMenu && m_contextMenu->isActive()) return m_contextMenu.get();
    if (m_homeLayoutMenu && m_homeLayoutMenu->isActive()) return m_homeLayoutMenu.get();
    if (m_quickSettings && m_quickSettings->isActive()) return m_quickSettings.get();
    if (m_userSelect && m_userSelect->isActive()) return m_userSelect.get();
    if (m_heroCustomize && m_heroCustomize->isActive())
        return m_heroCustomize.get();
    // Must beat Theme Shop route: palette sits on the overlay layer (sibling of
    // Theme Shop), so without this focusRoot stays on Theme Shop / HOME and
    // D-pad + page arrows keep driving the shell behind the editor.
    if (m_paletteCustomize && m_paletteCustomize->isActive())
        return m_paletteCustomize.get();
    if (m_steamGridDbPicker && m_steamGridDbPicker->isActive())
        return m_steamGridDbPicker.get();
    switch (m_navigator.route()) {
        case switchu::navigation::Route::Settings:
            return m_settings ? m_settings.get() : &rootBox();
        case switchu::navigation::Route::ThemeShop:
            return m_themeShop ? m_themeShop.get() : &rootBox();
        case switchu::navigation::Route::GameOptions:
            return m_gameOptions ? m_gameOptions.get() : &rootBox();
        case switchu::navigation::Route::FolderOptions:
            return m_folderOptions ? m_folderOptions.get() : &rootBox();
        case switchu::navigation::Route::ControllerTest:
            return m_controllerTest ? m_controllerTest.get() : &rootBox();
        case switchu::navigation::Route::ProfileSelect:
            return m_profileCarousel ? m_profileCarousel.get() : &rootBox();
        case switchu::navigation::Route::AutoTheme:
            return m_autoThemeScreen ? m_autoThemeScreen.get() : &rootBox();
        case switchu::navigation::Route::Home:
            break;
    }
    return &rootBox();
}

void WiiUMenuApp::toggleAccessibilitySpeech() {
    auto& i18n = nxui::I18n::instance();
    const bool enabled = !m_config.accessibilityEnabled;
    m_config.accessibilityEnabled = enabled;
    if (m_settings)
        m_settings->setAccessibilityEnabledState(enabled);
    if (m_themeShop)
        m_themeShop->setAccessibilityVoiceEnabled(enabled);
    if (m_gameOptions)
        m_gameOptions->setAccessibilityVoiceEnabled(enabled);
    if (m_folderOptions)
        m_folderOptions->setAccessibilityVoiceEnabled(enabled);

    if (enabled) {
        m_audio.playSfx(Sfx::ThemeToggle);
        m_accessibility.setEnabled(true);
        m_accessibility.announce(i18n.tr("accessibility.speech.enabled",
                                         "Voice guidance enabled."), true, true);
    } else {
        m_accessibility.announceAndDisable(i18n.tr("accessibility.speech.disabled",
                                                   "Voice guidance disabled."));
    }
    m_config.save();
}

bool WiiUMenuApp::handleAccessibilityToggleCombo() {
    if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
        return false;
    auto& input = app().input();
    // isDown() is true only on the frame a button is pressed, so requiring
    // both would demand a same-frame press. Accept both held with one fresh press.
    if (!input.isHeld(nxui::Button::Plus) || !input.isHeld(nxui::Button::Minus))
        return false;
    if (m_accessibilityToggleComboHeld)
        return true;
    if (!input.isDown(nxui::Button::Plus) && !input.isDown(nxui::Button::Minus))
        return false;
    m_accessibilityToggleComboHeld = true;
    m_plusExitPending = false;
    m_plusExitPendingTimer = 0.f;
    toggleAccessibilitySpeech();
    return true;
}

void WiiUMenuApp::tryActivateFocusedHomeIcon() {
    if (m_editPlacementConsumedA) {
        m_editPlacementConsumedA = false;
        return;
    }
    if (m_editMode || m_navigator.route() != switchu::navigation::Route::Home ||
        focusRoot() != &rootBox())
        return;
    auto* cur = focusManager().current();
    if (!cur || cur->tag() != "glossy_icon")
        return;
    const auto& input = app().input();
    if (input.isHeld(nxui::Button::R) || input.isDown(nxui::Button::R))
        DebugLog::log("[launch] title override (R held)");
    cur->activate();
}

void WiiUMenuApp::armHomeChordShortcut(HomeChordShortcut which) {
    const auto idx = static_cast<std::size_t>(which);
    if (idx >= static_cast<std::size_t>(HomeChordShortcut::Count))
        return;

    nxui::Button self = nxui::Button::L;
    switch (which) {
        case HomeChordShortcut::QuickSettings: self = nxui::Button::L; break;
        case HomeChordShortcut::Sort:          self = nxui::Button::R; break;
        case HomeChordShortcut::EditMove:      self = nxui::Button::Y; break;
        case HomeChordShortcut::Activate:      self = nxui::Button::A; break;
        case HomeChordShortcut::PagePrev:      self = nxui::Button::ZL; break;
        case HomeChordShortcut::PageNext:      self = nxui::Button::ZR; break;
        case HomeChordShortcut::Properties:    self = nxui::Button::Plus; break;
        case HomeChordShortcut::ChangeView:    self = nxui::Button::Minus; break;
        case HomeChordShortcut::Orientation:   self = nxui::Button::LStick; break;
        case HomeChordShortcut::ActionHints:   self = nxui::Button::RStick; break;
        case HomeChordShortcut::NavLeft:       self = nxui::Button::DLeft; break;
        case HomeChordShortcut::NavRight:      self = nxui::Button::DRight; break;
        case HomeChordShortcut::NavUp:         self = nxui::Button::DUp; break;
        case HomeChordShortcut::NavDown:       self = nxui::Button::DDown; break;
        case HomeChordShortcut::Count:         return;
    }

    const auto& input = app().input();
    // D-pad nav only treats face/shoulder as chord companions so diagonals
    // (two D-pad buttons) still settle into a focus step.
    // Atmosphere title override is R held + A — do not treat R as an overlay
    // companion for Activate, and launch immediately while R is still down.
    const bool overlayNav =
        which == HomeChordShortcut::NavLeft || which == HomeChordShortcut::NavRight ||
        which == HomeChordShortcut::NavUp || which == HomeChordShortcut::NavDown;
    const bool chordBlocked = overlayNav
            ? homeChordHasOverlayModifiers(input)
            : (which == HomeChordShortcut::Activate
                   ? homeChordHasCompanions(input, self, nxui::Button::R)
                   : homeChordHasCompanions(input, self));
    if (chordBlocked) {
        if (overlayNav)
            m_pendingHomeChordSec[idx] = -1.f;
        else
            cancelHomeChordShortcuts();
        return;
    }
    if (which == HomeChordShortcut::Activate &&
        (input.isHeld(nxui::Button::R) || input.isDown(nxui::Button::R))) {
        tryActivateFocusedHomeIcon();
        return;
    }
    m_pendingHomeChordSec[idx] = 0.f;
}

void WiiUMenuApp::cancelHomeChordShortcuts() {
    for (float& pending : m_pendingHomeChordSec)
        pending = -1.f;
}

void WiiUMenuApp::openFocusedSelectionProperties() {
#ifdef SWITCHU_MENU
    if (m_navigator.route() != switchu::navigation::Route::Home ||
        m_editMode ||
        (m_contextMenu && m_contextMenu->isActive()) ||
        (m_dialog && m_dialog->isActive()) ||
        (m_quickSettings && m_quickSettings->isActive()) ||
        (m_textEntry && m_textEntry->isActive()) ||
        (m_settings && m_settings->isActive()) ||
        (m_themeShop && m_themeShop->isActive()) ||
        (m_gameOptions && m_gameOptions->isActive()) ||
        (m_folderOptions && m_folderOptions->isActive()) ||
        (m_controllerTest && m_controllerTest->isActive()) ||
        (m_profileCarousel && m_profileCarousel->isActive()) ||
        (m_userSelect && m_userSelect->isActive()))
        return;

    auto* current = focusManager().current();
    if (isRailButton(current)) {
        int side = -1, slot = -1;
        if (!resolveFocusedRailSlot(side, slot)) {
            DebugLog::log("[plus] rail focus unresolved");
            return;
        }
        const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
        const auto& slotData = railSide[static_cast<std::size_t>(slot)];
        DebugLog::log("[plus] rail side=%d slot=%d kind=%d tid=0x%016llX",
                      side, slot, static_cast<int>(slotData.kind),
                      static_cast<unsigned long long>(slotData.titleId));
        if (slotData.isTitle()) {
            nxui::Texture* icon = nullptr;
            auto it = m_sideRailTitleIcons.find(slotData.titleId);
            if (it != m_sideRailTitleIcons.end())
                icon = it->second.get();
            else if (auto* btn = m_sidebar.findButtonForTitle(slotData.titleId))
                icon = btn->icon();
            showRailTitleOptions(slotData.titleId, icon);
            return;
        }
        // System chrome: tailored OverlayDialog (Game Options has no system tabs yet).
        showSideRailOptions();
        return;
    }
    if (!current || current->tag() != "glossy_icon" || !m_grid)
        return;

    auto* icon = static_cast<GlossyIcon*>(current);
    const auto& icons = m_grid->allIcons();
    const auto found = std::find_if(
        icons.begin(), icons.end(),
        [icon](const auto& candidate) { return candidate.get() == icon; });
    const int index = found == icons.end()
        ? -1 : static_cast<int>(std::distance(icons.begin(), found));
    if (index < 0 || index >= m_model.count())
        return;

    DebugLog::log("[plus] direct index=%d kind=%u title=0x%016lX",
                  index, static_cast<unsigned>(m_model.at(index).kind),
                  static_cast<unsigned long>(m_model.at(index).titleId));
    // titleId=0 is the canonical empty-slot marker. Keep this
    // defensive check even if a stale loader entry carries the
    // wrong kind so Plus can never route an empty slot as a game.
    if (m_model.at(index).titleId == 0 ||
        m_model.at(index).kind == GridEntryKind::Empty) {
        if (m_openFolderId == 0) // folders do not nest
            showAddContextMenu(index, icon->focusRect());
    } else if (m_model.at(index).isFolder())
        showFolderContextMenu(m_model.at(index).folderId);
    else if (m_model.at(index).isWidget())
        showWidgetOptionsMenu(m_model.at(index).widgetId,
                              index, icon->focusRect());
    else if (m_model.at(index).isApplication()) {
        if (m_giftStore.isGifted(icon->titleId()))
            showGiftOptionsDialog(icon);
        else
            showGameContextMenu(icon);
    }
#endif
}

std::uint64_t WiiUMenuApp::resolveAlbumFullRamDonorTitleId() const {
    auto isPreferredRetail = [](const AppEntry& app) {
        return app.isApplication() && app.titleId != 0
            && ((app.titleId >> 48) == 0x0100u) && !app.isGameCard();
    };

    auto titleIdFallbackName = [](const AppEntry& app) {
        char expected[17]{};
        std::snprintf(expected, sizeof(expected), "%016lX",
                      static_cast<unsigned long>(app.titleId));
        return app.title == expected;
    };

    auto unhealthyReason = [&](const AppEntry& app) -> const char* {
        if (app.isGameCardNotInserted())
            return "gamecard-missing";
        if (app.viewFlags != 0 && !app.canLaunch())
            return "cannot-launch";
        if (app.viewFlags != 0 && !app.hasContents())
            return "no-contents";
        if (titleIdFallbackName(app))
            return "title-id-fallback";
#ifdef SWITCHU_MENU
        if (!switchu::control_cache::hasMeta(app.titleId))
            return "no-control-cache";
#endif
        return nullptr;
    };

    int skipLogs = 0;
    auto pickFrom = [&](const AppEntry& app, bool requireHealthy) -> bool {
        if (!isPreferredRetail(app))
            return false;
        if (!requireHealthy)
            return true;
        if (const char* reason = unhealthyReason(app)) {
            if (skipLogs < 8) {
                DebugLog::log("[album] fullram skip donor=0x%016lX reason=%s",
                              static_cast<unsigned long>(app.titleId), reason);
                ++skipLogs;
            }
            return false;
        }
        return true;
    };

    auto finish = [](std::uint64_t titleId, const char* source, bool healthy) {
        if (titleId != 0) {
            DebugLog::log("[album] fullram donor=0x%016lX source=%s healthy=%d",
                          static_cast<unsigned long>(titleId), source, healthy ? 1 : 0);
        }
        return titleId;
    };

    auto scanVisible = [&](bool requireHealthy) -> std::uint64_t {
        if (m_openFolderId != 0 || !m_grid)
            return 0;
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int start = std::max(0, m_grid->currentPage() * perPage);
        const int end = std::min(m_model.count(), start + perPage);
        for (int i = start; i < end; ++i) {
            const auto& entry = m_model.at(i);
            if (pickFrom(entry, requireHealthy))
                return entry.titleId;
        }
        for (int i = 0; i < m_model.count(); ++i) {
            const auto& entry = m_model.at(i);
            if (pickFrom(entry, requireHealthy))
                return entry.titleId;
        }
        return 0;
    };

    auto scanLibrary = [&](bool requireHealthy) -> std::uint64_t {
        std::uint64_t homeRetail = 0;
        std::uint64_t anyRetail = 0;
        std::uint64_t gameCardRetail = 0;
        const auto surface = (m_config.separatePortraitLayout && m_homeLayout.isPortrait())
            ? switchu::folders::FolderStore::HomeSurface::Portrait
            : switchu::folders::FolderStore::HomeSurface::Landscape;
        for (const auto& app : m_allApps) {
            if (!app.isApplication() || app.titleId == 0)
                continue;
            if (requireHealthy && unhealthyReason(app))
                continue;
            const bool isRetail = ((app.titleId >> 48) == 0x0100u);
            if (isRetail && !app.isGameCard()) {
                if (homeRetail == 0 && m_folderStore.isOnHome(app.titleId, surface))
                    homeRetail = app.titleId;
                if (anyRetail == 0)
                    anyRetail = app.titleId;
            } else if (isRetail && gameCardRetail == 0
                       && !app.isGameCardNotInserted()) {
                gameCardRetail = app.titleId;
            }
        }
        if (homeRetail != 0)
            return homeRetail;
        if (anyRetail != 0)
            return anyRetail;
        if (gameCardRetail != 0)
            return gameCardRetail;
        for (const auto& app : m_allApps) {
            if (!app.isApplication() || app.titleId == 0)
                continue;
            if (requireHealthy && unhealthyReason(app))
                continue;
            return app.titleId;
        }
        return 0;
    };

    if (const std::uint64_t visible = scanVisible(true))
        return finish(visible, "home-page", true);
    if (const std::uint64_t library = scanLibrary(true))
        return finish(library, "library", true);

    DebugLog::log("[album] fullram no healthy donor; falling back to first retail title");
    if (const std::uint64_t visible = scanVisible(false))
        return finish(visible, "home-page-fallback", false);
    if (const std::uint64_t library = scanLibrary(false))
        return finish(library, "library-fallback", false);
    return 0;
}

void WiiUMenuApp::handleAlbumAction() {
#ifdef SWITCHU_MENU
    // Holding R bypasses Atmosphere's hbmenu override to open the original
    // Nintendo Album applet, regardless of the configured default action.
    if (app().input().isHeld(nxui::Button::R) || app().input().isDown(nxui::Button::R)) {
        scheduleLeaveCapture([this]() { m_launcher.launchAlbum(); });
        return;
    }
    switch (std::clamp(m_config.albumAction, 0, 3)) {
        case 1:
            launchAlbumFullRamMode();
            break;
        case 2:
            showAlbumActionMenu();
            break;
        case 3:
            launchAlbumNativeMode();
            break;
        default:
            launchAlbumAppletMode();
            break;
    }
#else
    m_audio.playSfx(Sfx::Activate);
#endif
}

void WiiUMenuApp::launchAlbumAppletMode() {
#ifdef SWITCHU_MENU
    const std::uint64_t suspended = m_launcher.suspendedTitleId();
    // Forwarders (non-0x0100) often run hbmenu/Sphaira in Full RAM; opening
    // hbmenu again in Applet Mode while suspended can black-screen.
    if (suspended != 0 && (suspended >> 48) != 0x0100u && m_dialog) {
        std::string titleName = "Software";
        for (const auto& app : m_allApps) {
            if (app.titleId == suspended && !app.title.empty()) {
                titleName = app.title;
                break;
            }
        }
        auto& i18n = nxui::I18n::instance();
        m_dialogReturnFocus = albumUiAnchor();
        m_audio.playSfx(Sfx::ModalShow);
        m_dialog->show(
            i18n.tr("album.conflict.title", "Homebrew already running"),
            titleName + " " + i18n.tr(
                "album.conflict.desc",
                "is currently suspended. Opening hbmenu in Applet Mode while another homebrew app is open can cause a black screen."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                {i18n.tr("album.conflict.open_anyway", "Open Anyway"), [this]() {
                    scheduleLeaveCapture([this]() { m_launcher.launchAlbum(); });
                }, true},
                {i18n.tr("game.close_title", "Close software"), [this]() {
                    beginCloseSoftwareBusy();
                }, false},
            },
            2,
            {}
        );
        focusManager().setFocus(m_dialog.get());
        return;
    }
    scheduleLeaveCapture([this]() { m_launcher.launchAlbum(); });
#endif
}

void WiiUMenuApp::launchAlbumNativeMode() {
#ifdef SWITCHU_MENU
    scheduleLeaveCapture([this]() { m_launcher.launchNativeAlbum(); });
#endif
}

void WiiUMenuApp::launchAlbumFullRamMode() {
#ifdef SWITCHU_MENU
    const std::uint64_t donor = resolveAlbumFullRamDonorTitleId();
    if (donor == 0) {
        if (m_dialog) {
            auto& i18n = nxui::I18n::instance();
            m_dialogReturnFocus = albumUiAnchor();
            m_audio.playSfx(Sfx::ModalShow);
            m_dialog->show(
                i18n.tr("album.fullram.no_donor_title", "No installed title"),
                i18n.tr("album.fullram.no_donor_desc",
                        "Install at least one title to launch Homebrew with Full RAM."),
                {{i18n.tr("button.ok", "OK"), [this]() {}, true}},
                0,
                {}
            );
            focusManager().setFocus(m_dialog.get());
        }
        return;
    }
    const std::uint64_t suspended = m_launcher.suspendedTitleId();
    if (suspended != 0 && m_dialog) {
        std::string titleName = "Software";
        for (const auto& app : m_allApps) {
            if (app.titleId == suspended && !app.title.empty()) {
                titleName = app.title;
                break;
            }
        }
        auto& i18n = nxui::I18n::instance();
        m_dialogReturnFocus = albumUiAnchor();
        m_audio.playSfx(Sfx::ModalShow);
        m_dialog->show(
            i18n.tr("album.fullram.close_title", "Launch Homebrew (Full RAM)"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + titleName
                + i18n.tr("album.fullram.close_suffix",
                          " to launch Homebrew with Full RAM?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                {i18n.tr("album.fullram.close_open", "Close & Open"), [this, donor]() {
                    DebugLog::log("[album] fullram launch donor=0x%016lX after close",
                                  static_cast<unsigned long>(donor));
                    scheduleLeaveCapture([this, donor]() {
                        m_launcher.launchHomebrewFullRam(donor);
                    });
                }, true},
            },
            1,
            {}
        );
        focusManager().setFocus(m_dialog.get());
        return;
    }
    DebugLog::log("[album] fullram launch donor=0x%016lX suspended=0x%016lX",
                  static_cast<unsigned long>(donor),
                  static_cast<unsigned long>(suspended));
    scheduleLeaveCapture([this, donor]() {
        m_launcher.launchHomebrewFullRam(donor);
    });
#endif
}

nxui::Widget* WiiUMenuApp::albumUiAnchor() {
    if (AppletButton* btn = m_sidebar.albumButton())
        return btn;
    if (m_clock)
        return m_clock.get();
    return focusManager().current();
}

void WiiUMenuApp::showAlbumActionMenu() {
#ifdef SWITCHU_MENU
    nxui::Widget* anchorWidget = albumUiAnchor();
    if (!m_contextMenu || !anchorWidget)
        return;
    auto& i18n = nxui::I18n::instance();
    m_contextMenuReturnFocus = anchorWidget;
    const nxui::Rect focus = anchorWidget->focusRect();
    const nxui::Rect anchor = focus.width > 1.f && focus.height > 1.f
        ? focus : anchorWidget->rect();
    std::vector<ContextMenu::Item> items;
    items.push_back({
        i18n.tr("album.menu.native", "Open Nintendo Album"),
        [this]() {
            if (m_contextMenu) m_contextMenu->hide();
            launchAlbumNativeMode();
        },
    });
    items.push_back({
        i18n.tr("album.menu.applet", "Launch in Applet Mode"),
        [this]() {
            if (m_contextMenu) m_contextMenu->hide();
            launchAlbumAppletMode();
        },
    });
    items.push_back({
        i18n.tr("album.menu.fullram", "Launch with Full RAM"),
        [this]() {
            if (m_contextMenu) m_contextMenu->hide();
            launchAlbumFullRamMode();
        },
    });
    items.push_back({
        i18n.tr("album.menu.settings", "Settings"),
        [this]() {
            if (m_contextMenu) m_contextMenu->hide();
            showAlbumSettingsDialog();
        },
    });
    m_contextMenu->show(anchor, i18n.tr("sidebar.album", "Album"), std::move(items));
    m_audio.playSfx(Sfx::ModalShow);
    focusManager().setFocus(m_contextMenu.get());
#endif
}

bool WiiUMenuApp::isRailButton(nxui::Widget* w) const {
    if (!w)
        return false;
    for (const auto& btn : m_sidebar.leftButtons()) {
        if (btn.get() == w)
            return true;
    }
    for (const auto& btn : m_sidebar.rightButtons()) {
        if (btn.get() == w)
            return true;
    }
    return false;
}

void WiiUMenuApp::activateRailTitle(std::uint64_t titleId) {
    if (titleId == 0 || m_editMode)
        return;
    if (isFolderTitleId(titleId)) {
        requestOpenFolder(folderIdFromTitleId(titleId));
        return;
    }
    AppEntry* entry = nullptr;
    const std::uint64_t railTitleId = titleId;
    if (isCartridgeSlotTitleId(titleId)) {
        if (const AppEntry* cart = insertedGameCard()) {
            titleId = cart->titleId;
        } else {
            auto& i18n = nxui::I18n::instance();
            m_audio.playSfx(Sfx::ModalShow);
            m_dialog->show(i18n.tr("error.title", "Cannot Launch"),
                           i18n.tr("error.gamecard_not_inserted",
                                   "Game card is not inserted."),
                           {{i18n.tr("button.ok", "OK"), [this]() {}, true}}, 0, {});
            focusManager().setFocus(m_dialog.get());
            return;
        }
    }
    for (auto& app : m_allApps) {
        if (app.titleId == titleId) {
            entry = &app;
            break;
        }
    }
    if (!entry)
        return;

    if (m_giftStore.isGifted(titleId)) {
        unwrapGift(titleId, nullptr);
        return;
    }

#ifdef SWITCHU_MENU
    if (switchu::pctl_honor::shouldBlockApplicationStart()) {
        // Reuse grid launch gate via a transient dialog on the rail button.
        AppletButton* btn = m_sidebar.findButtonForTitle(railTitleId);
        if (!btn)
            btn = m_sidebar.findButtonForTitle(titleId);
        m_dialogReturnFocus = btn;
        auto& i18n = nxui::I18n::instance();
        m_audio.playSfx(Sfx::ModalShow);
        const std::uint64_t pendingTid = titleId;
        m_dialog->show(
            i18n.tr("parental.play_time_up", "Play time is up"),
            i18n.tr("parental.enter_pin_to_play",
                    "Enter the Parental Controls PIN to keep playing."),
            {{i18n.tr("parental.enter_pin", "Enter PIN"),
              [this, pendingTid]() {
                  requestParentalUnlock(switchu::smi::ParentalAuthMode::Launch,
                                        pendingTid, AccountUid{});
              }, true},
             {i18n.tr("button.cancel", "Cancel"), []() {}, false}},
            0, {});
        focusManager().setFocus(m_dialog.get());
        return;
    }
#endif

#ifdef SWITCHU_MENU
    if (m_launcher.isAppSuspended(titleId)) {
        resumeSuspendedApplication(titleId, entry->title);
        return;
    }
#endif
    if (!entry->isLaunchable()) {
        m_audio.playSfx(Sfx::ModalShow);
        return;
    }

    AppletButton* btn = m_sidebar.findButtonForTitle(railTitleId);
    if (!btn)
        btn = m_sidebar.findButtonForTitle(titleId);
    const nxui::Rect frame = btn ? btn->focusRect()
                                 : nxui::Rect{580.f, 310.f, 120.f, 120.f};
    const float radius = btn ? btn->cornerRadius() : 16.f;
    const nxui::Texture* texture = btn ? btn->icon() : nullptr;
    if ((!texture || !texture->valid()) && m_sideRailTitleIcons.count(titleId)) {
        texture = m_sideRailTitleIcons[titleId].get();
    }
    const std::string launchTitle = entry->title;
    const bool expandLaunch = m_config.launchAnimationStyle == 1;
    const nxui::Texture* parentTex = nullptr;
    if (expandLaunch) {
        std::string path = SteamGridDbManager::slotSourcePath(titleId, 1, 1);
        if (!path.empty()) {
            if (consumeLaunchExpandPrefetch(titleId, path)) {
                parentTex = &m_launchExpandTex;
            } else {
                auto decoded = steamgriddb::artwork::decodeFit(path, 720, 720);
                if (!decoded.rgba.empty()
                    && steamgriddb::artwork::uploadRgbaBc7(
                        m_launchExpandTex, app().gpu(), app().renderer(),
                        decoded.rgba.data(), decoded.width, decoded.height,
                        "launch-expand", titleId))
                    parentTex = &m_launchExpandTex;
            }
        }
    }
    auto startLaunch = [this, frame, texture, radius, expandLaunch, parentTex,
                        titleId, launchTitle](AccountUid uid) {
        scheduleLeaveCapture([this, frame, texture, radius, expandLaunch, parentTex,
                              titleId, launchTitle, uid]() {
            reclaimForFrameTapLaunch("launch");
            m_audio.playSfx(Sfx::LaunchGame);
            m_launchAnim->setStyle(expandLaunch ? 1 : 0);
            m_launchAnim->start(frame, texture, radius, m_theme.panelBase,
                                m_theme.panelBorder, titleId, uid,
                [this, launchTitle](std::uint64_t id, AccountUid selectedUid) {
                    m_config.noteOpened(id);
                    m_config.save();
                    m_widgetStore.recordLaunch(id, launchTitle,
                        static_cast<std::int64_t>(std::time(nullptr)));
                    m_widgetStore.save();
                    m_launcher.launchApplication(id, selectedUid);
                }, {}, false, 8.f, parentTex);
        }, titleId);
    };

#ifdef SWITCHU_MENU
    const std::uint64_t suspended = m_launcher.suspendedTitleId();
    if (suspended != 0 && suspended != titleId && m_dialog) {
        std::string suspendedName = "Software";
        for (const auto& app : m_allApps) {
            if (app.titleId == suspended && !app.title.empty()) {
                suspendedName = app.title;
                break;
            }
        }
        auto& i18n = nxui::I18n::instance();
        m_dialogReturnFocus = btn;
        m_audio.playSfx(Sfx::ModalShow);
        m_dialog->show(
            i18n.tr("game.switch_title", "Close running software?"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + suspendedName
                + i18n.tr("game.switch_to_mid", " to open ") + launchTitle
                + i18n.tr("game.close_suffix", "?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), []() {}, true},
                {i18n.tr("album.fullram.close_open", "Close & Open"),
                 [this, startLaunch]() {
                     AccountUid empty{};
                     startLaunch(empty);
                 }, true},
            },
            1, {});
        focusManager().setFocus(m_dialog.get());
        return;
    }
#endif

    AccountUid silentUid{};
    const bool networkRequired = entry->startupUserAccount == 2;
    const Result silentResult = accountTrySelectUserWithoutInteraction(
        &silentUid, networkRequired);
    if (R_SUCCEEDED(silentResult) && accountUidIsValid(&silentUid)) {
        startLaunch(silentUid);
        return;
    }
    AccountUid emptyUid{};
    startLaunch(emptyUid);
}

bool WiiUMenuApp::resolveFocusedRailSlot(int& side, int& slotIndex) const {
    auto* cur = focusManager().current();
    if (!cur)
        return false;
    for (std::size_t i = 0; i < m_sidebar.leftButtons().size(); ++i) {
        if (m_sidebar.leftButtons()[i].get() == cur) {
            if (const auto* meta = m_sidebar.leftButtonMeta(i)) {
                side = 0;
                slotIndex = meta->slotIndex;
                return true;
            }
        }
    }
    for (std::size_t i = 0; i < m_sidebar.rightButtons().size(); ++i) {
        if (m_sidebar.rightButtons()[i].get() == cur) {
            if (const auto* meta = m_sidebar.rightButtonMeta(i)) {
                side = 1;
                slotIndex = meta->slotIndex;
                return true;
            }
        }
    }
    return false;
}

void WiiUMenuApp::bindEditRailActions(AppletButton* btn) {
    if (!btn)
        return;
    if (m_editBoundRailButton == btn)
        return;
    unbindEditActions();
    m_editBoundRailButton = btn;
    btn->clearActions();
    btn->addDirectionAction(nxui::FocusDirection::LEFT, [this]() {
        moveFocusedIcon(nxui::FocusDirection::LEFT);
    });
    btn->addDirectionAction(nxui::FocusDirection::RIGHT, [this]() {
        moveFocusedIcon(nxui::FocusDirection::RIGHT);
    });
    btn->addDirectionAction(nxui::FocusDirection::UP, [this]() {
        moveFocusedIcon(nxui::FocusDirection::UP);
    });
    btn->addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        moveFocusedIcon(nxui::FocusDirection::DOWN);
    });
    btn->addAction(static_cast<uint64_t>(nxui::Button::A), [this]() {
        activateEditModeTarget();
        m_editPlacementConsumedA = true;
        cancelHomeChordShortcuts();
    });
    btn->addAction(static_cast<uint64_t>(nxui::Button::B), [this]() {
        m_editConsumedB = true;
        exitEditMode();
        m_audio.playSfx(Sfx::ModalHide);
    });
}

const SidebarManager::ButtonSlotMeta* WiiUMenuApp::focusedRailMeta() const {
    auto* cur = focusManager().current();
    if (!cur)
        return nullptr;
    for (std::size_t i = 0; i < m_sidebar.leftButtons().size(); ++i) {
        if (m_sidebar.leftButtons()[i].get() == cur)
            return m_sidebar.leftButtonMeta(i);
    }
    for (std::size_t i = 0; i < m_sidebar.rightButtons().size(); ++i) {
        if (m_sidebar.rightButtons()[i].get() == cur)
            return m_sidebar.rightButtonMeta(i);
    }
    return nullptr;
}

bool WiiUMenuApp::singleRowSideRailEdit() const {
    return m_editMode
        && m_openFolderId == 0
        && m_appLayoutMode == AppLayoutMode::DynamicLine
        && sideRailsShown();
}

bool WiiUMenuApp::moveEditAlongSingleRowRail(int delta) {
    if (!singleRowSideRailEdit() || delta == 0 || m_editTargetRailSide < 0)
        return false;

    struct RailHit {
        int side = 0;
        int slot = 0;
        float x = 0.f;
    };
    std::vector<RailHit> hits;
    hits.reserve(static_cast<std::size_t>(switchu::siderail::kSlotsPerSide) * 2);
    for (int side = 0; side < 2; ++side) {
        for (int slot = 0; slot < switchu::siderail::kSlotsPerSide; ++slot) {
            const nxui::Rect rect = m_sidebar.slotScreenRect(side, slot);
            if (rect.width <= 1.f || rect.height <= 1.f)
                continue;
            hits.push_back({side, slot, rect.x + rect.width * 0.5f});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const RailHit& a, const RailHit& b) {
        if (a.x != b.x)
            return a.x < b.x;
        if (a.side != b.side)
            return a.side < b.side;
        return a.slot < b.slot;
    });

    int current = -1;
    for (int i = 0; i < static_cast<int>(hits.size()); ++i) {
        if (hits[static_cast<std::size_t>(i)].side == m_editTargetRailSide
            && hits[static_cast<std::size_t>(i)].slot == m_editTargetRailSlot) {
            current = i;
            break;
        }
    }
    if (current < 0)
        return false;
    const int next = current + (delta < 0 ? -1 : 1);
    if (next < 0 || next >= static_cast<int>(hits.size()))
        return false;
    const RailHit& dest = hits[static_cast<std::size_t>(next)];
    return setEditTargetRail(dest.side, dest.slot);
}

bool WiiUMenuApp::leaveSingleRowRailToTitles() {
    if (!singleRowSideRailEdit() || !m_grid || m_editTargetRailSide < 0)
        return false;
    if (m_editHeldRailSlot.isSystem()
        || switchu::siderail::isSystemTitleId(m_editHeldTitleId))
        return false;

    const nxui::Rect slotRect = m_sidebar.slotScreenRect(
        m_editTargetRailSide, m_editTargetRailSlot);
    const float anchorX = (slotRect.width > 1.f)
        ? slotRect.x + slotRect.width * 0.5f
        : 0.f;

    int land = -1;
    float best = 0.f;
    for (int i = 0; i < m_model.count(); ++i) {
        if (m_model.at(i).kind == GridEntryKind::WidgetContinuation)
            continue;
        const nxui::Rect rect = m_grid->gridSpanRect(i, 1, 1);
        if (rect.width <= 1.f)
            continue;
        const float dist = std::abs((rect.x + rect.width * 0.5f) - anchorX);
        if (land < 0 || dist < best) {
            land = i;
            best = dist;
        }
    }
    if (land < 0)
        land = std::clamp(m_editSourceIndex, 0, std::max(0, m_model.count() - 1));
    if (land < 0 || land >= m_model.count())
        return false;

    m_editTargetRailSide = -1;
    m_editTargetRailSlot = -1;
    m_editTargetIndex = land;
    if (m_grid->focusGlobalIndex(land)) {
        if (auto* focused = m_grid->focusManager().current()) {
            focusManager().setFocus(focused);
            if (focused->tag() == "glossy_icon")
                bindEditActions(static_cast<GlossyIcon*>(focused));
        }
    }
    m_editGhostTargetRect = m_grid->gridSpanRect(land, 1, 1);
    if (m_editGhostIcon) {
        m_editGhostRect.set(m_editGhostTargetRect, kEditGhostMoveDuration,
                            nxui::Easing::outCubic);
        m_editGhostRectInit = true;
    }
    updateCursor();
    m_audio.playSfx(Sfx::Navigate);
    return true;
}

bool WiiUMenuApp::moveEditTowardNearestRail() {
    if (!singleRowSideRailEdit())
        return false;
    if (switchu::widgets::isWidgetTitleId(m_editHeldTitleId))
        return false;

    float anchorX = 0.f;
    bool haveAnchor = false;
    if (m_grid && m_editTargetIndex >= 0) {
        const nxui::Rect rect = m_grid->gridSpanRect(m_editTargetIndex, 1, 1);
        if (rect.width > 1.f) {
            anchorX = rect.x + rect.width * 0.5f;
            haveAnchor = true;
        }
    }

    bool anyEmpty = false;
    for (int side = 0; side < 2 && !anyEmpty; ++side) {
        const auto& rail = side == 0 ? m_sideRail.left : m_sideRail.right;
        anyEmpty = switchu::siderail::firstEmptyIndex(rail) >= 0;
    }

    int bestSide = -1;
    int bestSlot = -1;
    float best = 0.f;
    for (int side = 0; side < 2; ++side) {
        const auto& rail = side == 0 ? m_sideRail.left : m_sideRail.right;
        for (int slot = 0; slot < switchu::siderail::kSlotsPerSide; ++slot) {
            if (anyEmpty && !rail[static_cast<std::size_t>(slot)].empty())
                continue;
            const nxui::Rect rect = m_sidebar.slotScreenRect(side, slot);
            if (rect.width <= 1.f || rect.height <= 1.f)
                continue;
            const float cx = rect.x + rect.width * 0.5f;
            const float dist = haveAnchor ? std::abs(cx - anchorX) : cx;
            if (bestSide < 0 || dist < best) {
                bestSide = side;
                bestSlot = slot;
                best = dist;
            }
        }
    }
    if (bestSide < 0)
        return false;
    return setEditTargetRail(bestSide, bestSlot);
}

bool WiiUMenuApp::setEditTargetRail(int side, int slotIndex) {
    if (!m_editMode || m_openFolderId != 0 || !sideRailsShown()
        || side < 0 || side > 1 || slotIndex < 0
        || slotIndex >= switchu::siderail::kSlotsPerSide)
        return false;
    // Systems and titles/folders may land on rails. Widgets stay on the grid.
    if (switchu::widgets::isWidgetTitleId(m_editHeldTitleId))
        return false;
    if (m_editHeldRailSlot.isSystem()
        || switchu::siderail::isSystemTitleId(m_editHeldTitleId)) {
        // ok — systems stay on rails
    }

    m_editTargetRailSide = side;
    m_editTargetRailSlot = slotIndex;
    const nxui::Rect slotRect = m_sidebar.slotScreenRect(side, slotIndex);
    if (slotRect.width > 1.f && slotRect.height > 1.f) {
        m_editGhostTargetRect = slotRect;
        if (m_editGhostIcon) {
            m_editGhostIcon->setRect(slotRect);
            m_editGhostRect.setImmediate(slotRect);
            m_editGhostRectInit = true;
        }
    }
    if (AppletButton* btn = m_sidebar.findButtonForSlot(side, slotIndex)) {
        focusManager().setFocus(btn);
        bindEditRailActions(btn);
        updateCursor();
        m_audio.playSfx(Sfx::Navigate);
        return true;
    }
    // Slot geometry is enough to keep the ghost parked even if the widget
    // briefly disappears during a remount.
    if (slotRect.width > 1.f && slotRect.height > 1.f) {
        updateCursor();
        m_audio.playSfx(Sfx::Navigate);
        return true;
    }
    return false;
}

bool WiiUMenuApp::moveEditTowardRail(bool leftSide) {
    if (!m_editMode || m_openFolderId != 0 || !sideRailsShown())
        return false;
    if (switchu::widgets::isWidgetTitleId(m_editHeldTitleId))
        return false;

    const auto& side = leftSide ? m_sideRail.left : m_sideRail.right;
    int slot = switchu::siderail::firstEmptyIndex(side);
    if (slot < 0) {
        // Prefer the edge-most occupied slot so the user can swap/reorder.
        slot = leftSide ? 0 : 0;
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            if (!side[static_cast<std::size_t>(i)].empty())
                slot = i;
        }
    }
    return setEditTargetRail(leftSide ? 0 : 1, slot);
}

bool WiiUMenuApp::commitEditToRailTarget() {
    if (!m_editMode || m_openFolderId != 0
        || m_editTargetRailSide < 0 || m_editTargetRailSlot < 0)
        return false;
    if (switchu::widgets::isWidgetTitleId(m_editHeldTitleId))
        return false;

    auto& side = m_editTargetRailSide == 0 ? m_sideRail.left : m_sideRail.right;
    auto& dest = side[static_cast<std::size_t>(m_editTargetRailSlot)];

    switchu::siderail::Slot placing = m_editHeldRailSlot;
    if (placing.empty()) {
        if (switchu::siderail::isSystemTitleId(m_editHeldTitleId))
            placing = switchu::siderail::Slot::makeSystem(
                switchu::siderail::systemIdFromTitleId(m_editHeldTitleId));
        else if (m_editHeldTitleId != 0)
            placing = switchu::siderail::Slot::makeTitle(m_editHeldTitleId);
        else
            return false;
    }
    auto returnTitleToGrid = [this](std::uint64_t tid) {
        if (tid == 0)
            return;
        auto& slots = m_layoutSlots;
        auto empty = std::find(slots.begin(), slots.end(), 0ULL);
        if (empty != slots.end())
            *empty = tid;
        else
            slots.push_back(tid);
        if (m_config.separatePortraitLayout) {
            auto portEmpty = std::find(m_portraitLayoutSlots.begin(),
                                       m_portraitLayoutSlots.end(), 0ULL);
            if (portEmpty != m_portraitLayoutSlots.end())
                *portEmpty = tid;
            else
                m_portraitLayoutSlots.push_back(tid);
        }
        if (!isFolderTitleId(tid)) {
            m_folderStore.setOnHome(
                tid, switchu::folders::FolderStore::HomeSurface::Landscape, true);
            if (m_config.separatePortraitLayout)
                m_folderStore.setOnHome(
                    tid, switchu::folders::FolderStore::HomeSurface::Portrait, true);
        }
    };
    auto placeOverflow = [this, &returnTitleToGrid](switchu::siderail::Slot overflow) {
        if (overflow.empty())
            return;
        if (overflow.isTitle()) {
            returnTitleToGrid(overflow.titleId);
            switchu::siderail::clearTitle(m_sideRail, overflow.titleId);
            return;
        }
        if (!overflow.isSystem())
            return;
        // Keep the system on a rail. Prefer an empty hole; if both rails are
        // full, send a title pin back to HOME and seat the system there.
        int destSide = 0;
        int dest = switchu::siderail::firstEmptyIndex(m_sideRail.left);
        if (dest < 0) {
            destSide = 1;
            dest = switchu::siderail::firstEmptyIndex(m_sideRail.right);
        }
        if (dest < 0) {
            auto takeTitleSlot = [&](switchu::siderail::Side& rail, int sideIndex) {
                for (int i = switchu::siderail::kSlotsPerSide - 1; i >= 0; --i) {
                    auto& slot = rail[static_cast<std::size_t>(i)];
                    if (!slot.isTitle())
                        continue;
                    returnTitleToGrid(slot.titleId);
                    switchu::siderail::clearTitle(m_sideRail, slot.titleId);
                    destSide = sideIndex;
                    dest = i;
                    return true;
                }
                return false;
            };
            if (!takeTitleSlot(m_sideRail.right, 1))
                takeTitleSlot(m_sideRail.left, 0);
        }
        if (dest < 0)
            return;
        auto& oSide = destSide == 0 ? m_sideRail.left : m_sideRail.right;
        oSide[static_cast<std::size_t>(dest)] = overflow;
    };

    const bool keepFollow = m_editFromRail && placing.isTitle()
        && switchu::siderail::titlePackTintEnabled(m_sideRail, placing.titleId);
    if (placing.isTitle()) {
        switchu::siderail::clearTitle(m_sideRail, placing.titleId);
        auto stripSlots = [&](std::vector<std::uint64_t>& slots) {
            std::replace(slots.begin(), slots.end(), placing.titleId, std::uint64_t{0});
        };
        stripSlots(m_layoutSlots);
        stripSlots(m_portraitLayoutSlots);
        if (!isFolderTitleId(placing.titleId)) {
            m_folderStore.setOnHome(
                placing.titleId, switchu::folders::FolderStore::HomeSurface::Landscape, true);
            if (m_config.separatePortraitLayout)
                m_folderStore.setOnHome(
                    placing.titleId, switchu::folders::FolderStore::HomeSurface::Portrait, true);
        }
    }

    // Rail↔rail: swap into origin. Grid→rail onto an occupied slot: insert and
    // push dest + below down (systems stay on rails instead of vanishing).
    if (m_editFromRail && m_editOriginRailSide >= 0 && m_editOriginRailSlot >= 0
        && (m_editOriginRailSide != m_editTargetRailSide
            || m_editOriginRailSlot != m_editTargetRailSlot)) {
        const auto displaced = dest;
        dest = placing;
        auto& originSide = m_editOriginRailSide == 0 ? m_sideRail.left : m_sideRail.right;
        originSide[static_cast<std::size_t>(m_editOriginRailSlot)] =
            switchu::siderail::Slot::makeEmpty();
        if (!displaced.empty()
            && originSide[static_cast<std::size_t>(m_editOriginRailSlot)].empty())
            originSide[static_cast<std::size_t>(m_editOriginRailSlot)] = displaced;
        else if (displaced.isTitle()) {
            returnTitleToGrid(displaced.titleId);
            switchu::siderail::clearTitle(m_sideRail, displaced.titleId);
        }
        else
            placeOverflow(displaced);
    } else if (!m_editFromRail && !dest.empty()) {
        const int destSlot = m_editTargetRailSlot;
        switchu::siderail::Slot overflow =
            side[static_cast<std::size_t>(switchu::siderail::kSlotsPerSide - 1)];
        for (int i = switchu::siderail::kSlotsPerSide - 1; i > destSlot; --i)
            side[static_cast<std::size_t>(i)] = side[static_cast<std::size_t>(i - 1)];
        side[static_cast<std::size_t>(destSlot)] = placing;
        if (!overflow.empty()
            && !(overflow.isTitle() && overflow.titleId == placing.titleId)
            && !(overflow.isSystem() && placing.isSystem()
                 && overflow.systemId == placing.systemId))
            placeOverflow(overflow);
    } else {
        // Empty dest (or same-slot confirm): write through.
        if (m_editFromRail && m_editOriginRailSide >= 0 && m_editOriginRailSlot >= 0
            && (m_editOriginRailSide != m_editTargetRailSide
                || m_editOriginRailSlot != m_editTargetRailSlot)) {
            auto& originSide = m_editOriginRailSide == 0 ? m_sideRail.left
                                                        : m_sideRail.right;
            originSide[static_cast<std::size_t>(m_editOriginRailSlot)] =
                switchu::siderail::Slot::makeEmpty();
        }
        dest = placing;
    }

    // New grid pins start with Follow off. Rail moves keep the prior Follow flag.
    // clearTitle() drops the flag, so restore it after the pin lands.
    if (placing.isTitle() && keepFollow)
        switchu::siderail::setTitlePackTint(m_sideRail, placing.titleId, true);

    // Prevent exitEditMode from restoring the held origin slot.
    m_editHeldRailSlot = {};
    m_editFromRail = false;
    const std::uint64_t focusTid = placing.isTitle() ? placing.titleId : 0;
    const auto focusSys = placing.isSystem() ? placing.systemId
                                             : switchu::siderail::SystemId::Count;
    exitEditMode();
    applySideRailState(true);
    saveMenuLayout();
    m_folderStore.save();
    if (focusTid != 0) {
        if (AppletButton* btn = m_sidebar.findButtonForTitle(focusTid))
            focusManager().setFocus(btn);
    } else if (focusSys != switchu::siderail::SystemId::Count) {
        if (AppletButton* btn = m_sidebar.findButtonForSystem(focusSys))
            focusManager().setFocus(btn);
    }
    m_audio.playSfx(Sfx::ConfirmPositive);
    return true;
}

bool WiiUMenuApp::enterEditModeFromRail() {
    int side = -1;
    int slot = -1;
    if (!resolveFocusedRailSlot(side, slot))
        return false;

    // Snapshot identity before compact/remount (empties sink to the bottom).
    const SidebarManager::ButtonSlotMeta* meta = focusedRailMeta();
    auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
    switchu::siderail::Slot held = railSide[static_cast<std::size_t>(slot)];

    const std::uint64_t metaTid = (meta && meta->titleId != 0) ? meta->titleId : 0;
    const std::uint64_t slotTid = held.titleId;
    std::uint64_t tid = 0;
    switchu::siderail::SystemId sysId = switchu::siderail::SystemId::Count;
    if (meta && meta->kind == switchu::siderail::SlotKind::Title && metaTid != 0)
        tid = metaTid;
    else if (held.isTitle())
        tid = slotTid;
    else if (meta && meta->isSystem()) {
        sysId = meta->systemId;
        tid = switchu::siderail::systemTitleId(meta->systemId);
    } else if (held.isSystem()) {
        sysId = held.systemId;
        tid = switchu::siderail::systemTitleId(held.systemId);
    }

    if (tid != 0 && (held.empty() || (held.kind == switchu::siderail::SlotKind::Title
                                      && held.titleId == 0))) {
        held = switchu::siderail::Slot::makeTitle(tid);
        railSide[static_cast<std::size_t>(slot)] = held;
    }
    if (held.empty() && meta && meta->isSystem()) {
        held = switchu::siderail::Slot::makeSystem(meta->systemId);
        railSide[static_cast<std::size_t>(slot)] = held;
        sysId = meta->systemId;
        tid = switchu::siderail::systemTitleId(meta->systemId);
    }

    if (held.empty() || tid == 0)
        return false;

    // Compact + remount *before* capturing src so empty holes sit under icons.
    switchu::siderail::compactState(m_sideRail);
    side = -1;
    slot = -1;
    for (int s = 0; s < 2 && side < 0; ++s) {
        const auto& sideSlots = s == 0 ? m_sideRail.left : m_sideRail.right;
        for (int i = 0; i < switchu::siderail::kSlotsPerSide; ++i) {
            const auto& cand = sideSlots[static_cast<std::size_t>(i)];
            if (held.isTitle() && cand.isTitle() && cand.titleId == tid) {
                side = s;
                slot = i;
                held = cand;
                break;
            }
            if (held.isSystem() && cand.isSystem() && cand.systemId == sysId) {
                side = s;
                slot = i;
                held = cand;
                break;
            }
        }
    }
    if (side < 0 || slot < 0)
        return false;

    m_sidebar.setState(m_sideRail);
    remountSidebarButtons();
    syncSideRailTitleIcons();
    AppletButton* src = m_sidebar.findButtonForSlot(side, slot);

    DebugLog::log(
        "[edit] rail resolve side=%d slot=%d kind=%d tid=%08X%08X src=%d",
        side, slot, static_cast<int>(held.kind),
        static_cast<unsigned>((tid >> 32) & 0xffffffffu),
        static_cast<unsigned>(tid & 0xffffffffu),
        src ? 1 : 0);

    if (!src)
        return false;

    const nxui::Rect startRect = src->focusRect().width > 1.f
        ? src->focusRect()
        : m_sidebar.slotScreenRect(side, slot);

    stopEditGhost();
    nxui::Texture* startTex = nullptr;
    const bool titlePin = held.isTitle();
    if (titlePin) {
        auto it = m_sideRailTitleIcons.find(tid);
        if (it != m_sideRailTitleIcons.end() && it->second && it->second->valid()) {
            startTex = it->second.get();
        } else {
            auto decoded = decodeRailTitleFace(tid);
            if (!decoded.rgba.empty() && decoded.w > 0 && decoded.h > 0) {
                auto owned = std::make_unique<nxui::Texture>();
                if (owned->loadFromPixels(app().gpu(), app().renderer(),
                                          decoded.rgba.data(), decoded.w, decoded.h)) {
                    m_editGhostTexture = std::move(owned);
                    startTex = m_editGhostTexture.get();
                }
            }
        }
    }
    if (!startTex && src->icon() && src->icon()->valid())
        startTex = src->icon();

    m_editMode = true;
    m_editFromRail = true;
    m_editOriginRailSide = side;
    m_editOriginRailSlot = slot;
    m_editTargetRailSide = side;
    m_editTargetRailSlot = slot;
    m_editHeldRailSlot = held;
    m_editSourceIndex = -1;
    m_editTargetIndex = -1;
    m_editOriginRootSlot = -1;
    m_editOriginFolderIndex = -1;
    m_editOriginFolderId = 0;
    m_editHeldTitleId = tid;
    m_editHeldTitle.clear();
    if (titlePin) {
        for (const auto& app : m_allApps) {
            if (app.titleId == tid) {
                m_editHeldTitle = app.title;
                break;
            }
        }
        if (m_editHeldTitle.empty())
            m_editHeldTitle = catalogTitleFor(tid);
        if (m_editHeldTitle.empty() && isFolderTitleId(tid)) {
            if (const auto* folder = m_folderStore.find(folderIdFromTitleId(tid)))
                m_editHeldTitle = folder->name;
        }
        if (m_editHeldTitle.empty()) {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "%08X%08X",
                          static_cast<unsigned>((tid >> 32) & 0xffffffffu),
                          static_cast<unsigned>(tid & 0xffffffffu));
            m_editHeldTitle = buf;
        }
    } else {
        m_editHeldTitle = switchu::siderail::systemLabelFallback(held.systemId);
    }

    // Pin source before revealing holes so setEditRailSlotsVisible won't remount.
    src->setOpacity(0.35f);
    src->setPanelOpacity(0.40f);
    m_editSourceRailButton = src;
    setEditRailSlotsVisible(true);

    auto ghost = std::make_shared<GlossyIcon>();
    ghost->setTag("edit_ghost");
    ghost->setFocusable(false);
    ghost->setTitle(m_editHeldTitle);
    ghost->setTitleId(m_editHeldTitleId);
    ghost->setGridSpan(1, 1);
    ghost->setTexture(startTex);
    ghost->setCornerRadius(16.f);
    ghost->setBlurEnabled(false);
    ghost->setPanelOpacity(0.84f);
    ghost->setOpacity(0.84f);
    ghost->setScale(1.06f);
    ghost->forceVisible();

    const nxui::Rect ghostRect = startRect.width > 1.f
        ? startRect
        : m_sidebar.slotScreenRect(side, slot);

    focusManager().setFocus(src);
    bindEditRailActions(src);

    m_editGhostTargetRect = ghostRect;
    ghost->setRect(ghostRect);
    m_editGhostRect.setImmediate(ghostRect);
    m_editGhostRectInit = true;
    m_editGhostIcon = ghost;
    syncEditJiggle();

    if (m_titlePill) {
        m_titlePill->setText(nxui::I18n::instance().tr("game.move_prefix", "Move: ")
                             + m_editHeldTitle);
        m_titlePill->setVisible(true);
    }
    m_audio.playSfx(Sfx::Activate);
    m_accessibility.announce(nxui::I18n::instance().tr(
        "accessibility.move_mode.enter",
        "Moving game: ") + m_editHeldTitle, true, true);
    DebugLog::log(
        "[edit] rail pick side=%d slot=%d kind=%d tid=%08X%08X rect=%.0f,%.0f %.0fx%.0f tex=%d",
        side, slot, static_cast<int>(held.kind),
        static_cast<unsigned>((m_editHeldTitleId >> 32) & 0xffffffffu),
        static_cast<unsigned>(m_editHeldTitleId & 0xffffffffu),
        ghostRect.x, ghostRect.y, ghostRect.width, ghostRect.height,
        startTex ? 1 : 0);
    return true;
}

bool WiiUMenuApp::setTitleFolderMembership(std::uint32_t folderId,
                                           std::uint64_t titleId,
                                           bool member,
                                           bool restoreHomeIfLast) {
    if (folderId == 0 || titleId == 0)
        return false;
    const bool wasMember = m_folderStore.containsTitle(folderId, titleId);
    if (wasMember == member)
        return true;
    if (!member && !restoreHomeIfLast
        && m_folderStore.membershipCount(titleId, m_config.separatePortraitLayout) <= 1)
        return false;
    if (member && m_folderStore.isFolderFull(folderId))
        return false;

    const auto land = switchu::folders::FolderStore::HomeSurface::Landscape;
    const auto port = switchu::folders::FolderStore::HomeSurface::Portrait;
    // addTitle/removeTitle change the default HOME rule (on HOME iff in 0 folders).
    const bool wasOnLand = m_folderStore.isOnHome(titleId, land);
    const bool wasOnPort = m_folderStore.isOnHome(titleId, port);
    const bool ok = member
        ? m_folderStore.addTitle(folderId, titleId)
        : m_folderStore.removeTitle(folderId, titleId);
    if (!ok)
        return false;

    m_folderStore.setOnHome(titleId, land, wasOnLand);
    m_folderStore.setOnHome(titleId, port, wasOnPort);
    if (!member && restoreHomeIfLast
        && m_folderStore.membershipCount(titleId, m_config.separatePortraitLayout) <= 0) {
        if (m_config.separatePortraitLayout) {
            if (m_homeLayout.isPortrait())
                m_folderStore.setOnHome(titleId, port, true);
            else
                m_folderStore.setOnHome(titleId, land, true);
        } else {
            m_folderStore.setOnHome(titleId, land, true);
            m_folderStore.setOnHome(titleId, port, true);
        }
    }
    if (!saveFoldersOrReport("folder_membership"))
        return false;
    refreshFolderPeekComposite(folderId);
    m_layoutDirty = true;
    return true;
}

void WiiUMenuApp::bindGameOptionsFolderControls(std::uint64_t titleId, bool railPin) {
    if (!m_gameOptions || titleId == 0)
        return;
    auto buildFolderEntries = [this, titleId]() {
        std::vector<GameOptionsScreen::FolderEntry> entries;
        entries.reserve(m_folderStore.all().size());
        for (const auto& folder : m_folderStore.all()) {
            GameOptionsScreen::FolderEntry e;
            e.id = folder.id;
            e.name = folder.name;
            e.titleCount = folder.titleCount();
            e.member = m_folderStore.containsTitle(folder.id, titleId);
            e.full = m_folderStore.isFolderFull(folder.id);
            entries.push_back(std::move(e));
        }
        return entries;
    };
    auto pushFolderState = [this, titleId, buildFolderEntries]() {
        if (!m_gameOptions)
            return;
        m_gameOptions->refreshFolderMembership(
            isTitleOnLandscapeHome(titleId),
            m_folderStore.isOnHome(
                titleId, switchu::folders::FolderStore::HomeSurface::Portrait),
            m_config.separatePortraitLayout,
            buildFolderEntries());
    };
    m_gameOptions->onLandscapeHomeChange([this, titleId, railPin, pushFolderState](bool on) {
        const auto land = switchu::folders::FolderStore::HomeSurface::Landscape;
        const auto port = switchu::folders::FolderStore::HomeSurface::Portrait;
        if (!railPin && !on && m_folderStore.isOnHome(titleId, land)
            && m_folderStore.membershipCount(titleId, m_config.separatePortraitLayout) <= 1) {
            pushFolderState();
            return;
        }
        if (railPin && !on) {
            // Leaving HOME while on a rail clears the pin.
            switchu::siderail::clearTitle(m_sideRail, titleId);
            applySideRailState(true);
            saveMenuLayout();
        }
        m_folderStore.setOnHome(titleId, land, on);
        if (!m_config.separatePortraitLayout)
            m_folderStore.setOnHome(titleId, port, on);
        saveFoldersOrReport(railPin ? "rail_landscape_home" : "landscape_home_membership");
        m_layoutDirty = true;
        m_gameOptionsMembershipChanged = true;
        pushFolderState();
    });
    m_gameOptions->onPortraitHomeChange([this, titleId, pushFolderState](bool on) {
        if (!m_config.separatePortraitLayout) {
            pushFolderState();
            return;
        }
        const auto port = switchu::folders::FolderStore::HomeSurface::Portrait;
        if (!on && m_folderStore.isOnHome(titleId, port)
            && m_folderStore.membershipCount(titleId, true) <= 1) {
            pushFolderState();
            return;
        }
        m_folderStore.setOnHome(titleId, port, on);
        saveFoldersOrReport("portrait_home_membership");
        m_layoutDirty = true;
        m_gameOptionsMembershipChanged = true;
        pushFolderState();
    });
    m_gameOptions->onFolderSortChange([this](int sort) {
        m_config.folderListSort = std::clamp(sort, 0, 5);
        m_config.save();
    });
    m_gameOptions->onFolderMembershipChange(
        [this, titleId, pushFolderState](std::uint32_t folderId, bool member) {
            if (setTitleFolderMembership(folderId, titleId, member,
                                         /*restoreHomeIfLast=*/false))
                m_gameOptionsMembershipChanged = true;
            pushFolderState();
        });
}

void WiiUMenuApp::handleEmptyCartridgeArtChange(std::uint64_t titleId,
                                               std::uint64_t artTitleId,
                                               bool enabled) {
    if (m_config.cartridgeEmptyArt == enabled)
        return;
    m_config.cartridgeEmptyArt = enabled;
    m_config.save();
    if (enabled)
        ensureCartridgeSlotDefaultArtwork();
    // Streamer keys follow cartridgeHomeArtworkTitleId. Art Off remaps the
    // empty slot to 0, and reloadTitle(0) is a no-op, so the live F400 face
    // stayed until Tile Size rebuilt the model. Reconcile those keys in
    // place instead of rebuilding HOME.
    if (m_grid) {
        const std::uint64_t homeArtId = cartridgeHomeArtworkTitleId(titleId);
        for (const auto& icon : m_grid->allIcons()) {
            if (!icon || !isCartridgeSlotTitleId(icon->titleId()))
                continue;
            const bool tallPosterTile = switchu::widgets::isTallPosterGameTile(
                icon->gridSpanColumns(), icon->gridSpanRows());
            const bool faceArt = homeArtId != 0 && steamgriddb::slots::hasFaceArt(
                homeArtId, icon->gridSpanColumns(), icon->gridSpanRows());
            icon->setPosterFrame(
                tallPosterTile ? faceArt
                : (preferSingleRowPosters()
                   && homeArtId != 0
                   && SteamGridDbManager::hasPoster(homeArtId)));
            if (homeArtId == 0) {
                icon->setWideGameTextures(nullptr, nullptr);
                icon->setTallGamePoster(nullptr);
                icon->setTexture(nullptr);
            }
        }
        std::vector<std::uint64_t> titleIds;
        titleIds.reserve(static_cast<std::size_t>(m_model.count()));
        for (int i = 0; i < m_model.count(); ++i) {
            const auto& entry = m_model.at(i);
            titleIds.push_back(entry.isApplication()
                ? cartridgeHomeArtworkTitleId(entry.titleId) : 0);
        }
        m_iconStreamer.invalidateTitleArt(artTitleId);
        m_iconStreamer.reconcileTitleIds(titleIds);
        if (homeArtId != 0) {
            streamerReloadTitle(artTitleId, m_grid->currentPage(),
                                m_grid->iconsPerPage(),
                                app().gpu(), app().renderer(),
                                m_grid->allIcons());
            ensureGameArtwork(homeArtId, true);
        } else {
            streamerOnPageChanged(m_grid->currentPage(),
                                  m_grid->iconsPerPage(),
                                  app().gpu(), app().renderer(),
                                  m_grid->allIcons());
            syncGameArtworkTextures(titleId);
        }
    }
    m_sideRailTitleIcons.erase(kCartridgeSlotTitleId);
    m_sideRailTitleContrastMasks.erase(kCartridgeSlotTitleId);
    m_sideRailTitleIconKeys.erase(kCartridgeSlotTitleId);
    syncSideRailTitleIcons();
    showFocusedSteamGridDbArtwork(true);
    if (m_gameOptions && m_gameOptions->isActive()) {
        const int sizeIndex = m_gameOptions->railArtwork()
            ? 0
            : steamgriddb::slots::sizeIndexForSpan(
                gameGridSize(titleId, AppLayoutMode::Grid).columns,
                gameGridSize(titleId, AppLayoutMode::Grid).rows);
        m_gameOptions->refreshArtwork(buildArtworkState(artTitleId, sizeIndex));
        refreshGameOptionsHeaderIcon(titleId);
        focusManager().setFocus(m_gameOptions.get());
    }
}

void WiiUMenuApp::showRailTitleOptions(std::uint64_t titleId, nxui::Texture* icon) {
    if (titleId == 0)
        return;
    if (isFolderTitleId(titleId)) {
        showFolderContextMenu(folderIdFromTitleId(titleId));
        return;
    }
    if (!m_gameOptions)
        return;
    // Reuse Game Options with rail-tailored flags (no Tile Size).
    const uint64_t artTitleId = cartridgeArtworkTitleId(titleId);
    const uint64_t launchTitleId = cartridgeLaunchTitleId(titleId);
    std::string title = catalogTitleFor(titleId);
    if (title.empty()) {
        for (const auto& app : m_allApps) {
            if (app.titleId == titleId) {
                title = app.title;
                break;
            }
        }
    }
    if (title.empty()) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%016llX",
                      static_cast<unsigned long long>(titleId));
        title = buf;
    }

    // Build a temporary GlossyIcon-like path via the existing context menu
    // helpers — synthesize GameInfo directly.
    auto& i18n = nxui::I18n::instance();
#ifdef SWITCHU_MENU
    switchu::control_cache::Meta meta{};
    const bool hasMeta = switchu::control_cache::readMeta(launchTitleId, meta);
#else
    const bool hasMeta = false;
    struct { char display_version[1]{}; char publisher[1]{}; } meta{};
#endif
    GameOptionsScreen::GameInfo game;
    game.titleId = titleId;
    game.name = title;
    game.version = hasMeta && meta.display_version[0] != '\0'
        ? std::string(meta.display_version)
        : i18n.tr("game.version_unknown", "Unknown");
    game.publisher = hasMeta && meta.publisher[0] != '\0'
        ? std::string(meta.publisher)
        : i18n.tr("game.publisher_unknown", "Unknown publisher");
    game.icon = icon;
    game.gameCard = isCartridgeSlotTitleId(titleId);
    if (!game.gameCard) {
        for (const auto& app : m_allApps) {
            if (app.titleId == titleId) {
                game.gameCard = app.isGameCard();
                break;
            }
        }
    }
    game.canMove = true;
    game.canResize = false;
    game.sideRailChrome = true;
    game.railArtwork = true;
    game.railPackTint = switchu::siderail::titlePackTintEnabled(m_sideRail, titleId);
    game.giftWrapNewInstalls = m_config.giftWrapNewInstalls;
    game.canRewrapTitle = !m_giftStore.isGifted(titleId);
    game.giftThumb = m_giftTex.valid() ? &m_giftTex : nullptr;
    game.hasCustomGiftImage = hasCustomGiftImage();
    game.sizeIndex = 0;
    game.art = buildArtworkState(artTitleId, 0);
    game.emptyCartridgeSlot = isCartridgeSlotTitleId(titleId) && !insertedGameCard();
    game.emptyCartridgeArt = m_config.cartridgeEmptyArt;
    if (game.art.railThumb)
        game.icon = game.art.railThumb;
    else if (game.art.squareThumb)
        game.icon = game.art.squareThumb;
    else if (game.art.systemIconThumb)
        game.icon = game.art.systemIconThumb;
    if (nxui::Texture* tinted = sideRailTintedTitleFace(titleId))
        game.icon = tinted;
    fillSideRailSystemVisibility(game);
    game.onLandscapeHome = isTitleOnLandscapeHome(titleId);
    game.onPortraitHome = m_folderStore.isOnHome(
        titleId, switchu::folders::FolderStore::HomeSurface::Portrait);
    game.separatePortraitLayout = m_config.separatePortraitLayout;
    game.folderSort = std::clamp(m_config.folderListSort, 0, 5);
    for (const auto& folder : m_folderStore.all()) {
        GameOptionsScreen::FolderEntry e;
        e.id = folder.id;
        e.name = folder.name;
        e.titleCount = folder.titleCount();
        e.member = m_folderStore.containsTitle(folder.id, titleId);
        e.full = m_folderStore.isFolderFull(folder.id);
        game.folders.push_back(std::move(e));
    }

    m_gameOptionsMembershipChanged = false;
    m_dialogReturnFocus = focusManager().current();
    m_gameOptions->setTileSizePreviewState(false);
    m_gameOptions->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
    m_gameOptions->setGame(game);
    m_gameOptions->onRename([this, titleId]() {
        renameTitle(titleId);
    });
    m_gameOptions->onMove([this, titleId]() {
        if (m_gameOptions) m_gameOptions->hide();
        if (AppletButton* btn = m_sidebar.findButtonForTitle(titleId)) {
            focusManager().setFocus(btn);
            enterEditModeFromRail();
        }
    });
    m_gameOptions->onOpenPackTint([this]() { openAppliedIconPackTint(); });
    m_gameOptions->onRailPackTintChange([this, titleId](bool on) {
        switchu::siderail::setTitlePackTint(m_sideRail, titleId, on);
        m_sideRailTitleIcons.erase(titleId);
        m_sideRailTitleContrastMasks.erase(titleId);
        m_sideRailTitleIconKeys.erase(titleId);
        syncSideRailTitleIcons();
        saveMenuLayout();
        if (m_gameOptions && m_gameOptions->isActive()) {
            if (nxui::Texture* tinted = sideRailTintedTitleFace(titleId)) {
                m_gameOptions->setHeaderIcon(tinted);
            } else {
                // Follow off, or master pack tint off — show the authored face.
                auto art = buildArtworkState(titleId, 0);
                if (art.railThumb)
                    m_gameOptions->setHeaderIcon(art.railThumb);
                else if (art.squareThumb)
                    m_gameOptions->setHeaderIcon(art.squareThumb);
                else if (art.systemIconThumb)
                    m_gameOptions->setHeaderIcon(art.systemIconThumb);
                else if (AppletButton* btn = m_sidebar.findButtonForTitle(titleId))
                    m_gameOptions->setHeaderIcon(btn->icon());
            }
        }
    });
    bindSideRailSystemVisibility();
    bindGameOptionsFolderControls(titleId, true);
    // Same open path as grid titles / system chrome — navigate so updateCursor
    // treats Game Options as an overlay (no ring around the whole panel).
    m_gameOptions->onSelectArtwork([this](const ArtTarget& target) {
        openSteamGridDbPicker(target);
    });
    m_gameOptions->onAdjustArtwork([this, artTitleId](const ArtTarget& target) {
        if (target.kind == SteamGridDbManager::ArtworkKind::Logo)
            return;
        openArtworkCustomize(artTitleId, target);
    });
    m_gameOptions->onClearArtwork([this, artTitleId](const ArtTarget& target) {
        requestClearSteamGridDbArtwork(artTitleId, target);
    });
    m_gameOptions->onEmptyCartridgeArtChange([this, titleId, artTitleId](bool enabled) {
        handleEmptyCartridgeArtChange(titleId, artTitleId, enabled);
    });
    m_gameOptions->onGiftWrapNewInstallsChange([this](bool enabled) {
        setGiftWrapNewInstalls(enabled);
    });
    m_gameOptions->onRewrapGift([this, titleId]() {
        if (m_gameOptions)
            m_gameOptions->hide();
        m_navigator.resetToHome();
        rewrapGift(titleId);
    });
    m_gameOptions->onSelectGiftWrap([this]() { openGiftWrapPicker(); });
    m_gameOptions->onAdjustGiftWrap([this]() { openGiftWrapCustomize(); });
    m_gameOptions->onClearGiftWrap([this]() { clearGiftWrapImage(); });
    m_gameOptions->onDeleteSoftware([this, titleId, title]() {
        confirmDeleteSoftware(titleId, title, true);
    });
    m_gameOptionsTitleId = titleId;
    m_navigator.navigate(switchu::navigation::Route::GameOptions);
    m_gameOptions->setPreferredTabIndex(
        m_config.rememberMenuPosition ? m_config.rememberedGameOptionsTab : -1);
    m_gameOptions->show();
    focusManager().setFocus(m_gameOptions.get());
    updateCursor();
    m_audio.playSfx(Sfx::ModalShow);
}

void WiiUMenuApp::fillSideRailSystemVisibility(GameOptionsScreen::GameInfo& game) const {
    auto& i18n = nxui::I18n::instance();
    game.systemVisibility.clear();
    for (const auto id : switchu::siderail::kStockToggleOrder) {
        GameOptionsScreen::GameInfo::SystemVisibility row;
        row.systemIndex = static_cast<int>(id);
        row.label = i18n.tr(switchu::siderail::systemLabelKey(id),
                            switchu::siderail::systemLabelFallback(id));
        row.visible = switchu::siderail::holdsSystem(m_sideRail, id);
        game.systemVisibility.push_back(std::move(row));
    }
}

void WiiUMenuApp::bindSideRailSystemVisibility() {
    if (!m_gameOptions)
        return;
    m_gameOptions->onSystemVisibilityChange([this](int sysIndex, bool visible) {
        if (sysIndex < 0
            || sysIndex >= static_cast<int>(switchu::siderail::SystemId::Count))
            return;
        const auto id = static_cast<switchu::siderail::SystemId>(sysIndex);
        if (visible) {
            if (!switchu::siderail::restoreSystem(m_sideRail, id))
                return;
        } else {
            switchu::siderail::clearSystem(m_sideRail, id);
        }
        applySideRailState(false);
        saveMenuLayout();
        // Remount replaces AppletButton widgets — refresh return focus.
        if (switchu::siderail::isSystemTitleId(m_gameOptionsTitleId)) {
            const auto opener =
                switchu::siderail::systemIdFromTitleId(m_gameOptionsTitleId);
            if (AppletButton* btn = m_sidebar.findButtonForSystem(opener))
                m_dialogReturnFocus = btn;
            else
                m_dialogReturnFocus = nullptr;
        } else if (m_gameOptionsTitleId != 0) {
            if (AppletButton* btn = m_sidebar.findButtonForTitle(m_gameOptionsTitleId))
                m_dialogReturnFocus = btn;
        }
    });
}

void WiiUMenuApp::showSystemRailOptions(switchu::siderail::SystemId sysId) {
    if (!m_gameOptions || sysId >= switchu::siderail::SystemId::Count)
        return;
    const std::uint64_t titleId = switchu::siderail::systemTitleId(sysId);
    auto& i18n = nxui::I18n::instance();
    GameOptionsScreen::GameInfo game;
    game.systemChrome = true;
    game.titleId = titleId;
    game.name = i18n.tr(switchu::siderail::systemLabelKey(sysId),
                        switchu::siderail::systemLabelFallback(sysId));
    game.version = i18n.tr("siderail.system_button", "System button");
    game.publisher = i18n.tr("siderail.options_body", "Side rail options");
    game.canMove = switchu::siderail::holdsSystem(m_sideRail, sysId);
    game.canResize = false;
    game.railPackTint = m_sideRail.usePackTint;
    game.showAlbumSettings = (sysId == switchu::siderail::SystemId::Album);
    game.albumAction = std::clamp(m_config.albumAction, 0, 3);
    if (AppletButton* btn = m_sidebar.findButtonForSystem(sysId))
        game.icon = btn->icon();
    else
        game.icon = m_sidebar.systemIcon(sysId);
    game.art = buildArtworkState(titleId, 0);
    if (game.art.squareThumb)
        game.icon = game.art.squareThumb;
    else if (game.art.systemIconThumb)
        game.icon = game.art.systemIconThumb;
    fillSideRailSystemVisibility(game);

    m_dialogReturnFocus = focusManager().current();
    m_gameOptions->setGame(game);
    m_gameOptions->onMove([this]() {
        if (m_gameOptions) m_gameOptions->hide();
        m_navigator.resetToHome();
        if (m_dialogReturnFocus)
            focusManager().setFocus(m_dialogReturnFocus);
        enterEditModeFromRail();
    });
    bindSideRailSystemVisibility();
    m_gameOptions->onOpenPackTint([this]() { openAppliedIconPackTint(); });
    m_gameOptions->onRailPackTintChange([this](bool on) {
        if (m_sideRail.usePackTint == on)
            return;
        m_sideRail.usePackTint = on;
        invalidateSideRailPackTintedFaces();
        applySideRailState(false);
        saveMenuLayout();
    });
    m_gameOptions->onAlbumActionChange([this](int mode) {
        m_config.albumAction = std::clamp(mode, 0, 3);
        m_config.save();
    });
    m_gameOptions->onSelectArtwork([this](const ArtTarget& target) {
        openSteamGridDbPicker(target);
    });
    m_gameOptions->onAdjustArtwork([this, titleId](const ArtTarget& target) {
        if (target.kind == SteamGridDbManager::ArtworkKind::Logo)
            return;
        openArtworkCustomize(titleId, target);
    });
    m_gameOptions->onClearArtwork([this, titleId](const ArtTarget& target) {
        requestClearSteamGridDbArtwork(titleId, target);
    });
    m_gameOptionsTitleId = titleId;
    m_navigator.navigate(switchu::navigation::Route::GameOptions);
    m_gameOptions->setPreferredTabIndex(0);
    m_gameOptions->show();
    focusManager().setFocus(m_gameOptions.get());
    updateCursor();
    m_audio.playSfx(Sfx::ModalShow);
}

void WiiUMenuApp::openAppliedIconPackTint() {
    createThemeShop();
    if (!m_themeShop)
        return;
    m_audio.playSfx(Sfx::ModalShow);
    if (m_frameTapStatus.viewerConnected())
        reclaimForFrameTapLaunch("theme-shop");
    // Switch the route before Game Options finishes closing, so its close
    // handler does not drop input back to HOME.
    m_navigator.navigate(switchu::navigation::Route::ThemeShop);
    if (m_gameOptions && m_gameOptions->isActive())
        m_gameOptions->hide();
    refreshThemeShopState(true, /*forceEntries=*/false);
    m_themeShop->setCanvasSize(m_homeLayout.logicalW(), m_homeLayout.logicalH());
    m_themeShop->setPreferredTabIndex(2);
    m_themeShop->show();
    refreshCustomizeThemeShopState();
    m_themeShop->rebuildCurrentTab();
    m_themeShop->openAppliedIconPackDetail(resolvedIconPackId());
    focusManager().setFocus(m_themeShop.get());
    updateCursor();
}

void WiiUMenuApp::showSideRailOptions() {
    auto* current = focusManager().current();
    if (!isRailButton(current))
        return;

    const SidebarManager::ButtonSlotMeta* meta = nullptr;
    bool left = true;
    for (std::size_t i = 0; i < m_sidebar.leftButtons().size(); ++i) {
        if (m_sidebar.leftButtons()[i].get() == current) {
            meta = m_sidebar.leftButtonMeta(i);
            left = true;
            break;
        }
    }
    if (!meta) {
        for (std::size_t i = 0; i < m_sidebar.rightButtons().size(); ++i) {
            if (m_sidebar.rightButtons()[i].get() == current) {
                meta = m_sidebar.rightButtonMeta(i);
                left = false;
                break;
            }
        }
    }
    if (!meta)
        return;

    if (meta->isSystem()) {
        showSystemRailOptions(meta->systemId);
        return;
    }

    if (!m_dialog)
        return;

    auto& i18n = nxui::I18n::instance();
    m_dialogReturnFocus = current;
    m_audio.playSfx(Sfx::ModalShow);

    std::vector<OverlayDialog::ButtonDef> buttons;
    if (meta->isTitle()) {
        const std::uint64_t tid = meta->titleId;
        buttons.push_back({
            i18n.tr("siderail.to_grid", "Move to HOME grid"),
            [this, tid]() {
                switchu::siderail::clearTitle(m_sideRail, tid);
                auto& slots = m_layoutSlots;
                auto empty = std::find(slots.begin(), slots.end(), 0ULL);
                if (empty != slots.end())
                    *empty = tid;
                else
                    slots.push_back(tid);
                if (!isFolderTitleId(tid)) {
                    m_folderStore.setOnHome(
                        tid, switchu::folders::FolderStore::HomeSurface::Landscape, true);
                }
                applySideRailState(true);
                saveMenuLayout();
                m_folderStore.save();
            }, true
        });
        if (!isFolderTitleId(tid)) {
            buttons.push_back({
                i18n.tr("siderail.unpin", "Remove from rail"),
                [this, tid]() {
                    switchu::siderail::clearTitle(m_sideRail, tid);
                    applySideRailState(true);
                    saveMenuLayout();
                }, true
            });
        }
    }
    buttons.push_back({
        m_sideRail.usePackTint
            ? i18n.tr("siderail.pack_tint_off", "Pack tint: On")
            : i18n.tr("siderail.pack_tint_on", "Pack tint: Off"),
        [this]() {
            m_sideRail.usePackTint = !m_sideRail.usePackTint;
            invalidateSideRailPackTintedFaces();
            applySideRailState(false);
            saveMenuLayout();
        }, true
    });
    buttons.push_back({
        i18n.tr("button.cancel", "Cancel"), []() {}, false
    });

    const std::string title = left
        ? i18n.tr("siderail.left_pin", "Left rail")
        : i18n.tr("siderail.right_pin", "Right rail");
    m_dialog->show(title,
                   i18n.tr("siderail.options_body", "Side rail options"),
                   std::move(buttons), 0, {});
    focusManager().setFocus(m_dialog.get());
}

void WiiUMenuApp::showAlbumSettingsDialog() {
#ifdef SWITCHU_MENU
    if (!m_dialog)
        return;
    auto& i18n = nxui::I18n::instance();
    m_dialogReturnFocus = albumUiAnchor();
    const int cur = std::clamp(m_config.albumAction, 0, 3);
    auto mark = [&](int idx, const std::string& text) {
        return std::string(cur == idx ? "● " : "○ ") + text;
    };
    auto setMode = [this](int mode) {
        m_config.albumAction = std::clamp(mode, 0, 3);
        m_config.save();
        m_audio.playSfx(Sfx::ConfirmPositive);
    };
    m_audio.playSfx(Sfx::ModalShow);
    m_dialog->show(
        i18n.tr("album.settings.title", "Album Button Options"),
        i18n.tr("album.settings.choose", "Choose default Album action.")
            + "\n"
            + i18n.tr("album.settings.notes",
                      "Hold R + Album opens Nintendo Album from any default.\n"
                      "Hold touch on Album at any time for the quick menu."),
        {
            {mark(3, i18n.tr("album.settings.native", "Open Nintendo Album")),
             [setMode]() { setMode(3); }, true},
            {mark(0, i18n.tr("album.settings.applet", "Launch hbmenu in Applet Mode")),
             [setMode]() { setMode(0); }, true},
            {mark(1, i18n.tr("album.settings.fullram", "Launch hbmenu with Full RAM")),
             [setMode]() { setMode(1); }, true},
            {mark(2, i18n.tr("album.settings.menu", "Show menu with options")),
             [setMode]() { setMode(2); }, true},
        },
        cur == 3 ? 0 : cur + 1,
        {}
    );
    focusManager().setFocus(m_dialog.get());
#endif
}

void WiiUMenuApp::showHoldActionMenu() {
#ifdef SWITCHU_MENU
    auto* current = focusManager().current();
    if (current && current == m_sidebar.albumButton()) {
        showAlbumActionMenu();
        return;
    }
    if (isRailButton(current)) {
        showRailHoldContextMenu();
        return;
    }
    showTileHoldContextMenu();
#endif
}

void WiiUMenuApp::confirmDeleteSoftware(std::uint64_t titleId, const std::string& title,
                                        bool closeGameOptionsOnSuccess) {
#ifdef SWITCHU_MENU
    if (!m_dialog || titleId == 0)
        return;
    auto& localI18n = nxui::I18n::instance();
    m_dialogReturnFocus = (m_gameOptions && m_gameOptions->isActive())
        ? static_cast<nxui::Widget*>(m_gameOptions.get())
        : focusManager().current();
    m_dialog->show(
        localI18n.tr("game.uninstall_title", "Delete software"),
        localI18n.tr("game.delete_confirmation", "The software will be deleted. Save data will remain.")
            + std::string("\n") + title,
        {
            {localI18n.tr("button.cancel", "Cancel"), []() {}, true},
            {localI18n.tr("button.delete", "Delete"), [this, titleId, title, closeGameOptionsOnSuccess]() {
                startSoftwareDeletion(titleId, title, closeGameOptionsOnSuccess);
            }, true},
        }, 0, {});
    focusManager().setFocus(m_dialog.get());
#endif
}

void WiiUMenuApp::confirmDeleteFolder(std::uint32_t folderId) {
#ifdef SWITCHU_MENU
    if (!m_dialog || folderId == 0 || !m_folderStore.find(folderId))
        return;
    auto& local = nxui::I18n::instance();
    m_dialogReturnFocus = (m_folderOptions && m_folderOptions->isActive())
        ? static_cast<nxui::Widget*>(m_folderOptions.get())
        : focusManager().current();
    m_dialog->show(local.tr("folder.delete", "Delete folder"),
                   local.tr("folder.delete_desc", "Games inside will return to HOME."),
                   {
                       {local.tr("button.cancel", "Cancel"), {}, true},
                       {local.tr("button.delete", "Delete"), [this, folderId]() {
                           invalidateFolderPeekComposite(folderId);
                           m_folderStore.remove(folderId);
                           ensureAllTitlesHaveMembership();
                           if (!saveFoldersOrReport("delete")) return;
                           const auto pseudo = folderTitleId(folderId);
                           m_gameSizes.erase(pseudo);
                           m_gameArtwork.erase(pseudo);
                           std::replace(m_layoutSlots.begin(), m_layoutSlots.end(),
                                        pseudo, std::uint64_t{0});
                           std::replace(m_portraitLayoutSlots.begin(),
                                        m_portraitLayoutSlots.end(),
                                        pseudo, std::uint64_t{0});
                           if (switchu::siderail::clearTitle(m_sideRail, pseudo))
                               applySideRailState(false);
                           m_layoutDirty = true;
                           saveMenuLayout();
                           if (m_folderOptions) m_folderOptions->hide();
                           m_navigator.resetToHome();
                           applyDisplayModel(buildRootFolderModel(), 0, false);
                           m_audio.playSfx(Sfx::ConfirmPositive);
                       }, true}
                   }, 0, {});
    focusManager().setFocus(m_dialog.get());
#endif
}

void WiiUMenuApp::showRailHoldContextMenu() {
#ifdef SWITCHU_MENU
    if (!m_contextMenu || m_editMode)
        return;
    if (m_navigator.route() != switchu::navigation::Route::Home ||
        (m_contextMenu && m_contextMenu->isActive()) ||
        (m_dialog && m_dialog->isActive()) ||
        (m_quickSettings && m_quickSettings->isActive()) ||
        (m_textEntry && m_textEntry->isActive()) ||
        (m_settings && m_settings->isActive()) ||
        (m_themeShop && m_themeShop->isActive()) ||
        (m_gameOptions && m_gameOptions->isActive()) ||
        (m_folderOptions && m_folderOptions->isActive()) ||
        (m_controllerTest && m_controllerTest->isActive()) ||
        (m_profileCarousel && m_profileCarousel->isActive()) ||
        (m_userSelect && m_userSelect->isActive()))
        return;

    auto* current = focusManager().current();
    if (!isRailButton(current))
        return;
    if (current == m_sidebar.albumButton()) {
        showAlbumActionMenu();
        return;
    }

    int side = -1, slot = -1;
    if (!resolveFocusedRailSlot(side, slot))
        return;
    const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
    const auto& slotData = railSide[static_cast<std::size_t>(slot)];
    auto* btn = static_cast<AppletButton*>(current);
    const nxui::Rect focus = btn->focusRect();
    const nxui::Rect anchor = focus.width > 1.f && focus.height > 1.f
        ? focus : btn->rect();

    auto& i18n = nxui::I18n::instance();
    m_contextMenuReturnFocus = current;
    std::vector<ContextMenu::Item> items;
    std::string caption = btn->label();

    if (slotData.isTitle() && slotData.titleId != 0) {
        const std::uint64_t titleId = slotData.titleId;
        const bool folderPin = isFolderTitleId(titleId);
        const bool gifted = !folderPin && m_giftStore.isGifted(titleId);
        bool gameCard = false;
        if (folderPin) {
            if (const auto* folder = m_folderStore.find(folderIdFromTitleId(titleId)))
                caption = folder->name;
        } else {
            for (const auto& app : m_allApps) {
                if (app.titleId == titleId) {
                    gameCard = app.isGameCard();
                    if (caption.empty())
                        caption = app.title;
                    break;
                }
            }
        }
        items.push_back({
            i18n.tr("hint.move", "Move"),
            [this]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                enterEditModeFromRail();
                m_audio.playSfx(Sfx::Activate);
            },
        });
        if (!folderPin && !gifted && m_config.giftWrapNewInstalls) {
            items.push_back({
                i18n.tr("game.rewrap_gift", "Rewrap gift"),
                [this, titleId]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    rewrapGift(titleId);
                },
            });
        }
        items.push_back({
            i18n.tr("hint.options", "Options"),
            [this, titleId, btn]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                nxui::Texture* icon = btn ? btn->icon() : nullptr;
                auto it = m_sideRailTitleIcons.find(titleId);
                if (it != m_sideRailTitleIcons.end())
                    icon = it->second.get();
                showRailTitleOptions(titleId, icon);
            },
        });
        if (!folderPin && !gifted) {
            items.push_back({
                i18n.tr("game.rename", "Rename"),
                [this, titleId]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    renameTitle(titleId);
                },
            });
        }
        if (!folderPin && !gameCard) {
            const std::string title = caption;
            items.push_back({
                i18n.tr("button.delete", "Delete"),
                [this, titleId, title]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    confirmDeleteSoftware(titleId, title, false);
                },
            });
        }
    } else {
        items.push_back({
            i18n.tr("hint.options", "Options"),
            [this]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                showSideRailOptions();
            },
        });
        if (caption.empty())
            caption = i18n.tr("hint.options", "Options");
    }

    m_contextMenu->show(anchor, caption, std::move(items));
    m_audio.playSfx(Sfx::ModalShow);
    focusManager().setFocus(m_contextMenu.get());
#endif
}

void WiiUMenuApp::showTileHoldContextMenu() {
#ifdef SWITCHU_MENU
    if (!m_contextMenu || m_editMode)
        return;
    if (m_navigator.route() != switchu::navigation::Route::Home ||
        (m_contextMenu && m_contextMenu->isActive()) ||
        (m_dialog && m_dialog->isActive()) ||
        (m_quickSettings && m_quickSettings->isActive()) ||
        (m_textEntry && m_textEntry->isActive()) ||
        (m_settings && m_settings->isActive()) ||
        (m_themeShop && m_themeShop->isActive()) ||
        (m_gameOptions && m_gameOptions->isActive()) ||
        (m_folderOptions && m_folderOptions->isActive()) ||
        (m_controllerTest && m_controllerTest->isActive()) ||
        (m_profileCarousel && m_profileCarousel->isActive()) ||
        (m_userSelect && m_userSelect->isActive()))
        return;

    auto* current = focusManager().current();
    if (!current || current->tag() != "glossy_icon" || !m_grid)
        return;

    auto* icon = static_cast<GlossyIcon*>(current);
    const auto& icons = m_grid->allIcons();
    const auto found = std::find_if(
        icons.begin(), icons.end(),
        [icon](const auto& candidate) { return candidate.get() == icon; });
    const int index = found == icons.end()
        ? -1 : static_cast<int>(std::distance(icons.begin(), found));
    if (index < 0 || index >= m_model.count())
        return;

    const auto& entry = m_model.at(index);
    const nxui::Rect anchor = icon->focusRect();

    // Empty slot: existing Add popup (folder / widget).
    if (entry.titleId == 0 || entry.kind == GridEntryKind::Empty) {
        if (m_openFolderId == 0)
            showAddContextMenu(index, anchor);
        return;
    }

    auto& i18n = nxui::I18n::instance();
    m_contextMenuReturnFocus = current;

    const bool canMove = isEditableIcon(icon);
    std::vector<ContextMenu::Item> items;

    if (canMove) {
        items.push_back({
            i18n.tr("hint.move", "Move"),
            [this]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                enterEditMode();
                m_audio.playSfx(Sfx::Activate);
            },
        });
    }

    if (entry.isFolder()) {
        const std::uint32_t folderId = entry.folderId;
        items.push_back({
            i18n.tr("hint.options", "Options"),
            [this, folderId]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                showFolderContextMenu(folderId);
            },
        });
        items.push_back({
            i18n.tr("folder.rename", "Rename"),
            [this, folderId]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                renameFolder(folderId);
            },
        });
        items.push_back({
            i18n.tr("button.delete", "Delete"),
            [this, folderId]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                confirmDeleteFolder(folderId);
            },
        });
        m_contextMenu->show(anchor, icon->title(), std::move(items));
    } else if (entry.isWidget()) {
        const std::uint32_t widgetId = entry.widgetId;
        const int slot = index;
        items.push_back({
            i18n.tr("hint.options", "Options"),
            [this, widgetId, slot, anchor]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                showWidgetOptionsMenu(widgetId, slot, anchor);
            },
        });
        m_contextMenu->show(anchor, icon->title(), std::move(items));
    } else if (entry.isApplication()) {
        const std::uint64_t titleId = icon->titleId();
        const bool gifted = m_giftStore.isGifted(titleId);
        if (!gifted && m_config.giftWrapNewInstalls) {
            items.push_back({
                i18n.tr("game.rewrap_gift", "Rewrap gift"),
                [this, titleId]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    rewrapGift(titleId);
                },
            });
        }
        items.push_back({
            i18n.tr("hint.options", "Options"),
            [this, icon, gifted]() {
                if (m_contextMenu)
                    m_contextMenu->hide();
                if (gifted)
                    showGiftOptionsDialog(icon);
                else
                    showGameContextMenu(icon);
            },
        });
        if (!gifted) {
            items.push_back({
                i18n.tr("game.rename", "Rename"),
                [this, titleId]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    renameTitle(titleId);
                },
            });
        }
        if (!icon->isGameCard()) {
            const std::string title = icon->title();
            items.push_back({
                i18n.tr("button.delete", "Delete"),
                [this, titleId, title]() {
                    if (m_contextMenu)
                        m_contextMenu->hide();
                    confirmDeleteSoftware(titleId, title, false);
                },
            });
        }
        m_contextMenu->show(anchor, icon->title(), std::move(items));
    } else {
        return;
    }

    m_audio.playSfx(Sfx::ModalShow);
    focusManager().setFocus(m_contextMenu.get());
#endif
}

void WiiUMenuApp::tickHomeChordShortcutGuards(float dt) {
    auto& input = app().input();

    // Shoulder/face: fire only on a clean short release. Holding past
    // kHomeChordTapMaxSec (or with companions) treats the button as a modifier
    // for Sphaira / Ultrahand / HOS — never opens Quick Settings mid-hold.
    auto settleTapOnly = [&](HomeChordShortcut which, nxui::Button self, auto&& fire) {
        float& pendingSec = m_pendingHomeChordSec[static_cast<std::size_t>(which)];
        if (pendingSec < 0.f)
            return;
        if (homeChordHasCompanions(input, self)) {
            pendingSec = -1.f;
            return;
        }
        if (!input.isHeld(self)) {
            const float heldFor = pendingSec;
            pendingSec = -1.f;
            if (heldFor < kHomeChordTapMaxSec)
                fire();
            return;
        }
        pendingSec += dt;
        if (pendingSec >= kHomeChordTapMaxSec)
            pendingSec = -1.f; // became a hold-modifier; ignore later release
    };

    // R3 legend is global (any screen with hint capsules) — settle before the
    // HOME-root cancel so Ultrahand-style R3 chords never flip the legend.
    settleTapOnly(HomeChordShortcut::ActionHints, nxui::Button::RStick, [this]() {
        if (leaveSplashActive() || m_lockViewActive)
            return;
        if (m_controllerTest && m_controllerTest->isActive())
            return;
        if (m_folderOptions && m_folderOptions->isActive()
            && m_folderOptions->isSoftwareTab())
            return;
        if (m_settings && m_settings->isScreenSizeAdjusting())
            return;
        if (m_heroCustomize && m_heroCustomize->isActive()
            && m_heroCustomize->isAdjusting())
            return;
        if (m_paletteCustomize && m_paletteCustomize->isActive()
            && m_paletteCustomize->isAdjusting())
            return;
        if (m_launchAnim && m_launchAnim->isPlaying())
            return;
        if (m_hintCapsules.empty())
            return;
        m_config.actionHintsVisible = !m_config.actionHintsVisible;
        m_config.save();
        m_audio.playSfx(Sfx::Navigate);
    });

    // Leave HOME / overlays: drop HOME chord actions (keep R3 legend pending).
    // Edit-move / page / activate stay valid while rearranging; cancel only
    // when focus leaves the HOME root or a modal takes over.
    const bool homeRoot = m_navigator.route() == switchu::navigation::Route::Home
        && focusRoot() == &rootBox();
    if (!homeRoot
        || (m_quickSettings && m_quickSettings->isActive())
        || (m_settings && m_settings->isActive())
        || (m_themeShop && m_themeShop->isActive())
        || (m_dialog && m_dialog->isActive())
        || (m_contextMenu && m_contextMenu->isActive())
        || (m_textEntry && m_textEntry->isActive())
        || (m_gameOptions && m_gameOptions->isActive())
        || (m_folderOptions && m_folderOptions->isActive())
        || (m_controllerTest && m_controllerTest->isActive())
        || (m_profileCarousel && m_profileCarousel->isActive())
        || (m_userSelect && m_userSelect->isActive())) {
        const auto keep = static_cast<std::size_t>(HomeChordShortcut::ActionHints);
        for (std::size_t i = 0; i < static_cast<std::size_t>(HomeChordShortcut::Count); ++i) {
            if (i == keep)
                continue;
            m_pendingHomeChordSec[i] = -1.f;
        }
        m_rewrapHold = 0.f;
        m_rewrapPressSec = 0.f;
        m_rewrapHoldTitleId = 0;
        m_pageEdgeHoldSec = 0.f;
        m_pageEdgeHoldDir = 0;
        m_pageEdgeHoldFired = false;
        m_pageWalkRepeatSec = 0.f;
        return;
    }

    // D-pad: short grace then fire while held so Application repeat can continue.
    auto settleNav = [&](HomeChordShortcut which, nxui::Button self, auto&& fire) {
        float& pendingSec = m_pendingHomeChordSec[static_cast<std::size_t>(which)];
        if (pendingSec < 0.f)
            return;
        if (homeChordHasOverlayModifiers(input)) {
            pendingSec = -1.f;
            return;
        }
        if (!input.isHeld(self)) {
            pendingSec = -1.f;
            fire();
            return;
        }
        pendingSec += dt;
        if (pendingSec >= kHomeChordGraceSec) {
            pendingSec = -1.f;
            fire();
        }
    };

    settleTapOnly(HomeChordShortcut::QuickSettings, nxui::Button::L, [this]() {
        if (m_editMode || m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox())
            return;
        openQuickSettings();
    });
    settleTapOnly(HomeChordShortcut::Sort, nxui::Button::R, [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox() || m_openFolderId != 0 || m_editMode ||
            m_appLayoutMode == AppLayoutMode::DynamicLine)
            return;
        cycleSortMode();
    });
    settleTapOnly(HomeChordShortcut::EditMove, nxui::Button::Y, [this]() {
        if ((m_contextMenu && m_contextMenu->isActive()) ||
            (m_dialog && m_dialog->isActive()) ||
            (m_themeShop && m_themeShop->isActive()) ||
            (m_settings && m_settings->isActive()) ||
            (m_gameOptions && m_gameOptions->isActive()) ||
            (m_folderOptions && m_folderOptions->isActive()) ||
            (m_controllerTest && m_controllerTest->isActive()) ||
            (m_profileCarousel && m_profileCarousel->isActive()) ||
            (m_userSelect && m_userSelect->isActive()))
            return;
        if (m_editMode)
            return;
        auto* cur = focusManager().current();
        if (isRailButton(cur) || isEditableIcon(cur)) {
            enterEditMode();
            if (!m_editMode)
                return;
            if (isEditableIcon(cur))
                m_audio.playSfx(Sfx::Activate);
            return;
        }
    });
    {
        // R is Atmosphere title override — keep Activate armed while R is held.
        float& pendingSec =
            m_pendingHomeChordSec[static_cast<std::size_t>(HomeChordShortcut::Activate)];
        if (pendingSec >= 0.f) {
            if (homeChordHasCompanions(input, nxui::Button::A, nxui::Button::R)) {
                pendingSec = -1.f;
            } else if (!input.isHeld(nxui::Button::A)) {
                const float heldFor = pendingSec;
                pendingSec = -1.f;
                if (heldFor < kHomeChordTapMaxSec)
                    tryActivateFocusedHomeIcon();
            } else {
                pendingSec += dt;
                if (pendingSec >= kHomeChordTapMaxSec)
                    pendingSec = -1.f;
            }
        }
    }
    settleTapOnly(HomeChordShortcut::PagePrev, nxui::Button::ZL, [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home || focusRoot() != &rootBox())
            return;
        flipPage(-1);
    });
    settleTapOnly(HomeChordShortcut::PageNext, nxui::Button::ZR, [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home || focusRoot() != &rootBox())
            return;
        // Tap flips page; long ZR hold still drives add-page in onUpdateAwake.
        flipPage(+1);
    });
    // Hold ZL/ZR past the tap threshold:
    //  - Jump on: first / last page once (Beruchan #251; last-page ZR = add-page).
    //  - Jump off: keep walking pages while held (original repeat feel).
    // Edit/move: allow even with D-pad/stick still held (companions would
    // otherwise cancel the hold while rearranging).
    {
        const bool zlDown = input.isHeld(nxui::Button::ZL);
        const bool zrDown = input.isHeld(nxui::Button::ZR);
        const bool zlOk = zlDown
            && (m_editMode || !homeChordHasCompanions(input, nxui::Button::ZL));
        const bool zrOk = zrDown
            && (m_editMode || !homeChordHasCompanions(input, nxui::Button::ZR));
        const int dir = (zlOk && !zrDown) ? -1 : ((zrOk && !zlDown) ? 1 : 0);
        if (dir == 0
            || m_navigator.route() != switchu::navigation::Route::Home
            || focusRoot() != &rootBox()) {
            m_pageEdgeHoldSec = 0.f;
            m_pageEdgeHoldDir = 0;
            m_pageEdgeHoldFired = false;
            m_pageWalkRepeatSec = 0.f;
        } else {
            if (dir != m_pageEdgeHoldDir) {
                m_pageEdgeHoldDir = dir;
                m_pageEdgeHoldSec = 0.f;
                m_pageEdgeHoldFired = false;
                m_pageWalkRepeatSec = 0.f;
            }
            m_pageEdgeHoldSec += dt;
            if (m_config.pageEdgeJumpHold) {
                if (!m_pageEdgeHoldFired
                    && m_pageEdgeHoldSec >= kHomeChordTapMaxSec) {
                    m_pageEdgeHoldFired = true;
                    jumpToPageEdge(dir);
                }
            } else if (m_pageEdgeHoldSec >= kHomeChordTapMaxSec) {
                // First step at the tap threshold, then steady page walk.
                constexpr float kPageWalkRepeatSec = 0.20f;
                if (!m_pageEdgeHoldFired) {
                    m_pageEdgeHoldFired = true;
                    m_pageWalkRepeatSec = 0.f;
                    flipPage(dir);
                } else {
                    m_pageWalkRepeatSec += dt;
                    if (m_pageWalkRepeatSec >= kPageWalkRepeatSec) {
                        m_pageWalkRepeatSec = 0.f;
                        flipPage(dir);
                    }
                }
            }
        }
    }
    settleTapOnly(HomeChordShortcut::Properties, nxui::Button::Plus, [this]() {
#ifdef SWITCHU_HOMEBREW
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        if (handleAccessibilityToggleCombo())
            return;
        m_plusExitPending = true;
        m_plusExitPendingTimer = 0.80f;
#endif
        openFocusedSelectionProperties();
    });

    // Hold Minus on an unwrapped title → rewrap (same 1s ring as Add Page).
    // Short Minus tap still switches view via settleTapOnly — do not start
    // the ring until past the tap threshold. Empty-page Minus hold still
    // owns delete-page and never reaches a rewritable title.
    {
        constexpr float kRewrapHoldDur = 1.0f;
        const bool holdingMinus = input.isHeld(nxui::Button::Minus)
            && !homeChordHasCompanions(input, nxui::Button::Minus)
            && !deletePageAvailable();
        const std::uint64_t eligible =
            holdingMinus ? focusedRewappableTitleId() : 0;
        if (eligible != 0) {
            if (m_rewrapHoldTitleId != 0 && m_rewrapHoldTitleId != eligible) {
                m_rewrapHold = 0.f;
                m_rewrapPressSec = 0.f;
            }
            m_rewrapHoldTitleId = eligible;
            m_rewrapPressSec += dt;
            if (m_rewrapPressSec < kHomeChordTapMaxSec) {
                m_rewrapHold = 0.f;
            } else {
                m_rewrapHold = std::min(
                    1.f,
                    (m_rewrapPressSec - kHomeChordTapMaxSec) / kRewrapHoldDur);
                if (m_rewrapHold >= 1.f) {
                    const std::uint64_t titleId = m_rewrapHoldTitleId;
                    m_rewrapHold = 0.f;
                    m_rewrapPressSec = 0.f;
                    m_rewrapHoldTitleId = 0;
                    rewrapGift(titleId);
                }
            }
        } else if (m_rewrapHold > 0.f || m_rewrapHoldTitleId != 0
                   || m_rewrapPressSec > 0.f) {
            m_rewrapHold = std::max(
                0.f, m_rewrapHold - dt / (kRewrapHoldDur * 0.4f));
            m_rewrapPressSec = 0.f;
            if (m_rewrapHold <= 0.002f) {
                m_rewrapHold = 0.f;
                m_rewrapHoldTitleId = 0;
            }
        }
    }

    // Hold Plus → compact popup for titles, folders, and rail buttons
    // (Album keeps its dedicated action menu). Short Plus still opens options.
    {
        static float s_plusHold = 0.f;
        static bool s_plusHoldFired = false;
        const auto& input = app().input();
        const bool holding = input.isHeld(nxui::Button::Plus)
            && !homeChordHasCompanions(input, nxui::Button::Plus)
            && m_navigator.route() == switchu::navigation::Route::Home
            && focusRoot() == &rootBox()
            && !m_editMode;
        if (holding) {
            s_plusHold += dt;
            if (!s_plusHoldFired && s_plusHold >= kHomeChordTapMaxSec) {
                s_plusHoldFired = true;
                m_pendingHomeChordSec[static_cast<std::size_t>(
                    HomeChordShortcut::Properties)] = -1.f;
                showHoldActionMenu();
            }
        } else {
            s_plusHold = 0.f;
            s_plusHoldFired = false;
        }
    }

    settleTapOnly(HomeChordShortcut::ChangeView, nxui::Button::Minus, [this]() {
        if (handleAccessibilityToggleCombo())
            return;
        // Empty-page Minus hold opens delete; that path owns the button.
        if (deletePageAvailable())
            return;
        if (m_navigator.route() != switchu::navigation::Route::Home ||
            m_editMode ||
            (m_contextMenu && m_contextMenu->isActive()) ||
            (m_dialog && m_dialog->isActive()) ||
            (m_quickSettings && m_quickSettings->isActive()) ||
            (m_settings && m_settings->isActive()) ||
            (m_themeShop && m_themeShop->isActive()) ||
            (m_gameOptions && m_gameOptions->isActive()) ||
            (m_folderOptions && m_folderOptions->isActive()) ||
            (m_controllerTest && m_controllerTest->isActive()) ||
            (m_profileCarousel && m_profileCarousel->isActive()) ||
            (m_userSelect && m_userSelect->isActive()))
            return;
        toggleAppLayoutMode();
    });
    settleTapOnly(HomeChordShortcut::Orientation, nxui::Button::LStick, [this]() {
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        if (m_quickSettings && m_quickSettings->isActive())
            return;
        if (m_navigator.route() == switchu::navigation::Route::Home
            && focusRoot() == &rootBox()
            && !m_editMode
            && !(m_dialog && m_dialog->isActive())
            && m_config.homeOrientationButton) {
            const auto cycle = sanitizeHomeOrientationCycle(
                m_config.homeOrientationCycle,
                m_config.homeOrientation,
                true);
            int enabled = 0;
            for (std::uint8_t i = 0; i < kHomeOrientationCount; ++i) {
                if (homeOrientationCycleIncludes(cycle, static_cast<HomeOrientation>(i)))
                    ++enabled;
            }
            if (enabled >= 2) {
                m_audio.playSfx(Sfx::Navigate);
                cycleHomeOrientation();
                return;
            }
        }
        m_accessibility.repeatLastAnnouncement();
    });

    auto fireNav = [this](nxui::FocusDirection dir) {
        if (m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox())
            return;
        if (homeChordHasOverlayModifiers(app().input()))
            return;
        focusManager().navigate(dir, focusRoot());
    };
    settleNav(HomeChordShortcut::NavLeft, nxui::Button::DLeft,
              [&]() { fireNav(nxui::FocusDirection::LEFT); });
    settleNav(HomeChordShortcut::NavRight, nxui::Button::DRight,
              [&]() { fireNav(nxui::FocusDirection::RIGHT); });
    settleNav(HomeChordShortcut::NavUp, nxui::Button::DUp,
              [&]() { fireNav(nxui::FocusDirection::UP); });
    settleNav(HomeChordShortcut::NavDown, nxui::Button::DDown,
              [&]() { fireNav(nxui::FocusDirection::DOWN); });

    // Move-mode grid edge hold → page (short press already navigates onto rail).
    {
        const auto& input = app().input();
        const bool editEdge = m_editMode && m_editEdgeHoldArmed && m_editEdgeHoldDir != 0
            && m_navigator.route() == switchu::navigation::Route::Home
            && focusRoot() == &rootBox();
        const nxui::Button edgeBtn = m_editEdgeHoldDir < 0
            ? nxui::Button::DLeft : nxui::Button::DRight;
        if (!editEdge) {
            m_editEdgeHoldSec = 0.f;
            m_editEdgeHoldDir = 0;
            m_editEdgeHoldPaged = false;
            m_editEdgeHoldArmed = false;
        } else if (!input.isHeld(edgeBtn) && !input.isDown(edgeBtn)) {
            m_editEdgeHoldSec = 0.f;
            m_editEdgeHoldDir = 0;
            m_editEdgeHoldPaged = false;
            m_editEdgeHoldArmed = false;
        } else {
            m_editEdgeHoldSec += dt;
            if (!m_editEdgeHoldPaged && m_editEdgeHoldSec >= kHomeChordTapMaxSec) {
                m_editEdgeHoldPaged = true;
                // Leave the rail target and page instead.
                m_editTargetRailSide = -1;
                m_editTargetRailSlot = -1;
                const int pageDir = m_editEdgeHoldDir;
                const int page = m_grid ? m_grid->currentPage() : 0;
                const int totalPages = m_grid ? std::max(1, m_grid->totalPages()) : 1;
                if (pageDir < 0 && page > 0)
                    flipPage(-1);
                else if (pageDir > 0 && page + 1 < totalPages)
                    flipPage(+1);
            }
        }
    }
}

void WiiUMenuApp::wireGlobalActions() {
    auto& root = rootBox();

    root.addAction(static_cast<uint64_t>(nxui::Button::B), [this]() {
        if ((m_contextMenu && m_contextMenu->isActive()) ||
            (m_dialog && m_dialog->isActive()) ||
            (m_settings && m_settings->isActive()) ||
            (m_themeShop && m_themeShop->isActive()) ||
            (m_gameOptions && m_gameOptions->isActive()) ||
            (m_folderOptions && m_folderOptions->isActive()) ||
            (m_controllerTest && m_controllerTest->isActive()) ||
            (m_profileCarousel && m_profileCarousel->isActive()) ||
            (m_userSelect && m_userSelect->isActive()))
            return;
        if (m_overlayActionConsumed) {
            m_overlayActionConsumed = false;
            return;
        }
        // Overlay B can hide/restore HOME focus in the same dispatch. Root B
        // must not then close a folder or cancel a grab.
        if (focusRoot() != &rootBox())
            return;
        // Icon/rail B already ran this press (dispatch snapshots the parent
        // chain, so root still sees B after a folder close rebuild).
        if (m_editConsumedB) {
            m_editConsumedB = false;
            return;
        }
        // Fallback when rail/grid edit actions were cleared by a remount.
        if (m_editMode) {
            if (m_openFolderId != 0) {
                closeFolder(true);
                return;
            }
            exitEditMode();
            m_audio.playSfx(Sfx::ModalHide);
            return;
        }
        if (m_openFolderId != 0 && !(m_dialog && m_dialog->isActive()))
            closeFolder(false, true);
    });

    root.addAction(static_cast<uint64_t>(nxui::Button::L), [this]() {
        if (m_editMode || m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox())
            return;
        // Arm only — Ultrahand-style chords cancel during the grace window.
        armHomeChordShortcut(HomeChordShortcut::QuickSettings);
    });

    root.addAction(static_cast<uint64_t>(nxui::Button::LStick), [this]() {
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        // Quick Settings owns L3 for repeat/modes while open.
        if (m_quickSettings && m_quickSettings->isActive())
            return;
        // HOME orientation uses chord grace so Ultrahand-style L3 combos do not
        // spin the shell. Elsewhere L3 still repeats the last a11y announcement.
        if (m_navigator.route() == switchu::navigation::Route::Home
            && focusRoot() == &rootBox()
            && !m_editMode
            && !(m_dialog && m_dialog->isActive())
            && m_config.homeOrientationButton) {
            armHomeChordShortcut(HomeChordShortcut::Orientation);
            return;
        }
        m_accessibility.repeatLastAnnouncement();
    });

    root.addAction(static_cast<uint64_t>(nxui::Button::R), [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox() || m_openFolderId != 0 || m_editMode ||
            m_appLayoutMode == AppLayoutMode::DynamicLine)
            return;
        armHomeChordShortcut(HomeChordShortcut::Sort);
    });

    // The grid holds the open folder's model, so paging works inside a folder too.
    root.addAction(static_cast<uint64_t>(nxui::Button::ZL), [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home || focusRoot() != &rootBox())
            return;
        armHomeChordShortcut(HomeChordShortcut::PagePrev);
    });
    root.addAction(static_cast<uint64_t>(nxui::Button::ZR), [this]() {
        if (m_navigator.route() != switchu::navigation::Route::Home || focusRoot() != &rootBox())
            return;
        armHomeChordShortcut(HomeChordShortcut::PageNext);
    });
    root.addAction(static_cast<uint64_t>(nxui::Button::Y), [this]() {
        if ((m_contextMenu && m_contextMenu->isActive()) ||
            (m_dialog && m_dialog->isActive()) ||
            (m_themeShop && m_themeShop->isActive()) ||
            (m_settings && m_settings->isActive()) ||
            (m_gameOptions && m_gameOptions->isActive()) ||
            (m_folderOptions && m_folderOptions->isActive()) ||
            (m_controllerTest && m_controllerTest->isActive()) ||
            (m_profileCarousel && m_profileCarousel->isActive()) ||
            (m_userSelect && m_userSelect->isActive())) {
            return;
        }
        if (m_editMode)
            return;
        auto* cur = focusManager().current();
        if (!isEditableIcon(cur) && !isRailButton(cur))
            return;
        armHomeChordShortcut(HomeChordShortcut::EditMove);
    });
    // Consume A on HOME so Ultrahand chords can cancel launch. R+A is
    // Atmosphere title override and still launches. Chrome widgets activate
    // immediately. Edit-mode icons keep their own A action.
    root.addAction(static_cast<uint64_t>(nxui::Button::A), [this]() {
        if (m_overlayActionConsumed) {
            m_overlayActionConsumed = false;
            return;
        }
        if (m_editPlacementConsumedA) {
            m_editPlacementConsumedA = false;
            return;
        }
        // Fallback place when the focused rail/grid widget lost its edit A bind.
        if (m_editMode) {
            activateEditModeTarget();
            m_editPlacementConsumedA = true;
            cancelHomeChordShortcuts();
            return;
        }
        if (m_navigator.route() != switchu::navigation::Route::Home ||
            focusRoot() != &rootBox())
            return;
        auto* cur = focusManager().current();
        if (cur && cur->tag() == "glossy_icon") {
            armHomeChordShortcut(HomeChordShortcut::Activate);
            return;
        }
        if (cur)
            cur->activate();
    });
#ifdef SWITCHU_DEBUG_UI
    root.addAction(static_cast<uint64_t>(nxui::Button::Minus), [this]() {
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        if (handleAccessibilityToggleCombo())
            return;
        // Solo Minus still arms ChangeView from onUpdateAwake; debug overlay
        // stays an immediate chord-safe toggle for developers.
        if (homeChordHasCompanions(app().input(), nxui::Button::Minus))
            return;
        m_showDebugOverlay = !m_showDebugOverlay;
        DebugLog::log("[debug] ImGui overlay toggled: %d", m_showDebugOverlay ? 1 : 0);
    });
#else
    root.addAction(static_cast<uint64_t>(nxui::Button::Minus), [this]() {
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        handleAccessibilityToggleCombo();
    });
#endif
#ifdef SWITCHU_HOMEBREW
    root.addAction(static_cast<uint64_t>(nxui::Button::Plus), [this]() {
        if (m_navigator.route() == switchu::navigation::Route::ControllerTest)
            return;
        if (handleAccessibilityToggleCombo())
            return;
        armHomeChordShortcut(HomeChordShortcut::Properties);
    });
#endif

#ifdef SWITCHU_MENU
    root.addAction(static_cast<uint64_t>(nxui::Button::X), [this]() {
        if (m_editMode) return;
        if (m_launcher.suspendedTitleId() == 0) return;
        auto* cur = focusManager().current();
        if (!cur) return;

        std::uint64_t titleId = 0;
        std::string titleName;
        if (cur->tag() == "glossy_icon") {
            auto* icon = static_cast<GlossyIcon*>(cur);
            titleId = icon->titleId();
            titleName = icon->title();
        } else if (isRailButton(cur)) {
            int side = -1, slot = -1;
            if (!resolveFocusedRailSlot(side, slot))
                return;
            const auto& railSide = side == 0 ? m_sideRail.left : m_sideRail.right;
            const auto& slotData = railSide[static_cast<std::size_t>(slot)];
            if (!slotData.isTitle() || slotData.titleId == 0)
                return;
            titleId = slotData.titleId;
            titleName = catalogTitleFor(titleId);
            if (titleName.empty()) {
                for (const auto& app : m_allApps) {
                    if (app.titleId == titleId) {
                        titleName = app.title;
                        break;
                    }
                }
            }
            if (titleName.empty()) {
                char buf[24];
                std::snprintf(buf, sizeof(buf), "%016llX",
                              static_cast<unsigned long long>(titleId));
                titleName = buf;
            }
        } else {
            return;
        }
        if (!m_launcher.isAppSuspended(titleId))
            return;

        m_audio.playSfx(Sfx::ModalShow);
        m_dialogReturnFocus = cur;
        auto& i18n = nxui::I18n::instance();
        m_dialog->show(
            i18n.tr("game.close_title", "Close game"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + titleName
                + i18n.tr("game.close_suffix", "?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                // closeOnPress=false: keep the confirm fully opaque until the
                // menu-exit handoff kills us — a fade mid-close freezes half-dissolved.
                // Swap to busy "Closing Software…" and defer terminate a few paints
                // so the frozen frame shows the busy text, not Close/Cancel.
                {i18n.tr("button.close", "Close"),  [this]() {
                    beginCloseSoftwareBusy();
                }, false}
            },
            1,
            {}
        );
        focusManager().setFocus(m_dialog.get());
    });
#endif
}

#ifdef SWITCHU_MENU
void WiiUMenuApp::showGameContextMenu(GlossyIcon* icon) {
    if (!icon || !m_gameOptions || icon->titleId() == 0)
        return;

    const uint64_t titleId = icon->titleId();
    const uint64_t artTitleId = cartridgeArtworkTitleId(titleId);
    const uint64_t launchTitleId = cartridgeLaunchTitleId(titleId);
    const std::string title = icon->title();
    auto& i18n = nxui::I18n::instance();
    switchu::control_cache::Meta meta{};
    const bool hasMeta = switchu::control_cache::readMeta(launchTitleId, meta);
    const std::string version = hasMeta && meta.display_version[0] != '\0'
        ? std::string(meta.display_version)
        : i18n.tr("game.version_unknown", "Unknown");

    GameOptionsScreen::GameInfo game;
    game.titleId = titleId;
    game.name = title;
    game.version = version;
    game.publisher = hasMeta && meta.publisher[0] != '\0'
        ? std::string(meta.publisher)
        : i18n.tr("game.publisher_unknown", "Unknown publisher");
    game.icon = icon->texture();
    game.gameCard = icon->isGameCard();
    game.suspended = m_launcher.isAppSuspended(launchTitleId);
    game.canMove = m_openFolderId == 0;
    // Tile Size only applies on the HOME grid — folders force 1×1 slots, and
    // single-row (Dynamic Line) always uses a fixed 1×1 strip cell.
    game.canResize = m_openFolderId == 0
        && m_appLayoutMode != AppLayoutMode::DynamicLine;
    game.giftWrapNewInstalls = m_config.giftWrapNewInstalls;
    game.canRewrapTitle = !m_giftStore.isGifted(titleId);
    game.giftThumb = m_giftTex.valid() ? &m_giftTex : nullptr;
    game.hasCustomGiftImage = hasCustomGiftImage();
    const auto currentSize = gameGridSize(titleId, AppLayoutMode::Grid);
    game.sizeIndex = steamgriddb::slots::sizeIndexForSpan(currentSize.columns,
                                                          currentSize.rows);
    game.art = buildArtworkState(artTitleId, game.sizeIndex);
    game.emptyCartridgeSlot = isCartridgeSlotTitleId(titleId) && !insertedGameCard();
    game.emptyCartridgeArt = m_config.cartridgeEmptyArt;
    // Single-row faces are often posters — the Game Options header is a fixed
    // 1×1 chip, so prefer square / system icon so it is not squashed.
    if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
        if (game.art.squareThumb)
            game.icon = game.art.squareThumb;
        else if (game.art.systemIconThumb)
            game.icon = game.art.systemIconThumb;
    }
    if (switchu::siderail::holdsTitle(m_sideRail, titleId)) {
        game.sideRailChrome = true;
        game.railPackTint = switchu::siderail::titlePackTintEnabled(m_sideRail, titleId);
        if (nxui::Texture* tinted = sideRailTintedTitleFace(titleId))
            game.icon = tinted;
        fillSideRailSystemVisibility(game);
    }

    auto buildFolderEntries = [this, titleId]() {
        std::vector<GameOptionsScreen::FolderEntry> entries;
        entries.reserve(m_folderStore.all().size());
        for (const auto& folder : m_folderStore.all()) {
            GameOptionsScreen::FolderEntry e;
            e.id = folder.id;
            e.name = folder.name;
            e.titleCount = folder.titleCount();
            e.member = m_folderStore.containsTitle(folder.id, titleId);
            e.full = m_folderStore.isFolderFull(folder.id);
            entries.push_back(std::move(e));
        }
        return entries;
    };
    game.onLandscapeHome = isTitleOnLandscapeHome(titleId);
    game.onPortraitHome = m_folderStore.isOnHome(
        titleId, switchu::folders::FolderStore::HomeSurface::Portrait);
    game.separatePortraitLayout = m_config.separatePortraitLayout;
    game.folderSort = std::clamp(m_config.folderListSort, 0, 5);
    game.folders = buildFolderEntries();

    m_gameOptionsMembershipChanged = false;
    m_dialogReturnFocus = icon;
    m_gameOptions->setTileSizePreviewState(m_config.tileSizePreview);
    m_gameOptions->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
    m_gameOptions->setGame(game);

    bindGameOptionsFolderControls(titleId, false);
    m_gameOptions->onRename([this, titleId]() {
        renameTitle(titleId);
    });
    m_gameOptions->onMove([this]() {
        if (m_gameOptions) m_gameOptions->hide();
        if (focusTitle(m_gameOptionsTitleId)) {
            if (auto* focused = m_grid->focusManager().current())
                focusManager().setFocus(focused);
        }
        enterEditMode();
        m_audio.playSfx(Sfx::Activate);
    });
    m_gameOptions->onOpenPackTint([this]() { openAppliedIconPackTint(); });
    m_gameOptions->onRailPackTintChange([this, titleId](bool on) {
        switchu::siderail::setTitlePackTint(m_sideRail, titleId, on);
        m_sideRailTitleIcons.erase(titleId);
        m_sideRailTitleContrastMasks.erase(titleId);
        m_sideRailTitleIconKeys.erase(titleId);
        syncSideRailTitleIcons();
        saveMenuLayout();
        if (m_gameOptions && m_gameOptions->isActive()) {
            if (nxui::Texture* tinted = sideRailTintedTitleFace(titleId)) {
                m_gameOptions->setHeaderIcon(tinted);
            } else {
                auto art = buildArtworkState(titleId, 0);
                if (art.squareThumb)
                    m_gameOptions->setHeaderIcon(art.squareThumb);
                else if (art.systemIconThumb)
                    m_gameOptions->setHeaderIcon(art.systemIconThumb);
                else if (m_grid) {
                    for (auto& ic : m_grid->allIcons()) {
                        if (ic && ic->titleId() == titleId && ic->texture()) {
                            m_gameOptions->setHeaderIcon(ic->texture());
                            break;
                        }
                    }
                }
            }
        }
    });
    bindSideRailSystemVisibility();
    m_gameOptions->onGiftWrapNewInstallsChange([this](bool enabled) {
        setGiftWrapNewInstalls(enabled);
    });
    m_gameOptions->onRewrapGift([this, titleId]() {
        if (m_gameOptions)
            m_gameOptions->hide();
        m_navigator.resetToHome();
        rewrapGift(titleId);
    });
    m_gameOptions->onSelectGiftWrap([this]() { openGiftWrapPicker(); });
    m_gameOptions->onAdjustGiftWrap([this]() { openGiftWrapCustomize(); });
    m_gameOptions->onClearGiftWrap([this]() { clearGiftWrapImage(); });
    m_gameOptions->onResize([this, titleId, artTitleId](int sizeIndex) {
        const auto span = steamgriddb::slots::spanForSizeIndex(sizeIndex);
        const switchu::widgets::WidgetSize requested{span.cols, span.rows};
        m_gameSizes[titleId] = requested;
        if (switchu::widgets::isLandscapeWideGameTile(requested)
            || switchu::widgets::isTallPosterGameTile(requested)) {
            // Soft reload: keep the previous GPU face on the tile until the
            // new crop uploads — erase-first flashed streamer Poster/icon.
            ensureGameArtwork(artTitleId, /*forceReload=*/true);
        } else {
            m_gameArtwork.erase(artTitleId);
        }
        normalizeWidgetPlacements();
        m_layoutDirty = true;
        saveMenuLayout();
        // Keep Tile Size open so users can try several sizes before backing out.
        if (m_openFolderId == 0)
            applyDisplayModel(buildRootFolderModel(), titleId, false);
        // Always re-decode after resize: 2x3 ↔ icon sizes must not keep the
        // previous art kind (poster stuck on 1x1/2x2, or icon stuck on 2x3).
        if (m_grid) {
            streamerReloadTitle(artTitleId, m_grid->currentPage(),
                                       m_grid->iconsPerPage(),
                                       app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
        if (m_gameOptions && m_gameOptions->isActive()) {
            // Artwork "Custom" row tracks the live tile size.
            m_gameOptions->refreshArtwork(
                buildArtworkState(artTitleId, sizeIndex));
            focusManager().setFocus(m_gameOptions.get());
        }
        // Retarget HOME blue ring to the new span (Preview / stay-open resize).
        updateCursor();
    });
    m_gameOptions->onCloseSoftware([this]() {
        if (m_launcher.isTerminatePending())
            return;
        if (m_gameOptions && m_gameOptions->isActive())
            m_gameOptions->hide();
        beginCloseSoftwareBusy();
    });
    m_gameOptions->onDeleteSoftware([this, titleId, title]() {
        confirmDeleteSoftware(titleId, title, true);
    });
    m_gameOptions->onSelectArtwork([this](const ArtTarget& target) {
        openSteamGridDbPicker(target);
    });
    m_gameOptions->onAdjustArtwork([this, artTitleId](const ArtTarget& target) {
        if (target.kind == SteamGridDbManager::ArtworkKind::Logo)
            return;
        openArtworkCustomize(artTitleId, target);
    });
    m_gameOptions->onClearArtwork([this, artTitleId](const ArtTarget& target) {
        requestClearSteamGridDbArtwork(artTitleId, target);
    });
    m_gameOptions->onEmptyCartridgeArtChange([this, titleId, artTitleId](bool enabled) {
        handleEmptyCartridgeArtChange(titleId, artTitleId, enabled);
    });
    m_audio.playSfx(Sfx::ModalShow);
    m_gameOptionsTitleId = titleId;
    m_navigator.navigate(switchu::navigation::Route::GameOptions);
    m_gameOptions->setPreferredTabIndex(
        m_config.rememberMenuPosition ? m_config.rememberedGameOptionsTab : -1);
    m_gameOptions->show();
    focusManager().setFocus(m_gameOptions.get());
}

void WiiUMenuApp::showFolderContextMenu(std::uint32_t folderId) {
    const auto* folder = m_folderStore.find(folderId);
    if (!folder || !m_folderOptions || !m_dialog) return;

    const std::string name = folder->name;
    const std::uint64_t folderPseudo = folderTitleId(folderId);
    FolderOptionsScreen::FolderInfo info;
    fillFolderOptionsInfo(info, *folder, folderPseudo);
    info.sideRailPin = switchu::siderail::holdsTitle(m_sideRail, folderPseudo);
    m_folderOptions->setTileSizePreviewState(m_config.tileSizePreview);
    m_folderOptions->setGridLayoutState(m_config.gridColumns, m_config.gridRows);
    refreshFolderOptionsHeaderIcon();
    info.cover = m_folderOptionsHeaderIcon.get();
    m_folderOptions->setFolder(info);
    m_folderOptions->setCoverTexture(m_folderOptionsHeaderIcon.get());
    m_folderOptions->onOpen([this, folderId]() {
        if (m_folderOptions) m_folderOptions->hide();
        m_navigator.resetToHome();
        requestOpenFolder(folderId);
    });
    m_folderOptions->onMove([this, folderId]() {
        if (m_folderOptions) m_folderOptions->hide();
        m_navigator.resetToHome();
        const std::uint64_t pseudo = folderTitleId(folderId);
        if (AppletButton* btn = m_sidebar.findButtonForTitle(pseudo))
            focusManager().setFocus(btn);
        enterEditModeFromRail();
        m_audio.playSfx(Sfx::Activate);
    });
    m_folderOptions->onRename([this, folderId]() {
        renameFolder(folderId);
    });
    m_folderOptions->onColorChange([this, folderId](int colorIndex) {
        if (!m_folderStore.setColorIndex(folderId, colorIndex) ||
            !saveFoldersOrReport("folder_color"))
            return;
        const std::uint64_t id = folderTitleId(folderId);
        const int index = findTitleIndex(id);
        if (index >= 0 && index < m_model.count()) {
            m_model.at(index).folderColorIndex = colorIndex;
            const auto& icons = m_grid->allIcons();
            if (index < static_cast<int>(icons.size()) && icons[static_cast<std::size_t>(index)])
                icons[static_cast<std::size_t>(index)]->setFolderColorIndex(colorIndex);
        }
        if (m_openFolderId == folderId && m_pageIndicator)
            m_pageIndicator->setActiveColor(switchu::folders::colorForIndex(colorIndex));
        refreshFolderPeekComposite(folderId);
        if (switchu::siderail::holdsTitle(m_sideRail, id)) {
            m_sideRailTitleIcons.erase(id);
            m_sideRailTitleContrastMasks.erase(id);
            m_sideRailTitleIconKeys.erase(id);
            syncSideRailTitleIcons();
        }
    });
    m_folderOptions->onGridLayoutChange([this, folderId](int columns, int rows) {
        return applyFolderGridLayout(folderId, columns, rows);
    });
    m_folderOptions->onTileSizeChange([this, folderId](int sizeIndex) {
        const std::uint64_t pseudo = folderTitleId(folderId);
        const auto span = steamgriddb::slots::spanForSizeIndex(sizeIndex);
        const switchu::widgets::WidgetSize requested{span.cols, span.rows};
        m_gameSizes[pseudo] = requested;
        if (switchu::widgets::isLandscapeWideGameTile(requested)
            || switchu::widgets::isTallPosterGameTile(requested)) {
            ensureGameArtwork(pseudo, /*forceReload=*/true);
        } else {
            m_gameArtwork.erase(pseudo);
        }
        normalizeWidgetPlacements();
        m_layoutDirty = true;
        saveMenuLayout();
        // Keep Tile Size open so Preview can compare sizes on HOME.
        if (m_openFolderId == 0)
            applyDisplayModel(buildRootFolderModel(), pseudo, false);
        if (m_grid) {
            streamerReloadTitle(pseudo, m_grid->currentPage(),
                                       m_grid->iconsPerPage(),
                                       app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
        applyFolderCoversToIcons();
        showFocusedSteamGridDbArtwork(true);
        if (m_folderOptions && m_folderOptions->isActive()) {
            m_folderOptions->refreshArtwork(buildArtworkState(pseudo, sizeIndex),
                                            sizeIndex);
            focusManager().setFocus(m_folderOptions.get());
        }
        updateCursor();
    });
    auto applyFolderStyleVisual = [this](int styleIndex) {
        const int clamped = switchu::folders::normalizeFolderStyle(styleIndex);
        if (m_config.folderStyle == clamped)
            return;
        m_config.folderStyle = clamped;
        if (!m_grid)
            return;
        const auto& icons = m_grid->allIcons();
        for (int i = 0; i < m_model.count() && i < static_cast<int>(icons.size()); ++i) {
            if (!m_model.at(i).isFolder() || !icons[static_cast<std::size_t>(i)])
                continue;
            icons[static_cast<std::size_t>(i)]->setFolderStyleIndex(clamped);
        }
        applyFolderCoversToIcons();
    };
    m_folderOptions->onStylePreview(applyFolderStyleVisual);
    m_folderOptions->onStyleChange([this, applyFolderStyleVisual](int styleIndex) {
        applyFolderStyleVisual(styleIndex);
        if (m_configSaveFuture.valid())
            m_configSaveFuture.wait();
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
    });
    m_folderOptions->onDefaultViewChange([this](int viewIndex) {
        const int clamped = std::clamp(viewIndex, 0, 2);
        if (m_config.folderDefaultView == clamped)
            return;
        m_config.folderDefaultView = clamped;
        if (m_configSaveFuture.valid())
            m_configSaveFuture.wait();
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
    });
    m_folderOptions->onCoverChange([this](bool showCover) {
        if (m_config.folderShowCover == showCover)
            return;
        m_config.folderShowCover = showCover;
        if (m_configSaveFuture.valid())
            m_configSaveFuture.wait();
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
        applyFolderCoversToIcons();
    });
    auto refreshFolderOptionsAfterArt = [this, folderId]() {
        const std::uint64_t pseudo = folderTitleId(folderId);
        refreshArtworkOptions(pseudo);
        if (m_openFolderId == 0)
            applyDisplayModel(buildRootFolderModel(), pseudo, false);
        else
            applyFolderCoversToIcons();
        const auto tile = gameGridSize(pseudo, AppLayoutMode::Grid);
        if (switchu::widgets::isLandscapeWideGameTile(tile)
            || switchu::widgets::isTallPosterGameTile(tile)) {
            m_gameArtwork.erase(pseudo);
            ensureGameArtwork(pseudo);
        }
        showFocusedSteamGridDbArtwork(true);
    };
    m_folderOptions->onSelectArtwork([this, folderId, name](const ArtTarget& target) {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name, target, name);
    });
    m_folderOptions->onAdjustArtwork([this, folderId, name](const ArtTarget& target) {
        const std::uint64_t pseudo = folderTitleId(folderId);
        if (target.kind == SteamGridDbManager::ArtworkKind::Logo)
            return;
        openArtworkCustomize(pseudo, target);
        (void)name;
    });
    m_folderOptions->onClearArtwork([this, folderId](const ArtTarget& target) {
        requestClearSteamGridDbArtwork(folderTitleId(folderId), target);
    });
    m_folderOptions->onOverrideTitleHeroesChange(
        [this, folderId, refreshFolderOptionsAfterArt](bool enabled) {
            if (!m_folderStore.setOverrideTitleHeroes(folderId, enabled)
                || !saveFoldersOrReport("folder_override_heroes"))
                return;
            refreshFolderOptionsAfterArt();
        });
    m_folderOptions->onDelete([this, folderId, name]() {
        auto& local = nxui::I18n::instance();
        m_dialogReturnFocus = m_folderOptions.get();
        m_dialog->show(local.tr("folder.delete", "Delete folder"),
                       local.tr("folder.delete_desc", "Games inside will return to HOME."),
                       {
                           {local.tr("button.cancel", "Cancel"), {}, true},
                           {local.tr("button.delete", "Delete"), [this, folderId]() {
                               invalidateFolderPeekComposite(folderId);
                               m_folderStore.remove(folderId);
                               ensureAllTitlesHaveMembership();
                               if (!saveFoldersOrReport("delete")) return;
                               const auto pseudo = folderTitleId(folderId);
                               m_gameSizes.erase(pseudo);
                               m_gameArtwork.erase(pseudo);
                               std::replace(m_layoutSlots.begin(), m_layoutSlots.end(),
                                            pseudo, std::uint64_t{0});
                               std::replace(m_portraitLayoutSlots.begin(),
                                            m_portraitLayoutSlots.end(),
                                            pseudo, std::uint64_t{0});
                               if (switchu::siderail::clearTitle(m_sideRail, pseudo))
                                   applySideRailState(false);
                               m_layoutDirty = true;
                               saveMenuLayout();
                               if (m_folderOptions) m_folderOptions->hide();
                               m_navigator.resetToHome();
                               applyDisplayModel(buildRootFolderModel(), 0, false);
                               m_audio.playSfx(Sfx::ConfirmPositive);
                           }, true}
                       }, 0, {});
        focusManager().setFocus(m_dialog.get());
    });

    m_folderOptionsMembershipChanged = false;
    fillFolderSoftwareCatalog(folderId);
    bindFolderOptionsSoftwareControls(folderId);
    m_folderOptions->setSoftwareSortFilter(m_config.folderSoftwareSort,
                                           m_config.folderSoftwareFilter,
                                           m_config.folderSoftwareOrigin);

    m_audio.playSfx(Sfx::ModalShow);
    m_folderOptionsId = folderId;
    m_navigator.navigate(switchu::navigation::Route::FolderOptions);
    m_folderOptions->setPreferredTabIndex(
        m_config.rememberMenuPosition ? m_config.rememberedFolderOptionsTab : -1);
    m_folderOptions->show();
    focusManager().setFocus(m_folderOptions.get());
}

void WiiUMenuApp::fillFolderSoftwareCatalog(std::uint32_t folderId) {
    if (!m_folderOptions)
        return;
    std::vector<FolderOptionsScreen::SoftwareEntry> entries;
    entries.reserve(m_allApps.size());
    for (const auto& app : m_allApps) {
        if (!app.isApplication() || app.titleId == 0)
            continue;
        if (isFolderTitleId(app.titleId) || switchu::widgets::isWidgetTitleId(app.titleId))
            continue;
        FolderOptionsScreen::SoftwareEntry entry;
        entry.titleId = app.titleId;
        entry.name = displayTitleFor(app.titleId, app.title);
        entry.gameCard = app.isGameCard();
        // Official Switch titles use 0100… IDs. Game cards are official too.
        // Installed homebrew / forwarders use other prefixes (often 05…).
        entry.homebrew = !entry.gameCard && ((app.titleId >> 48) != 0x0100u);
        entry.member = m_folderStore.containsTitle(folderId, app.titleId);
        const auto cacheIt = m_folderSoftwarePlayCache.find(app.titleId);
        if (cacheIt != m_folderSoftwarePlayCache.end()) {
            entry.lastPlayedLoaded = cacheIt->second.lastPlayedLoaded;
            entry.playtimeLoaded = cacheIt->second.playtimeLoaded;
            entry.lastPlayedMinutes = cacheIt->second.lastPlayedMinutes;
            entry.playtimeSeconds = cacheIt->second.playtimeSeconds;
        }
        entries.push_back(std::move(entry));
    }
    m_folderOptions->setSoftwareCatalog(std::move(entries));
}

void WiiUMenuApp::bindFolderOptionsSoftwareControls(std::uint32_t folderId) {
    if (!m_folderOptions)
        return;
    m_folderOptions->onSoftwareToggle(
        [this, folderId](std::uint64_t titleId, bool member) {
            if (!setTitleFolderMembership(folderId, titleId, member,
                                          /*restoreHomeIfLast=*/true))
                return false;
            m_folderOptionsMembershipChanged = true;
            const auto* folder = m_folderStore.find(folderId);
            if (folder && m_folderOptions) {
                m_folderOptions->refreshSoftwareMembership(
                    folderId,
                    static_cast<int>(folder->titleCount()),
                    static_cast<int>(switchu::folders::maxFolderSlots(*folder)),
                    m_folderStore.isFolderFull(folderId),
                    [this, folderId](std::uint64_t id) {
                        return m_folderStore.containsTitle(folderId, id);
                    });
            }
            return true;
        });
    m_folderOptions->onSoftwareSortChange([this](int sort) {
        m_config.folderSoftwareSort = std::clamp(sort, 0, 5);
        m_config.save();
    });
    m_folderOptions->onSoftwareFilterChange([this](int filter) {
        m_config.folderSoftwareFilter = std::clamp(filter, 0, 3);
        m_config.save();
    });
    m_folderOptions->onSoftwareOriginChange([this](int origin) {
        m_config.folderSoftwareOrigin = std::clamp(origin, 0, 2);
        m_config.save();
    });
    m_folderOptions->onSoftwareNeedPlayStats(
        [this](bool lastPlayed, bool playtime) {
            queryFolderSoftwarePlayStats(lastPlayed, playtime);
        });
    m_folderOptions->onSoftwareNeedPublisher(
        [](FolderOptionsScreen::SoftwareEntry& entry) {
            if (entry.publisherLoaded)
                return;
            entry.publisherLoaded = true;
#ifdef SWITCHU_MENU
            switchu::control_cache::Meta meta{};
            if (switchu::control_cache::readMeta(entry.titleId, meta)
                && meta.publisher[0] != '\0')
                entry.publisher = meta.publisher;
#endif
        });
}

void WiiUMenuApp::queryFolderSoftwarePlayStats(bool lastPlayed, bool playtime) {
    if (!m_folderOptions)
        return;
#ifdef SWITCHU_MENU
    if (lastPlayed && !m_pdmQueryReady)
        m_pdmQueryReady = R_SUCCEEDED(pdmqryInitialize());
    if (!m_folderSoftwarePlayStatsLogging) {
        m_folderSoftwarePlayStatsLogging = true;
        m_folderSoftwarePlayStatsStartTick = armGetSystemTick();
        m_folderSoftwarePlayStatsTotal = 0;
        DebugLog::log("[folder-software] playstats start last=%d playtime=%d",
                      lastPlayed ? 1 : 0, playtime ? 1 : 0);
    }

    auto& entries = m_folderOptions->softwareEntries();
    constexpr int kBatch = 32;
    u64 ids[kBatch]{};
    int batchCount = 0;
    int remaining = 0;
    bool changed = false;

    for (auto& entry : entries) {
        const bool needLast = lastPlayed && !entry.lastPlayedLoaded;
        const bool needPlay = playtime && !entry.playtimeLoaded;
        if (!needLast && !needPlay)
            continue;
        auto& cache = m_folderSoftwarePlayCache[entry.titleId];
        if (needLast && cache.lastPlayedLoaded) {
            entry.lastPlayedMinutes = cache.lastPlayedMinutes;
            entry.lastPlayedLoaded = true;
            changed = true;
        }
        if (needPlay && cache.playtimeLoaded) {
            entry.playtimeSeconds = cache.playtimeSeconds;
            entry.playtimeLoaded = true;
            changed = true;
        }
        const bool stillNeed = (lastPlayed && !entry.lastPlayedLoaded)
            || (playtime && !entry.playtimeLoaded);
        if (!stillNeed)
            continue;
        if (batchCount < kBatch)
            ids[batchCount++] = entry.titleId;
        else
            ++remaining;
    }

    const u64 batchStart = armGetSystemTick();
    if (batchCount > 0) {
        if (lastPlayed && m_pdmQueryReady) {
            PdmLastPlayTime plays[kBatch]{};
            s32 total = 0;
            if (R_SUCCEEDED(pdmqryQueryLastPlayTime(
                    true, plays, ids, batchCount, &total))) {
                for (s32 i = 0; i < total; ++i) {
                    if (plays[i].flag == 0)
                        continue;
                    auto& cache = m_folderSoftwarePlayCache[plays[i].application_id];
                    cache.lastPlayedMinutes = plays[i].last_played_minutes;
                    cache.lastPlayedLoaded = true;
                }
            }
        }
        if (playtime) {
            PdmApplicationPlayStatistics stats[kBatch]{};
            s32 total = 0;
            if (R_SUCCEEDED(appletQueryApplicationPlayStatistics(
                    stats, ids, batchCount, &total))) {
                for (s32 i = 0; i < total; ++i) {
                    auto& cache = m_folderSoftwarePlayCache[stats[i].application_id];
                    cache.playtimeSeconds = stats[i].playtime / 1000000000ULL;
                    cache.playtimeLoaded = true;
                }
            }
        }
        for (int i = 0; i < batchCount; ++i) {
            auto& cache = m_folderSoftwarePlayCache[ids[i]];
            if (lastPlayed)
                cache.lastPlayedLoaded = true;
            if (playtime)
                cache.playtimeLoaded = true;
            for (auto& entry : entries) {
                if (entry.titleId != ids[i])
                    continue;
                if (lastPlayed) {
                    entry.lastPlayedMinutes = cache.lastPlayedMinutes;
                    entry.lastPlayedLoaded = true;
                }
                if (playtime) {
                    entry.playtimeSeconds = cache.playtimeSeconds;
                    entry.playtimeLoaded = true;
                }
                break;
            }
        }
        m_folderSoftwarePlayStatsTotal += batchCount;
        changed = true;
    }

    if (changed)
        m_folderOptions->refreshSoftwareView();

    const u64 batchMs = armTicksToNs(armGetSystemTick() - batchStart) / 1000000ULL;
    if (batchCount > 0 && batchMs >= 20) {
        DebugLog::log("[folder-software] playstats batch queried=%d remaining=%d %llums",
                      batchCount, remaining, static_cast<unsigned long long>(batchMs));
    }
    if (remaining == 0 && batchCount == 0 && m_folderSoftwarePlayStatsLogging) {
        const u64 totalMs = armTicksToNs(
            armGetSystemTick() - m_folderSoftwarePlayStatsStartTick) / 1000000ULL;
        DebugLog::log("[folder-software] playstats done titles=%d %llums cache=%zu",
                      m_folderSoftwarePlayStatsTotal,
                      static_cast<unsigned long long>(totalMs),
                      m_folderSoftwarePlayCache.size());
        m_folderSoftwarePlayStatsLogging = false;
    } else if (remaining == 0 && batchCount > 0) {
        bool pending = false;
        for (const auto& entry : entries) {
            if ((lastPlayed && !entry.lastPlayedLoaded)
                || (playtime && !entry.playtimeLoaded)) {
                pending = true;
                break;
            }
        }
        if (!pending && m_folderSoftwarePlayStatsLogging) {
            const u64 totalMs = armTicksToNs(
                armGetSystemTick() - m_folderSoftwarePlayStatsStartTick) / 1000000ULL;
            DebugLog::log("[folder-software] playstats done titles=%d %llums cache=%zu",
                          m_folderSoftwarePlayStatsTotal,
                          static_cast<unsigned long long>(totalMs),
                          m_folderSoftwarePlayCache.size());
            m_folderSoftwarePlayStatsLogging = false;
        }
    }
#else
    (void)lastPlayed;
    (void)playtime;
#endif
}
#endif

void WiiUMenuApp::handleTouch() {
    constexpr float kSwipeThreshold = 80.f;
    constexpr float kLongPressThreshold = 0.55f;
    constexpr float kLongPressMoveThreshold = 18.f;
    constexpr float kLineDragSlop = 18.f;

    auto& input = app().input();

    auto hitProfileLock = [this](float x, float y) {
        return m_profileLock && m_profileLock->isVisible() && m_profileLock->hitTest(x, y);
    };

    auto syncLineDragFocus = [this]() {
        if (!m_grid || !m_grid->isDynamicLine())
            return;
        const int nearest = m_grid->nearestFocusableToLineOffset();
        if (nearest < 0)
            return;
        const auto& icons = m_grid->allIcons();
        if (nearest >= static_cast<int>(icons.size()) || !icons[static_cast<std::size_t>(nearest)])
            return;
        auto* icon = icons[static_cast<std::size_t>(nearest)].get();
        if (focusManager().current() == icon)
            return;
        // wireFocusCallback syncs grid focus + icon streamer; mute Navigate
        // so a long swipe does not chirp on every title.
        m_suppressNextNavigateSfx = true;
        focusManager().setFocus(icon);
    };

    auto focusTouchedIcon = [this](int localHit) -> GlossyIcon* {
        if (!m_grid || localHit < 0)
            return nullptr;

        // IconGrid::hitTest already returns a global index in single-row mode
        // (the whole row is one list), but a page-local one in grid mode.
        const int global = m_grid->isDynamicLine()
            ? localHit
            : m_grid->currentPage() * m_grid->iconsPerPage() + localHit;
        if (m_editMode)
            m_editTargetIndex = global;
        if (!m_grid->focusGlobalIndex(global))
            return nullptr;

        auto* cur = m_grid->focusManager().current();
        if (!cur)
            return nullptr;

        focusManager().setFocus(cur);
        if (m_cursor) {
            nxui::Rect cursorRect = cur->focusRect();
            if (m_editMode && m_editGhostIcon) {
                const int folderAnchor = resolveEditFolderDropAnchor(global);
                if (folderAnchor >= 0
                    && m_editHeldTitleId != 0
                    && !isFolderTitleId(m_editHeldTitleId)
                    && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)) {
                    const AppEntry& folder = m_model.at(folderAnchor);
                    cursorRect = m_grid->gridSpanRect(
                        folderAnchor,
                        std::max(1, folder.widgetColumns),
                        std::max(1, folder.widgetRows));
                } else {
                    cursorRect = m_grid->gridSpanRect(
                        global, m_editGhostIcon->gridSpanColumns(),
                        m_editGhostIcon->gridSpanRows());
                }
            }
            m_cursor->moveTo(cursorRect.expanded(4.f), 0.f);
            m_cursor->setVisible(true);
        } else {
            updateCursor();
        }

        if (!isEditableIcon(cur))
            return nullptr;
        return static_cast<GlossyIcon*>(cur);
    };

    if (input.touchDown()) {
        float tx = input.touchX();
        float ty = input.touchY();

        m_touchArrowLeft = m_touchArrowRight = false;
        m_touchDeletePage = false;
        m_touchBattery = false;
        m_touchClock = false;
        m_touchLayoutFlip = false;
        m_touchOrientationBtn = false;
        m_touchHintInfo = false;
        m_touchLongPressOpenedMenu = false;
        // Legend Info chip (bottom-right when expanded; alone when hidden).
        if (m_hintInfoHitRect.width > 1.f && m_hintInfoHitRect.contains(tx, ty)
            && !leaveSplashActive() && !m_lockViewActive
            && !(m_controllerTest && m_controllerTest->isActive())
            && !(m_heroCustomize && m_heroCustomize->isActive()
                && m_heroCustomize->isAdjusting())
            && !(m_launchAnim && m_launchAnim->isPlaying())) {
            m_touchHintInfo = true;
            m_touchHitIndex = -1;
            return;
        }
        if (m_arrowAnimLeft.show > 0.5f && pageArrowRect(true).expanded(12.f).contains(tx, ty)) {
            m_touchArrowLeft = true;
            m_touchHitIndex = -1;
            return;
        }
        if (m_arrowAnimRight.show > 0.5f && pageArrowRect(false).expanded(12.f).contains(tx, ty)) {
            m_touchArrowRight = true;
            m_addPageTouchHold = m_addPageMode;
            m_touchHitIndex = -1;
            return;
        }
        if (m_deletePageShow > 0.5f && deletePageButtonRect().expanded(10.f).contains(tx, ty)) {
            m_touchDeletePage = true;
            m_touchHitIndex = -1;
            return;
        }

        // Whole battery pill opens Quick Settings (chevron = "more").
        if (m_battery && m_battery->isVisible() && m_battery->hitTest(tx, ty)
            && m_topHud && m_topHud->isVisible()) {
            m_touchBattery = true;
            m_touchHitIndex = -1;
            return;
        }

        if (m_clock && m_clock->isVisible() && m_clock->hitTest(tx, ty)
            && m_topHud && m_topHud->isVisible()) {
            m_touchClock = true;
            m_touchHitIndex = -1;
            return;
        }

        // Change View sits in the top HUD — claim the tap so an open-folder
        // outside dismiss does not steal it.
        if (m_layoutFlip && m_layoutFlip->isVisible()
            && m_layoutFlip->hitTest(tx, ty)) {
            m_touchLayoutFlip = true;
            m_touchHitIndex = -1;
            return;
        }
        if (m_orientationBtn && m_orientationBtn->isVisible()
            && m_orientationBtn->hitTest(tx, ty)) {
            m_touchOrientationBtn = true;
            m_touchHitIndex = -1;
            return;
        }

        m_touchProfileLock = hitProfileLock(tx, ty);
        if (m_touchProfileLock) {
            m_touchHitIndex = -1;
            m_touchOnFocused = false;
            m_touchEditDragActive = false;
            m_editGhostTouchFollow = false;
            m_touchLongPressOpenedMenu = false;
            return;
        }

        int hit = m_grid->hitTest(tx, ty);
        m_touchHitIndex = hit;
        m_touchOnFocused = false;
        m_touchLongPressOpenedMenu = false;
        m_touchEditDragActive = false;
        m_editGhostTouchFollow = false;
        if (hit >= 0) {
            const auto& icons = m_grid->pageIcons();
            if (hit < (int)icons.size())
                m_touchOnFocused = (icons[hit] == focusManager().current());
        }
        // Move mode: touching the held tile picks it up for drag. Tap elsewhere
        // (on touchUp) cancels — there is no longer a hold-to-enter-drag path.
        if (m_editMode && m_grid && hit >= 0 && m_editHeldTitleId != 0) {
            const int global = m_grid->isDynamicLine()
                ? hit
                : m_grid->currentPage() * m_grid->iconsPerPage() + hit;
            const bool onHeld =
                global == m_editSourceIndex ||
                (global >= 0 && global < m_model.count() &&
                 m_model.at(global).titleId == m_editHeldTitleId);
            if (onHeld) {
                m_touchEditDragActive = true;
                m_editGhostTouchFollow = true;
                m_editGhostTouchPos = {tx, ty};
                if (m_editGhostIcon) {
                    m_editGhostTargetRect = m_grid->gridSpanRect(
                        m_editSourceIndex >= 0 ? m_editSourceIndex : global,
                        m_editGhostIcon->gridSpanColumns(),
                        m_editGhostIcon->gridSpanRows());
                }
            }
        }
    }

    if (input.isTouching() && m_addPageTouchHold &&
        !pageArrowRect(false).expanded(20.f).contains(input.touchX(), input.touchY())) {
        m_addPageTouchHold = false;
    }

    // Single-row: horizontal drag scrolls the carousel title-by-title. Grid
    // swipes still page-flip on release (below). ZL/ZR keep half-page jumps.
    // Use grid layoutMode (not only m_appLayoutMode) so folder/prefetch
    // presentation stays in sync with what is on screen.
    if (input.isTouching()
        && !m_editMode
        && m_grid
        && m_grid->isDynamicLine()
        && !m_grid->isLayoutMorphing()
        && m_layoutTransition.kind == LayoutTransitionKind::Idle
        && !m_touchArrowLeft && !m_touchArrowRight
        && !m_touchBattery && !m_touchClock && !m_touchLayoutFlip && !m_touchOrientationBtn
        && !m_touchProfileLock
        && !m_touchDeletePage) {
        const float dx = input.touchDeltaX();
        const float dy = input.touchDeltaY();
        const bool inLineBand = m_grid->contentRect().contains(input.touchX(),
                                                               input.touchY())
            || m_touchHitIndex >= 0
            || m_grid->rect().contains(input.touchX(), input.touchY());
        if (!m_grid->isLineDragActive()
            && inLineBand
            && std::abs(dx) > kLineDragSlop
            && std::abs(dx) > std::abs(dy) * 1.2f) {
            m_grid->beginLineDrag();
            DebugLog::log("[touch] line-drag begin dx=%.1f hit=%d",
                          dx, m_touchHitIndex);
        }
        if (m_grid->isLineDragActive()) {
            m_grid->dragLineToTouchDelta(dx);
            syncLineDragFocus();
        }
    }

    // Touch hold on a rail button → compact popup (Album keeps its action menu).
    if (input.isTouching() && m_touchHitIndex < 0 && !m_editMode
        && !m_touchLongPressOpenedMenu
        && std::abs(input.touchDeltaX()) <= kLongPressMoveThreshold
        && std::abs(input.touchDeltaY()) <= kLongPressMoveThreshold
        && input.touchDuration() >= kLongPressThreshold) {
        AppletButton* hit = nullptr;
        auto consider = [&](const std::vector<std::shared_ptr<AppletButton>>& buttons) {
            for (const auto& btn : buttons) {
                if (btn && btn->isVisible()
                    && btn->hitTest(input.touchX(), input.touchY())) {
                    hit = btn.get();
                    return;
                }
            }
        };
        consider(m_sidebar.leftButtons());
        if (!hit)
            consider(m_sidebar.rightButtons());
        if (hit) {
            focusManager().setFocus(hit);
            showHoldActionMenu();
            m_touchLongPressOpenedMenu = true;
        }
    }

    if (input.isTouching() && m_touchHitIndex >= 0) {
        float dx = input.touchDeltaX();
        float dy = input.touchDeltaY();

        // Hold on a tile → Plus-style options (Move / Close / Settings / …).
        // Raw hold-to-drag was touch-hostile; Move stays in the options menu.
        if (!m_editMode
            && !m_touchLongPressOpenedMenu
            && !(m_grid && m_grid->isLineDragActive())
            && std::abs(dx) <= kLongPressMoveThreshold
            && std::abs(dy) <= kLongPressMoveThreshold
            && input.touchDuration() >= kLongPressThreshold)
        {
            // focusTouchedIcon focuses empty slots too (returns null only when
            // the hit is not editable for drag); the hold menu still needs focus.
            (void)focusTouchedIcon(m_touchHitIndex);
            showTileHoldContextMenu();
            m_touchLongPressOpenedMenu = true;
            m_touchHitIndex = -1;
            m_touchEditDragActive = false;
            m_editGhostTouchFollow = false;
        }

        if (m_editMode && m_touchEditDragActive) {
            // The dragged tile follows the finger; the slot under it is still
            // tracked so the drop target and cursor update as before.
            m_editGhostTouchFollow = true;
            m_editGhostTouchPos = {input.touchX(), input.touchY()};
            // Drag to the outside perimeter while in a folder = B (leave folder,
            // keep Move). Matches tap-outside dismiss, but preserves the grab.
            if (m_openFolderId != 0 && m_grid &&
                !m_grid->contentRect().contains(input.touchX(), input.touchY()) &&
                !(m_layoutFlip && m_layoutFlip->isVisible()
                  && m_layoutFlip->hitTest(input.touchX(), input.touchY())) &&
                !(m_orientationBtn && m_orientationBtn->isVisible()
                  && m_orientationBtn->hitTest(input.touchX(), input.touchY())) &&
                !(m_battery && m_battery->isVisible()
                  && m_battery->hitTest(input.touchX(), input.touchY()))) {
                closeFolder(true);
                // Keep dragging on the root grid after the folder collapses.
                m_touchEditDragActive = true;
                m_editGhostTouchFollow = true;
                m_editGhostTouchPos = {input.touchX(), input.touchY()};
            }
            // While the grid swaps to the folder opened by the hover timer the
            // hits still belong to the root model, so skip slot tracking until
            // the folder model is live.
            int dragHit = m_editDragFolderOpenWait > 0.f
                ? -1 : m_grid->hitTest(input.touchX(), input.touchY());
            if (dragHit >= 0)
                focusTouchedIcon(dragHit);
            else
                updateCursor();
        }
    }

    if (input.touchUp()) {
        if (m_touchLongPressOpenedMenu) {
            m_touchLongPressOpenedMenu = false;
            m_touchHitIndex = -1;
            m_touchEditDragActive = false;
            return;
        }

        if (m_touchDeletePage) {
            m_touchDeletePage = false;
            if (deletePageAvailable() &&
                deletePageButtonRect().expanded(10.f).contains(input.touchX(), input.touchY()))
                showDeletePageDialog();
            return;
        }

        if (m_touchHintInfo) {
            m_touchHintInfo = false;
            float dx = input.touchDeltaX();
            float dy = input.touchDeltaY();
            if (std::abs(dx) < 20.f && std::abs(dy) < 20.f
                && m_hintInfoHitRect.width > 1.f
                && m_hintInfoHitRect.contains(input.touchX(), input.touchY())
                && !m_hintCapsules.empty()
                && !(m_folderOptions && m_folderOptions->isActive()
                     && m_folderOptions->isSoftwareTab())) {
                m_config.actionHintsVisible = !m_config.actionHintsVisible;
                m_config.save();
                m_audio.playSfx(Sfx::Navigate);
            }
            return;
        }

        if (m_touchBattery) {
            m_touchBattery = false;
            float dx = input.touchDeltaX();
            float dy = input.touchDeltaY();
            if (std::abs(dx) < 20.f && std::abs(dy) < 20.f
                && m_battery && m_battery->isVisible()
                && m_battery->hitTest(input.touchX(), input.touchY())) {
                openQuickSettings();
            }
            return;
        }

        if (m_touchClock) {
            m_touchClock = false;
            float dx = input.touchDeltaX();
            float dy = input.touchDeltaY();
            if (std::abs(dx) < 20.f && std::abs(dy) < 20.f
                && m_clock && m_clock->isVisible()
                && m_clock->hitTest(input.touchX(), input.touchY())) {
                m_audio.playSfx(Sfx::ModalShow);
                showHomeLayoutMenu();
            }
            return;
        }

        if (m_touchLayoutFlip) {
            // Claimed so open-folder outside-dismiss does not fire. FocusManager
            // already activates Change View (activateOnFirstTouch) — do not
            // activate again or the view toggles twice and looks stuck.
            m_touchLayoutFlip = false;
            return;
        }
        if (m_touchOrientationBtn) {
            m_touchOrientationBtn = false;
            return;
        }

        if (m_touchArrowLeft || m_touchArrowRight) {
            const bool left = m_touchArrowLeft;
            const bool wasAddHold = m_addPageTouchHold;
            m_touchArrowLeft = m_touchArrowRight = false;
            m_addPageTouchHold = false;
            if (!wasAddHold &&
                pageArrowRect(left).expanded(12.f).contains(input.touchX(), input.touchY()))
                flipPage(left ? -1 : +1);
            return;
        }

        if (m_touchProfileLock) {
            // Claimed so grid swipe / folder dismiss do not steal the tap.
            // FocusManager activates on first touch (activateOnFirstTouch).
            m_touchProfileLock = false;
            return;
        }

        if (m_editMode && m_touchEditDragActive) {
            const bool folderSwapPending = m_editDragFolderOpenWait > 0.f;
            bool changed = activateEditModeTarget();
            // A release with no resolvable target (the hover-opened folder is
            // still swapping in) must not leave move mode armed on a floating
            // ghost: a touch user has no way to grab it again. Put it back.
            if (!changed && folderSwapPending && m_editMode)
                exitEditMode();
            m_audio.playSfx(changed ? Sfx::ConfirmPositive : Sfx::ModalHide);
            m_touchHitIndex = -1;
            m_touchEditDragActive = false;
            m_editGhostTouchFollow = false;
            m_editDragEdgeDir = 0;
            m_editDragEdgeHold = 0.f;
            m_editDragFolderHold = 0.f;
            m_editDragFolderOpenWait = 0.f;
            return;
        }

        // Move mode, no drag: tap outside the held tile cancels (B equivalent).
        if (m_editMode) {
            float edx = input.touchDeltaX();
            float edy = input.touchDeltaY();
            if (std::abs(edx) < 20.f && std::abs(edy) < 20.f) {
                bool onHeld = false;
                if (m_grid && m_editHeldTitleId != 0) {
                    const int hitNow =
                        m_grid->hitTest(input.touchX(), input.touchY());
                    if (hitNow >= 0) {
                        const int global = m_grid->isDynamicLine()
                            ? hitNow
                            : m_grid->currentPage() * m_grid->iconsPerPage()
                                  + hitNow;
                        onHeld =
                            global == m_editSourceIndex ||
                            (global >= 0 && global < m_model.count() &&
                             m_model.at(global).titleId == m_editHeldTitleId);
                    }
                }
                if (!onHeld) {
                    exitEditMode();
                    m_audio.playSfx(Sfx::ModalHide);
                    m_touchHitIndex = -1;
                    m_touchEditDragActive = false;
                    m_editGhostTouchFollow = false;
                    return;
                }
            }
        }

        if (m_grid && m_grid->isLineDragActive()) {
            const int settled = m_grid->endLineDrag();
            DebugLog::log("[touch] line-drag end settled=%d", settled);
            if (settled >= 0) {
                if (auto* focused = m_grid->focusManager().current()) {
                    if (focusManager().current() != focused) {
                        m_suppressNextNavigateSfx = true;
                        focusManager().setFocus(focused);
                    }
                }
                syncSteamGridDbLogoArea();
                showFocusedSteamGridDbArtwork(false);
                updateCursor();
                m_audio.playSfx(Sfx::Navigate);
            }
            m_touchHitIndex = -1;
            m_touchEditDragActive = false;
            return;
        }

        float dx = input.touchDeltaX();
        float dy = input.touchDeltaY();
        // Grid: swipe flips pages. Single-row is handled by line-drag above —
        // do not half-page-jump on release (that was the jumpy feel).
        if (!(m_grid && m_grid->isDynamicLine())
            && std::abs(dx) > kSwipeThreshold
            && std::abs(dx) > std::abs(dy) * 1.5f) {
            DebugLog::log("[touch] grid swipe flip dx=%.1f", dx);
            flipPage(dx < 0 ? 1 : -1);
        } else if (m_openFolderId != 0
                   && m_touchHitIndex < 0
                   && !m_touchLayoutFlip
                   && !m_touchOrientationBtn
                   && std::abs(dx) < 20.f && std::abs(dy) < 20.f
                   && m_grid
                   && m_grid->hitTest(input.touchX(), input.touchY()) < 0
                   && !(m_layoutFlip && m_layoutFlip->isVisible()
                        && m_layoutFlip->hitTest(input.touchX(), input.touchY()))
                   && !(m_orientationBtn && m_orientationBtn->isVisible()
                        && m_orientationBtn->hitTest(input.touchX(), input.touchY()))) {
            // Tap anywhere that isn't an icon / Change View (dimmed margins,
            // empty gaps) to leave - mirrors B, including edit-mode keep-move.
            closeFolder(m_editMode, true);
        }
        m_touchHitIndex = -1;
        m_touchEditDragActive = false;
    }
}

#ifdef SWITCHU_MENU
void WiiUMenuApp::handleSystemAction(SysAction a) {
    switch (a) {
        case SysAction::HomeDismiss: {
            // Physical HOME while already browsing the menu.
            if (m_lockViewActive && m_lockScreen) {
                DebugLog::log("[pump] HomeDismiss -> unlock Lock view");
                m_lockScreen->requestUnlock();
                break;
            }
            DebugLog::log("[pump] HomeDismiss -> close folder/overlays");
            m_launcher.setAppHasForeground(false);
            // Like the stock HOME menu: with nothing left to dismiss, HOME goes
            // back to the suspended game instead of doing nothing.
            // Keep folder-open as a dismiss step first — resume from inside a
            // folder would leave the folder open on return and bake folder UI
            // into the leave splash.
            const std::uint64_t suspendedId = m_launcher.suspendedTitleId();
            if (suspendedId != 0 && m_openFolderId == 0 && !m_editMode &&
                m_navigator.route() == switchu::navigation::Route::Home &&
                focusRoot() == &rootBox() &&
                !(m_launchAnim && m_launchAnim->isPlaying())) {
                const AppEntry* suspended = m_model.findByTitleId(suspendedId);
                DebugLog::log("[pump] HomeDismiss -> resume suspended title 0x%016lX",
                              static_cast<unsigned long>(suspendedId));
                resumeSuspendedApplication(suspendedId, suspended ? suspended->title : std::string());
                break;
            }
            const std::uint32_t folderBefore = m_openFolderId;
            closeActiveOverlays(true);
            if (folderBefore != 0) {
                // Land on the folder tile — never focusTitle(inner game) or the
                // folder reopens and the frosted dim stacks.
                focusTitle(folderTitleId(folderBefore));
            }
            showFocusedSteamGridDbArtwork(true);
            break;
        }
        case SysAction::OperationModeChanged: {
            // Prefer daemon-forwarded mode (payload path). Fallback query is
            // often stale — library applet rarely processes msg=30 itself.
            DebugLog::log("[display] OperationModeChanged -> apply layer fit mode=%d",
                          m_lastOperationMode);
            switchu::menu::applyScreenUnderscan(m_lastOperationMode);
            applyHomeOrientationState(false);
            break;
        }
        case SysAction::HomeButton: {
            DebugLog::log("[pump] HomeButton -> UI update");
            m_launcher.setAppHasForeground(false);

            std::uint64_t returnFocusId = m_launcher.suspendedTitleId();
            if (returnFocusId == 0 && m_grid) {
                if (auto* focused = m_grid->focusManager().current();
                    focused && focused->tag() == "glossy_icon")
                    returnFocusId = static_cast<GlossyIcon*>(focused)->titleId();
            }
            refreshRecentActivityDuration();
            if (!m_widgetStore.save())
                DebugLog::log("[widgets] recent activity duration could not be saved");
            // Keep an already-open folder — closing+refocus was reopening it and
            // stacking FolderBackdrop dims on every HOME-from-title return.
            closeActiveOverlays(false);
            resumeMenuMusicAfterReturn();
            const bool hasActivityWidget = std::any_of(
                m_widgetStore.all().begin(), m_widgetStore.all().end(),
                [](const switchu::widgets::Widget& widget) {
                    return widget.type == switchu::widgets::WidgetType::RecentlyPlayed
                        || widget.type == switchu::widgets::WidgetType::RecentPlaytime;
                });
            if (hasActivityWidget && m_openFolderId == 0) {
                applyDisplayModel(buildRootFolderModel(), returnFocusId, false);
            } else {
                markSuspendedIcon(m_launcher.suspendedTitleId());
                focusTitle(returnFocusId);
            }
            break;
        }
        default:
            break;
    }
}
#endif

void WiiUMenuApp::updateCursor() {
    if (!m_cursor)
        return;
    // Settled Lock must never show the ring — without a hero the Lock plane is
    // chrome-only, so a parked cursor reads as selection above the Lock.
    // Unlocking may park under the curtain only via forced teleport
    // (onUnlocking / finishExitLockView).
    if (m_lockViewActive) {
        const bool unlocking = m_lockScreen && m_lockScreen->isUnlocking();
        if (!unlocking || !m_forceCursorTeleport) {
            m_cursor->setVisible(false);
            return;
        }
    }
    if (m_contextMenu && m_contextMenu->isActive()) {
        m_cursor->setVisible(false);
        return;
    }
    if (m_homeLayoutMenu && m_homeLayoutMenu->isActive()) {
        m_cursor->setVisible(false);
        return;
    }
    if ((m_grid && m_grid->isTransitioning()) ||
        (m_folderZoom && m_folderZoom->isPlaying())) {
        m_cursor->setVisible(false); // it would sit at the landing spot
        return;
    }

    const auto route = m_navigator.route();
    // Tile Size / folder resize keeps Game/Folder Options open while HOME
    // peeks through Preview. Frame the edited title so the blue ring tracks
    // the live span instead of freezing at the size when the menu opened.
    const bool optionsPreviewRoute =
        route == switchu::navigation::Route::GameOptions
        || route == switchu::navigation::Route::FolderOptions;
    if (optionsPreviewRoute) {
        const std::uint64_t titleId =
            route == switchu::navigation::Route::GameOptions
                ? m_gameOptionsTitleId
                : folderTitleId(m_folderOptionsId);
        const int idx = (titleId != 0 && m_grid) ? findTitleIndex(titleId) : -1;
        GlossyIcon* icon = nullptr;
        if (idx >= 0) {
            const auto& icons = m_grid->allIcons();
            if (idx < (int)icons.size())
                icon = icons[static_cast<std::size_t>(idx)].get();
        }
        if (!icon) {
            m_cursor->setVisible(false);
            return;
        }
        nxui::Rect fr = icon->focusRect();
        float corner = m_theme.cursorCornerRadius;
        const int cols = icon->gridSpanColumns();
        const int rows = icon->gridSpanRows();
        const bool outsideFit =
            switchu::widgets::isTallPosterGameTile(cols, rows)
            || switchu::widgets::isLandscapeWideGameTile(cols, rows);
        if (outsideFit) {
            const float fs = std::max(icon->focusScaleValue(),
                                      icon->focusScaleTarget());
            if (fs > 1.001f) {
                const float w = fr.width * fs;
                const float h = fr.height * fs;
                fr.x += (fr.width - w) * 0.5f;
                fr.y += (fr.height - h) * 0.5f;
                fr.width = w;
                fr.height = h;
            }
            corner = icon->cornerRadius();
            m_cursor->moveTo(fr, corner, 0.f);
        } else {
            m_cursor->moveTo(fr.expanded(4.f), 0.f);
        }
        m_cursor->setVisible(true);
        return;
    }

    if (route != switchu::navigation::Route::Home ||
        (m_dialog && m_dialog->isActive()) ||
        (m_progressDialog && m_progressDialog->isActive()) ||
        (m_userSelect && m_userSelect->isActive()))
        return;

    auto* cur = focusManager().current();
    if (cur) {
        const bool morphing = m_grid && m_grid->isLayoutMorphing();
        const bool morphJustEnded = m_wasLayoutMorphing && !morphing;
        m_wasLayoutMorphing = morphing;
        const bool movingLineFocus = m_grid
                                  && (m_grid->isDynamicLine() || morphing)
                                  && cur->tag() == "glossy_icon";
        // Single-row keeps the outline ring: centred scale alone is not a
        // focus cue (chrome above can own focus while a tile stays large).
        // Grid 2x3 / 4x2 (and 2x1) need the same outside-fit: focusScale grows
        // the drawn card past focusRect, so a pre-padded ring reads inset.
        nxui::Rect fr = movingLineFocus
            ? m_grid->focusedDisplayRect()
            : cur->focusRect();
        float corner = m_theme.cursorCornerRadius;
        const bool glossyFocus = cur->tag() == "glossy_icon";
        bool outsideFitCursor = movingLineFocus;
        if (!outsideFitCursor && glossyFocus && !m_editMode) {
            auto* icon = static_cast<GlossyIcon*>(cur);
            const int cols = icon->gridSpanColumns();
            const int rows = icon->gridSpanRows();
            outsideFitCursor =
                switchu::widgets::isTallPosterGameTile(cols, rows)
                || switchu::widgets::isLandscapeWideGameTile(cols, rows);
        }
        if (m_editMode && m_editGhostIcon) {
            if (m_editTargetRailSide >= 0) {
                // Rail target: follow the slot / ghost, never gridSpanRect(-1)
                // (empty → origin) which parked the ring in the top-left corner.
                nxui::Rect slot = m_sidebar.slotScreenRect(
                    m_editTargetRailSide, m_editTargetRailSlot);
                if (slot.width <= 1.f || slot.height <= 1.f)
                    slot = m_editGhostTargetRect;
                if (slot.width <= 1.f || slot.height <= 1.f)
                    slot = m_editGhostIcon->rect();
                fr = slot;
                outsideFitCursor = false;
            } else if (m_grid) {
                const int folderAnchor = resolveEditFolderDropAnchor(m_editTargetIndex);
                if (folderAnchor >= 0
                    && m_editHeldTitleId != 0
                    && !isFolderTitleId(m_editHeldTitleId)
                    && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)) {
                    // Nestable game over a multi-cell folder: frame the whole folder.
                    const AppEntry& folder = m_model.at(folderAnchor);
                    fr = m_grid->gridSpanRect(folderAnchor,
                                              std::max(1, folder.widgetColumns),
                                              std::max(1, folder.widgetRows));
                } else {
                    fr = m_grid->gridSpanRect(m_editTargetIndex,
                                              m_editGhostIcon->gridSpanColumns(),
                                              m_editGhostIcon->gridSpanRows());
                }
                outsideFitCursor = false;
            }
        } else if (outsideFitCursor && glossyFocus) {
            // GlossyIcon also applies focusScale at draw time; without it the
            // blue ring sits inside tall/wide tiles (same as single-row posters).
            // Grid only calls updateCursor on focus-change (not every frame), so
            // use the focus-scale *target* — value is still ~1.0 on the gain
            // frame and would lock an inset ring while the tile eases to 1.075.
            auto* icon = static_cast<GlossyIcon*>(cur);
            const float fs = std::max(icon->focusScaleValue(),
                                      icon->focusScaleTarget());
            if (fs > 1.001f) {
                const float w = fr.width * fs;
                const float h = fr.height * fs;
                fr.x += (fr.width - w) * 0.5f;
                fr.y += (fr.height - h) * 0.5f;
                fr.width = w;
                fr.height = h;
            }
            corner = icon->cornerRadius();
        }
        // The app carousel already owns the motion curve; attaching the ring
        // directly avoids a second easing curve that would visibly lag behind.
        // Snap after morph so a remapped grid cell never eases in from the
        // carousel's far-right ghost position.
        const bool carouselScrolling = movingLineFocus
                                    && (morphing || m_grid->isDynamicLineScrolling());
        const bool snap = m_snapHomeFocus || m_leaveCaptureLockCursor
                       || m_forceCursorTeleport
                       || carouselScrolling || morphJustEnded
                       || touchPointerActive();
        const float dur = snap ? 0.f : 0.2f;
        if (outsideFitCursor) {
            // Card rect only — SelectionCursor expands outward like the green
            // suspended ring (no pre-pad that insets into poster/wide art).
            m_cursor->moveTo(fr, corner, dur);
        } else {
            m_cursor->moveTo(fr.expanded(4.f), dur);
        }
        m_cursor->setVisible(true);
        if (m_snapHomeFocus)
            m_snapHomeFocus = false;
        if (m_grid && m_grid->isDynamicLine())
            syncSteamGridDbLogoArea();
    } else {
        m_wasLayoutMorphing = false;
        m_cursor->setVisible(false);
        m_snapHomeFocus = false;
    }
}
