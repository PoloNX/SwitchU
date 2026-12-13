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

    addDirectionAction(nxui::FocusDirection::UP, [this]() { moveSelection(-1); });
    addDirectionAction(nxui::FocusDirection::DOWN, [this]() { moveSelection(1); });
    addDirectionAction(nxui::FocusDirection::LEFT, [this]() {
        if (!m_active || m_selected < 0 ||
            m_selected >= static_cast<int>(m_items.size()))
            return;
        if (m_items[static_cast<std::size_t>(m_selected)].kind == Kind::Stepper)
            adjustStepper(-1);
        else
            activateSelected();
    });
    addDirectionAction(nxui::FocusDirection::RIGHT, [this]() {
        if (!m_active || m_selected < 0 ||
            m_selected >= static_cast<int>(m_items.size()))
            return;
        if (m_items[static_cast<std::size_t>(m_selected)].kind == Kind::Stepper)
            adjustStepper(+1);
        else
            activateSelected();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::A),
              [this]() { activateSelected(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::B),
              [this]() { cancel(); });
}

void HomeLayoutMenu::layoutPanel(const nxui::Rect& anchor) {
    const float titleBand = m_title.empty() ? 0.f : kTitleHeight + kItemGap;
    const int count = std::max(1, static_cast<int>(m_items.size()));
    const float panelHeight = kPanelPadding * 2.f + titleBand
        + count * kItemHeight
        + std::max(0, count - 1) * kItemGap;
    constexpr float kScreenPadding = 18.f;
    constexpr float kAnchorGap = 12.f;
    float x = anchor.x + (anchor.width - kPanelWidth) * 0.5f;
    x = std::clamp(x, kScreenPadding, m_canvasW - kScreenPadding - kPanelWidth);
    float y = anchor.y + anchor.height + kAnchorGap;
    if (y + panelHeight > m_canvasH - kScreenPadding)
        y = std::max(kScreenPadding, anchor.y - kAnchorGap - panelHeight);
    y = std::clamp(y, kScreenPadding, m_canvasH - kScreenPadding - panelHeight);
    setRect({x, y, kPanelWidth, panelHeight});
}

void HomeLayoutMenu::show(const nxui::Rect& anchor, std::string title,
                          std::vector<Item> items) {
    m_title = std::move(title);
    m_items = std::move(items);
    m_selected = m_items.empty() ? -1 : 0;
    m_anchor = anchor;
    m_touchItem = -1;
    m_touchStepperDir = 0;
    m_suppressOpenTouch = true;
    layoutPanel(anchor);

    if (m_theme) {
        // Match OverlayDialog: opaque panel so text stays readable over heroes.
        setBackingColor(m_theme->panelBase.withAlpha(1.f));
        setBaseColor(m_theme->panelBase.withAlpha(0.98f));
        setBorderColor(m_theme->panelBorder.withAlpha(0.70f));
        setHighlightColor(m_theme->panelHighlight.withAlpha(0.24f));
    }
    setAccessibilityLabel(m_title.empty() ? "Layout" : m_title);
    setAccessibilityRole("menu");
    setAccessibilityHint("Up and down to choose. A to change. B to close.");
    m_reveal.setImmediate(0.86f);
    m_reveal.set(1.f, 0.16f, nxui::Easing::outBack);
    m_active = true;
    setVisible(true);
}

void HomeLayoutMenu::refreshItems(std::vector<Item> items) {
    const int keep = m_selected;
    m_items = std::move(items);
    m_selected = m_items.empty() ? -1
        : std::clamp(keep, 0, static_cast<int>(m_items.size()) - 1);
    if (m_active)
        layoutPanel(m_anchor);
}

void HomeLayoutMenu::hide(bool notify) {
    if (!m_active && !isVisible()) return;
    m_active = false;
    setVisible(false);
    m_items.clear();
    if (notify && m_onClose) m_onClose();
}

void HomeLayoutMenu::moveSelection(int direction) {
    if (!m_active || m_items.empty()) return;
    const int count = static_cast<int>(m_items.size());
    m_selected = (m_selected + direction + count) % count;
    if (m_onNavigate) m_onNavigate();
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
    if (item.kind == Kind::Toggle) {
        item.boolVal = !item.boolVal;
        applyItemChange(m_selected);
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

void HomeLayoutMenu::cancel() {
    if (!m_active) return;
    hide();
}

nxui::Rect HomeLayoutMenu::itemRect(int index) const {
    const float titleBand = m_title.empty() ? 0.f : kTitleHeight + kItemGap;
    return {m_rect.x + kPanelPadding,
            m_rect.y + kPanelPadding + titleBand
                + index * (kItemHeight + kItemGap),
            m_rect.width - kPanelPadding * 2.f,
            kItemHeight};
}

nxui::Rect HomeLayoutMenu::stepperMinusRect(const nxui::Rect& row) const {
    const float size = 34.f;
    return {row.right() - 8.f - size * 2.f - 44.f,
            row.y + (row.height - size) * 0.5f, size, size};
}

nxui::Rect HomeLayoutMenu::stepperPlusRect(const nxui::Rect& row) const {
    const float size = 34.f;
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
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            const nxui::Rect row = itemRect(i);
            if (!row.expanded(4.f).contains(input.touchX(), input.touchY()))
                continue;
            m_touchItem = i;
            m_selected = i;
            if (m_items[static_cast<std::size_t>(i)].kind == Kind::Stepper) {
                if (stepperMinusRect(row).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = -1;
                else if (stepperPlusRect(row).expanded(4.f).contains(
                        input.touchX(), input.touchY()))
                    m_touchStepperDir = +1;
                else
                    m_touchStepperDir = 0;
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
            if (item.kind == Kind::Stepper) {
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
            {saved.x + kPanelPadding, divY, saved.width - kPanelPadding * 2.f, 1.f},
            secondary.withAlpha(0.28f * reveal));
    }

    nxui::Font* itemFont = m_smallFont ? m_smallFont : m_font;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        const auto& item = m_items[static_cast<std::size_t>(i)];
        const nxui::Rect row = itemRect(i);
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
                itemFont, primary.withAlpha(reveal), scale);
        }

        if (item.kind == Kind::Toggle) {
            const nxui::Rect track = toggleTrackRect(row);
            const nxui::Color onCol = accent.withAlpha(0.92f * reveal);
            const nxui::Color offCol = secondary.withAlpha(0.28f * reveal);
            renderer.drawRoundedRect(track, item.boolVal ? onCol : offCol,
                                     track.height * 0.5f);
            const float knob = track.height - 6.f;
            const float kx = item.boolVal
                ? track.right() - 3.f - knob
                : track.x + 3.f;
            renderer.drawRoundedRect({kx, track.y + 3.f, knob, knob},
                nxui::Color::white().withAlpha(0.94f * reveal), knob * 0.5f);
        } else {
            const nxui::Rect minus = stepperMinusRect(row);
            const nxui::Rect plus = stepperPlusRect(row);
            renderer.drawRoundedRect(minus, secondary.withAlpha(0.18f * reveal), 9.f);
            renderer.drawRoundedRect(plus, secondary.withAlpha(0.18f * reveal), 9.f);
            if (itemFont) {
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
                std::snprintf(buf, sizeof(buf), "%d", item.intVal);
                const nxui::Vec2 vz = itemFont->measure(buf);
                renderer.drawText(buf,
                    {(minus.right() + plus.x) * 0.5f - vz.x * 0.5f,
                     row.y + (row.height - vz.y) * 0.5f},
                    itemFont, primary.withAlpha(reveal), 1.f);
            }
        }
    }
}
