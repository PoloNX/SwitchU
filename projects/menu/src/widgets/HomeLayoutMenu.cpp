#include "HomeLayoutMenu.hpp"

#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

HomeLayoutMenu::HomeLayoutMenu() {
    setVisible(false);
    setFocusable(true);
    setFrameworkTouchEnabled(false);
    setTag("home_layout_menu");
    setCornerRadius(20.f);
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setLiquidGlassShaderEnabled(false);
    setBlurEnabled(false);
    setPanelOpacity(1.f);
    setBackingEnabled(true);
    setBackingColor({0.10f, 0.12f, 0.16f, 1.f});

    addDirectionAction(nxui::FocusDirection::UP, [this]() {
        if (m_stepperLocked)
            return;
        moveSelection(-1);
    });
    addDirectionAction(nxui::FocusDirection::DOWN, [this]() {
        if (m_stepperLocked)
            return;
        moveSelection(1);
    });
    addDirectionAction(nxui::FocusDirection::LEFT, [this]() {
        if (!m_active || m_selected < 0 ||
            m_selected >= static_cast<int>(m_items.size()))
            return;
        auto& item = m_items[static_cast<std::size_t>(m_selected)];
        if (item.kind == Kind::IconRow) {
            moveSelectionHorizontal(-1);
            return;
        }
        if (item.kind == Kind::DualStepper) {
            if (m_stepperLocked) {
                adjustDualStepper(m_dualHalf, -1);
                return;
            }
            if (m_dualHalf > 0) {
                m_dualHalf = 0;
                m_navCol = 0;
                if (m_onNavigate) m_onNavigate();
            }
            return;
        }
        if (columnCount() > 1) {
            moveSelectionHorizontal(-1);
            return;
        }
        if (item.kind == Kind::Stepper)
            adjustStepper(-1);
        else
            activateSelected();
    });
    addDirectionAction(nxui::FocusDirection::RIGHT, [this]() {
        if (!m_active || m_selected < 0 ||
            m_selected >= static_cast<int>(m_items.size()))
            return;
        auto& item = m_items[static_cast<std::size_t>(m_selected)];
        if (item.kind == Kind::IconRow) {
            moveSelectionHorizontal(+1);
            return;
        }
        if (item.kind == Kind::DualStepper) {
            if (m_stepperLocked) {
                adjustDualStepper(m_dualHalf, +1);
                return;
            }
            if (m_dualHalf < 1) {
                m_dualHalf = 1;
                m_navCol = 1;
                if (m_onNavigate) m_onNavigate();
            }
            return;
        }
        if (columnCount() > 1) {
            moveSelectionHorizontal(+1);
            return;
        }
        if (item.kind == Kind::Stepper)
            adjustStepper(+1);
        else
            activateSelected();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::A), [this]() {
        if (m_stepperLocked) {
            setStepperLocked(false);
            if (m_onActivate) m_onActivate();
            return;
        }
        activateSelected();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::B), [this]() {
        if (m_stepperLocked) {
            setStepperLocked(false);
            if (m_onNavigate) m_onNavigate();
            return;
        }
        cancel();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::Plus), [this]() {
        if (!m_active || m_selected < 0
            || m_selected >= static_cast<int>(m_items.size()))
            return;
        auto& item = m_items[static_cast<std::size_t>(m_selected)];
        if (item.kind != Kind::IconRow)
            return;
        if (m_dualHalf < 0 || m_dualHalf >= static_cast<int>(item.icons.size()))
            return;
        // Copy first: options hides the menu, and hide must not destroy the
        // callback that is still running (Plus on a hidden system button).
        auto options = item.icons[static_cast<std::size_t>(m_dualHalf)].onOptions;
        if (options)
            options();
    });
}

bool HomeLayoutMenu::itemSpansFullWidth(int index) const {
    if (index < 0 || index >= static_cast<int>(m_items.size()))
        return false;
    const auto kind = m_items[static_cast<std::size_t>(index)].kind;
    return kind == Kind::DualStepper || kind == Kind::IconRow;
}

float HomeLayoutMenu::itemHeightFor(int index) const {
    (void)index;
    // IconRow matches Columns/Rows: one compact row, label left / chips right.
    return kItemHeight;
}

