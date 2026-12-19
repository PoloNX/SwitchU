#include "DateTimeWidget.hpp"
#include "core/UiMetrics.hpp"
#include "services/ClockService.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cstdio>

namespace {
// Date line under the clock: caption role from the shared type scale.
constexpr float kDateScale = ui::fontScale(ui::kCaptionPx, ui::kSmallFontPx);
// AM/PM sits beside the time at caption size so the digits stay the hero.
constexpr float kAmpmScale = ui::fontScale(ui::kCaptionPx, ui::kSmallFontPx);
constexpr float kEllipsisCol = 20.f;
constexpr float kLineGap = 3.f;

const char* shortWeekday(unsigned wday) {
    static const char* const kNames[7] = {
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return kNames[std::min(wday, 6u)];
}

const char* shortMonth(unsigned month) {
    static const char* const kNames[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const unsigned idx = std::clamp(month, 1u, 12u) - 1u;
    return kNames[idx];
}
} // namespace

DateTimeWidget::DateTimeWidget() {
    setTag("clock");
    setFocusable(true);
    setActivateOnFirstTouch(true);
    auto& i18n = nxui::I18n::instance();
    setAccessibilityLabel(i18n.tr("clock.label", "Clock"));
    setAccessibilityRole(i18n.tr("accessibility.roles.button", "button"));
    setAccessibilityHint(i18n.tr("clock.hint", "A to open layout settings."));
}

void DateTimeWidget::setUse12HourClock(bool enabled) {
    if (m_use12HourClock == enabled)
        return;

    m_use12HourClock = enabled;
    // Keep the current text until the next refresh replaces it: clearing it
    // left the HUD clock blank whenever that refresh could not read the time.
    m_timer = 1.f;
}

void DateTimeWidget::onContentUpdate(float dt) {
    // Once a second, also while the text is still empty (that used to be a
    // time-service round trip every frame until the clock answered).
    m_timer += dt;
    if (m_timer < 1.f) return;
    m_timer = 0.f;

    if (!m_clockService)
        return;
    const auto snapshot = m_clockService->refresh();
    if (!snapshot.valid)
        return;
    const auto& calendar = snapshot.calendar;

    char buf[64];
    if (m_use12HourClock) {
        int hour = calendar.hour % 12;
        if (hour == 0)
            hour = 12;
        std::snprintf(buf, sizeof(buf), "%d:%02d", hour, calendar.minute);
        m_timeStr = buf;
        m_ampmStr = calendar.hour >= 12 ? "PM" : "AM";
    } else {
        std::snprintf(buf, sizeof(buf), "%02u:%02u",
                      static_cast<unsigned>(calendar.hour),
                      static_cast<unsigned>(calendar.minute));
        m_timeStr = buf;
        m_ampmStr.clear();
    }
    std::snprintf(buf, sizeof(buf), "%s, %s %u",
                  shortWeekday(snapshot.additional.wday),
                  shortMonth(calendar.month),
                  static_cast<unsigned>(calendar.day));
    m_dateStr = buf;
}

void DateTimeWidget::onContentRender(nxui::Renderer& ren) {
    if (!m_font) return;

    nxui::Rect cr = contentRect();
    nxui::Font* sf = m_smallFont ? m_smallFont : m_font;

    nxui::Vec2 timeSz = m_font->measure(m_timeStr);
    nxui::Vec2 dateSz = sf->measure(m_dateStr);
    nxui::Vec2 ampmSz = m_ampmStr.empty() ? nxui::Vec2{} : sf->measure(m_ampmStr);
    const float ampmW = m_ampmStr.empty() ? 0.f : 5.f + ampmSz.x * kAmpmScale;
    const float timeBlockW = timeSz.x + ampmW;
    float contentH = timeSz.y + kLineGap + dateSz.y * kDateScale;
    const float textAreaW = std::max(8.f, cr.width - kEllipsisCol);
    const float textBlockW = std::max(timeBlockW, dateSz.x * kDateScale);
    const float textLeft = cr.x + (textAreaW - textBlockW) * 0.5f;
    float tx = textLeft + (textBlockW - timeBlockW) * 0.5f;
    float ty = cr.y + (cr.height - contentH) * 0.5f;
    const nxui::Color timeCol = m_textColor.withAlpha(m_opacity);
    ren.drawText(m_timeStr, {tx, ty}, m_font, timeCol, 1.f);
    if (!m_ampmStr.empty()) {
        const float ay = ty + (timeSz.y - ampmSz.y * kAmpmScale) * 0.62f;
        ren.drawText(m_ampmStr, {tx + timeSz.x + 5.f, ay}, sf,
                     m_secondaryColor.withAlpha(m_opacity), kAmpmScale);
    }

    float dx = textLeft + (textBlockW - dateSz.x * kDateScale) * 0.5f;
    float dy = ty + timeSz.y + kLineGap;
    ren.drawText(m_dateStr, {dx, dy}, sf, m_secondaryColor.withAlpha(m_opacity), kDateScale);

    {
        const float textRight = std::max(tx + timeBlockW, dx + dateSz.x * kDateScale);
        const float cx = (textRight + cr.right()) * 0.5f;
        const float cy = cr.y + cr.height * 0.5f;
        const nxui::Color dot = m_textColor.withAlpha(0.78f * m_opacity);
        for (int i = -1; i <= 1; ++i)
            ren.drawCircle({cx, cy + static_cast<float>(i) * 6.6f}, 2.35f, dot);
    }
}

nxui::Vec2 DateTimeWidget::computeContentSize() const {
    if (!m_font) return {150.f, 46.f};
    nxui::Vec2 timeSz = m_font->measure("00:00");
    nxui::Font* sf = m_smallFont ? m_smallFont : m_font;
    nxui::Vec2 dateSz = sf->measure("Wed, Dec 00");
    nxui::Vec2 ampmSz = sf->measure("PM");
    float timeW = timeSz.x + (m_use12HourClock ? 5.f + ampmSz.x * kAmpmScale : 0.f);
    float w = std::max(timeW, dateSz.x * kDateScale) + kEllipsisCol;
    float h = timeSz.y + kLineGap + dateSz.y * kDateScale;
    return {w, h};
}
