#include "BatteryWidget.hpp"
#include "BatteryDrawing.hpp"
#include "core/UiMetrics.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <switch.h>
#include <cstdio>
#include <algorithm>
#include <cmath>

using switchu::battery_drawing::drawLightningBolt;

namespace {
// Percentage label under the battery (m_font is the 18 px small font).
constexpr float kPercentScale = ui::fontScale(ui::kLabelPx, ui::kSmallFontPx);
} // namespace

BatteryWidget::BatteryWidget() {
    setTag("battery");
    setFocusable(true);
    setActivateOnFirstTouch(true);
    refreshAccessibility();
}

void BatteryWidget::setBatteryStatus(uint32_t percentage, bool charging) {
    if (percentage > 100)
        percentage = 100;
    m_level = static_cast<float>(percentage) / 100.f;
    m_charging = charging;
    m_timer = 0.f;
    refreshAccessibility();
}

void BatteryWidget::refreshAccessibility() {
    auto& i18n = nxui::I18n::instance();
    char buf[32];
    if (m_level < 0.f)
        std::snprintf(buf, sizeof(buf), "%s",
                      i18n.tr("battery.label", "Battery").c_str());
    else
        std::snprintf(buf, sizeof(buf), "%s %d%%",
                      i18n.tr("battery.label", "Battery").c_str(),
                      static_cast<int>(m_level * 100.f + 0.5f));
    setAccessibilityLabel(buf);
    setAccessibilityRole(i18n.tr("accessibility.roles.button", "button"));
    setAccessibilityHint(i18n.tr("battery.hint", "A to open Quick Settings."));
}

void BatteryWidget::onContentUpdate(float dt) {
    if (m_charging)
        m_chargeAnim += dt;
#ifdef SWITCHU_MENU
    // The daemon owns PSM and pushes state changes. Duplicating the query here
    // woke both processes periodically and could race service teardown.
    return;
#else
    m_timer += dt;
    if (m_timer < 1.f && m_level >= 0.f) return;
    m_timer = 0.f;

    u32 charge = 100;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) {
        if (charge > 100)
            charge = 100;
        m_level = charge / 100.f;
    }

    PsmChargerType ct = PsmChargerType_Unconnected;
    if (R_SUCCEEDED(psmGetChargerType(&ct)))
        m_charging = (ct != PsmChargerType_Unconnected);
#endif
}

