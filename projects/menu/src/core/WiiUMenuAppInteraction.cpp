#include "WiiUMenuApp.hpp"
#include "widgets/GlossyIcon.hpp"
#include "widgets/FolderPalette.hpp"
#include "DebugLog.hpp"
#include "screen_fit.hpp"
#ifdef SWITCHU_MENU
#include <switchu/control_cache.hpp>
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
                      "A to launch. Plus for options. Hold Plus to rewrap as a gift. Y to move. Minus to change view.")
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
            && SteamGridDbManager::hasPoster(sourceIcon->titleId())) {
            auto decoded = steamgriddb::artwork::decode(
                SteamGridDbManager::posterPath(sourceIcon->titleId()),
                400, 600, true);
            if (!decoded.rgba.empty()
                && owned->loadFromPixels(app().gpu(), app().renderer(),
                                         decoded.rgba.data(),
                                         decoded.width, decoded.height)) {
                m_editGhostTexture = std::move(owned);
                return m_editGhostTexture.get();
            }
        } else if (switchu::widgets::isLandscapeWideGameTile(cols, rows)) {
            if (SteamGridDbManager::hasGridWide(sourceIcon->titleId())) {
                auto decoded = steamgriddb::artwork::decode(
                    SteamGridDbManager::gridWidePath(sourceIcon->titleId()),
                    460, 215, true);
                if (!decoded.rgba.empty()
                    && owned->loadFromPixels(app().gpu(), app().renderer(),
                                             decoded.rgba.data(),
                                             decoded.width, decoded.height)) {
                    m_editGhostTexture = std::move(owned);
                    return m_editGhostTexture.get();
                }
            } else if (SteamGridDbManager::hasArtwork(sourceIcon->titleId())) {
                auto decoded = steamgriddb::artwork::decode(
                    SteamGridDbManager::heroPath(sourceIcon->titleId()),
                    640, 360, true);
                if (!decoded.rgba.empty()
                    && owned->loadFromPixels(app().gpu(), app().renderer(),
                                             decoded.rgba.data(),
                                             decoded.width, decoded.height)) {
                    m_editGhostTexture = std::move(owned);
                    return m_editGhostTexture.get();
                }
            }
        }
    }
    const bool preferPoster = sourceIcon->entryKind() == GridEntryKind::Application
        && preferPosterIconData(sourceIcon->titleId());
    const auto bytes = AppListLoader::loadIconData(sourceIcon->titleId(), preferPoster);
    if (!bytes.empty()) {
        auto owned = std::make_unique<nxui::Texture>();
        if (owned->loadFromMemory(app().gpu(), app().renderer(),
                                  bytes.data(), bytes.size(), 192)) {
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
    if (!m_grid)
        return;
    const auto& icons = m_grid->allIcons();
    for (std::size_t i = 0; i < icons.size(); ++i) {
        if (!icons[i])
            continue;
        const bool on = m_editMode && icons[i].get() != m_editSourceIcon;
        icons[i]->setJiggle(on, static_cast<float>(i) * 1.7f);
    }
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
    if (m_grid && m_editTargetIndex >= 0) {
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
    if (!m_editBoundIcon)
        return;
    m_editBoundIcon->clearActions();
    m_editBoundIcon = nullptr;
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

void WiiUMenuApp::enterEditMode() {
    auto* cur = focusManager().current();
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
    m_editSourceIndex = m_grid ? m_grid->focusedGlobalIndex() : -1;
    m_editTargetIndex = m_editSourceIndex;
    m_editHeldTitleId = icon->titleId();
    m_editOriginFolderId = m_openFolderId;
    m_editOriginFolderIndex = m_openFolderId != 0 ? m_editSourceIndex : -1;
    m_editOriginRootSlot = m_openFolderId == 0 ? m_editSourceIndex : -1;
    m_editHeldTitle = icon->title();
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

    m_editMode = false;
    unbindEditActions();
    m_editSourceIndex = -1;
    m_editTargetIndex = -1;
    m_editOriginRootSlot = -1;
    m_editOriginFolderIndex = -1;
    m_editOriginFolderId = 0;
    m_editHeldTitleId = 0;
    m_editHeldTitle.clear();
    stopEditGhost();
    syncEditJiggle();

    auto* cur = focusManager().current();
    if (isEditableIcon(cur)) {
        auto* icon = static_cast<GlossyIcon*>(cur);
        m_titlePill->setText(icon->title());
        m_titlePill->setVisible(true);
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
        std::size_t destinationOrder = 0;
        if (targetTitleId != 0) {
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
        const int rowsPerPage = std::clamp(m_config.gridRows, 1, 5);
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

        // Always clear tiles under any held-size footprint that covers the
        // ghost anchor first. A 4x2 moved down only advances its top-left by
        // one row; without this, layoutDropAnchorFor happily re-fits the tile
        // into the vacated rows above and never sees the shelf on the row
        // below (placeAt == from → silent no-op).
        clearAnchors(collectBlockingAnchors());

        // Snap held to a legal top-left covering the drop cell (so a 4x2 can
        // land on a 2x1 that is not itself a valid 4-wide origin). Prefer a
        // real move over snapping back to `from` when the ghost has moved.
        int placeAt = layoutDropAnchorFor(slots, target, heldSize);
        if (placeAt == from && target != from) {
            // Temporarily occupy from so the search must pick a shifted seat.
            slots[static_cast<std::size_t>(from)] = m_editHeldTitleId;
            const int shifted = layoutDropAnchorFor(slots, target, heldSize);
            slots[static_cast<std::size_t>(from)] = 0;
            if (shifted >= 0)
                placeAt = shifted;
        }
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

        // Prefer a clean trade: held → placeAt, single displacee → from.
        // Avoids shoving tiles into corners / other pages when a swap works.
        if (displaced.size() == 1 && from >= 0 && from != placeAt) {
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
                const int homeEnd = std::min(homePage + perPage,
                                             static_cast<int>(slots.size()));
                for (int candidate = homePage; candidate < homeEnd; ++candidate) {
                    if (!fitsPark(candidate, size))
                        continue;
                    // Prefer vacated hole, then closeness to previous seat.
                    const int score =
                        (containedInVacated(candidate, size) ? 0 : 10000)
                        + std::abs(candidate - previous);
                    if (score < bestScore) {
                        bestScore = score;
                        best = candidate;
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
        m_iconStreamer.onPageChanged(newPage, m_grid->iconsPerPage(),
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
    if (!m_editMode || !m_grid)
        return false;

    if (m_editHeldTitleId == 0)
        return false;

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
    if (!m_editMode || !m_grid)
        return false;

    const int from = m_editTargetIndex;
    if (from < 0 || from >= m_model.count())
        return false;

    if (m_grid->isDynamicLine()) {
        int target = from;
        if (dir == nxui::FocusDirection::LEFT)
            --target;
        else if (dir == nxui::FocusDirection::RIGHT)
            ++target;
        else
            return false;
        if (target < 0 || target >= m_model.count() ||
            !m_grid->focusGlobalIndex(target))
            return false;
        m_editTargetIndex = target;
        if (auto* focused = m_grid->focusManager().current())
            focusManager().setFocus(focused);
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
            else if (page > 0)
                // A wide tile cannot be anchored in the last column: land on the
                // rightmost column where its whole footprint still fits.
                target = (page - 1) * perPage + row * cols +
                         std::max(0, cols - spanColumns);
            else
                return false;
            break;
        case nxui::FocusDirection::RIGHT:
            if (col + spanColumns < cols)
                target = from + 1;
            else if (page + 1 < totalPages)
                target = (page + 1) * perPage + row * cols;
            else
                return false;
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

    m_editTargetIndex = target;
    const int targetPage = target / perPage;
    if (targetPage != m_grid->currentPage()) {
        m_grid->startPageTransition(targetPage);
        m_iconStreamer.onPageChanged(targetPage, perPage,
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

        if (cur && cur->tag() == "glossy_icon") {
            m_grid->focusManager().setFocus(cur);
            auto* icon = static_cast<GlossyIcon*>(cur);
            if (m_appLayoutMode == AppLayoutMode::DynamicLine) {
                const int focusedIndex = m_grid->focusedGlobalIndex();
                if (focusedIndex >= 0) {
                    m_iconStreamer.onPageChanged(focusedIndex, 1,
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
                if (m_editMode && m_editHeldTitleId != 0
                    && m_editHeldTitleId < kFolderTitleIdPrefix
                    && !switchu::widgets::isWidgetTitleId(m_editHeldTitleId)) {
                    m_steamGridDbBackdrop->showTitle(m_editHeldTitleId);
                } else if (icon->titleId() != 0
                           && icon->titleId() < kFolderTitleIdPrefix) {
                    m_steamGridDbBackdrop->showTitle(icon->titleId());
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
            if (m_editMode)
                exitEditMode();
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
    return -1;
}

bool WiiUMenuApp::focusTitle(uint64_t titleId, bool instantFocus) {
    if (!m_grid)
        return false;

    int idx = findTitleIndex(titleId);
    if (idx < 0 && titleId != 0) {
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
        m_iconStreamer.onPageChanged(page, pageSize, app().gpu(), app().renderer(),
                                     m_grid->allIcons());
    }

    if (auto* cur = m_grid->focusManager().current())
        focusManager().setFocus(cur);
    updateCursor();
    return true;
}

void WiiUMenuApp::markSuspendedIcon(uint64_t titleId) {
    setSuspendedIconVisuals(titleId);
    if (titleId != 0)
        focusTitle(titleId);

    if (auto* cur = m_grid ? m_grid->focusManager().current() : nullptr) {
        auto* icon = static_cast<GlossyIcon*>(cur);
        m_titlePill->setText(icon->title());
    }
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
    if (current && current == m_sidebar.albumButton()) {
        showAlbumSettingsDialog();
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

    // 1. Prefer an installed retail title on the current HOME page so returning
    //    from Full-RAM homebrew keeps the user on the same HOME page.
    if (m_openFolderId == 0 && m_grid) {
        const int perPage = std::max(1, m_grid->iconsPerPage());
        const int start = std::max(0, m_grid->currentPage() * perPage);
        const int end = std::min(m_model.count(), start + perPage);
        for (int i = start; i < end; ++i) {
            const auto& entry = m_model.at(i);
            if (isPreferredRetail(entry))
                return entry.titleId;
        }
        // 2. Otherwise prefer any installed retail title on the active HOME screen.
        for (int i = 0; i < m_model.count(); ++i) {
            const auto& entry = m_model.at(i);
            if (isPreferredRetail(entry))
                return entry.titleId;
        }
    }

    // 3. Fall back to any installed retail title on HOME (when called from a folder),
    //    then any installed retail title, then any retail/gamecard title.
    std::uint64_t homeRetail = 0;
    std::uint64_t anyRetail = 0;
    std::uint64_t gameCardRetail = 0;
    const auto surface = (m_config.separatePortraitLayout && m_homeLayout.isPortrait())
        ? switchu::folders::FolderStore::HomeSurface::Portrait
        : switchu::folders::FolderStore::HomeSurface::Landscape;
    for (const auto& app : m_allApps) {
        if (!app.isApplication() || app.titleId == 0)
            continue;
        const bool isRetail = ((app.titleId >> 48) == 0x0100u);
        if (isRetail && !app.isGameCard()) {
            if (homeRetail == 0 && m_folderStore.isOnHome(app.titleId, surface))
                homeRetail = app.titleId;
            if (anyRetail == 0)
                anyRetail = app.titleId;
        } else if (isRetail && gameCardRetail == 0) {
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
        if (app.isApplication() && app.titleId != 0)
            return app.titleId;
    }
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
    switch (std::clamp(m_config.albumAction, 0, 2)) {
        case 1:
            launchAlbumFullRamMode();
            break;
        case 2:
            showAlbumActionMenu();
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
        m_dialogReturnFocus = m_sidebar.albumButton();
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
                    if (m_grid)
                        m_iconStreamer.startSoftLanding(3.0f, 1, 2.0f, 2);
                    m_launcher.terminateApplication();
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

void WiiUMenuApp::launchAlbumFullRamMode() {
#ifdef SWITCHU_MENU
    const std::uint64_t donor = resolveAlbumFullRamDonorTitleId();
    if (donor == 0) {
        if (m_dialog) {
            auto& i18n = nxui::I18n::instance();
            m_dialogReturnFocus = m_sidebar.albumButton();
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
        m_dialogReturnFocus = m_sidebar.albumButton();
        m_audio.playSfx(Sfx::ModalShow);
        m_dialog->show(
            i18n.tr("album.fullram.close_title", "Launch Homebrew (Full RAM)"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + titleName
                + i18n.tr("album.fullram.close_suffix",
                          " to launch Homebrew with Full RAM?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                {i18n.tr("album.fullram.close_open", "Close & Open"), [this, donor]() {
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
    scheduleLeaveCapture([this, donor]() {
        m_launcher.launchHomebrewFullRam(donor);
    });
#endif
}

void WiiUMenuApp::showAlbumActionMenu() {
#ifdef SWITCHU_MENU
    if (!m_contextMenu || !m_sidebar.albumButton())
        return;
    auto& i18n = nxui::I18n::instance();
    m_contextMenuReturnFocus = m_sidebar.albumButton();
    const nxui::Rect anchor = m_sidebar.albumButton()->focusRect();
    std::vector<ContextMenu::Item> items;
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

void WiiUMenuApp::showAlbumSettingsDialog() {
#ifdef SWITCHU_MENU
    if (!m_dialog)
        return;
    auto& i18n = nxui::I18n::instance();
    m_dialogReturnFocus = m_sidebar.albumButton();
    const int cur = std::clamp(m_config.albumAction, 0, 2);
    auto mark = [&](int idx, const std::string& text) {
        return std::string(cur == idx ? "● " : "○ ") + text;
    };
    auto setMode = [this](int mode) {
        m_config.albumAction = std::clamp(mode, 0, 2);
        m_config.save();
        m_audio.playSfx(Sfx::ConfirmPositive);
    };
    m_audio.playSfx(Sfx::ModalShow);
    m_dialog->show(
        i18n.tr("album.settings.title", "Album Button Options"),
        i18n.tr("album.settings.desc",
                "Choose the default action when pressing Album.\nHold R + Album to open the original Nintendo Album.\nHold touch on Album at any time for the quick menu."),
        {
            {mark(0, i18n.tr("album.settings.applet", "Launch hbmenu in Applet Mode")),
             [setMode]() { setMode(0); }, true},
            {mark(1, i18n.tr("album.settings.fullram", "Launch hbmenu with Full RAM")),
             [setMode]() { setMode(1); }, true},
            {mark(2, i18n.tr("album.settings.menu", "Show menu with options")),
             [setMode]() { setMode(2); }, true},
        },
        cur,
        {}
    );
    focusManager().setFocus(m_dialog.get());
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
        if (m_settings && m_settings->isScreenSizeAdjusting())
            return;
        if (m_heroCustomize && m_heroCustomize->isActive()
            && m_heroCustomize->isAdjusting())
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
        m_rewrapHoldTitleId = 0;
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
        if (!isEditableIcon(cur))
            return;
        enterEditMode();
        m_audio.playSfx(Sfx::Activate);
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

    // Hold Plus (Start) on an unwrapped title: same 1s ring as Add Page → rewrap.
    // Short Plus tap still opens options via settleTapOnly above.
    {
        constexpr float kRewrapHoldDur = 1.0f;
        const bool holdingPlus = input.isHeld(nxui::Button::Plus)
            && !homeChordHasCompanions(input, nxui::Button::Plus);
        const std::uint64_t eligible =
            holdingPlus ? focusedRewappableTitleId() : 0;
        if (eligible != 0) {
            if (m_rewrapHoldTitleId != 0 && m_rewrapHoldTitleId != eligible) {
                m_rewrapHold = 0.f;
            }
            m_rewrapHoldTitleId = eligible;
            m_rewrapHold = std::min(1.f, m_rewrapHold + dt / kRewrapHoldDur);
            if (m_rewrapHold >= 1.f) {
                const std::uint64_t titleId = m_rewrapHoldTitleId;
                m_rewrapHold = 0.f;
                m_rewrapHoldTitleId = 0;
                rewrapGift(titleId);
            }
        } else if (m_rewrapHold > 0.f || m_rewrapHoldTitleId != 0) {
            m_rewrapHold = std::max(
                0.f, m_rewrapHold - dt / (kRewrapHoldDur * 0.4f));
            if (m_rewrapHold <= 0.002f) {
                m_rewrapHold = 0.f;
                m_rewrapHoldTitleId = 0;
            }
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
        if (!isEditableIcon(focusManager().current()))
            return;
        armHomeChordShortcut(HomeChordShortcut::EditMove);
    });
    // Consume A on HOME so Ultrahand chords can cancel launch. R+A is
    // Atmosphere title override and still launches. Chrome widgets activate
    // immediately. Edit-mode icons keep their own A action.
    root.addAction(static_cast<uint64_t>(nxui::Button::A), [this]() {
        if (m_editPlacementConsumedA) {
            m_editPlacementConsumedA = false;
            return;
        }
        if (m_editMode || m_navigator.route() != switchu::navigation::Route::Home ||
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
        if (!cur || cur->tag() != "glossy_icon") return;
        auto* icon = static_cast<GlossyIcon*>(cur);
        if (!m_launcher.isAppSuspended(icon->titleId())) return;

        m_audio.playSfx(Sfx::ModalShow);
        m_dialogReturnFocus = cur;
        auto& i18n = nxui::I18n::instance();
        m_dialog->show(
            i18n.tr("game.close_title", "Close game"),
            i18n.tr("game.close_prefix", "Close") + std::string(" ") + icon->title()
                + i18n.tr("game.close_suffix", "?\nUnsaved progress will be lost."),
            {
                {i18n.tr("button.cancel", "Cancel"), [this]() {}, true},
                // closeOnPress=false: keep the confirm fully opaque until the
                // menu-exit handoff kills us — a fade mid-close freezes half-dissolved.
                {i18n.tr("button.close", "Close"),  [this]() {
                    if (m_grid)
                        m_iconStreamer.startSoftLanding(3.0f, 1, 2.0f, 2);
                    if (m_settings) {
                        m_settings->requestToast(
                            nxui::I18n::instance().tr("game.closing", "Closing…"),
                            4.0f);
                    }
                    m_launcher.terminateApplication();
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
    const std::string title = icon->title();
    auto& i18n = nxui::I18n::instance();
    switchu::control_cache::Meta meta{};
    const bool hasMeta = switchu::control_cache::readMeta(titleId, meta);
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
    game.suspended = m_launcher.isAppSuspended(titleId);
    game.canMove = m_openFolderId == 0;
    game.canResize = m_openFolderId == 0;
    game.giftWrapNewInstalls = m_config.giftWrapNewInstalls;
    game.canRewrapTitle = !m_giftStore.isGifted(titleId);
    const auto currentSize = gameGridSize(titleId, AppLayoutMode::Grid);
    if (currentSize == switchu::widgets::WidgetSize{2, 1})
        game.sizeIndex = 1;
    else if (currentSize == switchu::widgets::WidgetSize{4, 2})
        game.sizeIndex = 2;
    else if (currentSize == switchu::widgets::WidgetSize{2, 2})
        game.sizeIndex = 3;
    else if (currentSize == switchu::widgets::WidgetSize{2, 3})
        game.sizeIndex = 4;
    else
        game.sizeIndex = 0;
    {
        std::error_code ec;
        game.hasHeroArt = std::filesystem::exists(
            SteamGridDbManager::heroPath(titleId), ec);
        ec.clear();
        game.hasLogoArt = std::filesystem::exists(
            SteamGridDbManager::logoPath(titleId), ec);
        game.hasIconArt = SteamGridDbManager::hasIcon(titleId);
        game.hasPosterArt = SteamGridDbManager::hasPoster(titleId);
        game.hasPosterWideArt = SteamGridDbManager::hasGridWide(titleId);
        game.hasSquareCoverArt = SteamGridDbManager::hasGridSquare(titleId);
        game.hasHeroPresentation = SteamGridDbManager::hasHeroPresentation(titleId);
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
    m_gameOptions->setGame(game);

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
    m_gameOptions->onLandscapeHomeChange([this, titleId, pushFolderState](bool on) {
        const auto land = switchu::folders::FolderStore::HomeSurface::Landscape;
        const auto port = switchu::folders::FolderStore::HomeSurface::Portrait;
        if (!on && m_folderStore.isOnHome(titleId, land)
            && m_folderStore.membershipCount(titleId, m_config.separatePortraitLayout) <= 1) {
            pushFolderState();
            return;
        }
        m_folderStore.setOnHome(titleId, land, on);
        if (!m_config.separatePortraitLayout)
            m_folderStore.setOnHome(titleId, port, on);
        saveFoldersOrReport("landscape_home_membership");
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
    m_gameOptions->onSeparatePortraitLayoutChange([this, pushFolderState](bool enabled) {
        setSeparatePortraitLayout(enabled);
        m_gameOptionsMembershipChanged = true;
        pushFolderState();
    });
    m_gameOptions->onFolderSortChange([this](int sort) {
        m_config.folderListSort = std::clamp(sort, 0, 5);
        m_config.save();
    });
    m_gameOptions->onFolderMembershipChange(
        [this, titleId, pushFolderState](std::uint32_t folderId, bool member) {
            const auto land = switchu::folders::FolderStore::HomeSurface::Landscape;
            const auto port = switchu::folders::FolderStore::HomeSurface::Portrait;
            const bool wasMember = m_folderStore.containsTitle(folderId, titleId);
            if (wasMember == member) {
                pushFolderState();
                return;
            }
            if (!member && m_folderStore.membershipCount(
                    titleId, m_config.separatePortraitLayout) <= 1) {
                pushFolderState();
                return;
            }
            // Keep Landscape/Portrait HOME checkboxes independent of folder count.
            const bool wasOnLand = m_folderStore.isOnHome(titleId, land);
            const bool wasOnPort = m_folderStore.isOnHome(titleId, port);
            const bool ok = member
                ? m_folderStore.addTitle(folderId, titleId)
                : m_folderStore.removeTitle(folderId, titleId);
            if (ok) {
                m_folderStore.setOnHome(titleId, land, wasOnLand);
                m_folderStore.setOnHome(titleId, port, wasOnPort);
                if (saveFoldersOrReport("folder_membership")) {
                    refreshFolderPeekComposite(folderId);
                    m_layoutDirty = true;
                    m_gameOptionsMembershipChanged = true;
                }
            }
            pushFolderState();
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
    m_gameOptions->onGiftWrapNewInstallsChange([this](bool enabled) {
        setGiftWrapNewInstalls(enabled);
    });
    m_gameOptions->onRewrapGift([this, titleId]() {
        if (m_gameOptions)
            m_gameOptions->hide();
        m_navigator.resetToHome();
        rewrapGift(titleId);
    });
    m_gameOptions->onResize([this, titleId](int sizeIndex) {
        switchu::widgets::WidgetSize requested{1, 1};
        switch (sizeIndex) {
            case 1: requested = {2, 1}; break;
            case 2: requested = {4, 2}; break;
            case 3: requested = {2, 2}; break;
            case 4: requested = {2, 3}; break;
            default: break;
        }
        m_gameSizes[titleId] = requested;
        if (switchu::widgets::isLandscapeWideGameTile(requested)
            || switchu::widgets::isTallPosterGameTile(requested)) {
            m_gameArtwork.erase(titleId);
            ensureGameArtwork(titleId);
        } else {
            m_gameArtwork.erase(titleId);
        }
        normalizeWidgetPlacements();
        m_layoutDirty = true;
        saveMenuLayout();
        if (m_gameOptions) m_gameOptions->hide();
        m_navigator.resetToHome();
        if (m_openFolderId == 0)
            applyDisplayModel(buildRootFolderModel(), titleId, false);
        // Always re-decode after resize: 2x3 ↔ icon sizes must not keep the
        // previous art kind (poster stuck on 1x1/2x2, or icon stuck on 2x3).
        if (m_grid) {
            m_iconStreamer.reloadTitle(titleId, m_grid->currentPage(),
                                       m_grid->iconsPerPage(),
                                       app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
    });
    m_gameOptions->onCloseSoftware([this]() {
        if (m_launcher.isTerminatePending())
            return;
        if (m_grid)
            m_iconStreamer.startSoftLanding(3.0f, 1, 2.0f, 2);
        if (m_gameOptions)
            m_gameOptions->requestToast(
                nxui::I18n::instance().tr("game.closing", "Closing…"), 4.0f);
        else if (m_settings)
            m_settings->requestToast(
                nxui::I18n::instance().tr("game.closing", "Closing…"), 4.0f);
        m_launcher.terminateApplication();
    });
    m_gameOptions->onDeleteSoftware([this, titleId, title]() {
        auto& localI18n = nxui::I18n::instance();
        m_dialogReturnFocus = m_gameOptions.get();
        m_dialog->show(
            localI18n.tr("game.uninstall_title", "Delete software"),
            localI18n.tr("game.delete_confirmation", "The software will be deleted. Save data will remain.")
                + std::string("\n") + title,
            {
                {localI18n.tr("button.cancel", "Cancel"), []() {}, true},
                {localI18n.tr("button.delete", "Delete"), [this, titleId, title]() {
                    startSoftwareDeletion(titleId, title, true);
                }, true},
            }, 0, {});
        focusManager().setFocus(m_dialog.get());
    });
    m_gameOptions->onSelectArtwork([this](GameOptionsScreen::ArtworkKind kind) {
        openSteamGridDbPicker(kind);
    });
    m_gameOptions->onClearArtwork([this, titleId](GameOptionsScreen::ArtworkKind kind) {
        clearSteamGridDbArtwork(titleId, kind);
    });
    m_gameOptions->onCustomizeHero([this]() { openHeroCustomize(); });
    m_gameOptions->onClearHeroPresentation([this, titleId]() {
        SteamGridDbManager::clearHeroPresentation(titleId);
        SteamGridDbManager::clearHeroDecodeCaches(titleId);
        if (m_steamGridDbBackdrop)
            m_steamGridDbBackdrop->invalidateArtworkCaches();
        showFocusedSteamGridDbArtwork(true);
        m_audio.playSfx(Sfx::ConfirmPositive);
        if (m_gameOptions && m_gameOptions->isActive()) {
            std::error_code ec;
            const bool hasHero = std::filesystem::exists(
                SteamGridDbManager::heroPath(titleId), ec);
            ec.clear();
            const bool hasLogo = std::filesystem::exists(
                SteamGridDbManager::logoPath(titleId), ec);
            m_gameOptions->refreshArtworkPresence(
                hasHero, hasLogo, SteamGridDbManager::hasIcon(titleId),
                SteamGridDbManager::hasPoster(titleId),
                SteamGridDbManager::hasGridWide(titleId),
                false,
                SteamGridDbManager::hasGridSquare(titleId));
            m_gameOptions->requestToast(nxui::I18n::instance().tr(
                "game.steamgriddb.hero_presentation_cleared",
                "Hero crop reset to default."), 2.6f);
        }
    });
    m_audio.playSfx(Sfx::ModalShow);
    m_gameOptionsTitleId = titleId;
    m_navigator.navigate(switchu::navigation::Route::GameOptions);
    m_gameOptions->show();
    focusManager().setFocus(m_gameOptions.get());
}

void WiiUMenuApp::showFolderContextMenu(std::uint32_t folderId) {
    const auto* folder = m_folderStore.find(folderId);
    if (!folder || !m_folderOptions || !m_dialog) return;

    const std::string name = folder->name;
    const std::uint64_t folderPseudo = folderTitleId(folderId);
    auto fillFolderOptionsInfo = [this](FolderOptionsScreen::FolderInfo& info,
                                        const switchu::folders::Folder& folder,
                                        std::uint64_t pseudo) {
        info.id = folder.id;
        info.name = folder.name;
        info.itemCount = static_cast<int>(folder.titleCount());
        info.colorIndex = folder.colorIndex;
        info.sizeIndex = folder.sizeIndex;
        info.styleIndex = m_config.folderStyle;
        info.defaultViewIndex = std::clamp(m_config.folderDefaultView, 0, 2);
        info.showCover = m_config.folderShowCover;
        const auto tile = gameGridSize(pseudo, AppLayoutMode::Grid);
        if (tile.columns == 2 && tile.rows == 1) info.tileSizeIndex = 1;
        else if (tile.columns == 4 && tile.rows == 2) info.tileSizeIndex = 2;
        else if (tile.columns == 2 && tile.rows == 2) info.tileSizeIndex = 3;
        else if (tile.columns == 2 && tile.rows == 3) info.tileSizeIndex = 4;
        else info.tileSizeIndex = 0;
        info.hasCustomIcon = SteamGridDbManager::hasIcon(pseudo);
        info.hasCustomSquareCover = SteamGridDbManager::hasGridSquare(pseudo);
        info.hasCustomPoster = SteamGridDbManager::hasPoster(pseudo);
        info.hasCustomPosterWide = SteamGridDbManager::hasGridWide(pseudo);
        {
            std::error_code ec;
            info.hasCustomLogo = std::filesystem::exists(
                SteamGridDbManager::logoPath(pseudo), ec);
            ec.clear();
            info.hasCustomHero = std::filesystem::exists(
                SteamGridDbManager::heroPath(pseudo), ec);
        }
        info.hasHeroPresentation = SteamGridDbManager::hasHeroPresentation(pseudo);
        info.overrideTitleHeroes = folder.overrideTitleHeroes && info.hasCustomHero;
        const std::uint64_t coverTitleId = resolveFolderCoverTitleId(
            folder, preferSingleRowPosters());
        info.cover = folderCoverTexture(coverTitleId, preferSingleRowPosters());
    };
    FolderOptionsScreen::FolderInfo info;
    fillFolderOptionsInfo(info, *folder, folderPseudo);
    m_folderOptions->setFolder(info);
    m_folderOptions->onOpen([this, folderId]() {
        if (m_folderOptions) m_folderOptions->hide();
        m_navigator.resetToHome();
        requestOpenFolder(folderId);
    });
    m_folderOptions->onRename([this, folderId]() {
        if (m_folderOptions) m_folderOptions->hide();
        m_navigator.resetToHome();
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
    });
    m_folderOptions->onSizeChange([this, folderId](int sizeIndex) {
        if (!m_folderStore.setSizeIndex(folderId, sizeIndex))
            return;
        saveFoldersOrReport("folder_size");
    });
    m_folderOptions->onTileSizeChange([this, folderId](int sizeIndex) {
        const std::uint64_t pseudo = folderTitleId(folderId);
        switchu::widgets::WidgetSize requested{1, 1};
        switch (sizeIndex) {
            case 1: requested = {2, 1}; break;
            case 2: requested = {4, 2}; break;
            case 3: requested = {2, 2}; break;
            case 4: requested = {2, 3}; break;
            default: break;
        }
        m_gameSizes[pseudo] = requested;
        if (switchu::widgets::isLandscapeWideGameTile(requested)
            || switchu::widgets::isTallPosterGameTile(requested)) {
            m_gameArtwork.erase(pseudo);
            ensureGameArtwork(pseudo);
        } else {
            m_gameArtwork.erase(pseudo);
        }
        normalizeWidgetPlacements();
        m_layoutDirty = true;
        saveMenuLayout();
        if (m_folderOptions) m_folderOptions->hide();
        m_navigator.resetToHome();
        if (m_openFolderId == 0)
            applyDisplayModel(buildRootFolderModel(), pseudo, false);
        if (m_grid) {
            m_iconStreamer.reloadTitle(pseudo, m_grid->currentPage(),
                                       m_grid->iconsPerPage(),
                                       app().gpu(), app().renderer(),
                                       m_grid->allIcons());
        }
        applyFolderCoversToIcons();
        showFocusedSteamGridDbArtwork(true);
    });
    m_folderOptions->onStyleChange([this](int styleIndex) {
        const int clamped = std::clamp(styleIndex, 0, switchu::folders::kFolderStyleCount - 1);
        if (m_config.folderStyle == clamped)
            return;
        m_config.folderStyle = clamped;
        if (m_configSaveFuture.valid())
            m_configSaveFuture.wait();
        m_configSaveFuture = m_threadPool.submit([config = m_config]() {
            config.save();
        });
        if (!m_grid)
            return;
        const auto& icons = m_grid->allIcons();
        for (int i = 0; i < m_model.count() && i < static_cast<int>(icons.size()); ++i) {
            if (!m_model.at(i).isFolder() || !icons[static_cast<std::size_t>(i)])
                continue;
            icons[static_cast<std::size_t>(i)]->setFolderStyleIndex(clamped);
        }
        applyFolderCoversToIcons();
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
    m_folderOptions->onCustomIconSelect([this, folderId, name]() {
        const std::uint64_t pseudo = folderTitleId(folderId);
        openSteamGridDbPickerForTitle(pseudo, name,
                                      GameOptionsScreen::ArtworkKind::Icon, name);
    });
    auto refreshFolderOptionsAfterArt = [this, folderId, fillFolderOptionsInfo]() {
        if (!m_folderOptions) return;
        if (const auto* folder = m_folderStore.find(folderId)) {
            FolderOptionsScreen::FolderInfo info = {};
            fillFolderOptionsInfo(info, *folder, folderTitleId(folderId));
            m_folderOptions->setFolder(info);
        }
        const std::uint64_t pseudo = folderTitleId(folderId);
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
    m_folderOptions->onCustomIconClear([this, folderId, refreshFolderOptionsAfterArt]() {
        clearSteamGridDbArtwork(folderTitleId(folderId),
                                GameOptionsScreen::ArtworkKind::Icon);
        refreshFolderOptionsAfterArt();
    });
    m_folderOptions->onCustomSquareCoverSelect([this, folderId, name]() {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name,
                                      GameOptionsScreen::ArtworkKind::SquareCover, name);
    });
    m_folderOptions->onCustomSquareCoverClear(
        [this, folderId, refreshFolderOptionsAfterArt]() {
            clearSteamGridDbArtwork(folderTitleId(folderId),
                                    GameOptionsScreen::ArtworkKind::SquareCover);
            refreshFolderOptionsAfterArt();
        });
    m_folderOptions->onCustomPosterSelect([this, folderId, name]() {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name,
                                      GameOptionsScreen::ArtworkKind::Poster, name);
    });
    m_folderOptions->onCustomPosterClear([this, folderId, refreshFolderOptionsAfterArt]() {
        clearSteamGridDbArtwork(folderTitleId(folderId),
                                GameOptionsScreen::ArtworkKind::Poster);
        refreshFolderOptionsAfterArt();
    });
    m_folderOptions->onCustomPosterWideSelect([this, folderId, name]() {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name,
                                      GameOptionsScreen::ArtworkKind::PosterWide, name);
    });
    m_folderOptions->onCustomPosterWideClear(
        [this, folderId, refreshFolderOptionsAfterArt]() {
            clearSteamGridDbArtwork(folderTitleId(folderId),
                                    GameOptionsScreen::ArtworkKind::PosterWide);
            refreshFolderOptionsAfterArt();
        });
    m_folderOptions->onCustomLogoSelect([this, folderId, name]() {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name,
                                      GameOptionsScreen::ArtworkKind::Logo, name);
    });
    m_folderOptions->onCustomLogoClear([this, folderId, refreshFolderOptionsAfterArt]() {
        clearSteamGridDbArtwork(folderTitleId(folderId),
                                GameOptionsScreen::ArtworkKind::Logo);
        refreshFolderOptionsAfterArt();
    });
    m_folderOptions->onCustomHeroSelect([this, folderId, name]() {
        openSteamGridDbPickerForTitle(folderTitleId(folderId), name,
                                      GameOptionsScreen::ArtworkKind::Hero, name);
    });
    m_folderOptions->onCustomHeroClear([this, folderId, refreshFolderOptionsAfterArt]() {
        const std::uint64_t pseudo = folderTitleId(folderId);
        clearSteamGridDbArtwork(pseudo, GameOptionsScreen::ArtworkKind::Hero);
        SteamGridDbManager::clearHeroPresentation(pseudo);
        if (m_folderStore.setOverrideTitleHeroes(folderId, false))
            saveFoldersOrReport("folder_hero_clear");
        refreshFolderOptionsAfterArt();
    });
    m_folderOptions->onCustomizeHero([this, folderId, name]() {
        openHeroCustomize(folderTitleId(folderId), name);
    });
    m_folderOptions->onClearHeroPresentation(
        [this, folderId, refreshFolderOptionsAfterArt]() {
            SteamGridDbManager::clearHeroPresentation(folderTitleId(folderId));
            SteamGridDbManager::clearHeroDecodeCaches(folderTitleId(folderId));
            refreshFolderOptionsAfterArt();
            if (m_folderOptions)
                m_folderOptions->requestToast(nxui::I18n::instance().tr(
                    "game.steamgriddb.hero_presentation_cleared",
                    "Hero crop reset to default."), 2.6f);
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

    m_audio.playSfx(Sfx::ModalShow);
    m_folderOptionsId = folderId;
    m_navigator.navigate(switchu::navigation::Route::FolderOptions);
    m_folderOptions->show();
    focusManager().setFocus(m_folderOptions.get());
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
            auto icons = m_grid->pageIcons();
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

    // Touch hold on the Album sidebar button → compact Applet / Full RAM / Settings popup.
    if (input.isTouching() && m_touchHitIndex < 0 && !m_editMode
        && !m_touchLongPressOpenedMenu
        && m_sidebar.albumButton()
        && m_sidebar.albumButton()->hitTest(input.touchX(), input.touchY())
        && std::abs(input.touchDeltaX()) <= kLongPressMoveThreshold
        && std::abs(input.touchDeltaY()) <= kLongPressMoveThreshold
        && input.touchDuration() >= kLongPressThreshold) {
        focusManager().setFocus(m_sidebar.albumButton());
        showAlbumActionMenu();
        m_touchLongPressOpenedMenu = true;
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
                && !m_hintCapsules.empty()) {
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
    if (m_navigator.route() != switchu::navigation::Route::Home ||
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
        if (m_editMode && m_editGhostIcon && m_grid) {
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
                       || carouselScrolling || morphJustEnded;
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
