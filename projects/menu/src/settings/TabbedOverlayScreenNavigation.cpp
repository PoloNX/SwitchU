#include "TabbedOverlayScreen.hpp"

#include <nxui/core/I18n.hpp>
#include <algorithm>
#include <cmath>

namespace {
float sliderStepValue(const TabbedOverlayScreen::SettingItem& item) {
    return 1.f / (float)std::max(1, item.sliderSteps);
}

float quantizeSliderValue(const TabbedOverlayScreen::SettingItem& item, float value) {
    int steps = std::max(1, item.sliderSteps);
    return std::clamp(std::round(std::clamp(value, 0.f, 1.f) * (float)steps) / (float)steps, 0.f, 1.f);
}

std::string itemTypeName(TabbedOverlayScreen::ItemType type) {
    auto& i18n = nxui::I18n::instance();
    switch (type) {
        case TabbedOverlayScreen::ItemType::Toggle: return i18n.tr("accessibility.roles.toggle", "toggle");
        case TabbedOverlayScreen::ItemType::Slider: return i18n.tr("accessibility.roles.slider", "slider");
        case TabbedOverlayScreen::ItemType::Selector: return i18n.tr("accessibility.roles.selector", "selector");
        case TabbedOverlayScreen::ItemType::Choice: return i18n.tr("accessibility.roles.choice", "option");
        case TabbedOverlayScreen::ItemType::Action: return i18n.tr("accessibility.roles.button", "button");
        case TabbedOverlayScreen::ItemType::Progress: return i18n.tr("accessibility.roles.progress", "progress");
        case TabbedOverlayScreen::ItemType::Info:
        case TabbedOverlayScreen::ItemType::InfoDeck:
        case TabbedOverlayScreen::ItemType::Loading:
            return i18n.tr("accessibility.roles.info", "information");
        case TabbedOverlayScreen::ItemType::Section: return i18n.tr("accessibility.roles.section", "section");
    }
    return {};
}

std::string itemValueText(const TabbedOverlayScreen::SettingItem& item) {
    auto& i18n = nxui::I18n::instance();
    switch (item.type) {
        case TabbedOverlayScreen::ItemType::Toggle:
            return item.boolVal
                ? i18n.tr("common.active", "Active")
                : i18n.tr("common.disabled", "Disabled");
        case TabbedOverlayScreen::ItemType::Choice:
            return item.boolVal
                ? i18n.tr("common.selected", "Selected")
                : i18n.tr("common.not_selected", "Not selected");
        case TabbedOverlayScreen::ItemType::Slider: {
            if (!item.infoText.empty())
                return item.infoText;
            int pct = (int)std::round(std::clamp(item.floatVal, 0.f, 1.f) * 100.f);
            return std::to_string(pct) + " " + i18n.tr("accessibility.value.percent", "percent");
        }
        case TabbedOverlayScreen::ItemType::Selector: {
            if (item.options.empty())
                return {};
            int idx = std::clamp(item.intVal, 0, (int)item.options.size() - 1);
            return item.options[(size_t)idx];
        }
        case TabbedOverlayScreen::ItemType::Action:
            return item.effectiveButtonLabel();
        case TabbedOverlayScreen::ItemType::Info:
        case TabbedOverlayScreen::ItemType::Loading:
        case TabbedOverlayScreen::ItemType::Progress:
            return item.infoText;
        case TabbedOverlayScreen::ItemType::InfoDeck:
            if (item.deckEntries.empty())
                return {};
            return item.deckEntries.front().value;
        default:
            return {};
    }
}

std::string itemActionText(const TabbedOverlayScreen::SettingItem& item) {
    auto& i18n = nxui::I18n::instance();
    switch (item.type) {
        case TabbedOverlayScreen::ItemType::Toggle:
            return i18n.tr("accessibility.settings.toggle_actions", "A to change. Left to return to tabs.");
        case TabbedOverlayScreen::ItemType::Choice:
            return i18n.tr("accessibility.settings.choice_actions", "A to select. Left to return to tabs.");
        case TabbedOverlayScreen::ItemType::Slider:
            return i18n.tr("accessibility.settings.slider_actions", "Left or right to adjust. B to return to tabs.");
        case TabbedOverlayScreen::ItemType::Selector:
            if (item.cycleOnLeftRight)
                return i18n.tr("accessibility.settings.selector_cycle_actions",
                               "Left or right to change. A to open the list. B to return to tabs.");
            return i18n.tr("accessibility.settings.selector_actions", "A or right to open the list. B to return to tabs.");
        case TabbedOverlayScreen::ItemType::Action:
            if (item.hasExtraActions())
                return i18n.tr("accessibility.settings.action_secondary_actions",
                               "Left and right choose Select or clear. A to activate. B to return to tabs.");
            return i18n.tr("accessibility.settings.action_actions", "A to run the action. B to return to tabs.");
        default:
            return {};
    }
}
}

std::string TabbedOverlayScreen::currentAccessibilitySummary() const {
    std::string context;
    std::string position;
    std::string summary;
    bool forceRepeat = false;
    currentAccessibilityParts(context, position, summary, forceRepeat);
    if (context.empty() && position.empty())
        return summary;
    std::string out;
    if (!context.empty())
        out = context;
    if (!position.empty())
        out += (out.empty() ? "" : ". ") + position;
    if (!summary.empty())
        out += (out.empty() ? "" : ". ") + summary;
    return out;
}

void TabbedOverlayScreen::currentAccessibilityParts(std::string& context,
                                                    std::string& position,
                                                    std::string& summary,
                                                    bool& forceRepeat) const {
    context.clear();
    position.clear();
    summary.clear();
    forceRepeat = false;

    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return;

    const auto& tab = m_tabs[(size_t)m_tabIndex];
    auto& i18n = nxui::I18n::instance();
    if (m_focusArea == FocusArea::Tabs) {
        context = m_mode == ScreenMode::ThemeShop
            ? i18n.tr("accessibility.context.themes", "Themes")
            : m_mode == ScreenMode::GameOptions
                ? i18n.tr("game.options", "Software options")
                : m_mode == ScreenMode::FolderOptions
                    ? i18n.tr("folder.options", "Folder options")
                : i18n.tr("accessibility.context.settings", "Settings");
        if (m_accessibilitySpeakPosition) {
            position = std::to_string(m_tabIndex + 1) + " "
                     + i18n.tr("accessibility.context.of", "of") + " "
                     + std::to_string((int)m_tabs.size());
        }
        summary = i18n.tr("accessibility.settings.tab_prefix", "Tab") + " " + tab.name
                + (m_accessibilitySpeakHints
                    ? ". " + i18n.tr("accessibility.settings.tab_actions", "A or right to enter. Up and down to change tab. B to close.")
                    : "");
        return;
    }

    if (m_dropdownOpen && m_dropdownRawIdx >= 0 && m_dropdownRawIdx < (int)tab.items.size()) {
        const auto& item = tab.items[(size_t)m_dropdownRawIdx];
        if (!item.options.empty()) {
            int idx = std::clamp(m_dropdownHover, 0, (int)item.options.size() - 1);
            context = tab.name
                    + ". " + i18n.tr("accessibility.settings.list_prefix", "List")
                    + " " + item.label;
            if (m_accessibilitySpeakPosition) {
                position = std::to_string(idx + 1) + " "
                         + i18n.tr("accessibility.context.of", "of") + " "
                         + std::to_string((int)item.options.size());
            }
            summary = item.options[(size_t)idx];
            if (m_accessibilitySpeakHints)
                summary += ". " + i18n.tr("accessibility.settings.list_actions", "Up and down to choose. A to confirm. B to close the list.");
            return;
        }
    }

    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    if (rawIdx < 0 || rawIdx >= (int)tab.items.size())
        return;

    const auto& item = tab.items[(size_t)rawIdx];
    context = tab.name;
    const int count = focusableCount();
    if (m_accessibilitySpeakPosition && count > 0) {
        position = std::to_string(m_contentIdx + 1) + " "
                 + i18n.tr("accessibility.context.of", "of") + " "
                 + std::to_string(count);
    }

    std::string out = item.label;
    std::string role = itemTypeName(item.type);
    if (!role.empty())
        out += ", " + role;
    std::string value = itemValueText(item);
    if (!value.empty())
        out += ". " + i18n.tr("accessibility.value.label", "Value") + ": " + value;
    if (!item.description.empty())
        out += ". " + item.description;
    std::string actions = m_accessibilitySpeakHints ? itemActionText(item) : std::string();
    if (!actions.empty())
        out += ". " + actions;
    summary = out;
}

