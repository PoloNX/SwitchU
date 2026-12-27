// The achievements widget of the grid, in its four sizes.
#include "GlossyIcon.hpp"
#include "TrophyDraw.hpp"
#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <algorithm>
#include <array>

namespace {

enum class Align { Left, Center, Right };

/// Text helper: everything is one line, shrunk a little and then cut to fit its box.
struct Pen {
    nxui::Renderer& ren;
    nxui::Font* font;
    float opacity;

    nxui::Color white(float alpha = 1.f) const {
        return nxui::Color::white().withAlpha(alpha * opacity);
    }
    float width(const std::string& text, float scale) const {
        return font->measure(text).x * scale;
    }
    float lineHeight(float scale) const { return font->measure("Ag").y * scale; }

    /// Draws centred on `centerY`; returns the width used.
    float text(const std::string& source, float x, float centerY, float maxWidth, float scale,
               float alpha = 1.f, Align align = Align::Left) const {
        if (source.empty() || maxWidth <= 0.f) return 0.f;
        std::string line = source;
        if (const float full = width(line, scale); full > maxWidth)
            scale = std::max(scale * 0.86f, scale * maxWidth / full);
        if (width(line, scale) > maxWidth) {
            while (!line.empty() && width(line + "...", scale) > maxWidth) {
                // Drop one whole UTF-8 character.
                while (!line.empty()
                       && (static_cast<unsigned char>(line.back()) & 0xC0u) == 0x80u)
                    line.pop_back();
                if (!line.empty()) line.pop_back();
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            line += "...";
        }
        const nxui::Vec2 size = font->measure(line);
        const float used = size.x * scale;
        const float left = align == Align::Left ? x
            : align == Align::Center ? x + (maxWidth - used) * 0.5f : x + maxWidth - used;
        ren.drawText(line, {left, centerY - size.y * scale * 0.5f}, font, white(alpha), scale);
        return used;
    }

    void bar(const nxui::Rect& box, float progress, const nxui::Color& color) const {
        const float radius = box.height * 0.5f;
        ren.drawRoundedRect(box, white(0.22f), radius);
        const float filled = box.width * std::clamp(progress, 0.f, 1.f);
        if (filled > 0.f)
            ren.drawRoundedRect({box.x, box.y, std::max(box.height, filled), box.height},
                                color, radius);
    }
};

nxui::Rect coverSource(const nxui::Texture& texture, const nxui::Rect& box) {
    const float w = static_cast<float>(texture.width());
    const float h = static_cast<float>(texture.height());
    if (w <= 0.f || h <= 0.f || box.width <= 0.f || box.height <= 0.f) return {0.f, 0.f, w, h};
    const float aspect = box.width / box.height;
    if (w / h > aspect) return {(w - h * aspect) * 0.5f, 0.f, h * aspect, h};
    return {0.f, (h - w / aspect) * 0.5f, w, w / aspect};
}

/// Bronze, silver or gold, by the points it is worth.
nxui::Color tierColor(int points) {
    if (points <= 10) return {0.72f, 0.45f, 0.25f, 1.f};
    if (points <= 25) return {0.50f, 0.57f, 0.66f, 1.f};
    return {0.84f, 0.60f, 0.10f, 1.f};
}

void drawGlyph(nxui::Renderer& ren, bool stamp, const nxui::Rect& box, const nxui::Color& color) {
    if (stamp) drawStamp(ren, box, color);
    else drawTrophy(ren, box, color);
}

} // namespace

void GlossyIcon::drawAchievements(nxui::Renderer& ren, const nxui::Rect& inner, float radius) {
    const Pen pen{ren, m_font, m_opacity};
    const bool wide = m_widgetColumns >= 2;
    const bool tall = m_widgetRows >= 2;
    const bool small = !wide && !tall;
    // Every size below is for a cell of 140 px, so dense grids get the same layout, smaller.
    const float u = std::min(inner.width / static_cast<float>(std::max(1, m_widgetColumns)),
                             inner.height / static_cast<float>(std::max(1, m_widgetRows))) / 140.f;
    const float pad = 11.f * u;
    const auto lineColor = [&](const AchievementLine& line) {
        return (line.progress >= 1.f ? kTrophyGold : nxui::Color::white()).withAlpha(m_opacity);
    };

    // The game's artwork behind, darkened so that the text reads on any picture.
    const bool gameIcon = m_widgetGameIcon && m_widgetGameIcon->valid();
    nxui::Texture* back = m_widgetHero && m_widgetHero->valid() && !small ? m_widgetHero
        : gameIcon ? m_widgetGameIcon : nullptr;
    if (back) {
        ren.drawTextureSubRounded(back, coverSource(*back, inner), inner, radius,
                                  nxui::Color::white().withAlpha(m_opacity));
        if (!small)
            ren.drawRoundedRect(inner, nxui::Color{0.03f, 0.05f, 0.08f, 0.74f * m_opacity}, radius);
    } else {
        ren.drawRoundedRect(inner, m_loadingColor.withAlpha(0.13f * m_opacity), radius);
    }
    if (!m_font) return;

    // Nothing unlocked anywhere: say so, and how to start.
    if (m_widgetLines.empty()) {
        const float side = (small ? 62.f : tall ? 96.f : 58.f) * u;
        const float textScale = (small ? 0.52f : 0.66f) * u;
        const bool hint = tall && !m_widgetFooter.empty();
        const float block = side + 8.f * u + pen.lineHeight(textScale)
            + (hint ? pen.lineHeight(0.5f * u) * 1.1f : 0.f);
        float y = inner.y + (inner.height - block) * 0.5f;
        drawTrophy(ren, {inner.x + (inner.width - side) * 0.5f, y, side, side}, pen.white(0.92f));
        y += side + 8.f * u + pen.lineHeight(textScale) * 0.5f;
        pen.text(m_widgetPrimary, inner.x + pad, y, inner.width - 2.f * pad, textScale, 0.96f,
                 Align::Center);
        if (hint)
            pen.text(m_widgetFooter, inner.x + pad, y + pen.lineHeight(textScale) * 0.95f,
                     inner.width - 2.f * pad, 0.5f * u, 0.66f, Align::Center);
        return;
    }

    // One cell: the game's picture whole, with the count on a strip at the bottom.
    if (small) {
        const AchievementLine& line = m_widgetLines.front();
        const bool bar = line.progress >= 0.f;
        const float stripHeight = (bar ? 45.f : 36.f) * u;
        const float gap = 6.f * u;
        const nxui::Rect strip{inner.x + gap, inner.bottom() - gap - stripHeight,
                               inner.width - 2.f * gap, stripHeight};
        if (!gameIcon) {
            const float side = std::min(inner.width, inner.height - stripHeight) * 0.56f;
            drawTrophy(ren, {inner.x + (inner.width - side) * 0.5f,
                             inner.y + (inner.height - stripHeight - gap - side) * 0.5f, side, side},
                       pen.white(0.95f));
        }
        ren.drawRoundedRect(strip, nxui::Color{0.03f, 0.05f, 0.08f, 0.78f * m_opacity}, 11.f * u);
        const float glyph = 21.f * u;
        const float textScale = 0.66f * u;
        const float textWidth = std::min(pen.width(line.count, textScale),
                                         strip.width - glyph - 20.f * u);
        const float x = strip.x + (strip.width - glyph - 6.f * u - textWidth) * 0.5f;
        const float centerY = strip.y + (bar ? 16.f * u : strip.height * 0.5f);
        drawGlyph(ren, line.stamp, {x, centerY - glyph * 0.5f, glyph, glyph}, lineColor(line));
        pen.text(line.count, x + glyph + 6.f * u, centerY, textWidth + 1.f, textScale);
        if (bar)
            pen.bar({strip.x + 9.f * u, strip.bottom() - 12.f * u, strip.width - 18.f * u, 5.f * u},
                    line.progress, lineColor(line));
        return;
    }

    // "Achievements by Greeny" on top; just the name in the narrow size when it is too long.
    const float headerScale = 0.54f * u;
    const float headerY = inner.y + 9.f * u + pen.lineHeight(headerScale) * 0.5f;
    const bool headerFits = pen.width(m_widgetHeader, headerScale) * 0.86f <= inner.width - 2.f * pad;
    pen.text(headerFits ? m_widgetHeader : "Greeny", inner.x + pad, headerY,
             inner.width - 2.f * pad, headerScale, 0.80f);
    float y = headerY + pen.lineHeight(headerScale) * 0.5f + 7.f * u;

    // One list: its mark, the count and the bar in a single row.
    const auto drawLine = [&](const AchievementLine& line, const nxui::Rect& row) {
        const float centerY = row.y + row.height * 0.5f;
        const float glyph = std::min(19.f * u, row.height * 0.9f);
        const float textScale = 0.58f * u;
        drawGlyph(ren, line.stamp, {row.x, centerY - glyph * 0.5f, glyph, glyph}, lineColor(line));
        const float textX = row.x + glyph + 6.f * u;
        const bool bar = line.progress >= 0.f;
        const float countWidth = std::max(bar ? pen.width("99/99", textScale) : 0.f,
                                          pen.width(line.count, textScale));
        pen.text(line.count, textX, centerY, row.right() - textX, textScale, 0.96f);
        const float barX = textX + countWidth + 8.f * u;
        if (bar) {
            pen.bar({barX, centerY - 3.f * u, std::max(10.f * u, row.right() - barX), 6.f * u},
                    line.progress, lineColor(line));
            return;
        }
        // The number matters more than its unit.
        std::string points = line.points;
        if (pen.width(points, textScale) * 0.86f > row.right() - barX)
            points.resize(std::min(points.size(), points.rfind(' ')));
        pen.text(points, barX, centerY, row.right() - barX, textScale, 0.72f, Align::Right);
    };

    // The totals of every game, pinned at the bottom of the big square.
    float bottom = inner.bottom() - pad;
    if (wide && tall && !m_widgetTotals.empty()) {
        const float height = 32.f * u;
        const float gap = 7.f * u;
        const float count = static_cast<float>(m_widgetTotals.size());
        const float width = (inner.width - 2.f * pad - gap * (count - 1.f)) / count;
        bottom -= height;
        float x = inner.x + pad;
        for (const AchievementTotal& total : m_widgetTotals) {
            const nxui::Rect box{x, bottom, width, height};
            ren.drawRoundedRect(box, pen.white(0.12f), 10.f * u);
            const float centerY = box.y + box.height * 0.5f;
            if (total.icon == AchievementTotal::Points) {
                pen.text(total.text, box.x + 5.f * u, centerY, box.width - 10.f * u, 0.56f * u, 0.96f,
                         Align::Center);
            } else {
                const float glyph = 18.f * u;
                const float textWidth = std::min(pen.width(total.text, 0.60f * u),
                                                 box.width - glyph - 16.f * u);
                const float left = box.x + (box.width - glyph - 6.f * u - textWidth) * 0.5f;
                drawGlyph(ren, total.icon == AchievementTotal::Stamps,
                          {left, centerY - glyph * 0.5f, glyph, glyph}, pen.white());
                pen.text(total.text, left + glyph + 6.f * u, centerY, textWidth + 1.f, 0.60f * u, 0.96f);
            }
            x += width + gap;
        }
        bottom -= 9.f * u;
    }

    // The game: picture beside the name and the lists, or above them in the narrow size.
    const float lineHeight = 24.f * u;
    const float nameScale = 0.72f * u;
    const float nameHeight = pen.lineHeight(nameScale);
    const float side = tall ? (wide ? 84.f : 78.f) * u
                            : std::min(inner.bottom() - y - 9.f * u, 92.f * u);
    // Without a list of the latest ones, the game stays in the middle of the space.
    if (tall && m_widgetLatest.empty()) {
        const float block = wide ? side : side + 5.f * u + nameHeight
            + lineHeight * static_cast<float>(m_widgetLines.size());
        y += std::max(0.f, (bottom - y - block) * 0.5f);
    }
    const nxui::Rect picture{wide ? inner.x + pad : inner.x + (inner.width - side) * 0.5f, y,
                             side, side};
    if (gameIcon) {
        ren.drawTextureRounded(m_widgetGameIcon, picture, 12.f * u, pen.white());
    } else {
        ren.drawRoundedRect(picture, pen.white(0.12f), 12.f * u);
        drawTrophy(ren, picture.shrunk(side * 0.18f), pen.white(0.95f));
    }
    if (wide) {
        const float x = picture.right() + 12.f * u;
        const float width = inner.right() - pad - x;
        const float block = nameHeight + 2.f * u
            + lineHeight * static_cast<float>(m_widgetLines.size());
        float lineY = picture.y + (side - block) * 0.5f;
        pen.text(m_widgetPrimary, x, lineY + nameHeight * 0.5f, width, nameScale);
        lineY += nameHeight + 2.f * u;
        for (const AchievementLine& line : m_widgetLines) {
            drawLine(line, {x, lineY, width, lineHeight});
            lineY += lineHeight;
        }
        y = picture.bottom() + 9.f * u;
    } else {
        y = picture.bottom() + 5.f * u;
        pen.text(m_widgetPrimary, inner.x + pad, y + nameHeight * 0.5f, inner.width - 2.f * pad,
                 0.62f * u, 1.f, Align::Center);
        y += nameHeight;
        for (const AchievementLine& line : m_widgetLines) {
            drawLine(line, {inner.x + pad, y, inner.width - 2.f * pad, lineHeight});
            y += lineHeight;
        }
        y += 5.f * u;
    }
    if (!tall || m_widgetLatest.empty()) return;

    // The latest ones fill what is left: with few of them the rows grow and show what they ask for.
    const float labelScale = 0.48f * u;
    const float labelHeight = pen.lineHeight(labelScale);
    if (bottom - y < labelHeight + 26.f * u) return;
    pen.text(m_widgetLatestLabel, inner.x + pad, y + labelHeight * 0.5f, inner.width - 2.f * pad,
             labelScale, 0.70f);
    y += labelHeight + 3.f * u;
    const float gap = 5.f * u;
    const float minimum = (wide ? 32.f : 29.f) * u;
    const int fit = std::max(1, static_cast<int>((bottom - y + gap) / (minimum + gap)));
    const int rows = std::min(fit, static_cast<int>(m_widgetLatest.size()));
    const float rowHeight = std::min(66.f * u, (bottom - y - gap * static_cast<float>(rows - 1))
                                                   / static_cast<float>(rows));
    for (int i = 0; i < rows; ++i) {
        const LatestAchievement& latest = m_widgetLatest[static_cast<std::size_t>(i)];
        const nxui::Rect row{inner.x + pad, y, inner.width - 2.f * pad, rowHeight};
        ren.drawRoundedRect(row, pen.white(0.10f), 10.f * u);
        const float tile = std::min(rowHeight - 8.f * u, 42.f * u);
        const nxui::Rect mark{row.x + 5.f * u, row.y + (rowHeight - tile) * 0.5f, tile, tile};
        ren.drawRoundedRect(mark, tierColor(latest.points).withAlpha(m_opacity), tile * 0.26f);
        drawGlyph(ren, latest.stamp, mark.shrunk(tile * 0.20f), pen.white());
        const float x = mark.right() + 8.f * u;
        float right = row.right() - 9.f * u;
        if (wide && !latest.pointsLabel.empty()) {
            const float width = pen.width(latest.pointsLabel, 0.54f * u);
            pen.text(latest.pointsLabel, right - width - 1.f, row.y + rowHeight * 0.5f, width + 2.f,
                     0.54f * u, 0.80f);
            right -= width + 8.f * u;
        }
        const float textScale = 0.58f * u;
        const float detailScale = 0.47f * u;
        const float textHeight = pen.lineHeight(textScale);
        const float detailHeight = pen.lineHeight(detailScale);
        const bool detail = !latest.detail.empty() && rowHeight >= textHeight + detailHeight + 5.f * u;
        const float centerY = row.y + rowHeight * 0.5f;
        pen.text(latest.name, x, detail ? centerY - detailHeight * 0.5f : centerY, right - x,
                 textScale, 0.98f);
        if (detail)
            pen.text(latest.detail, x, centerY + textHeight * 0.5f, right - x, detailScale, 0.68f);
        y += rowHeight + gap;
    }
}
