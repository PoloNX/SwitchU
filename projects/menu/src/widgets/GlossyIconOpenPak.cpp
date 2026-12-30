#include "widgets/GlossyIcon.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <string>

namespace {

std::string ellipsizeText(nxui::Font* font, const std::string& text,
                          float maxWidth, float scale) {
    if (!font || text.empty() || maxWidth <= 0.f)
        return {};
    if (font->measure(text).x * scale <= maxWidth)
        return text;
    static const std::string kEllipsis = "...";
    const float ellipsisW = font->measure(kEllipsis).x * scale;
    if (ellipsisW >= maxWidth)
        return kEllipsis;

    std::size_t end = text.size();
    while (end > 0) {
        // Step back to a UTF-8 codepoint boundary.
        --end;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0u) == 0x80u)
            --end;
        std::string candidate = text.substr(0, end) + kEllipsis;
        if (font->measure(candidate).x * scale <= maxWidth)
            return candidate;
    }
    return kEllipsis;
}

} // namespace

void GlossyIcon::drawOpenPakTileBadge(nxui::Renderer& ren, const nxui::Rect& r,
                                      float s, float a) const {
    if (m_entryKind != GridEntryKind::Application || m_gifted || m_notLaunchable)
        return;
    const int displayPlayers = std::max(m_openPakPlayers, m_openPakFriends);
    if ((displayPlayers <= 0 && !m_openPakEvent) || s <= 0.5f || !m_font)
        return;

    // Inset inside the cover artwork (the outer tile border is 8px on standard
    // 1x1 tiles and 10px on wide/tall/2x2 card faces) so the pills never sit on
    // the white tile frame, while staying clear of GameCard (top-left),
    // suspended ring (bottom-right), and TitlePillWidget.
    const bool cardFace = (m_widgetColumns > 1 || m_widgetRows > 1);
    const float coverInset = cardFace ? std::max(8.f, 10.f * s) : (8.f * s);
    const nxui::Rect cover = r.shrunk(coverInset);
    const float margin = 5.f * s;
    float nextY = cover.y + margin;

    if (displayPlayers > 0) {
        const std::string countText = std::to_string(displayPlayers);
        const float textScale = 0.46f * s;
        const nxui::Vec2 textMeasure = m_font->measure(countText);
        const float textW = textMeasure.x * textScale;
        const float textH = textMeasure.y * textScale;

        const float dotRadius = 3.0f * s;
        const float padX = 6.0f * s;
        const float gap = 4.0f * s;
        const float pillH = std::max(17.f * s, textH + 4.5f * s);
        const float pillW = std::min(cover.width - margin * 2.f,
                                     padX * 2.f + dotRadius * 2.f + gap + textW);
        if (pillW > 0.f) {
            const nxui::Rect pill{
                cover.x + cover.width - pillW - margin,
                nextY,
                pillW,
                pillH,
            };
            const float pillRad = pillH * 0.5f;

            // Emerald normally; cyan dot & rim when a local friend is playing.
            const bool hasFriend = m_openPakFriends > 0;
            const nxui::Color dotColor = hasFriend
                ? nxui::Color(56.f / 255.f, 189.f / 255.f, 248.f / 255.f, 1.f)
                : nxui::Color(0.14f, 0.89f, 0.66f, 1.f);
            const nxui::Color rimColor = hasFriend
                ? nxui::Color(83.f / 255.f, 211.f / 255.f, 1.0f, 0.55f * a)
                : nxui::Color::white().withAlpha(0.18f * a);

            ren.drawRoundedRect(pill, nxui::Color(0.05f, 0.09f, 0.11f, 0.84f * a), pillRad);
            ren.drawRoundedRectOutline(pill, rimColor, pillRad, 1.f * s);

            const nxui::Vec2 dotCenter{
                pill.x + padX + dotRadius,
                pill.y + pill.height * 0.5f,
            };
            ren.drawCircle(dotCenter, dotRadius * 1.65f,
                           dotColor.withAlpha(0.24f * a), 14);
            ren.drawCircle(dotCenter, dotRadius,
                           dotColor.withAlpha(0.98f * a), 14);

            const float textX = dotCenter.x + dotRadius + gap;
            const float textY = pill.y + (pill.height - textH) * 0.5f;
            ren.drawText(countText, {textX, textY}, m_font,
                         nxui::Color::white().withAlpha(0.96f * a), textScale);
            nextY = pill.y + pill.height + 3.5f * s;
        }
    }

    if (m_openPakEvent) {
        auto& i18n = nxui::I18n::instance();
        const std::string eventText = i18n.tr("game.openpak_event_badge", "EVENT");
        const float textScale = 0.40f * s;
        const nxui::Vec2 textMeasure = m_font->measure(eventText);
        const float textW = textMeasure.x * textScale;
        const float textH = textMeasure.y * textScale;

        const float padX = 6.0f * s;
        const float pillH = std::max(15.5f * s, textH + 4.f * s);
        const float pillW = std::min(cover.width - margin * 2.f, padX * 2.f + textW);
        if (pillW > 0.f) {
            const nxui::Rect pill{
                cover.x + cover.width - pillW - margin,
                nextY,
                pillW,
                pillH,
            };
            const float pillRad = pillH * 0.5f;

            // Warm coral-orange EVENT pill matching OpenPak HOME event badges.
            ren.drawRoundedRect(pill, nxui::Color(0.93f, 0.42f, 0.11f, 0.94f * a), pillRad);
            ren.drawRoundedRectOutline(pill, nxui::Color(1.0f, 0.94f, 0.82f, 0.42f * a),
                                       pillRad, 1.f * s);
            const float textX = pill.x + (pill.width - textW) * 0.5f;
            const float textY = pill.y + (pill.height - textH) * 0.5f;
            ren.drawText(eventText, {textX, textY}, m_font,
                         nxui::Color::white().withAlpha(0.98f * a), textScale);
        }
    }
}

