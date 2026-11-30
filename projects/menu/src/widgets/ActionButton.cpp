#include "ActionButton.hpp"

#include <algorithm>

ActionButton::ActionButton() {
    setAxis(nxui::Axis::ROW);
    setPadding(9.f, 14.f, 9.f, 14.f);
    setAlignItems(nxui::AlignItems::CENTER);
    setJustifyContent(nxui::JustifyContent::CENTER);
    setCornerRadius(12.f);
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setLiquidGlassShaderEnabled(false);
    setBlurEnabled(false);
    setBackingEnabled(false);
    setMaterialTextureEnabled(false);
    setBorderWidth(0.f);
}

void ActionButton::setVisualState(float opacity, float emphasis, float accentMix) {
    m_styleOpacity = std::clamp(opacity, 0.f, 1.f);
    m_emphasis = std::clamp(emphasis, 0.f, 1.f);
    m_accentMix = accentMix;
}

void ActionButton::onRender(nxui::Renderer& ren) {
    const float opacity = m_opacity * m_panelOpacity * m_styleOpacity;
    auto style = switchu::ui::resolveActionButtonStyle(
        m_theme, opacity, m_emphasis, m_accentMix);
    if (m_danger) {
        // Same structure as a normal accent button, but a clean red tint —
        // avoid mixing with blue accent (that reads muddy/purple).
        const bool light = m_theme && m_theme->mode == nxui::ThemeMode::Light;
        const float accentMix = m_accentMix < 0.f
            ? std::clamp(m_emphasis, 0.f, 1.f)
            : std::clamp(m_accentMix, 0.f, 1.f);
        const nxui::Color danger = light
            ? nxui::Color(0.86f, 0.22f, 0.24f, 1.f)
            : nxui::Color(0.92f, 0.30f, 0.32f, 1.f);
        const nxui::Color panelBase = m_theme ? m_theme->panelBase
                                             : nxui::Color(0.24f, 0.28f, 0.34f, 0.42f);
        const nxui::Color shine = m_theme ? m_theme->panelHighlight
                                          : nxui::Color::white();
        const nxui::Color ceramic = light
            ? nxui::Color(0.80f, 0.84f, 0.88f, 0.68f)
            : nxui::Color(0.17f, 0.19f, 0.22f, 0.60f);
        const nxui::Color idleBase = nxui::Color::lerp(ceramic, panelBase, light ? 0.38f : 0.42f)
                                         .withAlpha((light ? 0.66f : 0.58f) * opacity);
        const nxui::Color dangerBase = nxui::Color::lerp(idleBase, danger, light ? 0.42f : 0.48f)
                                           .withAlpha((idleBase.a + 0.10f + 0.12f * accentMix) * opacity);
        const nxui::Color idleBorder = nxui::Color::lerp(
                                             shine,
                                             panelBase.lighter(light ? 1.05f : 1.45f),
                                             light ? 0.30f : 0.48f)
                                           .withAlpha((light ? 0.64f : 0.52f) * opacity);
        const nxui::Color dangerBorder = danger.lighter(light ? 1.18f : 1.28f)
                                             .withAlpha((light ? 0.78f : 0.86f) * opacity);
        style.baseColor = nxui::Color::lerp(idleBase, dangerBase, std::max(0.55f, accentMix));
        style.borderColor = nxui::Color::lerp(idleBorder, dangerBorder, std::max(0.70f, accentMix));
        style.highlightColor = nxui::Color::lerp(
            shine.withAlpha((light ? 0.25f : 0.13f) * opacity),
            danger.lighter(1.35f).withAlpha((light ? 0.28f : 0.20f) * opacity),
            std::max(0.55f, accentMix));
        style.borderWidth = 2.35f + 0.65f * std::max(0.55f, accentMix);
        style.scale = 1.f + 0.018f * std::max(0.55f, accentMix);
    }
    switchu::ui::drawActionButtonChrome(ren, m_rect, cornerRadius(), style);
}