float HomeLayoutMenu::iconChipsRegionLeft(const nxui::Rect& row,
                                          const std::string& label) const {
    constexpr float kPad = 8.f;
    constexpr float kLabelGap = 12.f;
    if (label.empty() || !m_font)
        return row.x + kPad;
    const nxui::Vec2 measure = m_font->measure(label);
    // Match IconRow inline label scale band used in render().
    float scale = 0.82f;
    const float maxW = row.width * 0.55f;
    if (measure.x > 0.f && maxW > 8.f)
        scale = std::min(scale, maxW / measure.x);
    scale = std::clamp(scale, 0.70f, 0.86f);
    return row.x + 12.f + measure.x * scale + kLabelGap;
}

nxui::Rect HomeLayoutMenu::iconChipRect(const nxui::Rect& row, int chipIndex,
                                        int chipCount, float regionLeft) const {
    if (chipCount <= 0)
        return {};
    constexpr float kPad = 8.f;
    constexpr float kGap = 8.f;
    const float size = std::min(40.f, row.height - 10.f);
    const float total = chipCount * size + (chipCount - 1) * kGap;
    const float regionRight = row.right() - kPad;
    const float regionW = std::max(0.f, regionRight - regionLeft);
    float x = regionLeft + (regionW - total) * 0.5f;
    if (x < regionLeft)
        x = regionLeft;
    x += static_cast<float>(chipIndex) * (size + kGap);
    const float y = row.y + (row.height - size) * 0.5f;
    return {x, y, size, size};
}

int HomeLayoutMenu::columnCount() const {
    return static_cast<int>(m_items.size()) >= kTwoColThreshold ? 2 : 1;
}

int HomeLayoutMenu::visualRowForIndex(int index) const {
    const int cols = columnCount();
    int row = 0;
    int col = 0;
    auto advancePast = [&](int i) {
        if (itemSpansFullWidth(i) || cols <= 1) {
            // Full-width rows never share with a neighbor.
            if (col != 0) {
                col = 0;
                ++row;
            }
            ++row;
            col = 0;
            return;
        }
        ++col;
        if (col >= cols) {
            col = 0;
            ++row;
        }
    };
    for (int i = 0; i < index && i < static_cast<int>(m_items.size()); ++i)
        advancePast(i);
    // DualStepper / full-width items start on a fresh row if the prior cell
    // left an open column (otherwise they paint over Page arrows, etc.).
    if (index >= 0 && index < static_cast<int>(m_items.size())
        && itemSpansFullWidth(index) && col != 0) {
        ++row;
    }
    return row;
}

int HomeLayoutMenu::columnForIndex(int index) const {
    if (index < 0 || index >= static_cast<int>(m_items.size()))
        return 0;
    if (columnCount() <= 1 || itemSpansFullWidth(index))
        return -1;
    const int row = visualRowForIndex(index);
    int col = 0;
    for (int i = 0; i < index; ++i) {
        if (visualRowForIndex(i) == row && !itemSpansFullWidth(i))
            ++col;
    }
    return col;
}

int HomeLayoutMenu::indexOnRow(int row, int preferredCol) const {
    int fallback = -1;
    int only = -1;
    int countOnRow = 0;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (visualRowForIndex(i) != row)
            continue;
        ++countOnRow;
        only = i;
        if (itemSpansFullWidth(i))
            return i;
        if (fallback < 0)
            fallback = i;
        if (columnForIndex(i) == preferredCol)
            return i;
    }
    if (countOnRow == 1)
        return only;
    return fallback;
}

void HomeLayoutMenu::focusGridItem(int index, int preferredCol) {
    if (index < 0 || index >= static_cast<int>(m_items.size()))
        return;
    m_selected = index;
    m_stepperLocked = false;
    const auto kind = m_items[static_cast<std::size_t>(index)].kind;
    if (kind == Kind::DualStepper) {
        m_dualHalf = preferredCol > 0 ? 1 : 0;
        m_navCol = m_dualHalf;
    } else if (kind == Kind::IconRow) {
        const int n = static_cast<int>(
            m_items[static_cast<std::size_t>(index)].icons.size());
        m_dualHalf = n > 0 ? std::clamp(m_dualHalf, 0, n - 1) : 0;
    } else {
        m_dualHalf = 0;
        const int col = columnForIndex(index);
        m_navCol = col < 0 ? 0 : col;
    }
    if (m_onNavigate) m_onNavigate();
}