void TabbedOverlayScreen::announceCurrentFocus() {
    if (m_accessibilityStructuredCb) {
        std::string context;
        std::string position;
        std::string summary;
        bool forceRepeat = false;
        currentAccessibilityParts(context, position, summary, forceRepeat);
        m_accessibilityStructuredCb(context, position, summary, forceRepeat, false);
        return;
    }
    if (m_accessibilityCb)
        m_accessibilityCb(currentAccessibilitySummary());
}

void TabbedOverlayScreen::announceCurrentValue() {
    if (!m_accessibilityCb || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return;
    const auto& tab = m_tabs[(size_t)m_tabIndex];
    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    if (rawIdx < 0 || rawIdx >= (int)tab.items.size())
        return;
    const auto& item = tab.items[(size_t)rawIdx];
    std::string value = itemValueText(item);
    if (!value.empty())
        m_accessibilityCb(value);
}

void TabbedOverlayScreen::setupActions() {
    clearActions();
    addAction(static_cast<uint64_t>(nxui::Button::B), [this]() { onPressB(); });
    addAction(static_cast<uint64_t>(nxui::Button::A), [this]() { onPressA(); });
    addAction(static_cast<uint64_t>(nxui::Button::X), [this]() { onPressX(); });
    addAction(static_cast<uint64_t>(nxui::Button::Y), [this]() {
        if (modalActive())
            return;
        if (handleCustomPressY())
            announceCurrentFocus();
    });
    addAction(static_cast<uint64_t>(nxui::Button::Minus), [this]() {
        if (modalActive())
            return;
        if (handleCustomPressMinus())
            announceCurrentFocus();
    });
    addAction(static_cast<uint64_t>(nxui::Button::Plus), [this]() {
        if (modalActive())
            return;
        if (handleCustomPressPlus())
            announceCurrentFocus();
    });
    addDirectionAction(nxui::FocusDirection::UP,    [this]() { onNavUp(); });
    addDirectionAction(nxui::FocusDirection::DOWN,  [this]() { onNavDown(); });
    addDirectionAction(nxui::FocusDirection::LEFT,  [this]() { onNavLeft(); });
    addDirectionAction(nxui::FocusDirection::RIGHT, [this]() { onNavRight(); });
    // Settings / Theme Shop / Game / Folder: L/R jump tabs (portrait + landscape).
    addAction(static_cast<uint64_t>(nxui::Button::L), [this]() {
        if (modalActive() || !shoulderCyclesTopTabs())
            return;
        const int focus = topRailFocusIndex();
        if (focus <= 0)
            return;
        activateTopRailSlot(focus - 1);
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
    });
    addAction(static_cast<uint64_t>(nxui::Button::R), [this]() {
        if (modalActive() || !shoulderCyclesTopTabs())
            return;
        const int focus = topRailFocusIndex();
        if (focus + 1 >= topRailSlotCount())
            return;
        activateTopRailSlot(focus + 1);
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
    });
    addAction(static_cast<uint64_t>(nxui::Button::ZL), [this]() {
        if (modalActive())
            return;
        if (handleCustomPressZL())
            announceCurrentFocus();
    });
    addAction(static_cast<uint64_t>(nxui::Button::ZR), [this]() {
        if (modalActive())
            return;
        if (handleCustomPressZR())
            announceCurrentFocus();
    });
}

void TabbedOverlayScreen::ensureSelectedTabVisible() {
    if (m_tabs.empty() || useTopTabRail())
        return;
    const nxui::Rect tr = tabsRect();
    const float totalHeight = tabRailContentHeight();
    const float maxTabScroll = std::max(0.f, totalHeight - tr.height);
    float rowTop = 14.f;
    for (int i = 0; i < m_tabIndex && i < (int)m_tabs.size(); ++i)
        rowTop += kTabRowHeight + tabBranchExtraHeight(i);
    float rowBottom = rowTop + (kTabRowHeight - 10.f);
    if (tabBranchConsumesFocus())
        rowBottom += tabBranchExtraHeight(m_tabIndex);
    const float viewTop = m_tabScrollTarget + 10.f;
    const float viewBottom = m_tabScrollTarget + tr.height - 10.f;
    if (rowTop < viewTop)
        m_tabScrollTarget = rowTop - 10.f;
    else if (rowBottom > viewBottom)
        m_tabScrollTarget = rowBottom - tr.height + 10.f;
    m_tabScrollTarget = std::clamp(m_tabScrollTarget, 0.f, maxTabScroll);
}

void TabbedOverlayScreen::onPressB() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalButton(nxui::Button::B); return; }
    if (usesCustomContentLayout() && handleCustomPressB()) {
        announceCurrentFocus();
        return;
    }

    if (m_dropdownOpen) {
        closeDropdown(true);
        announceCurrentFocus();
        return;
    }
    if (m_focusArea == FocusArea::Content) {
        m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
        return;
    }
    hide();
}

