#include "PaletteCustomizeScreen.hpp"

#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPanelMargin = 32.f;
constexpr float kPanelRadius = 26.f;
constexpr float kTabWidth = 260.f;
constexpr float kTabRowHeight = 58.f;
constexpr float kTabRailInset = 14.f;
constexpr float kTabCardGap = 8.f;
constexpr float kInnerPad = 30.f;
constexpr float kLegendReserve = 52.f;

bool hit(const nxui::Rect& r, float x, float y) {
    return x >= r.x && x <= r.right() && y >= r.y && y <= r.bottom();
}

void getSlotHsl(const ThemeColorSet& c, int index, float& h, float& s, float& l) {
    switch (std::clamp(index, 0, 4)) {
    case 0:
        if (c.cursorH >= 0.f && c.cursorS >= 0.f && c.cursorL >= 0.f) {
            h = c.cursorH; s = c.cursorS; l = c.cursorL;
        } else {
            h = c.accentH; s = c.accentS; l = c.accentL;
        }
        break;
    case 1: h = c.accentH; s = c.accentS; l = c.accentL; break;
    case 2: h = c.bgH; s = c.bgS; l = c.bgL; break;
    case 3: h = c.bgAccH; s = c.bgAccS; l = c.bgAccL; break;
    default: h = c.shapeH; s = c.shapeS; l = c.shapeL; break;
    }
}

void setSlotHsl(ThemeColorSet& c, int index, float h, float s, float l) {
    h = std::clamp(h, 0.f, 1.f);
    s = std::clamp(s, 0.f, 1.f);
    l = std::clamp(l, 0.f, 1.f);
    switch (std::clamp(index, 0, 4)) {
    case 0: c.cursorH = h; c.cursorS = s; c.cursorL = l; break;
    case 1: c.accentH = h; c.accentS = s; c.accentL = l; break;
    case 2: c.bgH = h; c.bgS = s; c.bgL = l; break;
    case 3: c.bgAccH = h; c.bgAccS = s; c.bgAccL = l; break;
    default: c.shapeH = h; c.shapeS = s; c.shapeL = l; break;
    }
}

const char* labelKey(int index) {
    switch (std::clamp(index, 0, 4)) {
    case 0: return "themeshop.customize.color_cursor";
    case 1: return "themeshop.customize.color_accent";
    case 2: return "themeshop.customize.color_background";
    case 3: return "themeshop.customize.color_bg_accent";
    default: return "themeshop.customize.color_shapes";
    }
}

const char* labelFb(int index) {
    switch (std::clamp(index, 0, 4)) {
    case 0: return "Cursor";
    case 1: return "Accent";
    case 2: return "Background";
    case 3: return "BG Accent";
    default: return "Shapes";
    }
}

} // namespace

