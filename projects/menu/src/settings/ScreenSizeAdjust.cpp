// Full-screen "Adjust Screen Size" template (docked TV only).
//
// Stock-style flow: open → TV goes to 100% once, and the markers start at the
// user's saved size → Up/Down resize the markers (no HDMI work while adjusting)
// → A saves with one re-sync, B restores the previous size with one re-sync.

#include "SettingsScreen.hpp"
#include "screen_fit.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <string>

namespace {
// Horizon tv.underscan: 0 = 100% (full screen), 20 = 80%. One step = 1%.
constexpr std::uint32_t kMaxUnderscan = 20;
} // namespace

void SettingsScreen::beginScreenSizeAdjust() {
    if (m_screenSizeAdjust || !switchu::menu::isConsoleDocked())
        return;

    std::uint32_t current = 0;
    if (!switchu::menu::readTvUnderscan(current))
        return;

    m_screenSizeStartUnderscan = current;
    // Brackets start at the user's saved size, so they show where their
    // picture currently lands.
    m_screenSizeUnderscan = current;
    m_screenSizeAdjust = true;

    // One re-sync to show the full 100% frame, so the brackets sit on the real
    // TV edges. Skipped when the TV is already at 100%.
    if (current != 0)
        switchu::menu::setTvUnderscanAndApply(0);
}

void SettingsScreen::endScreenSizeAdjust(bool save) {
    m_screenSizeAdjust = false;

    if (save) {
        switchu::menu::setTvUnderscanAndApply(m_screenSizeUnderscan);
        requestToast(nxui::I18n::instance().tr(
            "settings.display.screen_size_saved", "Screen size saved."), 2.2f);
    } else if (m_screenSizeStartUnderscan != 0) {
        // Cancel: put back the size the TV had before the template opened.
        switchu::menu::setTvUnderscanAndApply(m_screenSizeStartUnderscan);
    }

    // Refresh the "Current size" line on the Display row.
    rebuildCurrentTab();
}

void SettingsScreen::handleModalButton(nxui::Button button) {
    if (button == nxui::Button::A)
        endScreenSizeAdjust(true);
    else if (button == nxui::Button::B)
        endScreenSizeAdjust(false);
}

void SettingsScreen::handleModalDirection(nxui::FocusDirection direction) {
    // Up/Right grow the picture toward 100%; Down/Left shrink it toward 80%.
    if (direction == nxui::FocusDirection::UP || direction == nxui::FocusDirection::RIGHT) {
        if (m_screenSizeUnderscan > 0)
            --m_screenSizeUnderscan;
    } else if (m_screenSizeUnderscan < kMaxUnderscan) {
        ++m_screenSizeUnderscan;
    }
}

void SettingsScreen::onRender(nxui::Renderer& ren) {
    if (m_screenSizeAdjust) {
        drawScreenSizeAdjust(ren);
        return;
    }
    TabbedOverlayScreen::onRender(ren);
}

void SettingsScreen::drawScreenSizeAdjust(nxui::Renderer& ren) {
    const float W = m_canvasW;
    const float H = m_canvasH;

    // The picture the TV will show at the previewed size, centered.
    const float scale = static_cast<float>(100u - m_screenSizeUnderscan) / 100.f;
    const float w = W * scale;
    const float h = H * scale;
    const float x = (W - w) * 0.5f;
    const float y = (H - h) * 0.5f;

    const nxui::Color accent = m_theme ? m_theme->cursorNormal : nxui::Color::white();
    const nxui::Color text = nxui::Color::white();

    ren.drawRect({0.f, 0.f, W, H}, nxui::Color(0.f, 0.f, 0.f, 0.86f));
    ren.drawRectOutline({x, y, w, h}, accent.withAlpha(0.35f), 2.f);

    // Corner brackets sitting on the picture edge, pointing inward.
    const float arm = std::min(w, h) * 0.14f;
    const float thickness = 7.f;
    struct Corner { float cx, cy, dx, dy; };
    const Corner corners[4] = {
        {x,     y,     1.f,  1.f},
        {x + w, y,    -1.f,  1.f},
        {x,     y + h, 1.f, -1.f},
        {x + w, y + h,-1.f, -1.f},
    };
    for (const Corner& c : corners) {
        ren.drawLine(nxui::Vec2{c.cx, c.cy},
                     nxui::Vec2{c.cx + c.dx * arm, c.cy}, accent, thickness);
        ren.drawLine(nxui::Vec2{c.cx, c.cy},
                     nxui::Vec2{c.cx, c.cy + c.dy * arm}, accent, thickness);
    }

    if (m_font) {
        const std::string pct = std::to_string(100u - m_screenSizeUnderscan) + "%";
        const nxui::Vec2 size = m_font->measure(pct);
        ren.drawText(pct, nxui::Vec2{W * 0.5f - size.x * 0.5f, H * 0.5f - size.y * 0.5f},
                     m_font, text, 1.f);
    }

    // Controls (resize / save / cancel) are shown in the universal legend.
}