void TabbedOverlayScreen::onPressA() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalButton(nxui::Button::A); return; }
    if (usesCustomContentLayout() && handleCustomPressA()) {
        announceCurrentFocus();
        return;
    }
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content)
        return;

    if (m_focusArea == FocusArea::Tabs) {
        if (focusableCount() > 0) {
            m_focusArea = FocusArea::Content;
            m_contentIdx = 0;
            scrollToFocused();
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    auto& items = m_tabs[m_tabIndex].items;
    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    auto& item = items[rawIdx];

    if (m_dropdownOpen) {
        if (m_dropdownRawIdx >= 0 && m_dropdownRawIdx < (int)items.size()
            && items[m_dropdownRawIdx].type == ItemType::Selector) {
            auto& sel = items[m_dropdownRawIdx];
            int count = std::max(1, (int)sel.options.size());
            sel.intVal = std::clamp(m_dropdownHover, 0, count - 1);
            m_dropdownPreviewing = false;
            if (sel.onChange) sel.onChange(sel);
            if (m_activateSfxCb) m_activateSfxCb();
            announceCurrentFocus();
        }
        closeDropdown(true);
        return;
    }

    if (!item.enabled)
        return;

    if (item.type == ItemType::Toggle) {
        item.boolVal = !item.boolVal;
        if (item.onChange) item.onChange(item);
        if (m_toggleSfxCb && !item.suppressToggleSfx) m_toggleSfxCb(item.boolVal);
        announceCurrentFocus();
    } else if (item.type == ItemType::Choice) {
        const bool already = item.boolVal;
        item.boolVal = true;
        if (!item.choiceGroup.empty()) {
            for (auto& other : items) {
                if (&other == &item)
                    continue;
                if (other.type == ItemType::Choice
                    && other.choiceGroup == item.choiceGroup)
                    other.boolVal = false;
            }
        }
        if (item.onChange) item.onChange(item);
        if (!already) {
            if (m_toggleSfxCb && !item.suppressToggleSfx) m_toggleSfxCb(true);
            else if (m_activateSfxCb) m_activateSfxCb();
        }
        announceCurrentFocus();
    } else if (item.type == ItemType::Selector) {
        openDropdown(rawIdx);
        if (m_activateSfxCb) m_activateSfxCb();
        announceCurrentFocus();
    } else if (item.type == ItemType::Action) {
        if (item.actionButtonFocus == 1 && item.hasSecondaryAction()) {
            item.onSecondary(item);
        } else if (item.actionButtonFocus == 2 && item.hasTertiaryAction()) {
            item.onTertiary(item);
        } else if (item.onChange) {
            item.onChange(item);
        }
        if (m_activateSfxCb) m_activateSfxCb();
        announceCurrentFocus();
    }
}

void TabbedOverlayScreen::onPressX() {
    if (!m_active || m_animating)
        return;
    if (modalActive()) return;
    if (usesCustomContentLayout() && handleCustomPressX()) {
        announceCurrentFocus();
        return;
    }
    if (m_dropdownOpen || m_focusArea != FocusArea::Content)
        return;
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return;
    auto& items = m_tabs[m_tabIndex].items;
    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    if (rawIdx < 0 || rawIdx >= (int)items.size())
        return;
    auto& item = items[rawIdx];
    if (item.type != ItemType::Action || !item.hasSecondaryAction())
        return;
    item.actionButtonFocus = 1;
    item.onSecondary(item);
    if (m_activateSfxCb) m_activateSfxCb();
    announceCurrentFocus();
}

bool TabbedOverlayScreen::wantsFastNavRepeat() const {
    if (!m_active || m_animating || m_focusArea != FocusArea::Content)
        return false;
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return false;
    if (m_contentIdx < 0 || m_contentIdx >= focusableCount())
        return false;
    const int raw = rawIndexFromFocusable(m_contentIdx);
    const auto& items = m_tabs[m_tabIndex].items;
    if (raw < 0 || raw >= (int)items.size())
        return false;
    return items[raw].type == ItemType::Slider;
}

void TabbedOverlayScreen::onNavUp() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalDirection(nxui::FocusDirection::UP); return; }
    // Always offer custom nav first (Theme Shop Icon Shop sits between Icons and
    // Sounds even when the Sounds page itself is not custom-laid-out).
    if (handleCustomNavUp()) {
        announceCurrentFocus();
        return;
    }
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content)
        return;

    if (m_focusArea == FocusArea::Tabs) {
        // Portrait top rail: Left/Right cycle tabs. Landscape: Up/Down.
        if (useTopTabRail())
            return;
        if (m_tabIndex > 0) {
            m_tabSwitchDir = -1;
            --m_tabIndex;
            m_contentIdx = 0;
            m_scrollY = 0;
            m_scrollTarget = 0;
            m_contentSlideAnim.setImmediate(0.f);
            m_contentSlideAnim.set(1.f, 0.28f, nxui::Easing::outCubic);
            m_contentStaggerT = 0.f;
            m_tabAccentW.setImmediate(3.f);
            closeDropdown(false);
            rebuildContentItems();
            ensureSelectedTabVisible();
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    if (m_dropdownOpen) {
        auto& items = m_tabs[m_tabIndex].items;
        if (m_dropdownRawIdx >= 0 && m_dropdownRawIdx < (int)items.size()
            && items[m_dropdownRawIdx].type == ItemType::Selector) {
            int count = std::max(1, (int)items[m_dropdownRawIdx].options.size());
            setDropdownHover((m_dropdownHover + count - 1) % count);
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    if (m_contentIdx > 0) {
        int prevFocus = 0;
        int targetFocusIdx = m_contentIdx - 1;
        {
            const auto& items = m_tabs[m_tabIndex].items;
            int raw = rawIndexFromFocusable(m_contentIdx);
            if (raw >= 0 && raw < (int)items.size()) {
                prevFocus = items[raw].actionButtonFocus;
                m_tabs[m_tabIndex].items[raw].actionButtonFocus = 0;
                std::vector<ContentItemLayout> layout;
                computeContentLayout(contentRect(), layout);
                if (raw < (int)layout.size() && layout[raw].cols > 1) {
                    const int curRow = layout[raw].rowIdx;
                    const int wantCol = layout[raw].col;
                    int bestFocus = -1;
                    int bestRow = -1;
                    int fIdx = 0;
                    for (int i = 0; i < (int)items.size() && i < (int)layout.size(); ++i) {
                        if (!itemFocusable(items[i]))
                            continue;
                        if (layout[i].rowIdx < curRow) {
                            if (layout[i].rowIdx > bestRow) {
                                bestRow = layout[i].rowIdx;
                                bestFocus = fIdx;
                            } else if (layout[i].rowIdx == bestRow && layout[i].col == wantCol) {
                                bestFocus = fIdx;
                            }
                        }
                        ++fIdx;
                    }
                    if (bestFocus >= 0)
                        targetFocusIdx = bestFocus;
                }
            }
        }
        m_contentIdx = targetFocusIdx;
        {
            int raw = rawIndexFromFocusable(m_contentIdx);
            if (raw >= 0 && raw < (int)m_tabs[m_tabIndex].items.size()) {
                auto& next = m_tabs[m_tabIndex].items[raw];
                next.actionButtonFocus =
                    next.hasActionFocus(prevFocus) ? prevFocus : 0;
            }
        }
        if (m_navSfxCb) m_navSfxCb();
        scrollToFocused();
        announceCurrentFocus();
    } else if (m_scrollTarget > 0.f) {
        // There can be non-focusable information/section rows before the
        // first control. At the focus boundary, keep D-pad repeat useful by
        // scrolling the remaining content instead of swallowing the input.
        m_scrollTarget = std::max(0.f, m_scrollTarget - kRowHeight);
    } else if (useTopTabRail()) {
        m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
    }
}

void TabbedOverlayScreen::onNavDown() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalDirection(nxui::FocusDirection::DOWN); return; }
    if (handleCustomNavDown()) {
        announceCurrentFocus();
        return;
    }
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content)
        return;

    if (m_focusArea == FocusArea::Tabs) {
        if (useTopTabRail()) {
            // Custom pages (Theme Shop shelves) have no SettingItem focusables.
            if (usesCustomContentLayout() || focusableCount() > 0) {
                m_focusArea = FocusArea::Content;
                m_contentIdx = 0;
                scrollToFocused();
                if (m_navSfxCb) m_navSfxCb();
                announceCurrentFocus();
            }
            return;
        }
        if (m_tabIndex < (int)m_tabs.size() - 1) {
            m_tabSwitchDir = 1;
            ++m_tabIndex;
            m_contentIdx = 0;
            m_scrollY = 0;
            m_scrollTarget = 0;
            m_contentSlideAnim.setImmediate(0.f);
            m_contentSlideAnim.set(1.f, 0.28f, nxui::Easing::outCubic);
            m_contentStaggerT = 0.f;
            m_tabAccentW.setImmediate(3.f);
            closeDropdown(false);
            rebuildContentItems();
            ensureSelectedTabVisible();
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    if (m_dropdownOpen) {
        auto& items = m_tabs[m_tabIndex].items;
        if (m_dropdownRawIdx >= 0 && m_dropdownRawIdx < (int)items.size()
            && items[m_dropdownRawIdx].type == ItemType::Selector) {
            int count = std::max(1, (int)items[m_dropdownRawIdx].options.size());
            setDropdownHover((m_dropdownHover + 1) % count);
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    if (m_contentIdx < focusableCount() - 1) {
        int prevFocus = 0;
        int targetFocusIdx = m_contentIdx + 1;
        {
            const auto& items = m_tabs[m_tabIndex].items;
            int raw = rawIndexFromFocusable(m_contentIdx);
            if (raw >= 0 && raw < (int)items.size()) {
                prevFocus = items[raw].actionButtonFocus;
                m_tabs[m_tabIndex].items[raw].actionButtonFocus = 0;
                std::vector<ContentItemLayout> layout;
                computeContentLayout(contentRect(), layout);
                if (raw < (int)layout.size() && layout[raw].cols > 1) {
                    const int curRow = layout[raw].rowIdx;
                    const int wantCol = layout[raw].col;
                    int bestFocus = -1;
                    int bestRow = -1;
                    int fIdx = 0;
                    for (int i = 0; i < (int)items.size() && i < (int)layout.size(); ++i) {
                        if (!itemFocusable(items[i]))
                            continue;
                        if (layout[i].rowIdx > curRow) {
                            if (bestRow < 0 || layout[i].rowIdx < bestRow) {
                                bestRow = layout[i].rowIdx;
                                bestFocus = fIdx;
                            } else if (layout[i].rowIdx == bestRow && layout[i].col == wantCol) {
                                bestFocus = fIdx;
                            }
                        }
                        ++fIdx;
                    }
                    if (bestFocus >= 0)
                        targetFocusIdx = bestFocus;
                    else
                        targetFocusIdx = m_contentIdx; // already on last visual row
                }
            }
        }
        if (targetFocusIdx != m_contentIdx) {
            m_contentIdx = targetFocusIdx;
            {
                int raw = rawIndexFromFocusable(m_contentIdx);
                if (raw >= 0 && raw < (int)m_tabs[m_tabIndex].items.size()) {
                    auto& next = m_tabs[m_tabIndex].items[raw];
                    next.actionButtonFocus =
                        next.hasActionFocus(prevFocus) ? prevFocus : 0;
                }
            }
            if (m_navSfxCb) m_navSfxCb();
            scrollToFocused();
            announceCurrentFocus();
        }
    } else {
        const nxui::Rect cr = contentRect();
        const float listTopPad = contentListTopPad();
        const float viewH = std::max(1.f, cr.height - contentStickyHeaderHeight());
        const float maxScroll = std::max(
            0.f, contentTotalHeight() + listTopPad - viewH + 20.f);
        if (m_scrollTarget < maxScroll)
            m_scrollTarget = std::min(maxScroll, m_scrollTarget + kRowHeight);
    }
}

void TabbedOverlayScreen::onNavLeft() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalDirection(nxui::FocusDirection::LEFT); return; }
    // Always offer custom first (Theme Shop rail includes inset shops on
    // Sounds/Interface/Lock pages that are not custom-laid-out).
    if (handleCustomNavLeft()) {
        announceCurrentFocus();
        return;
    }
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content)
        return;

    if (m_dropdownOpen) {
        closeDropdown(true);
        announceCurrentFocus();
        return;
    }

    if (cycleFocusedSelector(-1))
        return;

    if (m_focusArea == FocusArea::Tabs) {
        if (useTopTabRail() && m_tabIndex > 0) {
            m_tabSwitchDir = -1;
            --m_tabIndex;
            m_contentIdx = 0;
            m_scrollY = 0;
            m_scrollTarget = 0;
            m_contentSlideAnim.setImmediate(0.f);
            m_contentSlideAnim.set(1.f, 0.28f, nxui::Easing::outCubic);
            m_contentStaggerT = 0.f;
            m_tabAccentW.setImmediate(3.f);
            closeDropdown(false);
            rebuildContentItems();
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    auto& items = m_tabs[m_tabIndex].items;
    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    auto& item = items[rawIdx];

    if (item.type == ItemType::Slider) {
        item.floatVal = quantizeSliderValue(item, item.floatVal - sliderStepValue(item));
        item.anim01 = item.floatVal;
        if (item.onChange) item.onChange(item);
        if (m_sliderSfxCb) m_sliderSfxCb(false);
        announceCurrentValue();
    } else if (item.type == ItemType::Action && item.hasExtraActions()
               && item.actionButtonFocus != 0) {
        item.actionButtonFocus = item.stepActionFocus(-1);
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
    } else if (item.gridCell()) {
        std::vector<ContentItemLayout> layout;
        computeContentLayout(contentRect(), layout);
        bool movedToLeftCol = false;
        if (rawIdx < (int)layout.size() && layout[rawIdx].col > 0) {
            const int curRow = layout[rawIdx].rowIdx;
            int bestCol = -1;
            int fIdx = 0;
            for (int i = 0; i < (int)items.size() && i < (int)layout.size(); ++i) {
                if (!itemFocusable(items[i]))
                    continue;
                if (layout[i].rowIdx == curRow && layout[i].col < layout[rawIdx].col
                    && layout[i].col > bestCol) {
                    bestCol = layout[i].col;
                    m_contentIdx = fIdx;
                    movedToLeftCol = true;
                }
                ++fIdx;
            }
        }
        if (movedToLeftCol) {
            if (m_navSfxCb) m_navSfxCb();
            scrollToFocused();
            announceCurrentFocus();
        } else if (!useTopTabRail()) {
            m_focusArea = FocusArea::Tabs;
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
    } else if (!useTopTabRail()) {
        m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        announceCurrentFocus();
    }
}

void TabbedOverlayScreen::onNavRight() {
    if (!m_active || m_animating) return;
    if (modalActive()) { handleModalDirection(nxui::FocusDirection::RIGHT); return; }
    if (handleCustomNavRight()) {
        announceCurrentFocus();
        return;
    }
    if (usesCustomContentLayout() && m_focusArea == FocusArea::Content)
        return;

    if (m_dropdownOpen) {
        closeDropdown(true);
        announceCurrentFocus();
        return;
    }

    if (cycleFocusedSelector(1))
        return;

    if (m_focusArea == FocusArea::Tabs) {
        if (useTopTabRail()) {
            if (m_tabIndex < (int)m_tabs.size() - 1) {
                m_tabSwitchDir = 1;
                ++m_tabIndex;
                m_contentIdx = 0;
                m_scrollY = 0;
                m_scrollTarget = 0;
                m_contentSlideAnim.setImmediate(0.f);
                m_contentSlideAnim.set(1.f, 0.28f, nxui::Easing::outCubic);
                m_contentStaggerT = 0.f;
                m_tabAccentW.setImmediate(3.f);
                closeDropdown(false);
                rebuildContentItems();
                if (m_navSfxCb) m_navSfxCb();
                announceCurrentFocus();
            }
            return;
        }
        if (focusableCount() > 0) {
            m_focusArea = FocusArea::Content;
            m_contentIdx = 0;
            scrollToFocused();
            if (m_navSfxCb) m_navSfxCb();
            announceCurrentFocus();
        }
        return;
    }

    auto& items = m_tabs[m_tabIndex].items;
    int rawIdx = rawIndexFromFocusable(m_contentIdx);
    auto& item = items[rawIdx];

    if (item.type == ItemType::Slider) {
        item.floatVal = quantizeSliderValue(item, item.floatVal + sliderStepValue(item));
        item.anim01 = item.floatVal;
        if (item.onChange) item.onChange(item);
        if (m_sliderSfxCb) m_sliderSfxCb(true);
        announceCurrentValue();
    } else if (item.type == ItemType::Action) {
        // Right only moves between the row's buttons. Opening a selector or
        // running an action is A's job: doing it here made a held stick open
        // and close dropdowns (or fire the action) over and over.
        if (item.hasExtraActions()) {
            const int nextFocus = item.stepActionFocus(1);
            if (nextFocus != item.actionButtonFocus) {
                item.actionButtonFocus = nextFocus;
                if (m_navSfxCb) m_navSfxCb();
                announceCurrentFocus();
            }
        }
    } else if (item.gridCell()) {
        std::vector<ContentItemLayout> layout;
        computeContentLayout(contentRect(), layout);
        if (rawIdx < (int)layout.size()) {
            const int curRow = layout[rawIdx].rowIdx;
            int bestCol = 99;
            int bestFocus = -1;
            int fIdx = 0;
            for (int i = 0; i < (int)items.size() && i < (int)layout.size(); ++i) {
                if (!itemFocusable(items[i]))
                    continue;
                if (layout[i].rowIdx == curRow && layout[i].col > layout[rawIdx].col
                    && layout[i].col < bestCol) {
                    bestCol = layout[i].col;
                    bestFocus = fIdx;
                }
                ++fIdx;
            }
            if (bestFocus >= 0) {
                m_contentIdx = bestFocus;
                if (m_navSfxCb) m_navSfxCb();
                scrollToFocused();
                announceCurrentFocus();
            }
        }
    }
}

void TabbedOverlayScreen::scrollToFocused() {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return;
    nxui::Rect cr = contentRect();
    const float listTopPad = contentListTopPad();
    const float stickyH = contentStickyHeaderHeight();
    const float viewH = std::max(1.f, cr.height - stickyH);
    // Focus ring is moveTo(expanded ~1) plus outer glow expanded(5) — keep that
    // fully inside the content clip (same idea as the side-rail's 10px pad).
    constexpr float kFocusScrollPad = 10.f;
    std::vector<ContentItemLayout> layout;
    float totalH = 0.f;
    computeContentLayout(cr, layout, &totalH);
    const int rawIdx = rawIndexFromFocusable(m_contentIdx);
    if (rawIdx < 0 || rawIdx >= (int)layout.size())
        return;
    const float itemY = listTopPad + layout[rawIdx].rowTop;
    const float focusedHeight = layout[rawIdx].rowHeight;
    if (itemY - m_scrollTarget < kFocusScrollPad + stickyH)
        m_scrollTarget = itemY - kFocusScrollPad - stickyH;
    if (itemY + focusedHeight + kFocusScrollPad - m_scrollTarget > cr.height)
        m_scrollTarget = itemY + focusedHeight + kFocusScrollPad - cr.height;
    float maxScroll = std::max(0.f, totalH + listTopPad - viewH + 20.f);
    m_scrollTarget = std::clamp(m_scrollTarget, 0.f, maxScroll);
}

void TabbedOverlayScreen::handleTouch(nxui::Input& input) {
    if (!m_active || m_animating) return;
    if (modalActive()) {
        handleModalTouch(input);
        return;
    }

    nxui::Rect panel = panelRect();
    nxui::Rect tr = tabsRect(panel);
    nxui::Rect cr = contentRect(panel);
    // Always offer the hook (Customize sticky sub-tabs use it without a
    // custom shelf layout). Subclasses no-op when the touch is irrelevant.
    if (handleCustomTouch(input, panel, tr, cr))
        return;
    if (handleContentStickyHeaderTouch(input, cr))
        return;

    constexpr float kContentTopPad = 16.f;
    const float listTopPad = contentListTopPad();
    constexpr float kCardInsetX = 16.f;
    constexpr float kCardInsetY = 1.f;
    auto rowInsetY = [](ItemType type) {
        if (type == ItemType::Section) return 1.f;
        if (type == ItemType::InfoDeck) return 4.f;
        return kCardInsetY;
    };
    auto rowShrink = [](ItemType type) {
        if (type == ItemType::Section) return 2.f;
        if (type == ItemType::InfoDeck) return 8.f;
        return 2.f;
    };

    auto clampScrollTarget = [this, &cr, listTopPad](float value) {
        const float viewH = std::max(1.f, cr.height - contentStickyHeaderHeight());
        float maxScroll = std::max(0.f, contentTotalHeight() + listTopPad - viewH + 20.f);
        return std::clamp(value, 0.f, maxScroll);
    };

    auto findContentHit = [this, &cr, listTopPad](float tx, float ty) {
        if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
            return -1;
        // Touches on the sticky header are handled separately.
        if (contentStickyHeaderHeight() > 0.5f
            && ty < cr.y + contentStickyHeaderHeight())
            return -1;

        auto& items = m_tabs[m_tabIndex].items;
        std::vector<ContentItemLayout> layout;
        computeContentLayout(cr, layout);
        const float baseY = cr.y + listTopPad - m_scrollY;
        int focusIdx = 0;
        for (int i = 0; i < (int)items.size() && i < (int)layout.size(); ++i) {
            if (itemFocusable(items[i])) {
                nxui::Rect itemRect = layout[i].rect;
                itemRect.y += baseY;
                bool visible = itemRect.y < cr.bottom() && itemRect.bottom() > cr.y;
                if (visible && itemRect.contains(tx, ty))
                    return focusIdx;
                ++focusIdx;
            }
        }
        return -1;
    };

    auto contentRowRect = [this, &cr, listTopPad](int focusIdx) {
        if (focusIdx < 0 || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};

        std::vector<ContentItemLayout> layout;
        computeContentLayout(cr, layout);
        const int rawIdx = rawIndexFromFocusable(focusIdx);
        if (rawIdx < 0 || rawIdx >= (int)layout.size())
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};
        nxui::Rect cardRect = layout[rawIdx].rect;
        cardRect.y += cr.y + listTopPad - m_scrollY;
        return cardRect;
    };

    auto sliderTrackRect = [this, &contentRowRect](int focusIdx) {
        if (focusIdx < 0)
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};

        int rawIdx = rawIndexFromFocusable(focusIdx);
        auto& item = m_tabs[m_tabIndex].items[rawIdx];
        if (item.type != ItemType::Slider)
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};

        nxui::Rect rowRect = contentRowRect(focusIdx);
        float rightW = std::max(170.f, rowRect.width * 0.42f);
        float trackW = std::clamp(rightW - 44.f - 10.f, 110.f, 260.f);
        float trackX = rowRect.right() - rightW;
        float trackY = rowRect.y + (rowRect.height - 12.f) * 0.5f;
        return nxui::Rect{trackX, trackY, trackW, 12.f};
    };

    auto contentControlRect = [this, &contentRowRect, &sliderTrackRect](int focusIdx) {
        if (focusIdx < 0 || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};

        int rawIdx = rawIndexFromFocusable(focusIdx);
        auto& item = m_tabs[m_tabIndex].items[rawIdx];
        nxui::Rect rowRect = contentRowRect(focusIdx);
        switch (item.type) {
            case ItemType::Toggle: {
                constexpr float kTrackW = 64.f;
                constexpr float kTrackH = 32.f;
                return nxui::Rect{
                    rowRect.right() - kTrackW,
                    rowRect.y + (rowRect.height - kTrackH) * 0.5f,
                    kTrackW,
                    kTrackH
                }.expanded(10.f);
            }
            case ItemType::Slider:
                return sliderTrackRect(focusIdx).expanded(18.f);
            case ItemType::Selector: {
                float w = std::max(210.f, rowRect.width * 0.48f);
                float h = std::max(38.f, rowRect.height - 14.f);
                return nxui::Rect{
                    rowRect.right() - w,
                    rowRect.y + (rowRect.height - h) * 0.5f,
                    w,
                    h
                }.expanded(10.f);
            }
            default:
                return nxui::Rect{0.f, 0.f, 0.f, 0.f};
        }
    };

    auto applySliderDrag = [this, &sliderTrackRect](int focusIdx, float tx) {
        if (focusIdx < 0)
            return false;

        nxui::Rect track = sliderTrackRect(focusIdx);
        if (track.width <= 0.f)
            return false;

        int rawIdx = rawIndexFromFocusable(focusIdx);
        auto& item = m_tabs[m_tabIndex].items[rawIdx];

        constexpr float kKnobW = 18.f;
        float newValue = (tx - track.x - kKnobW * 0.5f) / std::max(1.f, track.width - kKnobW);
        newValue = quantizeSliderValue(item, newValue);
        if (std::abs(newValue - item.floatVal) < 0.0001f)
            return true;

        bool increasing = newValue > item.floatVal;
        item.floatVal = newValue;
        item.anim01 = newValue;
        if (item.onChange) item.onChange(item);
        if (m_sliderSfxCb) m_sliderSfxCb(increasing);
        return true;
    };

    auto dropdownRect = [this, &cr]() {
        DropdownGeom geom = layoutDropdown(cr);
        if (!geom.valid)
            return nxui::Rect{0.f, 0.f, 0.f, 0.f};
        m_dropdownVisible = geom.visible;
        return nxui::Rect{geom.ctrlX, geom.dy, geom.ctrlW, geom.listH};
    };

    auto dropdownIndexAt = [this, &dropdownRect](float tx, float ty) {
        if (!m_dropdownOpen || m_dropdownRawIdx < 0 || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
            return -1;

        auto& items = m_tabs[m_tabIndex].items;
        if (m_dropdownRawIdx >= (int)items.size())
            return -1;

        auto& item = items[m_dropdownRawIdx];
        int total = (int)item.options.size();
        nxui::Rect dropRect = dropdownRect();
        int visible = dropdownVisibleCount(total);
        if (total <= 0 || visible <= 0)
            return -1;

        if (!dropRect.expanded(18.f).contains(tx, ty))
            return -1;

        float visualStart = 0.f;
        if (total > visible)
            visualStart = std::clamp(m_dropdownVisualStart, 0.f, (float)(total - visible));
        int start = std::clamp((int)std::floor(visualStart), 0, std::max(0, total - visible));
        float rowOffset = (float)start - visualStart;

        constexpr float optH = 46.f;
        float localY = std::clamp(ty - dropRect.y - 9.f, 0.f, optH * (float)visible - 0.001f);
        int idx = start + (int)std::floor(localY / optH - rowOffset);
        return std::clamp(idx, 0, total - 1);
    };

    constexpr float kTapThreshold = 20.f;
    constexpr float kPanThreshold = 6.f;

    if (input.touchDown()) {
        if (m_ignoreInitialTouchRelease)
            m_ignoreInitialTouchRelease = false;

        float tx = input.touchX();
        float ty = input.touchY();
        m_touchTarget = TouchTarget::None;
        m_touchHitIndex = -1;
        m_touchTabBranch = false;
        m_touchOnSelected = false;
        m_touchDirectControl = false;
        m_touchStartX = tx;
        m_touchStartY = ty;
        m_touchStartScroll = m_scrollY;
        m_touchStartDropdownVisualStart = m_dropdownVisualStart;
        m_touchScrolling = false;
        m_touchDraggingSlider = false;

        if (m_dropdownOpen && m_dropdownRawIdx >= 0 && m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
            auto& items = m_tabs[m_tabIndex].items;
            if (m_dropdownRawIdx < (int)items.size()) {
                nxui::Rect dropRect = dropdownRect();
                if (dropRect.contains(tx, ty)) {
                    m_touchTarget = TouchTarget::Dropdown;
                    int idx = dropdownIndexAt(tx, ty);
                    m_touchHitIndex = idx;
                    m_touchOnSelected = (idx == m_dropdownHover);
                    return;
                }
            }
        }

        if (tr.contains(tx, ty)) {
            m_touchTarget = TouchTarget::Tab;
            m_touchStartScroll = m_tabScrollY;
            m_touchTabBranch = false;
            int idx = -1;
            if (useTopTabRail() && m_tabBar) {
                if (tabBranchHitTest(tx, ty, idx)) {
                    m_touchTabBranch = true;
                } else {
                    const int slotCount = topRailSlotCount();
                    const auto& tabChildren = m_tabBar->children();
                    for (int i = 0; i < (int)tabChildren.size() && i < slotCount; ++i) {
                        if (tabChildren[i]->rect().contains(tx, ty)) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx < 0 && slotCount > 0) {
                        const float gap = useIconOnlyTopTabs() ? 4.f : 8.f;
                        const float inset = 14.f;
                        const float avail = std::max(0.f, tr.width - inset * 2.f
                            - gap * static_cast<float>(std::max(0, slotCount - 1)));
                        const float tabW = avail / static_cast<float>(std::max(1, slotCount));
                        idx = (int)((tx - tr.x - inset) / std::max(1.f, tabW + gap));
                        idx = std::clamp(idx, 0, slotCount - 1);
                    }
                }
            } else if (railUsesPeerSlots() && m_tabBar) {
                const int slotCount = topRailSlotCount();
                const auto& tabChildren = m_tabBar->children();
                for (int i = 0; i < (int)tabChildren.size() && i < slotCount; ++i) {
                    if (tabChildren[i]->rect().contains(tx, ty)) {
                        idx = i;
                        break;
                    }
                }
                if (idx < 0 && slotCount > 0) {
                    idx = (int)((ty - tr.y + m_tabScrollY - 14.f) / kTabRowHeight);
                    idx = std::clamp(idx, 0, slotCount - 1);
                }
            } else {
                float cursorY = tr.y + 14.f - m_tabScrollY;
                float tabH = kTabRowHeight - 10.f;
                for (int i = 0; i < (int)m_tabs.size(); ++i) {
                    if (ty >= cursorY && ty < cursorY + tabH) {
                        idx = i;
                        break;
                    }
                    cursorY += tabH + 10.f;
                    const float extra = tabBranchExtraHeight(i);
                    if (extra > 0.5f) {
                        if (ty >= cursorY && ty < cursorY + extra) {
                            idx = i;
                            m_touchTabBranch = true;
                            break;
                        }
                        cursorY += extra;
                    }
                }
                if (idx < 0) {
                    idx = (int)((ty - tr.y + m_tabScrollY - 14.f) / kTabRowHeight);
                    idx = std::clamp(idx, 0, (int)m_tabs.size() - 1);
                }
            }
            m_touchHitIndex = idx;
            if (useTopTabRail() || railUsesPeerSlots()) {
                m_touchOnSelected = (idx == topRailFocusIndex()
                    && m_focusArea == FocusArea::Tabs);
            } else {
                m_touchOnSelected = (idx == m_tabIndex && m_focusArea == FocusArea::Tabs
                    && m_touchTabBranch == tabBranchConsumesFocus());
            }
            return;
        }

        if (cr.contains(tx, ty) && m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
            m_touchTarget = TouchTarget::Content;
            m_touchHitIndex = findContentHit(tx, ty);
            m_touchOnSelected = (m_touchHitIndex >= 0
                && m_touchHitIndex == m_contentIdx
                && m_focusArea == FocusArea::Content);

            if (m_touchHitIndex >= 0) {
                nxui::Rect controlRect = contentControlRect(m_touchHitIndex);
                if (controlRect.width > 0.f && controlRect.contains(tx, ty)) {
                    m_touchDirectControl = m_touchOnSelected;
                }

                if (m_touchDirectControl) {
                    int rawIdx = rawIndexFromFocusable(m_touchHitIndex);
                    auto& item = m_tabs[m_tabIndex].items[rawIdx];
                    if (item.type == ItemType::Slider) {
                        m_touchDraggingSlider = true;
                        applySliderDrag(m_touchHitIndex, tx);
                    }
                } else if (m_touchOnSelected) {
                    nxui::Rect track = sliderTrackRect(m_touchHitIndex);
                    if (track.width > 0.f && track.expanded(12.f).contains(tx, ty)) {
                        m_touchDraggingSlider = true;
                        applySliderDrag(m_touchHitIndex, tx);
                    }
                }
            }
            return;
        }
    }

    if (input.isTouching()) {
        float tx = input.touchX();
        float ty = input.touchY();
        float dx = std::abs(tx - m_touchStartX);
        float dy = std::abs(ty - m_touchStartY);

        if (m_touchTarget == TouchTarget::None && cr.contains(tx, ty)) {
            m_touchTarget = TouchTarget::Content;
            m_touchHitIndex = -1;
            m_touchOnSelected = false;
            m_touchDirectControl = false;
            m_touchStartX = tx;
            m_touchStartY = ty;
            m_touchStartScroll = m_scrollY;
            m_touchScrolling = true;
        }

        if (m_touchTarget == TouchTarget::Tab) {
            if (!useTopTabRail()) {
                if (!m_touchScrolling && dy > kPanThreshold && dy > dx) {
                    m_touchScrolling = true;
                    m_touchStartY = ty;
                    m_touchStartScroll = m_tabScrollY;
                }
                if (m_touchScrolling) {
                    const float totalHeight = tabRailContentHeight();
                    const float maxScroll = std::max(0.f, totalHeight - tr.height);
                    const float next = std::clamp(
                        m_touchStartScroll - (ty - m_touchStartY), 0.f, maxScroll);
                    m_tabScrollTarget = next;
                    m_tabScrollY = next;
                }
            }
        } else if (m_touchTarget == TouchTarget::Content) {
            if (m_touchDraggingSlider && m_touchHitIndex >= 0) {
                applySliderDrag(m_touchHitIndex, tx);
            } else {
                if (!m_touchScrolling
                    && (dx > kPanThreshold || dy > kPanThreshold)
                    && dy > dx) {
                    m_touchDirectControl = false;
                    m_touchScrolling = true;
                    m_touchStartX = tx;
                    m_touchStartY = ty;
                    m_touchStartScroll = m_scrollY;
                }

                if (m_touchScrolling) {
                    float nextScroll = clampScrollTarget(m_touchStartScroll - (ty - m_touchStartY));
                    m_scrollTarget = nextScroll;
                    m_scrollY = nextScroll;
                }
            }
        } else if (m_touchTarget == TouchTarget::Dropdown) {
            auto& items = m_tabs[m_tabIndex].items;
            int count = (m_dropdownRawIdx >= 0 && m_dropdownRawIdx < (int)items.size())
                ? (int)items[m_dropdownRawIdx].options.size()
                : 0;
            if (count > 0) {
                if (!m_touchScrolling
                    && (dx > kPanThreshold || dy > kPanThreshold)
                    && dy > dx) {
                    m_touchScrolling = true;
                    m_touchStartX = tx;
                    m_touchStartY = ty;
                    m_touchStartDropdownVisualStart = m_dropdownVisualStart;
                }

                if (m_touchScrolling) {
                    int visible = dropdownVisibleCount(count);
                    float maxStart = (float)std::max(0, count - visible);
                    m_dropdownVisualStart = std::clamp(
                        m_touchStartDropdownVisualStart - (ty - m_touchStartY) / 46.f,
                        0.f,
                        maxStart);
                    int idx = dropdownIndexAt(tx, ty);
                    if (idx >= 0 && idx != m_dropdownHover) {
                        setDropdownHover(idx);
                        if (m_navSfxCb) m_navSfxCb();
                    }
                    return;
                }
            }

            if (!m_touchScrolling) {
                int idx = dropdownIndexAt(tx, ty);
                if (idx >= 0 && idx != m_touchHitIndex) {
                    if (idx != m_dropdownHover) {
                        setDropdownHover(idx);
                        if (m_navSfxCb) m_navSfxCb();
                    }
                }
            }
        }
    }

    if (input.touchUp()) {
        if (m_ignoreInitialTouchRelease) {
            m_ignoreInitialTouchRelease = false;
            m_touchTarget = TouchTarget::None;
            m_touchHitIndex = -1;
            m_touchOnSelected = false;
            m_touchDirectControl = false;
            m_touchScrolling = false;
            m_touchDraggingSlider = false;
            return;
        }

        float dx = std::abs(input.touchDeltaX());
        float dy = std::abs(input.touchDeltaY());
        bool dragged = m_touchScrolling || m_touchDraggingSlider
            || dx >= kTapThreshold || dy >= kTapThreshold;

        if (!dragged) {
            switch (m_touchTarget) {
            case TouchTarget::Tab:
                if ((useTopTabRail() || railUsesPeerSlots()) && m_touchHitIndex >= 0
                    && m_touchHitIndex < topRailSlotCount()) {
                    if (m_touchOnSelected) {
                        if (usesCustomContentLayout() || focusableCount() > 0) {
                            m_focusArea = FocusArea::Content;
                            m_contentIdx = 0;
                            scrollToFocused();
                            if (m_navSfxCb) m_navSfxCb();
                        }
                    } else {
                        activateTopRailSlot(m_touchHitIndex);
                        if (m_navSfxCb) m_navSfxCb();
                    }
                } else if (m_touchHitIndex >= 0 && m_touchHitIndex < (int)m_tabs.size()) {
                    if (m_touchTabBranch) {
                        m_focusArea = FocusArea::Tabs;
                        if (m_tabIndex != m_touchHitIndex) {
                            m_tabSwitchDir = (m_touchHitIndex > m_tabIndex) ? 1 : -1;
                            m_tabIndex = m_touchHitIndex;
                            m_contentIdx = 0;
                            m_scrollY = 0;
                            m_scrollTarget = 0;
                            m_tabReveal.setImmediate(1.f);
                            m_tabAccentW.setImmediate(3.f);
                            m_contentSlideAnim.setImmediate(0.f);
                            m_contentSlideAnim.set(1.f, 0.20f, nxui::Easing::outCubic);
                            m_contentStaggerT = 0.f;
                            closeDropdown(false);
                            rebuildContentItems();
                            ensureSelectedTabVisible();
                        }
                        if (onTabRailBranchActivated(m_touchHitIndex)) {
                            if (m_activateSfxCb) m_activateSfxCb();
                        } else if (m_navSfxCb) {
                            m_navSfxCb();
                        }
                    } else if (m_touchOnSelected) {
                        if (usesCustomContentLayout() || focusableCount() > 0) {
                            m_focusArea = FocusArea::Content;
                            m_contentIdx = 0;
                            scrollToFocused();
                            if (m_navSfxCb) m_navSfxCb();
                        }
                    } else {
                        m_focusArea = FocusArea::Tabs;
                        if (m_tabIndex != m_touchHitIndex) {
                            m_tabSwitchDir = (m_touchHitIndex > m_tabIndex) ? 1 : -1;
                            m_tabIndex = m_touchHitIndex;
                            m_contentIdx = 0;
                            m_scrollY = 0;
                            m_scrollTarget = 0;
                            m_tabReveal.setImmediate(1.f);
                            m_tabAccentW.setImmediate(3.f);
                            m_contentSlideAnim.setImmediate(0.f);
                            m_contentSlideAnim.set(1.f, 0.20f, nxui::Easing::outCubic);
                            m_contentStaggerT = 0.f;
                            closeDropdown(false);
                            rebuildContentItems();
                            ensureSelectedTabVisible();
                        }
                        onTabRailParentActivated(m_touchHitIndex);
                        if (m_navSfxCb) m_navSfxCb();
                    }
                }
                break;

            case TouchTarget::Content:
                if (m_touchHitIndex >= 0 && m_touchHitIndex < focusableCount()) {
                    if (m_touchDirectControl) {
                        m_focusArea = FocusArea::Content;
                        m_contentIdx = m_touchHitIndex;
                        scrollToFocused();

                        int rawIdx = rawIndexFromFocusable(m_touchHitIndex);
                        auto& item = m_tabs[m_tabIndex].items[rawIdx];
                        if (item.type == ItemType::Toggle) {
                            if (!item.enabled)
                                break;
                            item.boolVal = !item.boolVal;
                            item.anim01 = item.boolVal ? 1.f : 0.f;
                            if (item.onChange) item.onChange(item);
                            if (m_toggleSfxCb && !item.suppressToggleSfx) m_toggleSfxCb(item.boolVal);
                        } else if (item.type == ItemType::Choice
                                   || item.type == ItemType::Selector) {
                            onPressA();
                        } else if (item.type == ItemType::Action) {
                            const int hitFocus = item.actionFocusAtPoint(
                                input.touchX(), input.touchY());
                            if (hitFocus != 0) {
                                item.actionButtonFocus = hitFocus;
                                if (hitFocus == 2) item.onTertiary(item);
                                else item.onSecondary(item);
                                if (m_activateSfxCb) m_activateSfxCb();
                            } else {
                                item.actionButtonFocus = 0;
                                onPressA();
                            }
                        }
                    } else if (m_touchOnSelected) {
                        int rawIdx = rawIndexFromFocusable(m_touchHitIndex);
                        auto& item = m_tabs[m_tabIndex].items[rawIdx];
                        const int hitFocus = item.type == ItemType::Action
                            ? item.actionFocusAtPoint(input.touchX(), input.touchY()) : 0;
                        if (hitFocus != 0) {
                            item.actionButtonFocus = hitFocus;
                            if (hitFocus == 2) item.onTertiary(item);
                            else item.onSecondary(item);
                            if (m_activateSfxCb) m_activateSfxCb();
                        } else {
                            if (item.type == ItemType::Action)
                                item.actionButtonFocus = 0;
                            onPressA();
                        }
                    } else {
                        m_focusArea = FocusArea::Content;
                        m_contentIdx = m_touchHitIndex;
                        scrollToFocused();
                        if (m_navSfxCb) m_navSfxCb();
                    }
                }
                break;

            case TouchTarget::Dropdown:
                if (m_touchHitIndex >= 0) {
                    if (m_dropdownRawIdx >= 0 && m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
                        auto& items = m_tabs[m_tabIndex].items;
                        if (m_dropdownRawIdx < (int)items.size()) {
                            auto& sel = items[m_dropdownRawIdx];
                            int count = std::max(1, (int)sel.options.size());
                            int releasedIdx = dropdownIndexAt(input.touchX(), input.touchY());
                            if (releasedIdx < 0)
                                break;
                            int picked = std::clamp(releasedIdx, 0, count - 1);
                            if (m_touchOnSelected && picked == m_dropdownHover) {
                                sel.intVal = picked;
                                m_dropdownPreviewing = false;
                                if (sel.onChange) sel.onChange(sel);
                                if (m_activateSfxCb) m_activateSfxCb();
                                closeDropdown(true);
                            } else {
                                setDropdownHover(picked);
                                if (m_navSfxCb) m_navSfxCb();
                            }
                        }
                    }
                }
                break;

            case TouchTarget::None:
                if (m_dropdownOpen) {
                    closeDropdown(true);
                } else if (!panel.contains(input.touchX(), input.touchY())) {
                    hide();
                }
                break;
            }
        }

        m_touchTarget = TouchTarget::None;
        m_touchHitIndex = -1;
        m_touchOnSelected = false;
        m_touchDirectControl = false;
        m_touchScrolling = false;
        m_touchDraggingSlider = false;
    }
}

void TabbedOverlayScreen::onContentUpdate(float dt) {
    if (m_deferredRefresh) {
        m_deferredRefresh = false;
        refreshTranslations();
    }

    if (m_animating) {
        m_animT += dt / kAnimDuration;
        if (m_animT >= 1.f) {
            m_animT = 1.f;
            m_animating = false;
            if (!m_showing) {
                m_active = false;
                syncPanelState(0.f);
                setVisible(false);
                if (m_closedCb) m_closedCb();
                return;
            }
        }
    }

    syncPanelState(visibilityProgress());

    m_scrollY += (m_scrollTarget - m_scrollY) * std::min(1.f, dt * 14.f);
    if (!m_tabs.empty() && !useTopTabRail()) {
        const nxui::Rect tr = tabsRect();
        const float totalHeight = tabRailContentHeight();
        const float maxTabScroll = std::max(0.f, totalHeight - tr.height);
        // Clamp only — do not re-center on the selected tab every frame.
        // That locked scroll when About was selected (could not swipe back up).
        m_tabScrollTarget = std::clamp(m_tabScrollTarget, 0.f, maxTabScroll);
        m_tabScrollY += (m_tabScrollTarget - m_tabScrollY) * std::min(1.f, dt * 16.f);
    } else {
        m_tabScrollY = 0.f;
        m_tabScrollTarget = 0.f;
    }
    m_uiTime += dt;

    // Drive item widgets (loading cube, progress spinners, …). Settings overlays
    // are not in the activity root tree, so we tick them explicitly.
    if (m_tabContent)
        m_tabContent->update(dt);
    if (m_tabBar)
        m_tabBar->update(dt);

    if (m_active && !m_animating && m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
        auto& tab = m_tabs[m_tabIndex];
        if (tab.onUpdate) tab.onUpdate(tab, *this);
    }

    updateCustomContent(dt);

    {
        const float peekTarget = focusedItemPeeksBackground() ? 1.f : 0.f;
        if (std::abs(m_backgroundPeek.target() - peekTarget) > 0.001f)
            m_backgroundPeek.set(peekTarget, 0.28f, nxui::Easing::outCubic);
        m_backgroundPeek.update(dt);
    }

    m_focusCursor.update(dt);
    m_tabReveal.update(std::min(dt, 0.03f));
    m_dropdownAnim.update(dt);
    if ((m_dropdownOpen || m_dropdownClosing)
        && !(m_touchTarget == TouchTarget::Dropdown && m_touchScrolling)
        && m_dropdownRawIdx >= 0
        && m_tabIndex >= 0
        && m_tabIndex < (int)m_tabs.size()
        && m_dropdownRawIdx < (int)m_tabs[m_tabIndex].items.size()) {
        auto& item = m_tabs[m_tabIndex].items[m_dropdownRawIdx];
        int total = (int)item.options.size();
        DropdownGeom geom = layoutDropdown(contentRect());
        if (geom.valid)
            m_dropdownVisible = geom.visible;
        int visible = dropdownVisibleCount(total);
        float targetStart = 0.f;
        if (total > visible)
            targetStart = (float)std::clamp(m_dropdownHover - visible / 2, 0, total - visible);
        m_dropdownVisualStart += (targetStart - m_dropdownVisualStart) * std::min(1.f, dt * 18.f);
        if (std::abs(targetStart - m_dropdownVisualStart) < 0.001f)
            m_dropdownVisualStart = targetStart;
    }
    if (m_dropdownClosing && m_dropdownAnim.value() <= 0.01f) {
        m_dropdownClosing = false;
        m_dropdownRawIdx = -1;
        m_dropdownAnim.setImmediate(0.f);
    }
    m_trackToastAnim.update(dt);
    m_contentSlideAnim.update(std::min(dt, 0.03f));
    if (m_contentStaggerT < kContentStaggerDone)
        m_contentStaggerT += std::min(dt, 0.03f);
    m_tabAccentW.update(std::min(dt, 0.03f));

    if (m_trackToastHold > 0.f) {
        m_trackToastHold -= dt;
        if (m_trackToastHold <= 0.f) {
            m_trackToastHold = 0.f;
            if (!m_trackToastFading) {
                m_trackToastAnim.set(0.f, 0.35f, nxui::Easing::outCubic);
                m_trackToastFading = true;
            }
        }
    }

    if (m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
        auto& items = m_tabs[m_tabIndex].items;
        for (auto& item : items) {
            if (item.type == ItemType::Toggle || item.type == ItemType::Choice) {
                float target = item.boolVal ? 1.f : 0.f;
                item.anim01 += (target - item.anim01) * std::min(1.f, dt * 14.f);
                if (std::abs(target - item.anim01) < 0.0015f)
                    item.anim01 = target;
            } else if (item.type == ItemType::Slider) {
                float target = std::clamp(item.floatVal, 0.f, 1.f);
                item.anim01 += (target - item.anim01) * std::min(1.f, dt * 18.f);
                if (std::abs(target - item.anim01) < 0.0015f)
                    item.anim01 = target;
            } else if (item.type == ItemType::Action) {
                float target = (m_trackToastAnim.value() > 0.05f) ? 1.f : 0.f;
                item.anim01 += (target - item.anim01) * std::min(1.f, dt * 16.f);
                if (std::abs(target - item.anim01) < 0.0015f)
                    item.anim01 = target;
            }
        }
        // Custom layouts (Theme Shop Installed/Community) use empty SettingItem
        // lists and their own focus model - do not yank Content back to Tabs.
        if (!usesCustomContentLayout()) {
            const int focusables = focusableCount();
            if (m_focusArea == FocusArea::Content && focusables > 0)
                m_contentIdx = std::clamp(m_contentIdx, 0, focusables - 1);
            else if (focusables <= 0 && m_focusArea == FocusArea::Content)
                m_focusArea = FocusArea::Tabs;
        }
    }
}