int HomeLayoutMenu::visualRowCount() const {
    if (m_items.empty())
        return 1;
    return visualRowForIndex(static_cast<int>(m_items.size()) - 1) + 1;
}

int HomeLayoutMenu::rowCount() const {
    return visualRowCount();
}

float HomeLayoutMenu::panelWidth() const {
    return columnCount() > 1 ? kPanelWidthDouble : kPanelWidthSingle;
}

void HomeLayoutMenu::layoutPanel(const nxui::Rect& anchor) {
    const float titleBand = m_title.empty() ? 0.f : kTitleHeight + kItemGap;
    float contentH = 0.f;
    const int n = static_cast<int>(m_items.size());
    for (int i = 0; i < n; ++i) {
        // Sum unique visual rows by measuring the first item of each row.
        bool firstInRow = true;
        for (int j = 0; j < i; ++j) {
            if (visualRowForIndex(j) == visualRowForIndex(i)) {
                firstInRow = false;
                break;
            }
        }
        if (!firstInRow)
            continue;
        if (contentH > 0.f)
            contentH += kItemGap;
        contentH += itemHeightFor(i);
    }
    const float width = panelWidth();
    const float panelHeight = kPanelPadding * 2.f + titleBand + contentH;
    constexpr float kScreenPadding = 18.f;
    constexpr float kAnchorGap = 12.f;
    float x = anchor.x + (anchor.width - width) * 0.5f;
    x = std::clamp(x, kScreenPadding, m_canvasW - kScreenPadding - width);
    float y = anchor.y + anchor.height + kAnchorGap;
    if (y + panelHeight > m_canvasH - kScreenPadding)
        y = std::max(kScreenPadding, anchor.y - kAnchorGap - panelHeight);
    y = std::clamp(y, kScreenPadding, m_canvasH - kScreenPadding - panelHeight);
    setRect({x, y, width, panelHeight});
}

void HomeLayoutMenu::show(const nxui::Rect& anchor, std::string title,
                          std::vector<Item> items) {
    m_title = std::move(title);
    m_items = std::move(items);
    m_selected = m_items.empty() ? -1 : 0;
    m_dualHalf = 0;
    m_navCol = 0;
    m_stepperLocked = false;
    m_anchor = anchor;
    m_touchItem = -1;
    m_touchStepperDir = 0;
    m_touchDualHalf = 0;
    m_suppressOpenTouch = true;
    layoutPanel(anchor);

    if (m_theme) {
        setBackingColor(m_theme->panelBase.withAlpha(1.f));
        setBaseColor(m_theme->panelBase.withAlpha(0.98f));
        setBorderColor(m_theme->panelBorder.withAlpha(0.70f));
        setHighlightColor(m_theme->panelHighlight.withAlpha(0.24f));
    }
    setAccessibilityLabel(m_title.empty() ? "Layout" : m_title);
    setAccessibilityRole("menu");
    setAccessibilityHint("Move like a grid. A to change. B to close.");
    m_reveal.setImmediate(0.86f);
    m_reveal.set(1.f, 0.16f, nxui::Easing::outBack);
    m_active = true;
    setVisible(true);
}

std::string HomeLayoutMenu::focusedIconCaption() const {
    if (!m_active || m_selected < 0
        || m_selected >= static_cast<int>(m_items.size()))
        return {};
    const auto& item = m_items[static_cast<std::size_t>(m_selected)];
    if (item.kind != Kind::IconRow || item.icons.empty())
        return {};
    if (m_dualHalf < 0 || m_dualHalf >= static_cast<int>(item.icons.size()))
        return {};
    return item.icons[static_cast<std::size_t>(m_dualHalf)].label;
}

void HomeLayoutMenu::refreshItems(std::vector<Item> items) {
    const int keep = m_selected;
    m_items = std::move(items);
    m_selected = m_items.empty() ? -1
        : std::clamp(keep, 0, static_cast<int>(m_items.size()) - 1);
    if (m_selected >= 0) {
        const auto kind = m_items[static_cast<std::size_t>(m_selected)].kind;
        if (kind == Kind::IconRow) {
            const int n = static_cast<int>(
                m_items[static_cast<std::size_t>(m_selected)].icons.size());
            m_dualHalf = n > 0 ? std::clamp(m_dualHalf, 0, n - 1) : 0;
        } else if (kind != Kind::DualStepper) {
            const int col = columnForIndex(m_selected);
            if (col >= 0)
                m_navCol = col;
        }
    }
    if (m_active)
        layoutPanel(m_anchor);
}