PaletteCustomizeScreen::PaletteCustomizeScreen() {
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
        cycleColor(-1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::R), [this]() {
        if (m_adjusting) return;
        cycleColor(1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZL), [this]() {
        if (m_adjusting) return;
        cycleColor(-1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::ZR), [this]() {
        if (m_adjusting) return;
        cycleColor(1);
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::A), [this]() { activateFocused(); });
    addAction(static_cast<std::uint64_t>(nxui::Button::B), [this]() {
        if (m_adjusting)
            endAdjustKeep();
        else
            cancelAndClose();
    });
    addAction(static_cast<std::uint64_t>(nxui::Button::Y), [this]() {
        if (!m_adjusting) return;
        float h = 0.f, s = 0.f, l = 0.f;
        getSlotHsl(m_original, m_colorIndex, h, s, l);
        writeActive(h, s, l);
    });
}

void PaletteCustomizeScreen::setCanvasSize(float width, float height) {
    m_canvasW = std::max(1.f, width);
    m_canvasH = std::max(1.f, height);
    setRect({0.f, 0.f, m_canvasW, m_canvasH});
}

void PaletteCustomizeScreen::show(const ThemeColorSet& colors, int initialIndex) {
    m_original = colors;
    m_draft = colors;
    m_colorIndex = std::clamp(initialIndex, 0, kColorCount - 1);
    m_focus = FocusItem::Editor;
    m_adjusting = false;
    m_dragTrack = false;
    m_active = true;
    setVisible(true);
}

void PaletteCustomizeScreen::hide() {
    m_active = false;
    m_adjusting = false;
    m_dragTrack = false;
    setVisible(false);
}

nxui::Rect PaletteCustomizeScreen::legendFooterRect() const {
    const nxui::Rect content = contentRect(panelRect());
    return {content.x, content.bottom(), content.width, kLegendReserve};
}

void PaletteCustomizeScreen::readActive(float& h, float& s, float& l) const {
    getSlotHsl(m_draft, m_colorIndex, h, s, l);
}

void PaletteCustomizeScreen::writeActive(float h, float s, float l) {
    setSlotHsl(m_draft, m_colorIndex, h, s, l);
    emitChanged();
}

void PaletteCustomizeScreen::emitChanged() {
    if (m_changedCb)
        m_changedCb(m_draft);
}

void PaletteCustomizeScreen::setColorIndex(int index) {
    index = std::clamp(index, 0, kColorCount - 1);
    if (index == m_colorIndex)
        return;
    m_colorIndex = index;
}

void PaletteCustomizeScreen::cycleColor(int delta) {
    if (delta == 0 || m_adjusting)
        return;
    setColorIndex((m_colorIndex + delta + kColorCount) % kColorCount);
}

void PaletteCustomizeScreen::saveAndClose() {
    if (m_savedCb)
        m_savedCb(m_draft);
    hide();
    if (m_closedCb)
        m_closedCb();
}

void PaletteCustomizeScreen::cancelAndClose() {
    m_draft = m_original;
    emitChanged();
    if (m_cancelledCb)
        m_cancelledCb();
    hide();
    if (m_closedCb)
        m_closedCb();
}

void PaletteCustomizeScreen::enterAdjust() {
    m_adjusting = true;
    m_focus = FocusItem::Hue;
    m_dragTrack = false;
}

void PaletteCustomizeScreen::endAdjustKeep() {
    m_adjusting = false;
    m_dragTrack = false;
    m_focus = FocusItem::Editor;
}

void PaletteCustomizeScreen::activateFocused() {
    if (m_adjusting) {
        endAdjustKeep();
        return;
    }
    switch (m_focus) {
    case FocusItem::Tabs:
        m_focus = FocusItem::Editor;
        break;
    case FocusItem::Editor:
        enterAdjust();
        break;
    case FocusItem::Save:
        saveAndClose();
        break;
    case FocusItem::Cancel:
        cancelAndClose();
        break;
    default:
        break;
    }
}

void PaletteCustomizeScreen::nudgeFocused(float delta) {
    if (!m_adjusting)
        return;
    float h = 0.f, s = 0.f, l = 0.f;
    readActive(h, s, l);
    if (m_focus == FocusItem::Hue)
        h = std::clamp(h + delta, 0.f, 1.f);
    else if (m_focus == FocusItem::Sat)
        s = std::clamp(s + delta, 0.f, 1.f);
    else if (m_focus == FocusItem::Light)
        l = std::clamp(l + delta, 0.f, 1.f);
    else
        return;
    writeActive(h, s, l);
}

void PaletteCustomizeScreen::moveFocus(int dx, int dy) {
    // Locked in colour pane: Left/Right nudge, Up/Down pick Hue/Sat/Light.
    if (m_adjusting) {
        if (dx != 0
            && (m_focus == FocusItem::Hue || m_focus == FocusItem::Sat
                || m_focus == FocusItem::Light)) {
            nudgeFocused(dx * (1.f / 36.f));
            return;
        }
        if (dy > 0) {
            if (m_focus == FocusItem::Hue) m_focus = FocusItem::Sat;
            else if (m_focus == FocusItem::Sat) m_focus = FocusItem::Light;
            return;
        }
        if (dy < 0) {
            if (m_focus == FocusItem::Light) m_focus = FocusItem::Sat;
            else if (m_focus == FocusItem::Sat) m_focus = FocusItem::Hue;
            return;
        }
        return;
    }

    const bool topRail = m_canvasH > m_canvasW + 0.5f;

    // Outer menu: Tabs ↔ Editor ↔ Save/Cancel (same idea as wallpaper crop).
    if (m_focus == FocusItem::Tabs) {
        if (topRail) {
            if (dx < 0) { cycleColor(-1); return; }
            if (dx > 0) { cycleColor(1); return; }
            if (dy > 0) { m_focus = FocusItem::Editor; return; }
        } else {
            if (dy < 0) { cycleColor(-1); return; }
            if (dy > 0) { cycleColor(1); return; }
            if (dx > 0) { m_focus = FocusItem::Editor; return; }
        }
        return;
    }

    if (m_focus == FocusItem::Editor) {
        if (!topRail && dx < 0) { m_focus = FocusItem::Tabs; return; }
        if (topRail && dy < 0) { m_focus = FocusItem::Tabs; return; }
        if (dy > 0) { m_focus = FocusItem::Save; return; }
        return;
    }

    if (dx > 0 && m_focus == FocusItem::Save) {
        m_focus = FocusItem::Cancel;
        return;
    }
    if (dx < 0 && m_focus == FocusItem::Cancel) {
        m_focus = FocusItem::Save;
        return;
    }
    if (!topRail && dx < 0 && m_focus == FocusItem::Save) {
        m_focus = FocusItem::Tabs;
        return;
    }

    if (dy > 0) {
        if (m_focus == FocusItem::Save) m_focus = FocusItem::Cancel;
        return;
    }
    if (dy < 0) {
        if (m_focus == FocusItem::Cancel) m_focus = FocusItem::Save;
        else if (m_focus == FocusItem::Save) m_focus = FocusItem::Editor;
        return;
    }
}

nxui::Rect PaletteCustomizeScreen::panelRect() const {
    if (m_canvasH > m_canvasW + 0.5f) {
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

nxui::Rect PaletteCustomizeScreen::tabsRect(const nxui::Rect& panel) const {
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float headerH = 86.f;
    if (topRail) {
        return {panel.x + kInnerPad * 0.4f, panel.y + headerH,
                panel.width - kInnerPad * 0.8f, kTabRowHeight + kTabRailInset};
    }
    return {panel.x + 18.f, panel.y + headerH, kTabWidth,
            panel.height - headerH - 24.f - kLegendReserve};
}

nxui::Rect PaletteCustomizeScreen::contentRect(const nxui::Rect& panel) const {
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    const float headerH = 86.f;
    const nxui::Rect tabs = tabsRect(panel);
    if (topRail) {
        const float top = tabs.bottom() + 12.f;
        return {panel.x + kInnerPad, top, panel.width - kInnerPad * 2.f,
                panel.bottom() - 24.f - kLegendReserve - top};
    }
    return {tabs.right() + 18.f, panel.y + headerH,
            panel.right() - 24.f - (tabs.right() + 18.f),
            panel.height - headerH - 24.f - kLegendReserve};
}

nxui::Rect PaletteCustomizeScreen::tabRect(const nxui::Rect& tabs, int index,
                                           bool topRail) const {
    index = std::clamp(index, 0, kColorCount - 1);
    const float tabH = kTabRowHeight - kTabCardGap;
    if (topRail) {
        const float gap = 6.f;
        const float tabW = (tabs.width - kTabRailInset * 2.f - gap * (kColorCount - 1))
            / (float)kColorCount;
        return {tabs.x + kTabRailInset + (float)index * (tabW + gap),
                tabs.y + kTabRailInset, tabW, tabH};
    }
    return {tabs.x + kTabRailInset,
            tabs.y + kTabRailInset + (float)index * (tabH + kTabCardGap),
            tabs.width - kTabRailInset * 2.f, tabH};
}

nxui::Rect PaletteCustomizeScreen::previewColumn(const nxui::Rect& content) const {
    constexpr float kBtnH = 48.f;
    constexpr float kBtnGap = 14.f;
    const float bodyH = std::max(80.f, content.height - kBtnH - kBtnGap);
    const bool stack = m_canvasH > m_canvasW + 0.5f;
    if (stack) {
        const float previewH = std::clamp(bodyH * 0.40f, 120.f, 220.f);
        return {content.x, content.y, content.width, previewH};
    }
    const float previewW = std::clamp(content.width * 0.42f, 180.f, 320.f);
    return {content.x, content.y, previewW, bodyH};
}

nxui::Rect PaletteCustomizeScreen::controlsColumn(const nxui::Rect& content) const {
    constexpr float kBtnH = 48.f;
    constexpr float kBtnGap = 14.f;
    constexpr float kGap = 24.f;
    const float bodyBottom = content.y + std::max(80.f, content.height - kBtnH - kBtnGap);
    const bool stack = m_canvasH > m_canvasW + 0.5f;
    const nxui::Rect preview = previewColumn(content);
    if (stack) {
        const float y = preview.bottom() + 12.f;
        return {content.x, y, content.width, std::max(80.f, bodyBottom - y)};
    }
    const float x = preview.right() + kGap;
    return {x, content.y, std::max(160.f, content.right() - x), preview.height};
}

nxui::Rect PaletteCustomizeScreen::editorFrameRect(const nxui::Rect& content) const {
    constexpr float kBtnH = 48.f;
    constexpr float kBtnGap = 14.f;
    const float bodyH = std::max(80.f, content.height - kBtnH - kBtnGap);
    return {content.x, content.y, content.width, bodyH};
}

nxui::Rect PaletteCustomizeScreen::chipRect(const nxui::Rect& content) const {
    const nxui::Rect preview = previewColumn(content);
    const float size = std::min(preview.width, preview.height) * 0.78f;
    return {preview.x + (preview.width - size) * 0.5f,
            preview.y + (preview.height - size) * 0.5f,
            size, size};
}

nxui::Rect PaletteCustomizeScreen::hueTrackRect(const nxui::Rect& content) const {
    const nxui::Rect band = controlsColumn(content);
    constexpr float kLabelH = 20.f;
    constexpr float kLabelGap = 5.f;
    constexpr float kTrackH = 18.f;
    constexpr float kSectionGap = 16.f;
    const float blockH = 3.f * (kLabelH + kLabelGap + kTrackH) + 2.f * kSectionGap;
    float y = band.y + std::max(0.f, (band.height - blockH) * 0.5f);
    y += kLabelH + kLabelGap;
    return {band.x, y, band.width, kTrackH};
}

nxui::Rect PaletteCustomizeScreen::satTrackRect(const nxui::Rect& content) const {
    const nxui::Rect hue = hueTrackRect(content);
    constexpr float kLabelH = 20.f;
    constexpr float kLabelGap = 5.f;
    constexpr float kSectionGap = 16.f;
    const float y = hue.bottom() + kSectionGap + kLabelH + kLabelGap;
    return {hue.x, y, hue.width, hue.height};
}

nxui::Rect PaletteCustomizeScreen::lightTrackRect(const nxui::Rect& content) const {
    const nxui::Rect sat = satTrackRect(content);
    constexpr float kLabelH = 20.f;
    constexpr float kLabelGap = 5.f;
    constexpr float kSectionGap = 16.f;
    const float y = sat.bottom() + kSectionGap + kLabelH + kLabelGap;
    return {sat.x, y, sat.width, sat.height};
}

nxui::Rect PaletteCustomizeScreen::sliderLabelRect(const nxui::Rect& track) const {
    constexpr float kLabelH = 20.f;
    constexpr float kLabelGap = 5.f;
    return {track.x, track.y - kLabelGap - kLabelH, track.width, kLabelH};
}

nxui::Rect PaletteCustomizeScreen::saveButtonRect(const nxui::Rect& content) const {
    const float btnW = 150.f;
    const float btnH = 48.f;
    return {content.right() - btnW * 2.f - 12.f, content.bottom() - btnH, btnW, btnH};
}

nxui::Rect PaletteCustomizeScreen::cancelButtonRect(const nxui::Rect& content) const {
    const float btnW = 150.f;
    const float btnH = 48.f;
    return {content.right() - btnW, content.bottom() - btnH, btnW, btnH};
}

void PaletteCustomizeScreen::drawTab(nxui::Renderer& ren, const nxui::Rect& r,
                                     const std::string& label, bool selected,
                                     bool focused) const {
    if (!m_theme) return;
    const auto bg = selected
        ? m_theme->panelBase.withAlpha(0.98f)
        : m_theme->panelBorder.withAlpha(0.18f);
    ren.drawRoundedRect(r, bg, 16.f);
    ren.drawRoundedRectOutline(r, m_theme->panelBorder.withAlpha(selected ? 0.40f : 0.22f),
                               16.f, 1.f);
    if (selected) {
        ren.drawRoundedRect({r.x + 8.f, r.y + 10.f, 4.f, r.height - 20.f},
                            m_theme->cursorNormal.withAlpha(0.95f), 2.f);
    }
    if (focused)
        ren.drawRoundedRectOutline(r.expanded(2.f), m_theme->cursorNormal, 18.f, 2.2f);
    if (m_font) {
        const float scale = label.size() > 10 ? 0.62f : 0.78f;
        const float tw = m_font->measure(label).x * scale;
        ren.drawText(label,
                     {r.x + (r.width - tw) * 0.5f + (selected ? 4.f : 0.f),
                      r.y + (r.height - 18.f) * 0.5f},
                     m_font, m_theme->textPrimary, scale);
    }
}

void PaletteCustomizeScreen::drawActionButton(nxui::Renderer& ren, const nxui::Rect& r,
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

void PaletteCustomizeScreen::drawHueTrack(nxui::Renderer& ren, const nxui::Rect& track,
                                          float hue01, bool focused) const {
    constexpr int kBands = 24;
    const float bandW = track.width / static_cast<float>(kBands);
    for (int i = 0; i < kBands; ++i) {
        const float hue = static_cast<float>(i) / static_cast<float>(kBands);
        ren.drawRect({track.x + bandW * static_cast<float>(i), track.y, bandW + 0.6f, track.height},
                     nxui::Color::fromHSL(hue, 0.80f, 0.52f, 1.f));
    }
    ren.drawRoundedRectOutline(track,
                               focused ? nxui::Color(1.f, 1.f, 1.f, 0.55f)
                                       : nxui::Color(0.f, 0.f, 0.f, 0.28f),
                               track.height * 0.5f, focused ? 2.f : 1.f);
    const float knobX = track.x + std::clamp(hue01, 0.f, 1.f) * track.width;
    const float knobR = track.height * 0.72f;
    const nxui::Vec2 knobC = {knobX, track.y + track.height * 0.5f};
    ren.drawCircle(knobC, knobR + 2.6f, nxui::Color(0.f, 0.f, 0.f, 0.35f));
    ren.drawCircle(knobC, knobR + 1.4f, nxui::Color(1.f, 1.f, 1.f, 0.90f));
    ren.drawCircle(knobC, knobR,
                   nxui::Color::fromHSL(std::clamp(hue01, 0.f, 1.f), 0.78f, 0.55f, 1.f));
    if (focused && m_theme)
        ren.drawRoundedRectOutline(track.expanded(6.f), m_theme->cursorNormal, 14.f, 2.f);
}

void PaletteCustomizeScreen::drawValueTrack(nxui::Renderer& ren, const nxui::Rect& track,
                                            float value01, bool focused,
                                            bool saturation) const {
    float h = 0.58f, s = 0.f, l = 0.f;
    readActive(h, s, l);
    constexpr int kBands = 20;
    const float bandW = track.width / static_cast<float>(kBands);
    for (int i = 0; i < kBands; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kBands - 1);
        const nxui::Color c = saturation
            ? nxui::Color::fromHSL(h, t, 0.55f, 1.f)
            : nxui::Color::fromHSL(h, std::max(0.2f, s), t, 1.f);
        ren.drawRect({track.x + bandW * static_cast<float>(i), track.y, bandW + 0.6f, track.height},
                     c);
    }
    ren.drawRoundedRectOutline(track,
                               focused ? nxui::Color(1.f, 1.f, 1.f, 0.55f)
                                       : nxui::Color(0.f, 0.f, 0.f, 0.28f),
                               track.height * 0.5f, focused ? 2.f : 1.f);
    const float knobX = track.x + std::clamp(value01, 0.f, 1.f) * track.width;
    const float knobR = track.height * 0.72f;
    const nxui::Vec2 knobC = {knobX, track.y + track.height * 0.5f};
    ren.drawCircle(knobC, knobR + 2.6f, nxui::Color(0.f, 0.f, 0.f, 0.35f));
    ren.drawCircle(knobC, knobR + 1.4f, nxui::Color(1.f, 1.f, 1.f, 0.90f));
    ren.drawCircle(knobC, knobR, nxui::Color::fromHSL(h, saturation ? value01 : s,
                                                       saturation ? 0.55f : value01, 1.f));
    if (focused && m_theme)
        ren.drawRoundedRectOutline(track.expanded(6.f), m_theme->cursorNormal, 14.f, 2.f);
}

void PaletteCustomizeScreen::handleFrame(nxui::Input& input) {
    if (!m_active) return;

    const nxui::Rect panel = panelRect();
    const nxui::Rect tabs = tabsRect(panel);
    const nxui::Rect content = contentRect(panel);
    const bool topRail = m_canvasH > m_canvasW + 0.5f;

    // Continuous right-stick nudge only while locked into a slider.
    constexpr float kDead = 0.35f;
    if (m_adjusting
        && (m_focus == FocusItem::Hue || m_focus == FocusItem::Sat
            || m_focus == FocusItem::Light)) {
        const float rx = input.rightStickX();
        if (std::abs(rx) > kDead)
            nudgeFocused(rx * (1.f / 45.f));
    }

    if (!input.touchDown() && !input.touchUp() && !m_dragTrack)
        return;

    const float tx = input.touchX();
    const float ty = input.touchY();

    if (m_dragTrack && input.touchDown()) {
        const nxui::Rect track = m_dragWhich == FocusItem::Hue ? hueTrackRect(content)
            : (m_dragWhich == FocusItem::Sat ? satTrackRect(content) : lightTrackRect(content));
        float h = 0.f, s = 0.f, l = 0.f;
        readActive(h, s, l);
        const float t = std::clamp((tx - track.x) / std::max(1.f, track.width), 0.f, 1.f);
        if (m_dragWhich == FocusItem::Hue) h = t;
        else if (m_dragWhich == FocusItem::Sat) s = t;
        else l = t;
        writeActive(h, s, l);
        return;
    }
    if (!input.touchDown()) {
        m_dragTrack = false;
        return;
    }

    for (int i = 0; i < kColorCount; ++i) {
        if (hit(tabRect(tabs, i, topRail), tx, ty)) {
            if (m_adjusting)
                endAdjustKeep();
            setColorIndex(i);
            m_focus = FocusItem::Tabs;
            return;
        }
    }

    auto tryTrack = [&](FocusItem which, const nxui::Rect& track) {
        if (!hit(track.expanded(10.f), tx, ty))
            return false;
        m_adjusting = true;
        m_focus = which;
        m_dragTrack = true;
        m_dragWhich = which;
        float h = 0.f, s = 0.f, l = 0.f;
        readActive(h, s, l);
        const float t = std::clamp((tx - track.x) / std::max(1.f, track.width), 0.f, 1.f);
        if (which == FocusItem::Hue) h = t;
        else if (which == FocusItem::Sat) s = t;
        else l = t;
        writeActive(h, s, l);
        return true;
    };
    if (tryTrack(FocusItem::Hue, hueTrackRect(content))) return;
    if (tryTrack(FocusItem::Sat, satTrackRect(content))) return;
    if (tryTrack(FocusItem::Light, lightTrackRect(content))) return;

    if (hit(editorFrameRect(content), tx, ty)) {
        m_focus = FocusItem::Editor;
        if (!m_adjusting)
            enterAdjust();
        return;
    }

    if (hit(saveButtonRect(content), tx, ty)) {
        if (m_adjusting)
            endAdjustKeep();
        saveAndClose();
        return;
    }
    if (hit(cancelButtonRect(content), tx, ty)) {
        if (m_adjusting)
            endAdjustKeep();
        cancelAndClose();
    }
}

void PaletteCustomizeScreen::onUpdate(float dt) {
    if (!m_active) return;
    m_uiTime += dt;
}

void PaletteCustomizeScreen::onRender(nxui::Renderer& renderer) {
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
        renderer.drawText(
            i18n.tr("themeshop.customize.palette_adjust_title", "Customize Palette"),
            {panel.x + kInnerPad, panel.y + 28.f}, m_font, m_theme->textPrimary, 1.0f);
        const std::string subtitle = i18n.tr(labelKey(m_colorIndex), labelFb(m_colorIndex));
        renderer.drawText(subtitle, {panel.x + kInnerPad, panel.y + 58.f}, m_font,
                          m_theme->textSecondary, 0.72f);
    }

    const nxui::Rect tabs = tabsRect(panel);
    const bool topRail = m_canvasH > m_canvasW + 0.5f;
    renderer.drawRoundedRect(tabs, m_theme->panelBase.withAlpha(
        m_theme->mode == nxui::ThemeMode::Dark ? 0.94f : 0.96f), topRail ? 20.f : 24.f);
    renderer.drawRoundedRectOutline(tabs, m_theme->panelBorder.withAlpha(0.30f),
                                    topRail ? 20.f : 24.f, 1.f);
    for (int i = 0; i < kColorCount; ++i) {
        drawTab(renderer, tabRect(tabs, i, topRail),
                i18n.tr(labelKey(i), labelFb(i)),
                m_colorIndex == i,
                m_focus == FocusItem::Tabs && m_colorIndex == i && !m_adjusting);
    }

    const nxui::Rect content = contentRect(panel);
    float h = 0.f, s = 0.f, l = 0.f;
    readActive(h, s, l);
    const nxui::Color chip = nxui::Color::fromHSL(h, s, l, 1.f);

    const nxui::Rect editor = editorFrameRect(content);
    const bool editorFocused = (m_focus == FocusItem::Editor && !m_adjusting) || m_adjusting;
    renderer.drawRoundedRect(editor, m_theme->panelBorder.withAlpha(0.10f), 18.f);
    if (editorFocused) {
        const float pulse = m_adjusting
            ? (0.75f + 0.25f * std::sin(m_uiTime * 5.f))
            : 1.f;
        renderer.drawRoundedRectOutline(editor.expanded(3.f),
                                        m_theme->cursorNormal.withAlpha(pulse), 20.f, 2.4f);
    } else {
        renderer.drawRoundedRectOutline(editor, m_theme->panelBorder.withAlpha(0.28f), 18.f, 1.4f);
    }

    const nxui::Rect chipR = chipRect(content);
    const float radius = chipR.width * 0.5f;
    renderer.drawCircle(chipR.center(), radius, nxui::Color(0.f, 0.f, 0.f, 0.35f), 36);
    renderer.drawCircle(chipR.center(), radius - 3.f, chip, 36);
    renderer.drawRoundedRectOutline(chipR, m_theme->panelBorder.withAlpha(0.55f), radius, 1.6f);

    if (m_smallFont) {
        constexpr float kLabelScale = 0.80f;
        const nxui::Rect hue = hueTrackRect(content);
        const nxui::Rect sat = satTrackRect(content);
        const nxui::Rect light = lightTrackRect(content);
        const nxui::Rect hueLabel = sliderLabelRect(hue);
        const nxui::Rect satLabel = sliderLabelRect(sat);
        const nxui::Rect lightLabel = sliderLabelRect(light);
        renderer.drawText(i18n.tr("themeshop.icons.tint_hue", "Hue"),
                          {hueLabel.x, hueLabel.y}, m_smallFont, m_theme->textPrimary, kLabelScale);
        drawHueTrack(renderer, hue, h, m_adjusting && m_focus == FocusItem::Hue);
        renderer.drawText(i18n.tr("themeshop.icons.tint_saturation", "Saturation"),
                          {satLabel.x, satLabel.y}, m_smallFont, m_theme->textPrimary, kLabelScale);
        drawValueTrack(renderer, sat, s, m_adjusting && m_focus == FocusItem::Sat, true);
        renderer.drawText(i18n.tr("themeshop.icons.tint_lightness", "Lightness"),
                          {lightLabel.x, lightLabel.y}, m_smallFont, m_theme->textPrimary, kLabelScale);
        drawValueTrack(renderer, light, l, m_adjusting && m_focus == FocusItem::Light, false);
    }

    drawActionButton(renderer, saveButtonRect(content),
                     i18n.tr("button.save", "Save"),
                     m_focus == FocusItem::Save && !m_adjusting, true);
    drawActionButton(renderer, cancelButtonRect(content),
                     i18n.tr("button.cancel", "Cancel"),
                     m_focus == FocusItem::Cancel && !m_adjusting, false);
}