void GlossyIcon::drawOpenPakWidget(nxui::Renderer& ren, const nxui::Rect& inner,
                                   float rad) const {
    const bool lightTheme = (m_themeMode == nxui::ThemeMode::Light);
    const nxui::Color cardFill = lightTheme
        ? nxui::Color(0.95f, 0.97f, 0.98f, 0.72f * m_opacity)
        : nxui::Color(0.07f, 0.11f, 0.14f, 0.62f * m_opacity);
    const nxui::Color textPrimary = lightTheme
        ? nxui::Color(0.10f, 0.14f, 0.18f, 0.96f * m_opacity)
        : nxui::Color::white().withAlpha(0.96f * m_opacity);
    const nxui::Color textSecondary = lightTheme
        ? nxui::Color(0.28f, 0.34f, 0.40f, 0.80f * m_opacity)
        : nxui::Color::white().withAlpha(0.68f * m_opacity);
    const nxui::Color dividerColor = lightTheme
        ? nxui::Color(0.12f, 0.18f, 0.24f, 0.14f * m_opacity)
        : nxui::Color::white().withAlpha(0.14f * m_opacity);
    const nxui::Color liveDot = m_openPakHasData
        ? nxui::Color(0.14f, 0.89f, 0.66f, 0.98f * m_opacity)
        : nxui::Color(0.55f, 0.60f, 0.64f, 0.70f * m_opacity);

    ren.drawRoundedRect(inner, cardFill, std::max(9.f, rad - 5.f));
    if (!m_font)
        return;

    auto& i18n = nxui::I18n::instance();
    const std::string header = m_widgetHeader.empty() ? "OpenPak" : m_widgetHeader;
    const std::string countText = m_openPakHasData
        ? std::to_string(m_openPakSwitchPlayers)
        : "--";
    const std::string subText = m_openPakHasData
        ? i18n.tr("widget.openpak_online_count", "online")
        : i18n.tr("widget.openpak_offline", "Offline");

    const float pad = 12.f;

    // 1x1 (or DynamicLine 1x1): compact centered counter with live dot.
    if (m_widgetColumns <= 1 && m_widgetRows <= 1) {
        const float headerScale = 0.50f;
        const nxui::Vec2 hSize = m_font->measure(header);
        const float dotR = 3.5f;
        const float headerRowW = dotR * 2.f + 5.f + hSize.x * headerScale;
        const float headerX = inner.x + (inner.width - headerRowW) * 0.5f;
        const float headerY = inner.y + pad;

        ren.drawCircle({headerX + dotR, headerY + hSize.y * headerScale * 0.5f},
                       dotR, liveDot, 14);
        ren.drawText(header, {headerX + dotR * 2.f + 5.f, headerY},
                     m_font, textSecondary, headerScale);

        const nxui::Vec2 cMeasure = m_font->measure(countText);
        float cScale = 1.25f;
        if (cMeasure.x > 0.f)
            cScale = std::min(cScale, (inner.width - pad * 2.f) / cMeasure.x);
        cScale = std::max(0.55f, cScale);
        const float cH = cMeasure.y * cScale;

        const nxui::Vec2 sMeasure = m_font->measure(subText);
        float sScale = 0.50f;
        if (sMeasure.x > 0.f)
            sScale = std::min(sScale, (inner.width - pad * 2.f) / sMeasure.x);
        const float sH = sMeasure.y * sScale;

        const float bodyTop = headerY + hSize.y * headerScale + 4.f;
        const float bodyH = std::max(0.f, inner.bottom() - pad - bodyTop);
        const float stackH = cH + 3.f + sH;
        const float cY = bodyTop + std::max(0.f, (bodyH - stackH) * 0.5f);

        ren.drawText(countText,
                     {inner.x + (inner.width - cMeasure.x * cScale) * 0.5f, cY},
                     m_font, textPrimary, cScale);
        ren.drawText(subText,
                     {inner.x + (inner.width - sMeasure.x * sScale) * 0.5f, cY + cH + 3.f},
                     m_font, textSecondary, sScale);
        return;
    }

    // 2x1: left summary counter + right active games (up to 2 rows).
    if (m_widgetColumns >= 2 && m_widgetRows == 1) {
        const float leftW = inner.width * 0.38f;
        const float dividerX = inner.x + leftW;
        ren.drawRoundedRect({dividerX, inner.y + pad, 1.f, inner.height - pad * 2.f},
                            dividerColor, 0.5f);

        const float headerScale = 0.50f;
        const nxui::Vec2 hSize = m_font->measure(header);
        const float dotR = 3.5f;
        const float hRowW = dotR * 2.f + 5.f + hSize.x * headerScale;
        const float hX = inner.x + (leftW - hRowW) * 0.5f;
        const float hY = inner.y + pad;
        ren.drawCircle({hX + dotR, hY + hSize.y * headerScale * 0.5f}, dotR, liveDot, 14);
        ren.drawText(header, {hX + dotR * 2.f + 5.f, hY}, m_font, textSecondary, headerScale);

        const nxui::Vec2 cMeasure = m_font->measure(countText);
        float cScale = 1.25f;
        if (cMeasure.x > 0.f)
            cScale = std::min(cScale, (leftW - pad * 1.5f) / cMeasure.x);
        const float cH = cMeasure.y * cScale;
        const nxui::Vec2 sMeasure = m_font->measure(subText);
        const float sScale = 0.50f;
        const float sH = sMeasure.y * sScale;
        const float bodyTop = hY + hSize.y * headerScale + 4.f;
        const float bodyH = std::max(0.f, inner.bottom() - pad - bodyTop);
        const float cY = bodyTop + std::max(0.f, (bodyH - (cH + 2.f + sH)) * 0.5f);
        ren.drawText(countText,
                     {inner.x + (leftW - cMeasure.x * cScale) * 0.5f, cY},
                     m_font, textPrimary, cScale);
        ren.drawText(subText,
                     {inner.x + (leftW - sMeasure.x * sScale) * 0.5f, cY + cH + 2.f},
                     m_font, textSecondary, sScale);

        const float rightX = dividerX + pad;
        const float rightW = std::max(0.f, inner.right() - pad - rightX);
        const float rowScale = 0.56f;
        if (m_openPakTopTitles.empty()) {
            const std::string emptyLabel = m_openPakHasData
                ? i18n.tr("widget.openpak_no_active", "No active games")
                : subText;
            const nxui::Vec2 eSize = m_font->measure(emptyLabel);
            ren.drawText(ellipsizeText(m_font, emptyLabel, rightW, rowScale),
                         {rightX, inner.y + (inner.height - eSize.y * rowScale) * 0.5f},
                         m_font, textSecondary, rowScale);
            return;
        }

        const std::size_t maxRows = std::min<std::size_t>(2, m_openPakTopTitles.size());
        const float rowH = m_font->measure("Ag").y * rowScale;
        const float rowGap = 10.f;
        const float totalH = static_cast<float>(maxRows) * rowH
            + static_cast<float>(maxRows - 1) * rowGap;
        float rowY = inner.y + (inner.height - totalH) * 0.5f;
        const nxui::Color eventDot(0.93f, 0.42f, 0.11f, 0.98f * m_opacity);
        const nxui::Color friendDot(56.f / 255.f, 189.f / 255.f, 248.f / 255.f, 0.98f * m_opacity);
        for (std::size_t i = 0; i < maxRows; ++i) {
            const auto& item = m_openPakTopTitles[i];
            const std::string cnt = std::to_string(item.players);
            const float cntW = m_font->measure(cnt).x * rowScale;
            const float eventW = item.hasEvent ? 10.f : 0.f;
            const float nameMaxW = std::max(0.f, rightW - cntW - eventW - 10.f);
            ren.drawText(ellipsizeText(m_font, item.name, nameMaxW, rowScale),
                         {rightX, rowY}, m_font, textPrimary, rowScale);
            if (item.hasEvent) {
                ren.drawCircle({rightX + rightW - cntW - 6.f, rowY + rowH * 0.5f},
                               3.f, eventDot, 12);
            }
            ren.drawText(cnt, {rightX + rightW - cntW, rowY},
                         m_font, item.friends > 0 ? friendDot : liveDot, rowScale);
            rowY += rowH + rowGap;
        }
        return;
    }

    // 2x2: header bar with live count + hairline divider + top 4 active games.
    const float headerScale = 0.62f;
    const float dotR = 4.2f;
    const nxui::Vec2 hMeasure = m_font->measure(header);
    const float headerY = inner.y + pad;
    ren.drawCircle({inner.x + pad + dotR, headerY + hMeasure.y * headerScale * 0.5f},
                   dotR, liveDot, 16);
    ren.drawText(header, {inner.x + pad + dotR * 2.f + 7.f, headerY},
                 m_font, textPrimary, headerScale);

    const std::string summary = m_openPakHasData
        ? (countText + " " + subText)
        : subText;
    const float sumScale = 0.56f;
    const nxui::Vec2 sumMeasure = m_font->measure(summary);
    ren.drawText(summary,
                 {inner.right() - pad - sumMeasure.x * sumScale,
                  headerY + (hMeasure.y * headerScale - sumMeasure.y * sumScale) * 0.5f},
                 m_font, m_openPakHasData ? liveDot : textSecondary, sumScale);

    const float divY = headerY + hMeasure.y * headerScale + 10.f;
    ren.drawRoundedRect({inner.x + pad, divY, inner.width - pad * 2.f, 1.f},
                        dividerColor, 0.5f);

    const float listTop = divY + 12.f;
    const float listW = std::max(0.f, inner.width - pad * 2.f);
    const float rowScale = 0.58f;
    if (m_openPakTopTitles.empty()) {
        const std::string emptyLabel = m_openPakHasData
            ? i18n.tr("widget.openpak_no_active", "No active games")
            : subText;
        const nxui::Vec2 eSize = m_font->measure(emptyLabel);
        const float bodyH = std::max(0.f, inner.bottom() - pad - listTop);
        ren.drawText(ellipsizeText(m_font, emptyLabel, listW, rowScale),
                     {inner.x + (inner.width - std::min(listW, eSize.x * rowScale)) * 0.5f,
                      listTop + std::max(0.f, (bodyH - eSize.y * rowScale) * 0.5f)},
                     m_font, textSecondary, rowScale);
        return;
    }

    const std::size_t maxRows = std::min<std::size_t>(4, m_openPakTopTitles.size());
    const float availH = std::max(0.f, inner.bottom() - pad - listTop);
    const float rowH = m_font->measure("Ag").y * rowScale;
    const float stepY = maxRows > 1
        ? std::min(rowH + 14.f, std::max(rowH + 4.f, (availH - rowH) / static_cast<float>(maxRows - 1)))
        : 0.f;
    float rowY = listTop;
    const nxui::Color eventDot(0.93f, 0.42f, 0.11f, 0.98f * m_opacity);
    const nxui::Color friendDot(56.f / 255.f, 189.f / 255.f, 248.f / 255.f, 0.98f * m_opacity);
    for (std::size_t i = 0; i < maxRows; ++i) {
        const auto& item = m_openPakTopTitles[i];
        const std::string cnt = std::to_string(item.players);
        const float cntW = m_font->measure(cnt).x * rowScale;
        const float eventW = item.hasEvent ? 12.f : 0.f;
        const float nameMaxW = std::max(0.f, listW - cntW - eventW - 12.f);
        ren.drawText(ellipsizeText(m_font, item.name, nameMaxW, rowScale),
                     {inner.x + pad, rowY}, m_font, textPrimary, rowScale);
        if (item.hasEvent) {
            ren.drawCircle({inner.right() - pad - cntW - 7.f, rowY + rowH * 0.5f},
                           3.2f, eventDot, 12);
        }
        ren.drawText(cnt, {inner.right() - pad - cntW, rowY},
                     m_font, item.friends > 0 ? friendDot : liveDot, rowScale);
        rowY += stepY;
    }
}