void HomeLayoutMenu::hide(bool notify) {
    if (!m_active && !isVisible()) return;
    m_active = false;
    m_stepperLocked = false;
    setVisible(false);
    // Keep m_items until the next show(). A/Plus on a hidden system chip
    // calls hide() from inside that chip's callback, then continues into
    // launch or options. Clearing here frees the running std::function.
    if (notify && m_onClose) m_onClose();
}

void HomeLayoutMenu::moveSelection(int direction) {
    if (!m_active || m_items.empty() || direction == 0) return;
    const int rows = visualRowCount();
    if (rows <= 0) return;
    const int curRow = visualRowForIndex(m_selected);
    int col = columnForIndex(m_selected);
    if (col < 0) {
        // Full-width rows: Columns/Rows keep their focused half as the column.
        // The system-button well keeps the column you arrived from.
        const auto kind = m_items[static_cast<std::size_t>(m_selected)].kind;
        col = (kind == Kind::DualStepper) ? (m_dualHalf > 0 ? 1 : 0) : m_navCol;
    } else {
        m_navCol = col;
    }
    int targetRow = curRow + (direction < 0 ? -1 : 1);
    if (targetRow < 0)
        targetRow = rows - 1;
    else if (targetRow >= rows)
        targetRow = 0;
    const int pick = indexOnRow(targetRow, col);
    if (pick < 0 || pick == m_selected)
        return;
    focusGridItem(pick, col);
}

void HomeLayoutMenu::moveSelectionHorizontal(int direction) {
    if (!m_active || m_items.empty()) return;
    auto& item = m_items[static_cast<std::size_t>(m_selected)];
    if (item.kind == Kind::IconRow && !item.icons.empty()) {
        const int n = static_cast<int>(item.icons.size());
        const int next = std::clamp(m_dualHalf + direction, 0, n - 1);
        if (next != m_dualHalf) {
            m_dualHalf = next;
            if (m_onNavigate) m_onNavigate();
        }
        return;
    }
    if (item.kind == Kind::DualStepper) {
        if (m_stepperLocked) {
            adjustDualStepper(m_dualHalf, direction);
            return;
        }
        if (direction < 0 && m_dualHalf > 0) {
            m_dualHalf = 0;
            m_navCol = 0;
            if (m_onNavigate) m_onNavigate();
            return;
        }
        if (direction > 0 && m_dualHalf < 1) {
            m_dualHalf = 1;
            m_navCol = 1;
            if (m_onNavigate) m_onNavigate();
        }
        return;
    }
    const int count = static_cast<int>(m_items.size());
    const int cols = columnCount();
    if (cols <= 1) {
        if (item.kind == Kind::Stepper)
            adjustStepper(direction);
        else
            activateSelected();
        return;
    }
    const int curRow = visualRowForIndex(m_selected);
    int best = -1;
    for (int i = 0; i < count; ++i) {
        if (i == m_selected || visualRowForIndex(i) != curRow)
            continue;
        if (itemSpansFullWidth(i))
            continue;
        if (direction < 0 && i < m_selected)
            best = (best < 0 || i > best) ? i : best;
        if (direction > 0 && i > m_selected)
            best = (best < 0 || i < best) ? i : best;
    }
    if (best >= 0) {
        m_selected = best;
        m_dualHalf = 0;
        const int col = columnForIndex(best);
        m_navCol = col < 0 ? 0 : col;
        if (m_onNavigate) m_onNavigate();
    }
    // Grid edges stay put. A still toggles the focused option.
}

void HomeLayoutMenu::applyItemChange(int index) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    auto& item = m_items[static_cast<std::size_t>(index)];
    if (item.onChange) item.onChange(item);
}

