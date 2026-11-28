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
    auto style = switchu::ui::resolveActionButtonStyle(
        m_theme,
        m_opacity * m_panelOpacity * m_styleOpacity,
        m_emphasis,
        m_accentMix);
    if (m_danger) {
        const bool light = m_theme && m_theme->mode == nxui::ThemeMode::Light;
        const nxui::Color danger = light
            ? nxui::Color(0.80f, 0.16f, 0.16f, 1.f)
            : nxui::Color(0.96f, 0.36f, 0.36f, 1.f);
        const float a = style.borderColor.a;
        style.borderColor = danger.withAlpha(std::max(a, light ? 0.72f : 0.78f));
        style.baseColor = nxui::Color::lerp(style.baseColor, danger, 0.22f)
                              .withAlpha(style.baseColor.a);
        style.highlightColor = danger.lighter(1.25f).withAlpha(style.highlightColor.a);
    }
    switchu::ui::drawActionButtonChrome(ren, m_rect, cornerRadius(), style);
}