void BatteryWidget::onContentRender(nxui::Renderer& ren) {
    nxui::Rect cr = contentRect();
    constexpr float bw = 46.f, bh = 22.f;
    constexpr float kNub = 4.8f;
    constexpr float kNubGap = 2.f;
    constexpr float kChevronCol = 16.f;
    const float contentAreaW = std::max(8.f, cr.width - kChevronCol);
    const float iconW = bw + kNubGap + kNub;
    const float bx = cr.x + (contentAreaW - iconW) * 0.5f;
    const float textH = m_font ? m_font->measure("100%").y * kPercentScale : 14.f;
    const float contentH = bh + 6.f + textH;
    const float by = cr.y + (cr.height - contentH) * 0.5f;
    const float op = m_opacity;

    const bool known = m_level >= 0.f;
    const float level = known ? std::clamp(m_level, 0.f, 1.f) : 0.f;

    nxui::Rect body = {bx, by, bw, bh};
    const float radius = bh * 0.44f;
    const nxui::Color shell = m_textColor.withAlpha(0.20f * op);
    const nxui::Color shellTop = nxui::Color::white().withAlpha(0.16f * op);
    const nxui::Color shellEdge = m_textColor.withAlpha(0.52f * op);
    const nxui::Color terminal = m_textColor.withAlpha(0.38f * op);

    ren.drawRoundedRect(body, shell, radius);
    ren.drawRoundedRect({body.x + 2.f, body.y + 2.f, body.width - 4.f, body.height * 0.42f},
                        shellTop, radius * 0.72f);
    ren.drawRoundedRectOutline(body, shellEdge, radius, 1.35f);
    ren.drawRoundedRect({body.right() + kNubGap, body.y + bh * 0.32f, kNub, bh * 0.36f},
                        terminal, 2.4f);

    const float chargePulse = m_charging
        ? (0.74f + 0.26f * (0.5f + 0.5f * std::sin(m_chargeAnim * 5.2f))) : 1.f;
    if (known) {
        nxui::Color fill = level > 0.20f
            ? nxui::Color(0.32f, 0.93f, 0.52f, op * chargePulse)
            : nxui::Color(0.95f, 0.24f, 0.20f, op);
        if (m_charging && level > 0.20f)
            fill = nxui::Color(0.46f, 0.96f, 0.66f, op * chargePulse);

        nxui::Rect inner = body.shrunk(3.4f);
        const float innerW = std::max(0.f, inner.width * level);
        if (innerW > 0.5f) {
            nxui::Rect fillRect = {inner.x, inner.y, innerW, inner.height};
            ren.drawRoundedRect(fillRect, fill, std::min(radius * 0.68f, fillRect.width * 0.5f));
            ren.drawRoundedRect({fillRect.x + 1.4f, fillRect.y + 1.2f,
                                 std::max(0.f, fillRect.width - 2.8f), fillRect.height * 0.34f},
                                nxui::Color::white().withAlpha(0.16f * op * chargePulse),
                                std::min(radius * 0.45f, fillRect.width * 0.45f));
        }
    }

    if (m_charging) {
        const float boltPulse = 0.70f + 0.30f * (0.5f + 0.5f * std::sin(m_chargeAnim * 6.8f));
        const float boltH = 18.f + 1.2f * boltPulse;
        const float boltW = boltH * 0.62f;
        nxui::Rect boltRect = {
            body.x + (body.width - boltW) * 0.5f,
            body.y + (body.height - boltH) * 0.5f,
            boltW, boltH};

        const nxui::Color glow = nxui::Color(1.f, 0.74f, 0.12f, 0.22f * op * boltPulse);
        drawLightningBolt(ren, boltRect.expanded(2.2f), glow, glow.withAlpha(0.f), 0.f);

        const nxui::Color boltColor = nxui::Color(1.f, 0.90f, 0.28f, op * (0.92f + 0.08f * boltPulse));
        const nxui::Color boltEdge = nxui::Color(1.f, 0.64f, 0.08f, op * 0.78f);
        drawLightningBolt(ren, boltRect, boltColor, boltEdge, 1.05f);
        drawLightningBolt(ren, boltRect.shrunk(1.8f),
                          nxui::Color::white().withAlpha(0.16f * op),
                          nxui::Color::white().withAlpha(0.f), 0.f);
    }

    if (m_font) {
        char buf[16];
        if (known)
            std::snprintf(buf, sizeof(buf), "%d%%", (int)(level * 100 + 0.5f));
        else
            std::snprintf(buf, sizeof(buf), "--%%");
        const nxui::Vec2 sz = m_font->measure(buf);
        const float tx = bx + (iconW - sz.x * kPercentScale) * 0.5f;
        const float ty = by + bh + 6.f;
        ren.drawText(buf, {tx, ty}, m_font, m_textColor.withAlpha(op), kPercentScale);
    }

    const float iconRight = bx + iconW;
    {
        const float cx = (iconRight + cr.right()) * 0.5f;
        const float cy = cr.y + cr.height * 0.5f;
        const nxui::Color chev = m_textColor.withAlpha(0.78f * op);
        ren.drawLine({cx - 4.6f, cy - 7.4f}, {cx + 3.4f, cy}, chev, 2.4f);
        ren.drawLine({cx + 3.4f, cy}, {cx - 4.6f, cy + 7.4f}, chev, 2.4f);
    }
}

nxui::Vec2 BatteryWidget::computeContentSize() const {
    constexpr float bw = 46.f, bh = 22.f;
    const float textH = m_font ? m_font->measure("100%").y * kPercentScale : 14.f;
    return {bw + 4.f + 16.f, bh + 6.f + textH};
}