void HomeLayoutMenu::activateSelected() {
    if (!m_active || m_selected < 0 ||
        m_selected >= static_cast<int>(m_items.size())) return;
    auto& item = m_items[static_cast<std::size_t>(m_selected)];
    if (m_onActivate) m_onActivate();
    if (item.kind == Kind::IconRow) {
        if (m_dualHalf >= 0 && m_dualHalf < static_cast<int>(item.icons.size())) {
            auto activate = item.icons[static_cast<std::size_t>(m_dualHalf)].onActivate;
            if (activate)
                activate();
        }
        return;
    }
    if (item.kind == Kind::Toggle) {
        if (!item.enabled)
            return;
        item.boolVal = !item.boolVal;
        applyItemChange(m_selected);
    } else if (item.kind == Kind::DualStepper) {
        setStepperLocked(true);
    } else {
        adjustStepper(+1);
    }
}

void HomeLayoutMenu::adjustStepper(int delta) {
    if (!m_active || m_selected < 0 ||
        m_selected >= static_cast<int>(m_items.size())) return;
    auto& item = m_items[static_cast<std::size_t>(m_selected)];
    if (item.kind != Kind::Stepper) return;
    const int next = std::clamp(item.intVal + delta, item.intMin, item.intMax);
    if (next == item.intVal) return;
    item.intVal = next;
    if (m_onActivate) m_onActivate();
    applyItemChange(m_selected);
}

void HomeLayoutMenu::adjustDualStepper(int which, int delta) {
    if (!m_active || m_selected < 0 ||
        m_selected >= static_cast<int>(m_items.size())) return;
    auto& item = m_items[static_cast<std::size_t>(m_selected)];
    if (item.kind != Kind::DualStepper) return;
    if (which <= 0) {
        const int next = std::clamp(item.intVal + delta, item.intMin, item.intMax);
        if (next == item.intVal) return;
        item.intVal = next;
    } else {
        const int next = std::clamp(item.intVal2 + delta, item.intMin2, item.intMax2);
        if (next == item.intVal2) return;
        item.intVal2 = next;
    }
    if (m_onActivate) m_onActivate();
    applyItemChange(m_selected);
}

void HomeLayoutMenu::cancel() {
    if (!m_active) return;
    hide();
}

bool HomeLayoutMenu::dualStepperFocused() const {
    if (!m_active || m_selected < 0
        || m_selected >= static_cast<int>(m_items.size()))
        return false;
    return m_items[static_cast<std::size_t>(m_selected)].kind == Kind::DualStepper;
}

bool HomeLayoutMenu::stepperLocked() const {
    return m_active && m_stepperLocked && dualStepperFocused();
}

void HomeLayoutMenu::setStepperLocked(bool locked) {
    m_stepperLocked = locked && dualStepperFocused();
}

nxui::Rect HomeLayoutMenu::itemRect(int index) const {
    const float titleBand = m_title.empty() ? 0.f : kTitleHeight + kItemGap;
    const int cols = columnCount();
    const int row = visualRowForIndex(index);
    float y = m_rect.y + kPanelPadding + titleBand;
    for (int r = 0; r < row; ++r) {
        float rowH = kItemHeight;
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            if (visualRowForIndex(i) != r)
                continue;
            rowH = std::max(rowH, itemHeightFor(i));
        }
        y += rowH + kItemGap;
    }
    const float h = itemHeightFor(index);
    const float innerW = m_rect.width - kPanelPadding * 2.f;
    if (itemSpansFullWidth(index) || cols <= 1) {
        return {m_rect.x + kPanelPadding, y, innerW, h};
    }
    int col = 0;
    for (int i = 0; i < index; ++i) {
        if (visualRowForIndex(i) == row && !itemSpansFullWidth(i))
            ++col;
    }
    const float colW = (innerW - kColGap) * 0.5f;
    return {m_rect.x + kPanelPadding + col * (colW + kColGap), y, colW, h};
}

nxui::Rect HomeLayoutMenu::dualLeftWell(const nxui::Rect& row) const {
    const float gap = 8.f;
    const float w = (row.width - gap) * 0.5f;
    return {row.x, row.y, w, row.height};
}

nxui::Rect HomeLayoutMenu::dualRightWell(const nxui::Rect& row) const {
    const float gap = 8.f;
    const float w = (row.width - gap) * 0.5f;
    return {row.x + w + gap, row.y, w, row.height};
}

nxui::Rect HomeLayoutMenu::stepperMinusRect(const nxui::Rect& row) const {
    // Compact steppers leave room for an inline label in DualStepper half-wells.
    const float size = row.width < 220.f ? 28.f : 34.f;
    const float valueGap = row.width < 220.f ? 36.f : 44.f;
    return {row.right() - 8.f - size * 2.f - valueGap,
            row.y + (row.height - size) * 0.5f, size, size};
}

