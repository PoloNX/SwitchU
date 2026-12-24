#include "TitlePillWidget.hpp"
#include "TrophyDraw.hpp"
#include <nxui/core/Renderer.hpp>
#include <algorithm>

namespace {

constexpr float kBadgeIconSize = 24.f;
constexpr float kBadgeGapBefore = 16.f;
constexpr float kBadgeGapAfter = 6.f;

void removeLastUtf8Codepoint(std::string& text) {
    if (text.empty()) return;
    std::size_t start = text.size() - 1;
    while (start > 0 &&
           (static_cast<unsigned char>(text[start]) & 0xC0u) == 0x80u)
        --start;
    text.erase(start);
}

std::string ellipsize(nxui::Font* font, const std::string& text, float maxWidth) {
    if (!font || font->measure(text).x <= maxWidth)
        return text;
    std::string fitted = text;
    constexpr const char* suffix = "...";
    while (!fitted.empty() && font->measure(fitted + suffix).x > maxWidth)
        removeLastUtf8Codepoint(fitted);
    return fitted.empty() ? suffix : fitted + suffix;
}

}

TitlePillWidget::TitlePillWidget() {
    // Solid like OverlayDialog — liquid glass washed out title text over heroes.
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setLiquidGlassShaderEnabled(false);
    setBlurEnabled(false);
    setPanelOpacity(1.f);
    setBackingEnabled(true);
    setBackingColor({0.10f, 0.12f, 0.16f, 1.f});
    setBorderWidth(0.f);
}

void TitlePillWidget::onRender(nxui::Renderer& ren) {
    if (m_rect.width <= 0.5f || m_rect.height <= 0.5f)
        return;
    nxui::GlassWidget::onRender(ren);
}

void TitlePillWidget::relayoutForCanvas() {
    if (!m_layoutInitialized || m_sourceText.empty() || !isVisible())
        return;
    const std::string text = m_sourceText;
    auto badges = m_badges;
    m_sourceText.clear();
    m_layoutInitialized = false;
    applyText(text, std::move(badges), m_canvasWidth);
}

float TitlePillWidget::badgesWidth() const {
    if (!m_font) return 0.f;
    float width = 0.f;
    for (const auto& badge : m_badges)
        width += kBadgeGapBefore + kBadgeIconSize + kBadgeGapAfter
            + m_font->measure(badge.count).x;
    return width;
}

void TitlePillWidget::setText(const std::string& text, float screenWidth) {
    applyText(text, {}, screenWidth);
}

void TitlePillWidget::setTitle(const std::string& text, std::vector<Badge> badges) {
    applyText(text, std::move(badges), -1.f);
}

void TitlePillWidget::applyText(const std::string& text, std::vector<Badge> badges,
                                float screenWidth) {
    if (screenWidth < 0.f)
        screenWidth = m_canvasWidth;
    if (m_sourceText == text && m_badges == badges && m_layoutInitialized)
        return;

    const bool wasVisible = isVisible();
    m_hideOnCollapse = false;
    setVisible(true);
    // Portrait 720 canvas: less side chrome inset than landscape 1280.
    const float sideInset = screenWidth >= 1000.f ? 420.f : 80.f;
    const float maxContentWidth = std::max(120.f, std::min(736.f, screenWidth - sideInset));
    m_sourceText = text;
    m_badges = std::move(badges);
    m_text = ellipsize(m_font, text,
                       std::max(80.f, maxContentWidth - badgesWidth()));
    sizeToFit();
    setCornerRadius(m_rect.height * 0.5f);
    float targetW = m_rect.width;
    float targetX = (screenWidth - targetW) * 0.5f;

    if (!m_layoutInitialized) {
        m_layoutInitialized = true;
        m_animX.setImmediate(targetX);
        m_animW.setImmediate(targetW);
    } else {
        if (!wasVisible) {
            float seedW = std::min(targetW, 54.f);
            m_animW.setImmediate(seedW);
            m_animX.setImmediate((screenWidth - seedW) * 0.5f);
        }
        m_animX.set(targetX, 0.22f, nxui::Easing::outCubic);
        m_animW.set(targetW, 0.22f, nxui::Easing::outCubic);
        m_textReveal.setImmediate(0.32f);
        m_textReveal.set(1.f, 0.18f, nxui::Easing::outCubic);
    }

    m_rect.x = m_animX.value();
    m_rect.width = m_animW.value();
}

void TitlePillWidget::hideAnimated(float screenWidth) {
    if (screenWidth < 0.f)
        screenWidth = m_canvasWidth;
    if (!isVisible() && !m_hideOnCollapse)
        return;

    if (!m_layoutInitialized) {
        setVisible(false);
        return;
    }

    const float seedW = std::max(0.f, m_animW.value());
    m_animW.set(seedW, 0.01f, nxui::Easing::outCubic);
    m_animX.set((screenWidth - seedW) * 0.5f, 0.01f, nxui::Easing::outCubic);
    m_animW.set(0.f, 0.18f, nxui::Easing::outCubic);
    m_animX.set(screenWidth * 0.5f, 0.18f, nxui::Easing::outCubic);
    m_textReveal.set(0.f, 0.12f, nxui::Easing::outCubic);
    m_hideOnCollapse = true;
    setVisible(true);
}

void TitlePillWidget::onContentUpdate(float dt) {
    (void)dt;

    if (m_layoutInitialized) {
        m_rect.x = m_animX.value();
        m_rect.width = m_animW.value();
        if (m_hideOnCollapse && m_animW.value() <= 0.5f) {
            m_hideOnCollapse = false;
            m_sourceText.clear();
            m_text.clear();
            m_badges.clear();
            setVisible(false);
        }
    }
}

void TitlePillWidget::onContentRender(nxui::Renderer& ren) {
    if (!m_font || m_text.empty()) return;

    nxui::Rect cr = contentRect();
    nxui::Vec2 textSz = m_font->measure(m_text);
    const float badgeW = badgesWidth();
    float tx = cr.x + (cr.width  - textSz.x - badgeW) * 0.5f;
    float ty = cr.y + (cr.height - textSz.y) * 0.5f;
    float reveal = std::clamp(m_textReveal.value(), 0.f, 1.f);
    ren.pushClipRect(cr);
    ren.drawText(m_text, {tx, ty + (1.f - reveal) * 3.f}, m_font,
                 m_textColor.withAlpha(m_opacity * reveal), 1.f);
    float x = tx + textSz.x;
    for (const auto& badge : m_badges) {
        const nxui::Color tint = badge.complete ? kTrophyGold : m_textColor;
        x += kBadgeGapBefore;
        const nxui::Rect iconRect{x, cr.y + (cr.height - kBadgeIconSize) * 0.5f,
                                  kBadgeIconSize, kBadgeIconSize};
        const auto draw = badge.icon == Badge::Stamp ? drawStamp : drawTrophy;
        draw(ren, iconRect, tint.withAlpha(m_opacity * reveal));
        x += kBadgeIconSize + kBadgeGapAfter;
        ren.drawText(badge.count, {x, ty + (1.f - reveal) * 3.f}, m_font,
                     tint.withAlpha(0.85f * m_opacity * reveal), 1.f);
        x += m_font->measure(badge.count).x;
    }
    ren.popClipRect();
}

nxui::Vec2 TitlePillWidget::computeContentSize() const {
    if (!m_font || m_text.empty()) return {0.f, 0.f};
    nxui::Vec2 size = m_font->measure(m_text);
    size.x += badgesWidth();
    return size;
}