nxui::Rect HomeLayoutMenu::stepperPlusRect(const nxui::Rect& row) const {
    const float size = row.width < 220.f ? 28.f : 34.f;
    return {row.right() - 8.f - size,
            row.y + (row.height - size) * 0.5f, size, size};
}

nxui::Rect HomeLayoutMenu::toggleTrackRect(const nxui::Rect& row) const {
    constexpr float kW = 46.f;
    constexpr float kH = 26.f;
    return {row.right() - 10.f - kW, row.y + (row.height - kH) * 0.5f, kW, kH};
}

void HomeLayoutMenu::handleTouch(nxui::Input& input) {
    if (!m_active) return;

    if (m_suppressOpenTouch) {
        if (input.isTouching() || input.touchDown()) {
            if (input.touchUp() || !input.isTouching())
                m_suppressOpenTouch = false;
        } else {
            m_suppressOpenTouch = false;
        }
        return;
    }

    if (input.touchDown()) {
        m_touchItem = -1;
        m_touchStepperDir = 0;
        m_touchDualHalf = 0;
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            const nxui::Rect row = itemRect(i);
            if (!row.expanded(4.f).contains(input.touchX(), input.touchY()))
                continue;
            m_touchItem = i;
            m_selected = i;
            const int touchedCol = columnForIndex(i);
            if (touchedCol >= 0)
                m_navCol = touchedCol;
            auto& item = m_items[static_cast<std::size_t>(i)];
            if (item.kind == Kind::IconRow && !item.icons.empty()) {
                const float chipsRegion = iconChipsRegionLeft(row, item.label);
                const int n = static_cast<int>(item.icons.size());
                int hit = m_dualHalf;
                for (int c = 0; c < n; ++c) {
                    if (iconChipRect(row, c, n, chipsRegion).expanded(4.f).contains(
                            input.touchX(), input.touchY())) {
                        hit = c;
                        break;
                    }
                }
                m_dualHalf = std::clamp(hit, 0, n - 1);
                m_touchDualHalf = m_dualHalf;
            } else if (item.kind == Kind::DualStepper) {
                const nxui::Rect left = dualLeftWell(row);
                const nxui::Rect right = dualRightWell(row);
                m_touchDualHalf = right.expanded(4.f).contains(
                    input.touchX(), input.touchY()) ? 1 : 0;
                m_dualHalf = m_touchDualHalf;
                m_navCol = m_dualHalf;
                const nxui::Rect well = m_touchDualHalf ? right : left;
                if (stepperMinusRect(well).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = -1;
                else if (stepperPlusRect(well).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = +1;
            } else if (item.kind == Kind::Stepper) {
                if (stepperMinusRect(row).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = -1;
                else if (stepperPlusRect(row).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = +1;
            }
            break;
        }
    }
    if (!input.touchUp()) return;
    const float dx = input.touchDeltaX();
    const float dy = input.touchDeltaY();
    if (dx * dx + dy * dy <= 400.f) {
        if (m_touchItem >= 0 && m_touchItem < static_cast<int>(m_items.size())) {
            m_selected = m_touchItem;
            auto& item = m_items[static_cast<std::size_t>(m_touchItem)];
            if (item.kind == Kind::DualStepper) {
                m_dualHalf = m_touchDualHalf;
                if (m_touchStepperDir != 0)
                    adjustDualStepper(m_dualHalf, m_touchStepperDir);
            } else if (item.kind == Kind::Stepper) {
                if (m_touchStepperDir != 0)
                    adjustStepper(m_touchStepperDir);
            } else {
                activateSelected();
            }
        } else if (!m_rect.contains(input.touchX(), input.touchY())) {
            cancel();
        }
    }
    m_touchItem = -1;
    m_touchStepperDir = 0;
}

void HomeLayoutMenu::update(float dt) {
    if (!m_active) return;
    m_reveal.update(dt);
    nxui::GlassWidget::update(dt);
}

void HomeLayoutMenu::render(nxui::Renderer& renderer) {
    if (!m_active || !isVisible()) return;
    const float reveal = std::clamp(m_reveal.value(), 0.f, 1.f);
    const nxui::Rect saved = rect();
    const float width = saved.width * reveal;
    const float height = saved.height * reveal;
    setRect({saved.x + (saved.width - width) * 0.5f,
             saved.y + (saved.height - height) * 0.5f,
             width, height});
    nxui::GlassWidget::render(renderer);
    setRect(saved);

    const nxui::Color primary = m_theme ? m_theme->textPrimary : nxui::Color::white();
    const nxui::Color secondary = m_theme ? m_theme->textSecondary
        : nxui::Color(0.78f, 0.82f, 0.88f, 1.f);
    const nxui::Color accent = m_theme ? m_theme->cursorNormal
        : nxui::Color(0.35f, 0.75f, 1.f, 1.f);

    if (!m_title.empty() && m_font) {
        constexpr float kTitleScale = 0.62f;
        const nxui::Vec2 titleSz = m_font->measure(m_title);
        const float titleH = titleSz.y * kTitleScale;
        renderer.drawText(m_title,
            {saved.x + kPanelPadding + 6.f,
             saved.y + kPanelPadding + (kTitleHeight - titleH) * 0.35f},
            m_font, secondary.withAlpha(0.92f * reveal), kTitleScale);
        const float divY = saved.y + kPanelPadding + kTitleHeight - 2.f;
        renderer.drawRect(
            {saved.x + kPanelPadding, divY,
             saved.width - kPanelPadding * 2.f, 1.f},
            secondary.withAlpha(0.28f * reveal));
    }

    nxui::Font* itemFont = m_smallFont ? m_smallFont : m_font;
    auto drawStepperControls = [&](const nxui::Rect& well, int value) {
        const nxui::Rect minus = stepperMinusRect(well);
        const nxui::Rect plus = stepperPlusRect(well);
        renderer.drawRoundedRect(minus, secondary.withAlpha(0.18f * reveal), 9.f);
        renderer.drawRoundedRect(plus, secondary.withAlpha(0.18f * reveal), 9.f);
        if (!itemFont) return;
        const nxui::Vec2 mz = itemFont->measure("-");
        const nxui::Vec2 pz = itemFont->measure("+");
        renderer.drawText("-",
            {minus.x + (minus.width - mz.x) * 0.5f,
             minus.y + (minus.height - mz.y) * 0.5f},
            itemFont, primary.withAlpha(reveal), 1.f);
        renderer.drawText("+",
            {plus.x + (plus.width - pz.x) * 0.5f,
             plus.y + (plus.height - pz.y) * 0.5f},
            itemFont, primary.withAlpha(reveal), 1.f);
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d", value);
        const nxui::Vec2 vz = itemFont->measure(buf);
        renderer.drawText(buf,
            {(minus.right() + plus.x) * 0.5f - vz.x * 0.5f,
             well.y + (well.height - vz.y) * 0.5f},
            itemFont, primary.withAlpha(reveal), 1.f);
    };

    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        const auto& item = m_items[static_cast<std::size_t>(i)];
        const nxui::Rect row = itemRect(i);
        if (item.kind == Kind::IconRow) {
            renderer.drawRoundedRect(row, secondary.withAlpha(0.10f * reveal), 13.f);
            const int n = static_cast<int>(item.icons.size());
            const float chipsRegion = iconChipsRegionLeft(row, item.label);
            if (itemFont && !item.label.empty()) {
                const nxui::Vec2 measure = itemFont->measure(item.label);
                // Same scale band as Columns/Rows inline labels.
                float scale = 0.82f;
                const float maxW = chipsRegion - row.x - 16.f;
                if (measure.x > 0.f && maxW > 8.f)
                    scale = std::min(scale, maxW / measure.x);
                scale = std::clamp(scale, 0.70f, 0.86f);
                const float textHeight = measure.y * scale;
                renderer.drawText(item.label,
                    {row.x + 12.f, row.y + (row.height - textHeight) * 0.5f},
                    itemFont, primary.withAlpha(reveal), scale);
            }
            for (int c = 0; c < n; ++c) {
                const nxui::Rect chip = iconChipRect(row, c, n, chipsRegion);
                const bool focused = (i == m_selected && c == m_dualHalf);
                renderer.drawRoundedRect(chip, secondary.withAlpha(0.16f * reveal), 12.f);
                if (focused) {
                    renderer.drawRoundedRect(chip, accent.withAlpha(0.20f * reveal), 12.f);
                    renderer.drawRoundedRectOutline(chip, accent.withAlpha(0.95f * reveal),
                                                    12.f, 2.2f);
                }
                const auto& ic = item.icons[static_cast<std::size_t>(c)];
                if (ic.icon && ic.icon->valid()) {
                    const float pad = 6.f;
                    renderer.drawTextureRounded(
                        ic.icon,
                        {chip.x + pad, chip.y + pad,
                         chip.width - pad * 2.f, chip.height - pad * 2.f},
                        10.f, nxui::Color::white().withAlpha(reveal));
                }
            }
            continue;
        }

        if (item.kind == Kind::DualStepper) {
            const nxui::Rect left = dualLeftWell(row);
            const nxui::Rect right = dualRightWell(row);
            // One compact well: Columns + Rows share a single item row.
            renderer.drawRoundedRect(row, secondary.withAlpha(0.10f * reveal), 13.f);
            if (i == m_selected) {
                const nxui::Rect& well = m_dualHalf ? right : left;
                const float fill = m_stepperLocked ? 0.30f : 0.18f;
                const float stroke = m_stepperLocked ? 2.8f : 2.f;
                renderer.drawRoundedRect(well, accent.withAlpha(fill * reveal), 12.f);
                renderer.drawRoundedRectOutline(well, accent.withAlpha(0.92f * reveal),
                                                12.f, stroke);
            }
            auto drawInlineLabel = [&](const nxui::Rect& well, const std::string& text) {
                if (!itemFont || text.empty()) return;
                const nxui::Vec2 measure = itemFont->measure(text);
                // Keep Labels readable — shrink steppers (above) before crushing type.
                float scale = 0.82f;
                const float maxW = stepperMinusRect(well).x - well.x - 14.f;
                if (measure.x > 0.f && maxW > 8.f)
                    scale = std::min(scale, maxW / measure.x);
                scale = std::clamp(scale, 0.70f, 0.86f);
                const float textHeight = measure.y * scale;
                renderer.drawText(text,
                    {well.x + 12.f, well.y + (well.height - textHeight) * 0.5f},
                    itemFont, primary.withAlpha(reveal), scale);
            };
            drawInlineLabel(left, item.label);
            drawInlineLabel(right, item.label2.empty() ? item.label : item.label2);
            drawStepperControls(left, item.intVal);
            drawStepperControls(right, item.intVal2);
            continue;
        }

        if (i == m_selected) {
            renderer.drawRoundedRect(row, accent.withAlpha(0.18f * reveal), 13.f);
            renderer.drawRoundedRectOutline(row, accent.withAlpha(0.92f * reveal),
                                            13.f, 2.f);
        }
        if (itemFont) {
            const nxui::Vec2 measure = itemFont->measure(item.label);
            float scale = 0.86f;
            const float maxW = item.kind == Kind::Stepper
                ? stepperMinusRect(row).x - row.x - 16.f
                : toggleTrackRect(row).x - row.x - 16.f;
            if (measure.x > 0.f)
                scale = std::min(scale, maxW / measure.x);
            scale = std::max(0.52f, scale);
            const float textHeight = measure.y * scale;
            renderer.drawText(item.label,
                {row.x + 12.f, row.y + (row.height - textHeight) * 0.5f},
                itemFont, primary.withAlpha(reveal * (item.enabled ? 1.f : 0.42f)), scale);
        }

        if (item.kind == Kind::Toggle) {
            const float toggleReveal = reveal * (item.enabled ? 1.f : 0.42f);
            const nxui::Rect track = toggleTrackRect(row);
            const nxui::Color onCol = accent.withAlpha(0.92f * toggleReveal);
            const nxui::Color offCol = secondary.withAlpha(0.28f * toggleReveal);
            renderer.drawRoundedRect(track, item.boolVal ? onCol : offCol,
                                     track.height * 0.5f);
            const float knob = track.height - 6.f;
            const float kx = item.boolVal
                ? track.right() - 3.f - knob
                : track.x + 3.f;
            renderer.drawRoundedRect({kx, track.y + 3.f, knob, knob},
                nxui::Color::white().withAlpha(0.94f * toggleReveal), knob * 0.5f);
        } else {
            drawStepperControls(row, item.intVal);
        }
    }
}
