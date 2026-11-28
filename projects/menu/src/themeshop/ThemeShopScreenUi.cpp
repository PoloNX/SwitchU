#include "ThemeShopScreen.hpp"

#include "ThemeShopLayout.hpp"
#include "widgets/ActionButtonStyle.hpp"
#include "core/DebugLog.hpp"

#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <utility>

namespace {

// eShop-inspired shelf: wider store row, cover-first (art owns the card).
// Landscape 3×2 / portrait 2×3 — page size stays 6 (ThemeShopLayout.hpp).
constexpr float kContentInsetX = 22.f;
constexpr float kContentInsetY = 12.f;
constexpr float kHeaderHeight = 58.f;
constexpr float kGridGapX = 16.f;
constexpr float kGridGapY = 16.f;
constexpr float kFooterHintHeight = 64.f;
// Title + author caption under the cover — tall enough for gap and edge air.
constexpr float kCardCaptionH = 64.f;
constexpr float kCaptionPadX = 12.f;
constexpr float kCaptionPadTop = 8.f;
constexpr float kCaptionPadBottom = 12.f;
constexpr float kCaptionTitleScale = 0.82f;
constexpr float kCaptionAuthorScale = 0.72f;
constexpr float kCaptionTitleAuthorGap = 6.f;
constexpr float kPreviewAspect = 16.f / 9.f;
// Landscape: Refresh / Sort / Search share one chip width; clear is a compact ×.
// Portrait: icon Refresh + narrower Sort/Search so shelf titles fit.
constexpr float kHeaderActionWidth = 128.f;
constexpr float kCompactSortWidth = 96.f;   // fits "Newest" / "A-Z"
constexpr float kCompactSearchWidth = 104.f;
constexpr float kCompactRefreshWidth = 46.f;
constexpr float kClearButtonWidth = 46.f;
constexpr float kHeaderButtonGap = 10.f;
// Match parent tab pitch (kTabRowHeight); shop rows share the divider-rail language.
constexpr float kShopBranchRow = 58.f;
constexpr float kPageButtonWidth = 124.f;
constexpr float kPageCounterWidth = 96.f;
constexpr float kActionButtonRadius = 16.f;
constexpr size_t kTextMeasureCacheLimit = 1024;
constexpr size_t kEllipsizeCacheLimit = 1024;

std::unordered_map<std::string, nxui::Vec2> g_textMeasureCache;
std::unordered_map<std::string, std::string> g_ellipsizeCache;

std::string measureCacheKey(nxui::Font* font, const std::string& text) {
    return std::to_string((std::uintptr_t)font) + "\n"
         + std::to_string(font ? font->revision() : 0) + "\n"
         + text;
}

std::string ellipsizeCacheKey(nxui::Font* font, const std::string& text, float maxWidth, float scale) {
    return std::to_string((std::uintptr_t)font)
         + "\n" + std::to_string(font ? font->revision() : 0)
        + "\n" + std::to_string((int)std::lround(maxWidth * 4.f))
        + "\n" + std::to_string((int)std::lround(scale * 1000.f))
        + "\n" + text;
}

nxui::Vec2 measureTextCached(nxui::Font* font, const std::string& text) {
    if (!font || text.empty())
        return font ? font->measure(text) : nxui::Vec2{};

    std::string key = measureCacheKey(font, text);
    auto it = g_textMeasureCache.find(key);
    if (it != g_textMeasureCache.end())
        return it->second;

    nxui::Vec2 size = font->measure(text);
    if (g_textMeasureCache.size() >= kTextMeasureCacheLimit)
        g_textMeasureCache.clear();
    g_textMeasureCache.emplace(std::move(key), size);
    return size;
}

struct GridLayout {
    nxui::Rect header;
    nxui::Rect refreshButton;
    nxui::Rect sortButton;
    nxui::Rect searchButton;
    nxui::Rect clearButton;
    nxui::Rect pagePrevButton;
    nxui::Rect pageCounter;
    nxui::Rect pageNextButton;
    nxui::Rect grid;
    float cardW = 0.f;
    float cardH = 0.f;
    int cols = themeshop::layout::kGridCols;
    int rows = themeshop::layout::kVisibleRows;
};

int headerActionCount(bool showRefresh, bool showClear) {
    return (showRefresh ? 1 : 0) + 2 + (showClear ? 1 : 0);
}

GridLayout makeGridLayout(const nxui::Rect& content,
                          bool showRefresh,
                          bool showClear,
                          int cols,
                          int rows,
                          bool compactHeader = false) {
    GridLayout layout;
    layout.cols = std::max(1, cols);
    layout.rows = std::max(1, rows);
    layout.header = {
        content.x + kContentInsetX,
        content.y + kContentInsetY,
        content.width - kContentInsetX * 2.f,
        kHeaderHeight
    };

    const float sortW = compactHeader ? kCompactSortWidth : kHeaderActionWidth;
    const float searchW = compactHeader ? kCompactSearchWidth : kHeaderActionWidth;
    const float refreshW = compactHeader ? kCompactRefreshWidth : kHeaderActionWidth;

    const float buttonY = layout.header.y + 10.f;
    float cursorX = layout.header.right();
    if (showClear) {
        cursorX -= kClearButtonWidth;
        layout.clearButton = {cursorX, buttonY, kClearButtonWidth, 46.f};
        cursorX -= kHeaderButtonGap;
    } else {
        layout.clearButton = {cursorX, buttonY, 0.f, 46.f};
    }

    cursorX -= searchW;
    layout.searchButton = {cursorX, buttonY, searchW, 46.f};
    cursorX -= kHeaderButtonGap + sortW;
    layout.sortButton = {cursorX, buttonY, sortW, 46.f};

    if (showRefresh) {
        cursorX -= kHeaderButtonGap + refreshW;
        layout.refreshButton = {cursorX, buttonY, refreshW, 46.f};
    } else {
        layout.refreshButton = {cursorX, buttonY, 0.f, 46.f};
    }

    layout.grid = {
        content.x + kContentInsetX,
        layout.header.bottom() + 12.f,
        content.width - kContentInsetX * 2.f,
        content.height - (layout.header.bottom() - content.y) - 12.f - kFooterHintHeight
    };
    const float pageControlsW = kPageButtonWidth * 2.f + kPageCounterWidth + kHeaderButtonGap * 2.f;
    const float pageControlsX = layout.grid.x + std::max(0.f, (layout.grid.width - pageControlsW) * 0.5f);
    const float pageControlsY = layout.grid.bottom() + 8.f;
    layout.pagePrevButton = {
        pageControlsX,
        pageControlsY,
        kPageButtonWidth,
        46.f
    };
    layout.pageCounter = {
        layout.pagePrevButton.right() + kHeaderButtonGap,
        pageControlsY,
        kPageCounterWidth,
        46.f
    };
    layout.pageNextButton = {
        layout.pageCounter.right() + kHeaderButtonGap,
        pageControlsY,
        kPageButtonWidth,
        46.f
    };
    layout.cardW = (layout.grid.width - kGridGapX * (layout.cols - 1)) / (float)layout.cols;
    layout.cardH = (layout.grid.height - kGridGapY * (layout.rows - 1)) / (float)layout.rows;
    return layout;
}

nxui::Rect gridCardRect(const GridLayout& layout, int localIndex) {
    int col = localIndex % layout.cols;
    int row = localIndex / layout.cols;
    return {
        layout.grid.x + col * (layout.cardW + kGridGapX),
        layout.grid.y + row * (layout.cardH + kGridGapY),
        layout.cardW,
        layout.cardH
    };
}

nxui::Rect detailDialogRect(const nxui::Rect& content) {
    // Product sheet: closer to full content — eShop product page, not a modal card.
    return {
        content.x + 22.f,
        content.y + 24.f,
        content.width - 44.f,
        content.height - 52.f
    };
}

std::vector<nxui::Rect> detailButtonRects(const nxui::Rect& dialog, int count) {
    std::vector<nxui::Rect> rects;
    if (count <= 0)
        return rects;

    float gap = 14.f;
    float width = count == 1 ? 258.f : 246.f;
    float totalWidth = count * width + (count - 1) * gap;
    float x = dialog.right() - 30.f - totalWidth;
    float y = dialog.bottom() - 68.f;
    rects.reserve((size_t)count);
    for (int i = 0; i < count; ++i) {
        rects.push_back({x + i * (width + gap), y, width, 46.f});
    }
    return rects;
}

std::vector<nxui::Rect> headerButtonRects(const GridLayout& layout, bool showRefresh, bool showClear) {
    std::vector<nxui::Rect> rects;
    if (showRefresh && layout.refreshButton.width > 0.f)
        rects.push_back(layout.refreshButton);
    rects.push_back(layout.sortButton);
    rects.push_back(layout.searchButton);
    if (showClear && layout.clearButton.width > 0.f)
        rects.push_back(layout.clearButton);
    return rects;
}

std::string ellipsize(nxui::Font* font, const std::string& text, float maxWidth, float scale) {
    if (!font || text.empty() || maxWidth <= 0.f)
        return text;

    std::string cacheKey = ellipsizeCacheKey(font, text, maxWidth, scale);
    auto cached = g_ellipsizeCache.find(cacheKey);
    if (cached != g_ellipsizeCache.end())
        return cached->second;

    if (measureTextCached(font, text).x * scale <= maxWidth)
        return text;

    std::string out = text;
    while (!out.empty() && measureTextCached(font, out + "...").x * scale > maxWidth)
        out.pop_back();

    std::string result = out.empty() ? text : out + "...";
    if (g_ellipsizeCache.size() >= kEllipsizeCacheLimit)
        g_ellipsizeCache.clear();
    g_ellipsizeCache.emplace(std::move(cacheKey), result);
    return result;
}

nxui::Rect fitAspectRect(const nxui::Rect& bounds, float aspect) {
    if (bounds.width <= 0.f || bounds.height <= 0.f || aspect <= 0.f)
        return bounds;

    float width = std::min(bounds.width, bounds.height * aspect);
    float height = width / aspect;
    if (height > bounds.height) {
        height = bounds.height;
        width = height * aspect;
    }

    return {
        bounds.x + (bounds.width - width) * 0.5f,
        bounds.y + (bounds.height - height) * 0.5f,
        width,
        height
    };
}

nxui::Rect fitAspectRectTop(const nxui::Rect& bounds, float aspect) {
    if (bounds.width <= 0.f || bounds.height <= 0.f || aspect <= 0.f)
        return bounds;

    float width = std::min(bounds.width, bounds.height * aspect);
    float height = width / aspect;
    if (height > bounds.height) {
        height = bounds.height;
        width = height * aspect;
    }

    return {
        bounds.x + (bounds.width - width) * 0.5f,
        bounds.y,
        width,
        height
    };
}

nxui::Rect detailPreviewRect(const nxui::Rect& dialog) {
    // Leave a title band above the 16:9 screenshot (full-width name).
    // Preview sits on the right; meta text owns the left column.
    // Top-align so the shot sits under the title (no vertical centering gap).
    constexpr float kBodyTopInset = 78.f;
    constexpr float kBodyBottomInset = 92.f;
    const float previewW = dialog.width * 0.58f;
    nxui::Rect bounds = {
        dialog.right() - 28.f - previewW,
        dialog.y + kBodyTopInset,
        previewW,
        dialog.height - kBodyTopInset - kBodyBottomInset
    };
    return fitAspectRectTop(bounds, kPreviewAspect);
}

std::vector<std::string> wrapTextLines(nxui::Font* font,
                                       const std::string& text,
                                       float maxWidth,
                                       float scale,
                                       int maxLines) {
    std::vector<std::string> lines;
    if (!font || text.empty() || maxWidth <= 0.f || maxLines <= 0)
        return lines;

    auto fits = [&](const std::string& s) {
        return measureTextCached(font, s).x * scale <= maxWidth;
    };

    std::string remaining = text;
    while (!remaining.empty() && (int)lines.size() < maxLines) {
        if (fits(remaining) || (int)lines.size() + 1 >= maxLines) {
            if (!fits(remaining) && (int)lines.size() + 1 >= maxLines) {
                std::string clipped = remaining;
                while (!clipped.empty() && !fits(clipped + "..."))
                    clipped.pop_back();
                lines.push_back(clipped.empty() ? "..." : clipped + "...");
            } else {
                lines.push_back(remaining);
            }
            break;
        }

        // Prefer breaking on spaces; fall back to hard cut.
        std::string candidate;
        std::string lastFit;
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            candidate.push_back(remaining[i]);
            if (fits(candidate)) {
                if (remaining[i] == ' ')
                    lastFit = candidate;
            } else {
                break;
            }
        }
        if (lastFit.empty()) {
            // Single long token — hard-cut to width.
            candidate.clear();
            for (char c : remaining) {
                candidate.push_back(c);
                if (!fits(candidate)) {
                    candidate.pop_back();
                    break;
                }
            }
            if (candidate.empty())
                candidate = remaining.substr(0, 1);
            lines.push_back(candidate);
            remaining = remaining.substr(candidate.size());
            while (!remaining.empty() && remaining.front() == ' ')
                remaining.erase(remaining.begin());
            continue;
        }
        while (!lastFit.empty() && lastFit.back() == ' ')
            lastFit.pop_back();
        lines.push_back(lastFit);
        remaining = remaining.substr(lastFit.size());
        while (!remaining.empty() && remaining.front() == ' ')
            remaining.erase(remaining.begin());
    }
    return lines;
}

float drawWrappedText(nxui::Renderer& ren,
                      nxui::Font* font,
                      const std::string& text,
                      nxui::Vec2 origin,
                      float maxWidth,
                      const nxui::Color& color,
                      float scale,
                      float lineGap,
                      int maxLines) {
    if (!font || text.empty())
        return 0.f;
    const auto lines = wrapTextLines(font, text, maxWidth, scale, maxLines);
    float y = origin.y;
    float total = 0.f;
    for (const auto& line : lines) {
        const float h = measureTextCached(font, line).y * scale;
        ren.drawText(line, {origin.x, y}, font, color, scale);
        y += h + lineGap;
        total += h + lineGap;
    }
    if (total > 0.f)
        total -= lineGap;
    return total;
}

struct DetailPreviewControls {
    nxui::Rect prev;
    nxui::Rect counter;
    nxui::Rect next;
};

DetailPreviewControls detailPreviewControls(const nxui::Rect& preview) {
    DetailPreviewControls controls;
    float gap = 10.f;
    float rowY = preview.bottom() + 18.f;
    float rowH = 42.f;
    float prevW = 118.f;
    float counterW = 82.f;
    float nextW = 118.f;
    float totalW = prevW + counterW + nextW + gap * 2.f;
    float startX = preview.x + std::max(0.f, (preview.width - totalW) * 0.5f);

    controls.prev = {startX, rowY, prevW, rowH};
    controls.counter = {controls.prev.right() + gap, rowY, counterW, rowH};
    controls.next = {controls.counter.right() + gap, rowY, nextW, rowH};
    return controls;
}

std::vector<nxui::Rect> detailPreviewControlRects(const DetailPreviewControls& controls,
                                                 const nxui::Rect& preview,
                                                 int screenshotCount) {
    std::vector<nxui::Rect> rects;
    if (screenshotCount <= 0)
        return rects;
    if (screenshotCount > 1)
        rects.push_back(controls.prev);
    rects.push_back(preview);
    if (screenshotCount > 1)
        rects.push_back(controls.next);
    return rects;
}

nxui::Rect lerpRect(const nxui::Rect& from, const nxui::Rect& to, float t) {
    return {
        from.x + (to.x - from.x) * t,
        from.y + (to.y - from.y) * t,
        from.width + (to.width - from.width) * t,
        from.height + (to.height - from.height) * t,
    };
}

nxui::Rect scaledRect(const nxui::Rect& rect, float scale) {
    if (std::abs(scale - 1.f) <= 0.001f) {
        return rect;
    }

    float width = rect.width * scale;
    float height = rect.height * scale;
    return {
        rect.x + (rect.width - width) * 0.5f,
        rect.y + (rect.height - height) * 0.5f,
        width,
        height
    };
}

struct FullscreenOverlayLayout {
    nxui::Rect preview;
    nxui::Rect prev;
    nxui::Rect next;
    nxui::Rect close;
    nxui::Rect counter;
};

FullscreenOverlayLayout makeFullscreenOverlayLayout(const nxui::Rect& content) {
    FullscreenOverlayLayout layout;
    nxui::Rect inner = content.shrunk(18.f);
    nxui::Rect previewBounds = {
        inner.x + 44.f,
        inner.y + 44.f,
        inner.width - 88.f,
        inner.height - 88.f
    };
    layout.preview = fitAspectRect(previewBounds, kPreviewAspect);
    layout.prev = {inner.x + 16.f, layout.preview.y + layout.preview.height * 0.5f - 24.f, 92.f, 48.f};
    layout.next = {inner.right() - 108.f, layout.preview.y + layout.preview.height * 0.5f - 24.f, 92.f, 48.f};
    layout.close = {inner.right() - 128.f, inner.y + 18.f, 112.f, 40.f};
    layout.counter = {inner.x + (inner.width - 84.f) * 0.5f, inner.y + 18.f, 84.f, 40.f};
    return layout;
}

nxui::Rect fitTextureRect(const nxui::Rect& bounds, const nxui::Texture* texture) {
    if (!texture || texture->width() <= 0 || texture->height() <= 0)
        return bounds;

    float texW = (float)texture->width();
    float texH = (float)texture->height();
    float scale = std::min(bounds.width / texW, bounds.height / texH);
    float width = texW * scale;
    float height = texH * scale;
    return {
        bounds.x + (bounds.width - width) * 0.5f,
        bounds.y + (bounds.height - height) * 0.5f,
        width,
        height
    };
}

void drawSpinner(nxui::Renderer& ren, const nxui::Vec2& center, float radius,
                 float time, const nxui::Color& color, float opacity) {
    constexpr int kSegments = 12;
    for (int i = 0; i < kSegments; ++i) {
        float angle = ((float)i / (float)kSegments) * 6.2831853f + time * 5.0f;
        float lead = std::fmod((float)i + time * 12.f, (float)kSegments) / (float)kSegments;
        float alpha = std::clamp(0.12f + lead * 0.88f, 0.f, 1.f) * opacity;
        nxui::Vec2 from = {center.x + std::cos(angle) * (radius - 7.f), center.y + std::sin(angle) * (radius - 7.f)};
        nxui::Vec2 to = {center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
        ren.drawLine(from, to, color.withAlpha(alpha), 3.f);
    }
}

// GameCube-ish tumble: diagonal roll + GIF-style breathe + soft ghost trail.
void drawCatalogLoadingCubePose(nxui::Renderer& ren,
                                const nxui::Vec2& center,
                                float size,
                                float yaw,
                                float pitch,
                                float roll,
                                const nxui::Color& color,
                                float opacity,
                                float lineScale = 1.f) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float s = size * 0.40f;

    nxui::Vec2 projected[8];
    float depth[8];
    int nearest = 0;
    for (int i = 0; i < 8; ++i) {
        float x = (i & 1) ? 1.f : -1.f;
        float y = (i & 2) ? 1.f : -1.f;
        float z = (i & 4) ? 1.f : -1.f;
        // Roll → pitch → yaw (tumble over a corner).
        float x0 = x * cr - y * sr;
        float y0 = x * sr + y * cr;
        float y1 = y0 * cp - z * sp;
        float z1 = y0 * sp + z * cp;
        float x2 = x0 * cy + z1 * sy;
        float z2 = -x0 * sy + z1 * cy;
        depth[i] = z2;
        if (z2 > depth[nearest])
            nearest = i;
        projected[i] = {
            center.x + (x2 - z2) * s * 0.72f,
            center.y + (y1 * 0.92f + (x2 + z2) * 0.38f) * s * 0.72f
        };
    }

    struct Edge { int a; int b; float z; };
    Edge edges[12] = {
        {0, 1, 0}, {1, 3, 0}, {3, 2, 0}, {2, 0, 0},
        {4, 5, 0}, {5, 7, 0}, {7, 6, 0}, {6, 4, 0},
        {0, 4, 0}, {1, 5, 0}, {2, 6, 0}, {3, 7, 0},
    };
    for (auto& e : edges)
        e.z = 0.5f * (depth[e.a] + depth[e.b]);
    std::sort(edges, edges + 12, [](const Edge& lhs, const Edge& rhs) {
        return lhs.z < rhs.z;
    });

    const float zMin = edges[0].z;
    const float zMax = edges[11].z;
    const float zSpan = std::max(0.001f, zMax - zMin);

    for (const auto& e : edges) {
        const nxui::Vec2& a = projected[e.a];
        const nxui::Vec2& b = projected[e.b];
        const float t = (e.z - zMin) / zSpan;
        const bool touchesNear = (e.a == nearest || e.b == nearest);
        const float edgeAlpha = (0.28f + 0.72f * t) * opacity * (touchesNear ? 1.f : 0.82f);
        const float thick = (touchesNear ? 2.85f : 2.2f) * lineScale;
        ren.drawLine(a, b, nxui::Color(0.f, 0.f, 0.f, 0.20f * edgeAlpha), thick + 1.6f);
        ren.drawLine(a, b, color.withAlpha(edgeAlpha), thick);
    }

    // Soft highlight on the nearest corner (logo “apex” energy).
    if (opacity > 0.15f) {
        ren.drawCircle(projected[nearest], 2.6f * lineScale,
                       color.withAlpha(0.55f * opacity), 12);
    }
}

void drawCatalogLoadingCube(nxui::Renderer& ren,
                            const nxui::Vec2& center,
                            float size,
                            float time,
                            const nxui::Color& color,
                            float opacity) {
    // Slightly snappier breathe than the first tumble pass.
    const float breathe = 0.5f + 0.5f * std::sin(time * 2.65f);
    const float eased = breathe * breathe * (3.f - 2.f * breathe);
    const float pulse = 0.78f + 0.42f * eased;

    // Continuous corner-over-corner tumble (~25% faster).
    const float yaw = time * 1.35f;
    const float pitch = 0.55f + time * 0.92f;
    const float roll = time * 0.62f;

    // Ghost trail — slightly smaller / earlier pose.
    drawCatalogLoadingCubePose(ren, center, size * pulse * 0.96f,
                               yaw - 0.22f, pitch - 0.16f, roll - 0.12f,
                               color, opacity * 0.20f, 0.85f);
    drawCatalogLoadingCubePose(ren, center, size * pulse * 0.98f,
                               yaw - 0.10f, pitch - 0.07f, roll - 0.05f,
                               color, opacity * 0.38f, 0.92f);
    drawCatalogLoadingCubePose(ren, center, size * pulse,
                               yaw, pitch, roll,
                               color, opacity, 1.f);
}

void drawChip(nxui::Renderer& ren, nxui::Font* font, const nxui::Rect& rect,
              const std::string& text, const nxui::Color& fill, const nxui::Color& border,
              const nxui::Color& textColor, float opacity, float scale = 0.72f) {
    float borderWidth = rect.height >= 42.f ? 1.8f : (rect.height >= 34.f ? 1.5f : 1.3f);
    ren.drawRoundedRect(rect, fill.withAlpha(fill.a * opacity), rect.height * 0.5f);
    ren.drawRoundedRectOutline(rect, border.withAlpha(border.a * opacity), rect.height * 0.5f, borderWidth);
    if (font) {
        std::string fitted = ellipsize(font, text, rect.width - 16.f, scale);
        nxui::Vec2 size = measureTextCached(font, fitted);
        ren.drawText(fitted,
                     {rect.x + (rect.width - size.x * scale) * 0.5f,
                      rect.y + (rect.height - size.y * scale) * 0.5f},
                     font,
                     textColor.withAlpha(opacity),
                     scale);
    }
}

enum class ShelfBadgeKind { Icons, Music, Sounds };
enum class ShelfBadgeStyle { Icons, Music, Sounds, Tint, Auto };

struct ShelfBadgeColors {
    nxui::Color fill;
    nxui::Color border;
    nxui::Color ink;
};

// Dark: muted fills + light ink. Light: brighter fills + pure black ink so
// caption/detail/preview chips stay readable over panels and cover art.
ShelfBadgeColors shelfBadgeColors(ShelfBadgeStyle style, bool darkTheme) {
    const nxui::Color lightInk(0.f, 0.f, 0.f, 1.f);
    const nxui::Color darkInk(0.96f, 0.97f, 1.f, 1.f);
    if (darkTheme) {
        switch (style) {
        case ShelfBadgeStyle::Icons:
            return {nxui::Color(0.12f, 0.28f, 0.48f, 0.38f),
                    nxui::Color(0.45f, 0.72f, 1.f, 0.48f), darkInk};
        case ShelfBadgeStyle::Music:
            return {nxui::Color(0.32f, 0.16f, 0.28f, 0.40f),
                    nxui::Color(0.95f, 0.55f, 0.78f, 0.50f), darkInk};
        case ShelfBadgeStyle::Sounds:
            return {nxui::Color(0.18f, 0.30f, 0.16f, 0.40f),
                    nxui::Color(0.55f, 0.90f, 0.48f, 0.50f), darkInk};
        case ShelfBadgeStyle::Tint:
            return {nxui::Color(0.28f, 0.18f, 0.42f, 0.42f),
                    nxui::Color(0.82f, 0.55f, 1.f, 0.55f), darkInk};
        case ShelfBadgeStyle::Auto:
            return {nxui::Color(0.12f, 0.28f, 0.48f, 0.40f),
                    nxui::Color(0.45f, 0.78f, 1.f, 0.55f), darkInk};
        }
    }
    switch (style) {
    case ShelfBadgeStyle::Icons:
        return {nxui::Color(0.52f, 0.78f, 1.f, 0.90f),
                nxui::Color(0.12f, 0.40f, 0.82f, 0.88f), lightInk};
    case ShelfBadgeStyle::Music:
        return {nxui::Color(0.98f, 0.68f, 0.84f, 0.92f),
                nxui::Color(0.72f, 0.22f, 0.50f, 0.88f), lightInk};
    case ShelfBadgeStyle::Sounds:
        return {nxui::Color(0.62f, 0.92f, 0.58f, 0.92f),
                nxui::Color(0.16f, 0.52f, 0.22f, 0.88f), lightInk};
    case ShelfBadgeStyle::Tint:
        return {nxui::Color(0.86f, 0.72f, 1.f, 0.92f),
                nxui::Color(0.48f, 0.22f, 0.82f, 0.88f), lightInk};
    case ShelfBadgeStyle::Auto:
        return {nxui::Color(0.52f, 0.78f, 1.f, 0.90f),
                nxui::Color(0.12f, 0.40f, 0.82f, 0.88f), lightInk};
    }
    return {nxui::Color(0.75f, 0.78f, 0.82f, 0.90f),
            nxui::Color(0.35f, 0.40f, 0.48f, 0.80f), lightInk};
}

void drawShelfBadgeGlyph(nxui::Renderer& ren, ShelfBadgeKind kind,
                         nxui::Vec2 center, const nxui::Color& color) {
    const float s = 1.f;
    if (kind == ShelfBadgeKind::Icons) {
        // 2×2 tile grid — reads as "icons" at chip size.
        const float cell = 3.2f * s;
        const float gap = 1.6f * s;
        const float originX = center.x - cell - gap * 0.5f;
        const float originY = center.y - cell - gap * 0.5f;
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 2; ++col) {
                ren.drawRoundedRect(
                    {originX + col * (cell + gap), originY + row * (cell + gap), cell, cell},
                    color, 1.1f);
            }
        }
        return;
    }
    if (kind == ShelfBadgeKind::Music) {
        // Note head + stem (QS music-family weight).
        ren.drawCircle({center.x - 2.2f * s, center.y + 2.8f * s}, 2.6f * s, color);
        ren.drawLine({center.x + 0.2f * s, center.y + 2.8f * s},
                     {center.x + 0.2f * s, center.y - 5.5f * s}, color, 1.7f * s);
        ren.drawLine({center.x + 0.2f * s, center.y - 5.5f * s},
                     {center.x + 4.5f * s, center.y - 3.8f * s}, color, 1.5f * s);
        return;
    }
    // Sounds — mute speaker (body only; waves clipped the chip outline).
    const float cx = center.x - 0.6f * s;
    ren.drawLine({cx - 3.6f * s, center.y - 2.0f * s},
                 {cx - 1.2f * s, center.y - 2.0f * s}, color, 1.6f * s);
    ren.drawLine({cx - 3.6f * s, center.y + 2.0f * s},
                 {cx - 1.2f * s, center.y + 2.0f * s}, color, 1.6f * s);
    ren.drawLine({cx - 3.6f * s, center.y - 2.0f * s},
                 {cx - 3.6f * s, center.y + 2.0f * s}, color, 1.6f * s);
    ren.drawLine({cx - 1.2f * s, center.y - 2.0f * s},
                 {cx + 1.6f * s, center.y - 3.8f * s}, color, 1.6f * s);
    ren.drawLine({cx - 1.2f * s, center.y + 2.0f * s},
                 {cx + 1.6f * s, center.y + 3.8f * s}, color, 1.6f * s);
    ren.drawLine({cx + 1.6f * s, center.y - 3.8f * s},
                 {cx + 1.6f * s, center.y + 3.8f * s}, color, 1.6f * s);
}

void drawIconBadgeChip(nxui::Renderer& ren, const nxui::Rect& rect, ShelfBadgeKind kind,
                       const nxui::Color& fill, const nxui::Color& border,
                       const nxui::Color& glyph, float opacity) {
    const float radius = rect.height * 0.5f;
    ren.drawRoundedRect(rect, fill.withAlpha(fill.a * opacity), radius);
    ren.drawRoundedRectOutline(rect, border.withAlpha(border.a * opacity), radius, 1.3f);
    drawShelfBadgeGlyph(ren, kind,
                        {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f},
                        glyph.withAlpha(opacity));
}

void drawActionButtonChip(nxui::Renderer& ren,
                          nxui::Font* font,
                          const nxui::Rect& rect,
                          const std::string& text,
                          const nxui::Theme* theme,
                          const nxui::Color& textColor,
                          float opacity,
                          float emphasis,
                          float accentMix = -1.f,
                          float scale = 0.72f) {
    auto style = switchu::ui::resolveActionButtonStyle(theme, opacity, emphasis, accentMix);
    nxui::Rect buttonRect = switchu::ui::scaledActionButtonRect(rect, style.scale);
    float radius = std::min(kActionButtonRadius, buttonRect.height * 0.5f);

    switchu::ui::drawActionButtonChrome(ren, rect, radius, style);

    if (font && !text.empty()) {
        float textScale = scale * style.scale;
        std::string fitted = ellipsize(font, text, buttonRect.width - 24.f, textScale);
        nxui::Vec2 size = measureTextCached(font, fitted);
        ren.drawText(fitted,
                     {buttonRect.x + (buttonRect.width - size.x * textScale) * 0.5f,
                      buttonRect.y + (buttonRect.height - size.y * textScale) * 0.5f},
                     font,
                     textColor.withAlpha(textColor.a * opacity),
                     textScale);
    }
}

void drawRefreshIcon(nxui::Renderer& ren,
                     const nxui::Vec2& center,
                     const nxui::Color& color,
                     float scale) {
    const float s = scale;
    const float t = 1.7f * s;
    const float r = 7.2f * s;
    constexpr float kPi = 3.14159265f;
    // Open arc (refresh loop) with a small arrow tip.
    nxui::Vec2 prev;
    constexpr int steps = 14;
    for (int i = 0; i <= steps; ++i) {
        const float a = (-0.55f * kPi) + (1.55f * kPi) * ((float)i / (float)steps);
        const nxui::Vec2 pt = {center.x + r * std::cos(a), center.y + r * std::sin(a)};
        if (i > 0)
            ren.drawLine(prev, pt, color, t);
        prev = pt;
    }
    const float tipA = -0.55f * kPi;
    const nxui::Vec2 tip = {center.x + r * std::cos(tipA), center.y + r * std::sin(tipA)};
    ren.drawLine(tip,
                 {tip.x - 4.2f * s, tip.y - 1.2f * s},
                 color, t);
    ren.drawLine(tip,
                 {tip.x - 1.0f * s, tip.y + 4.0f * s},
                 color, t);
}

void drawFrostedInsetPanel(nxui::Renderer& ren,
                          const nxui::Theme* theme,
                          const nxui::Rect& rect,
                          float radius,
                          float opacity,
                          float borderBoost = 1.f) {
    if (!theme || opacity <= 0.01f)
        return;

    ren.drawRoundedRect(rect,
                        theme->panelBase.withAlpha(0.96f * opacity), radius);
    ren.drawRoundedRectOutline(
        rect,
        theme->panelBorder.withAlpha(0.34f * borderBoost * opacity),
        radius, 1.15f);
}

void drawPreviewPlaceholder(nxui::Renderer& ren,
                            nxui::Font* smallFont,
                            const nxui::Theme* theme,
                            const nxui::Rect& rect,
                            const std::string& label,
                            bool loading,
                            float time,
                            float opacity) {
    ren.drawRoundedRect(rect, theme->panelBase.withAlpha(0.16f * opacity), 14.f);
    ren.drawRoundedRectOutline(rect, theme->panelBorder.withAlpha(0.18f * opacity), 14.f, 1.f);

    nxui::Rect inner = {rect.x + 4.f, rect.y + 4.f, rect.width - 8.f, rect.height - 8.f};
    ren.drawRoundedRect(inner, theme->background.withAlpha(0.22f * opacity), 12.f);

    nxui::Vec2 center = {inner.x + inner.width * 0.5f, inner.y + inner.height * 0.5f};
    if (loading) {
        drawSpinner(ren, {center.x, center.y - 12.f}, 14.f, time, theme->cursorNormal, opacity);
    }

    if (smallFont && !label.empty()) {
        std::string fitted = ellipsize(smallFont, label, inner.width - 20.f, 0.64f);
        nxui::Vec2 size = measureTextCached(smallFont, fitted);
        float textY = center.y + (loading ? 12.f : -size.y * 0.32f);
        ren.drawText(fitted,
                     {inner.x + (inner.width - size.x * 0.64f) * 0.5f, textY},
                     smallFont,
                     theme->textSecondary.withAlpha(0.92f * opacity),
                     0.64f);
    }
}

void drawHueSpectrumTrack(nxui::Renderer& ren, const nxui::Rect& track, float hue01, float opacity,
                          bool focused) {
    constexpr int kBands = 24;
    const float bandW = track.width / static_cast<float>(kBands);
    for (int i = 0; i < kBands; ++i) {
        const float hue = static_cast<float>(i) / static_cast<float>(kBands);
        ren.drawRect({track.x + bandW * static_cast<float>(i), track.y, bandW + 0.6f, track.height},
                     nxui::Color::fromHSL(hue, 0.80f, 0.52f, opacity));
    }
    ren.drawRoundedRectOutline(track,
                               focused ? nxui::Color(1.f, 1.f, 1.f, 0.55f * opacity)
                                       : nxui::Color(0.f, 0.f, 0.f, 0.28f * opacity),
                               track.height * 0.5f,
                               focused ? 2.f : 1.f);
    const float knobX = track.x + std::clamp(hue01, 0.f, 1.f) * track.width;
    const float knobR = track.height * 0.72f;
    const nxui::Vec2 knobC = {knobX, track.y + track.height * 0.5f};
    ren.drawCircle(knobC, knobR + 2.6f, nxui::Color(0.f, 0.f, 0.f, 0.35f * opacity));
    ren.drawCircle(knobC, knobR + 1.4f, nxui::Color(1.f, 1.f, 1.f, 0.90f * opacity));
    ren.drawCircle(knobC, knobR,
                   nxui::Color::fromHSL(std::clamp(hue01, 0.f, 1.f), 0.78f, 0.55f, opacity));
}

void drawTintTogglePill(nxui::Renderer& ren,
                        nxui::Font* font,
                        const nxui::Rect& pill,
                        bool enabled,
                        float opacity,
                        bool focused) {
    const nxui::Color pillBg = enabled
        ? nxui::Color(0.20f, 0.82f, 0.45f, 0.90f * opacity)
        : nxui::Color(0.35f, 0.38f, 0.45f, 0.75f * opacity);
    ren.drawRoundedRect(pill, pillBg, pill.height * 0.5f);
    if (focused)
        ren.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.55f * opacity),
                                   pill.height * 0.5f, 2.f);
    const float knobX = enabled ? (pill.x + pill.width - pill.height * 0.5f)
                                : (pill.x + pill.height * 0.5f);
    ren.drawCircle({knobX, pill.y + pill.height * 0.5f}, pill.height * 0.40f,
                   nxui::Color(1.f, 1.f, 1.f, opacity));
    if (font) {
        // Label drawn by caller beside the pill.
        (void)font;
    }
}

struct IconTintLayout {
    nxui::Rect tintLabelRow;
    nxui::Rect tintPill;
    nxui::Rect matchLabelRow;
    nxui::Rect matchPill;
    nxui::Rect flattenLabelRow;
    nxui::Rect flattenPill;
    nxui::Rect grayLabelRow;
    nxui::Rect grayPill;
    nxui::Rect hueLabel;
    nxui::Rect hueTrack;
    nxui::Rect satLabel;
    nxui::Rect satTrack;
    nxui::Rect lightLabel;
    nxui::Rect lightTrack;
};

// HSL above toggles so Apply is reached without brushing sliders (which break Match).
// Block is always vertically centered against the preview band — if HSL makes the
// stack taller than the art, scale gaps/rows so it still fits and can center.
IconTintLayout makeIconTintLayout(const nxui::Rect& band, bool showSliders, bool showHueSat) {
    IconTintLayout layout;
    constexpr float kPillW = 56.f;
    float rowH = 34.f;
    float pillH = 28.f;
    float toggleGap = 6.f;
    float labelH = 20.f;
    float trackH = 16.f;
    float labelGap = 5.f;
    float sectionGap = 14.f;
    float sliderToToggleGap = 12.f;

    auto measureBlockH = [&]() {
        const float togglesH = 4.f * rowH + 3.f * toggleGap;
        if (!showSliders)
            return togglesH;
        const int sliderCount = showHueSat ? 3 : 1;
        const float slidersH = static_cast<float>(sliderCount) * (labelH + labelGap + trackH)
            + static_cast<float>(std::max(0, sliderCount - 1)) * sectionGap
            + sliderToToggleGap;
        return togglesH + slidersH;
    };

    float blockH = measureBlockH();
    constexpr float kMinPad = 6.f;
    if (showSliders && band.height > 1.f && blockH + 2.f * kMinPad > band.height) {
        const float target = std::max(40.f, band.height - 2.f * kMinPad);
        const float s = std::clamp(target / blockH, 0.55f, 1.f);
        rowH *= s;
        pillH *= s;
        toggleGap *= s;
        labelH *= s;
        trackH *= s;
        labelGap *= s;
        sectionGap *= s;
        sliderToToggleGap *= s;
        blockH = measureBlockH();
    }
    float y = band.y + std::max(0.f, (band.height - blockH) * 0.5f);

    auto placeToggle = [&](nxui::Rect& labelRow, nxui::Rect& pill, float rowY) {
        labelRow = {band.x, rowY, band.width, rowH};
        pill = {band.x + band.width - kPillW - 2.f,
                rowY + std::max(1.f, (rowH - pillH) * 0.5f),
                kPillW,
                pillH};
    };

    if (showSliders) {
        if (showHueSat) {
            layout.hueLabel = {band.x, y, band.width, labelH};
            y = layout.hueLabel.bottom() + labelGap;
            layout.hueTrack = {band.x, y, band.width, trackH};
            y = layout.hueTrack.bottom() + sectionGap;
            layout.satLabel = {band.x, y, band.width, labelH};
            y = layout.satLabel.bottom() + labelGap;
            layout.satTrack = {band.x, y, band.width, trackH};
            y = layout.satTrack.bottom() + sectionGap;
            layout.lightLabel = {band.x, y, band.width, labelH};
            y = layout.lightLabel.bottom() + labelGap;
            layout.lightTrack = {band.x, y, band.width, trackH};
            y = layout.lightTrack.bottom() + sliderToToggleGap;
        } else {
            // Lightness alone reuses the hue slots (same as draw/touch path).
            layout.hueLabel = {band.x, y, band.width, labelH};
            y = layout.hueLabel.bottom() + labelGap;
            layout.hueTrack = {band.x, y, band.width, trackH};
            y = layout.hueTrack.bottom() + sliderToToggleGap;
            layout.satLabel = {};
            layout.satTrack = {};
            layout.lightLabel = {};
            layout.lightTrack = {};
        }
    } else {
        layout.hueLabel = {};
        layout.hueTrack = {};
        layout.satLabel = {};
        layout.satTrack = {};
        layout.lightLabel = {};
        layout.lightTrack = {};
    }

    placeToggle(layout.matchLabelRow, layout.matchPill, y);
    y = layout.matchLabelRow.bottom() + toggleGap;
    placeToggle(layout.tintLabelRow, layout.tintPill, y);
    y = layout.tintLabelRow.bottom() + toggleGap;
    placeToggle(layout.flattenLabelRow, layout.flattenPill, y);
    y = layout.flattenLabelRow.bottom() + toggleGap;
    placeToggle(layout.grayLabelRow, layout.grayPill, y);
    return layout;
}

// Landscape: large left preview + tint column. Portrait: stack preview above
// HSL/toggles so the tall canvas is not wasted on a skinny side-by-side split.
nxui::Rect colourIconPreviewBounds(const nxui::Rect& dialog, bool stackPortrait) {
    constexpr float kBodyTopInset = 78.f; // room for title above the studio preview
    constexpr float kBodyBottomInset = 92.f;
    const float bodyTop = dialog.y + kBodyTopInset;
    const float bodyH = dialog.height - kBodyTopInset - kBodyBottomInset;
    if (stackPortrait) {
        // Full-width collage; leave the lower ~55% for sliders + toggles.
        const float previewH = std::clamp(bodyH * 0.40f, 220.f, 360.f);
        return {
            dialog.x + 28.f,
            bodyTop,
            dialog.width - 56.f,
            previewH
        };
    }
    return {
        dialog.x + 28.f,
        bodyTop,
        dialog.width * 0.48f,
        bodyH
    };
}

nxui::Rect colourIconTintBand(const nxui::Rect& dialog, const nxui::Rect& preview,
                              bool tintExpanded, bool stackPortrait) {
    (void)tintExpanded;
    constexpr float kBodyBottomInset = 92.f;
    if (stackPortrait) {
        constexpr float kGap = 14.f;
        const float y = preview.bottom() + kGap;
        const float bottom = dialog.bottom() - kBodyBottomInset;
        return {
            dialog.x + 28.f,
            y,
            dialog.width - 56.f,
            std::max(80.f, bottom - y)
        };
    }
    // Same vertical span as the preview art — controls center against that tile
    // (Apply stays in the dialog footer and is not part of this band).
    return {
        preview.right() + 24.f,
        preview.y,
        std::max(160.f, dialog.right() - preview.right() - 46.f),
        std::max(80.f, preview.height)
    };
}

void drawGradientValueTrack(nxui::Renderer& ren,
                            const nxui::Rect& track,
                            float value01,
                            float opacity,
                            bool focused,
                            const std::function<nxui::Color(float)>& colorAt) {
    constexpr int kBands = 24;
    const float bandW = track.width / static_cast<float>(kBands);
    for (int i = 0; i < kBands; ++i) {
        const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(kBands);
        ren.drawRect({track.x + bandW * static_cast<float>(i), track.y, bandW + 0.6f, track.height},
                     colorAt(t).withAlpha(opacity));
    }
    ren.drawRoundedRectOutline(track,
                               focused ? nxui::Color(1.f, 1.f, 1.f, 0.55f * opacity)
                                       : nxui::Color(0.f, 0.f, 0.f, 0.28f * opacity),
                               track.height * 0.5f,
                               focused ? 2.f : 1.f);
    const float knobX = track.x + std::clamp(value01, 0.f, 1.f) * track.width;
    const float knobR = track.height * 0.72f;
    const nxui::Vec2 knobC = {knobX, track.y + track.height * 0.5f};
    ren.drawCircle(knobC, knobR + 2.6f, nxui::Color(0.f, 0.f, 0.f, 0.35f * opacity));
    ren.drawCircle(knobC, knobR + 1.4f, nxui::Color(1.f, 1.f, 1.f, 0.90f * opacity));
    ren.drawCircle(knobC, knobR, colorAt(std::clamp(value01, 0.f, 1.f)).withAlpha(opacity));
}

void drawThemePreview(nxui::Renderer& ren,
                      nxui::Font* smallFont,
                      const nxui::Theme* theme,
                      const nxui::Rect& rect,
                      const nxui::Texture* texture,
                      const std::string& placeholderLabel,
                      bool loading,
                      float time,
                      float opacity,
                      bool adaptiveTint = false,
                      bool iconPackGlass = false,
                      const nxui::Texture* contrastMask = nullptr,
                      const nxui::Color* customTint = nullptr,
                      bool shelfCover = false) {
    if (!theme)
        return;

    if (texture && texture->valid()) {
        nxui::Rect drawRect = rect;
        float corner = 14.f;
        if (shelfCover) {
            // eShop shelf / product hero: cover is the plane — no inset frame.
            ren.drawRoundedRect(rect, nxui::Color(0.f, 0.f, 0.f, 0.22f * opacity), 16.f);
            drawRect = rect;
            corner = 16.f;
        } else if (iconPackGlass) {
            // Little glass well inside the pack card - theme-coloured (no hard
            // #1c1e25 plate). Glyphs keep alpha and sit on this glass.
            const bool dark = theme->mode == nxui::ThemeMode::Dark;
            const nxui::Color glassBase = theme->panelBase.withAlpha((dark ? 0.58f : 0.78f) * opacity);
            const nxui::Color glassBorder = theme->panelBorder.withAlpha(0.20f * opacity);
            const nxui::Color glassHighlight = theme->panelHighlight.withAlpha(0.10f * opacity);
            ren.drawFrostedInset(rect, glassBase, glassBorder, glassHighlight, 14.f, opacity);
            drawRect = {rect.x + 10.f, rect.y + 10.f, rect.width - 20.f, rect.height - 20.f};
            corner = 10.f;
        } else {
            // Theme screenshots keep a framed inset well.
            ren.drawRoundedRect(rect, theme->panelBase.withAlpha(0.14f * opacity), 14.f);
            ren.drawRoundedRectOutline(rect, theme->panelBorder.withAlpha(0.18f * opacity), 14.f, 1.f);
            drawRect = {rect.x + 4.f, rect.y + 4.f, rect.width - 8.f, rect.height - 8.f};
            ren.drawRoundedRect(drawRect, nxui::Color(0.f, 0.f, 0.f, 0.14f * opacity), 12.f);
            corner = 12.f;
        }
        const nxui::Texture* drawTex = texture;
        nxui::Color tint = adaptiveTint
            ? theme->textPrimary.withAlpha(theme->textPrimary.a * opacity)
            : nxui::Color(1.f, 1.f, 1.f, opacity);
        if (!adaptiveTint && customTint && contrastMask && contrastMask->valid()) {
            drawTex = contrastMask;
            tint = customTint->withAlpha(customTint->a * opacity);
        }
        ren.drawTextureRounded(drawTex,
                               fitTextureRect(drawRect, drawTex),
                               corner,
                               tint);
        return;
    }

    drawPreviewPlaceholder(ren, smallFont, theme, rect, placeholderLabel, loading, time, opacity);
}

std::string transferLabel(const ThemeTransferState& state) {
    if (state.label().empty())
        return {};
    if (state.progress01() < 0.f || state.progress01() > 1.f)
        return state.label();

    int percent = (int)std::lround(state.progress01() * 100.f);
    return state.label() + " (" + std::to_string(percent) + "%)";
}

void drawTransferProgressTrack(nxui::Renderer& ren,
                               const nxui::Rect& track,
                               float progress01,
                               float opacity,
                               const nxui::Color& accent) {
    if (track.width <= 1.f || track.height <= 1.f)
        return;
    const float radius = track.height * 0.5f;
    ren.drawRoundedRect(track, nxui::Color(0.f, 0.f, 0.f, 0.42f * opacity), radius);
    ren.drawRoundedRectOutline(track, nxui::Color(1.f, 1.f, 1.f, 0.14f * opacity), radius, 1.f);
    if (progress01 < 0.f)
        return;
    const float fillW = std::max(track.height,
                                 track.width * std::clamp(progress01, 0.f, 1.f));
    ren.drawRoundedRect({track.x, track.y, fillW, track.height},
                        accent.withAlpha(0.95f * opacity),
                        radius);
}

} // namespace

bool ThemeShopScreen::isThemesTab() const {
    return m_tabIndex == 0;
}

bool ThemeShopScreen::isIconsTab() const {
    return m_tabIndex == 1;
}

bool ThemeShopScreen::isInstalledTab() const {
    return isThemesTab() && m_themesShelfMode == ShelfMode::Installed;
}

bool ThemeShopScreen::isCommunityTab() const {
    return isThemesTab() && m_themesShelfMode == ShelfMode::Shop;
}

bool ThemeShopScreen::isIconsInstalledMode() const {
    return isIconsTab() && m_iconsShelfMode == ShelfMode::Installed;
}

bool ThemeShopScreen::isIconsShopMode() const {
    return isIconsTab() && m_iconsShelfMode == ShelfMode::Shop;
}

bool ThemeShopScreen::showsCatalogRefresh() const {
    return isCommunityTab() || isIconsShopMode();
}

bool ThemeShopScreen::showsShelfBranch() const {
    return isThemesTab() || isIconsTab();
}

ThemeShopScreen::ShelfMode ThemeShopScreen::activeShelfMode() const {
    return isIconsTab() ? m_iconsShelfMode : m_themesShelfMode;
}

void ThemeShopScreen::setActiveShelfMode(ShelfMode mode) {
    ShelfMode& slot = isIconsTab() ? m_iconsShelfMode : m_themesShelfMode;
    const bool modeChanged = (slot != mode);
    slot = mode;
    m_shopBranchFocused = showsShelfBranch() && mode == ShelfMode::Shop
        && m_focusArea == FocusArea::Tabs;
    if (!modeChanged)
        return;
    closeDetail();
    currentScrollRowRef() = 0;
    applySearchFilter();
    if (isCommunityTab() || isIconsShopMode())
        ensureCommunityCatalogWarm();
    rebuildCurrentTab();
}

float ThemeShopScreen::tabBranchExtraHeight(int tabIndex) const {
    // Portrait icon rail lists shops as peer slots — no inset branch row.
    if (useTopTabRail())
        return 0.f;
    // Landscape: Theme Shop + Icon Shop stay visible under Themes/Icons.
    if (tabIndex != 0 && tabIndex != 1)
        return 0.f;
    return kShopBranchRow;
}

float ThemeShopScreen::topTabRailBranchStripHeight() const {
    return 0.f;
}

int ThemeShopScreen::shelfGridCols() const {
    return useTopTabRail() ? themeshop::layout::kPortraitGridCols
                           : themeshop::layout::kGridCols;
}

int ThemeShopScreen::shelfVisibleRows() const {
    return useTopTabRail() ? themeshop::layout::kPortraitVisibleRows
                           : themeshop::layout::kVisibleRows;
}

int ThemeShopScreen::shelfEntriesPerPage() const {
    return shelfGridCols() * shelfVisibleRows();
}

int ThemeShopScreen::topRailSlotCount() const {
    // Portrait peers + landscape L/R: Themes, Theme Shop, Icons, Icon Shop, …
    return std::max(1, (int)m_tabs.size()) + 2;
}

TabbedOverlayScreen::TabGlyph ThemeShopScreen::topRailSlotGlyph(int slot) const {
    switch (slot) {
    case 0: return TabGlyph::Themes;
    case 1: return TabGlyph::ThemeShop;
    case 2: return TabGlyph::ThemeIcons;
    case 3: return TabGlyph::IconShop;
    case 4: return TabGlyph::Sounds;
    case 5: return TabGlyph::Interface;
    case 6: return TabGlyph::LockScreen;
    default: return TabGlyph::None;
    }
}

std::string ThemeShopScreen::topRailSlotTitle(int slot) const {
    auto& i18n = nxui::I18n::instance();
    switch (slot) {
    case 0:
        return (m_tabs.size() > 0) ? m_tabs[0].name
            : i18n.tr("themeshop.tabs.themes", "Themes");
    case 1:
        return i18n.tr("themeshop.themes.shop_item", "Theme Shop");
    case 2:
        return (m_tabs.size() > 1) ? m_tabs[1].name
            : i18n.tr("themeshop.tabs.icons", "Icons");
    case 3:
        return i18n.tr("themeshop.icons.shop_item", "Icon Shop");
    case 4:
        return (m_tabs.size() > 2) ? m_tabs[2].name
            : i18n.tr("themeshop.tabs.sounds", "Sounds");
    case 5:
        return (m_tabs.size() > 3) ? m_tabs[3].name
            : i18n.tr("themeshop.tabs.interface", "Interface");
    case 6:
        return (m_tabs.size() > 4) ? m_tabs[4].name
            : i18n.tr("themeshop.tabs.lock_screen", "Lock Screen");
    default:
        return {};
    }
}

int ThemeShopScreen::topRailFocusIndex() const {
    return currentRailFocusIndex();
}

void ThemeShopScreen::activateTopRailSlot(int slot) {
    // Always walk shop peers (portrait icons + landscape L/R). Do not fall
    // through to plain tab indices — that skips Theme Shop / Icon Shop.
    if (slot < 0 || slot >= topRailSlotCount())
        return;
    int tabIndex = 0;
    bool shopBranch = false;
    if (slot <= 1) {
        tabIndex = 0;
        shopBranch = (slot == 1);
    } else if (slot <= 3) {
        tabIndex = 1;
        shopBranch = (slot == 3);
    } else {
        tabIndex = slot - 2;
        shopBranch = false;
    }
    focusRailSlot(tabIndex, shopBranch);
}

void ThemeShopScreen::focusRailSlot(int tabIndex, bool shopBranch) {
    tabIndex = std::clamp(tabIndex, 0, std::max(0, (int)m_tabs.size() - 1));
    const bool tabChanged = (tabIndex != m_tabIndex);
    if (tabChanged) {
        m_tabSwitchDir = (tabIndex > m_tabIndex) ? 1 : -1;
        m_tabIndex = tabIndex;
        m_contentIdx = 0;
        m_scrollY = 0.f;
        m_scrollTarget = 0.f;
        m_contentSlideAnim.setImmediate(0.f);
        m_contentSlideAnim.set(1.f, 0.28f, nxui::Easing::outCubic);
        m_contentStaggerT = 0.f;
        m_tabAccentW.setImmediate(1.f);
        m_tabAccentW.set(3.f, 0.32f, nxui::Easing::outExpo);
        closeDropdown(false);
        m_lastCustomTabIndex = tabIndex;
        m_contentFocusArea = ContentFocusArea::Grid;
        closeDetail();
    }
    m_focusArea = FocusArea::Tabs;
    m_shopBranchFocused = shopBranch && (tabIndex == 0 || tabIndex == 1);
    if (tabIndex == 0 || tabIndex == 1) {
        setActiveShelfMode(m_shopBranchFocused ? ShelfMode::Shop : ShelfMode::Installed);
        // setActiveShelfMode no-ops when that shelf was already in mode — still
        // rebuild when the parent tab itself changed (Themes ↔ Icons).
        if (tabChanged)
            rebuildCurrentTab();
    } else if (tabChanged) {
        rebuildCurrentTab();
    }
}

int ThemeShopScreen::currentRailFocusIndex() const {
    // Visual order: Themes, Theme Shop, Icons, Icon Shop, Sounds, Interface, Lock…
    // Shelf mode counts even when focus is in content so L/R steps from the shop
    // you are viewing (not back onto the same shop again).
    const bool onShop = (m_shopBranchFocused
        || (showsShelfBranch() && activeShelfMode() == ShelfMode::Shop));
    if (m_tabIndex <= 0)
        return onShop ? 1 : 0;
    if (m_tabIndex == 1)
        return onShop ? 3 : 2;
    // After the two shop insets, remaining tabs are plain one-to-one.
    return m_tabIndex + 2;
}

bool ThemeShopScreen::stepRailFocus(int delta) {
    if (delta == 0 || m_tabs.empty())
        return false;
    const int railCount = (int)m_tabs.size() + 2; // + Theme Shop + Icon Shop
    const int next = currentRailFocusIndex() + delta;
    if (next < 0 || next >= railCount)
        return false;

    int tabIndex = 0;
    bool shopBranch = false;
    if (next <= 1) {
        tabIndex = 0;
        shopBranch = (next == 1);
    } else if (next <= 3) {
        tabIndex = 1;
        shopBranch = (next == 3);
    } else {
        tabIndex = next - 2;
        shopBranch = false;
    }
    focusRailSlot(tabIndex, shopBranch);
    return true;
}

bool ThemeShopScreen::tabBranchConsumesFocus() const {
    // Portrait: shops are peer icon slots — parent tab keeps normal selection chrome.
    if (useTopTabRail())
        return false;
    return showsShelfBranch() && m_shopBranchFocused && m_focusArea == FocusArea::Tabs;
}

bool ThemeShopScreen::tabBranchHitTest(float x, float y, int& outTabIndex) const {
    if (useTopTabRail())
        return false;
    if (m_themeShopBranchRect.width > 1.f && m_themeShopBranchRect.contains(x, y)) {
        outTabIndex = 0;
        return true;
    }
    if (m_iconShopBranchRect.width > 1.f && m_iconShopBranchRect.contains(x, y)) {
        outTabIndex = 1;
        return true;
    }
    return false;
}

bool ThemeShopScreen::tabFocusCursorRect(nxui::Rect& outRect) const {
    if (useTopTabRail() || !tabBranchConsumesFocus() || m_shopBranchRect.width <= 1.f)
        return false;
    outRect = m_shopBranchRect.expanded(1.f);
    return true;
}

void ThemeShopScreen::onTabRailParentActivated(int tabIndex) {
    if (tabIndex != 0 && tabIndex != 1)
        return;
    m_shopBranchFocused = false;
    setActiveShelfMode(ShelfMode::Installed);
}

bool ThemeShopScreen::onTabRailBranchActivated(int parentTabIndex) {
    if (parentTabIndex != 0 && parentTabIndex != 1)
        return false;
    focusRailSlot(parentTabIndex, true);
    return true;
}

void ThemeShopScreen::drawTabBranch(nxui::Renderer& ren,
                                    int tabIndex,
                                    const nxui::Rect& branchRect,
                                    float opacity) {
    if (!m_theme || !m_font || (tabIndex != 0 && tabIndex != 1))
        return;
    if (branchRect.width <= 1.f || branchRect.height <= 1.f)
        return;

    auto& i18n = nxui::I18n::instance();
    nxui::Rect r = branchRect;
    if (tabIndex == 0)
        m_themeShopBranchRect = r;
    else if (tabIndex == 1)
        m_iconShopBranchRect = r;
    // Focus cursor uses the active parent's shop child rect.
    if (tabIndex == m_tabIndex)
        m_shopBranchRect = r;

    const bool shopActive = (tabIndex == m_tabIndex)
        && activeShelfMode() == ShelfMode::Shop;
    const float alpha = opacity;
    const bool dark = m_theme->mode == nxui::ThemeMode::Dark;

    // Peer tab chrome — same wash / accent / icon+label as SettingsTabWidget.
    if (shopActive) {
        ren.drawRoundedRect(
            r,
            m_theme->panelBase.withAlpha((dark ? 0.50f : 0.56f) * alpha),
            14.f);
        const float accentH = std::max(16.f, r.height * 0.46f);
        const float accentY = r.y + (r.height - accentH) * 0.5f;
        ren.drawRoundedRect(
            {r.x + 8.f, accentY, 3.f, accentH},
            m_theme->cursorNormal.withAlpha(0.92f * alpha),
            2.f);
        ren.drawRoundedRect(
            {r.x + 16.f, r.bottom() - 5.f, std::max(24.f, r.width - 32.f), 2.f},
            m_theme->cursorNormal.withAlpha(0.18f * alpha),
            1.f);
    }

    const auto shopGlyph = (tabIndex == 1)
        ? TabGlyph::IconShop
        : TabGlyph::ThemeShop;
    const nxui::Color iconCol = (shopActive ? m_theme->textPrimary : m_theme->textSecondary)
        .withAlpha(alpha);
    const float iconScale = std::clamp(r.height / 42.f, 0.80f, 1.12f);
    drawTabGlyph(ren, shopGlyph, {r.x + 30.f, r.y + r.height * 0.48f}, iconCol, iconScale,
                 m_iconFont);

    const std::string label = (tabIndex == 1)
        ? i18n.tr("themeshop.icons.shop_item", "Icon Shop")
        : i18n.tr("themeshop.themes.shop_item", "Theme Shop");
    constexpr float kPadLeft = 58.f;
    constexpr float kPadRight = 16.f;
    float scale = shopActive ? 0.91f : 0.87f;
    nxui::Vec2 size = measureTextCached(m_font, label);
    if (size.x > 0.f && r.width > kPadLeft + kPadRight + 4.f)
        scale = std::max(0.55f, std::min(scale, (r.width - kPadLeft - kPadRight) / size.x));
    ren.drawText(label,
                 {r.x + kPadLeft, r.y + (r.height - size.y * scale) * 0.5f},
                 m_font,
                 (shopActive ? m_theme->textPrimary : m_theme->textSecondary).withAlpha(alpha),
                 scale);
}

int ThemeShopScreen::currentEntryCount() const {
    if (isCommunityTab())
        return (int)m_communityEntries.size();
    if (isIconsTab())
        return (int)m_iconPackEntries.size();
    return (int)m_themeShopEntries.size();
}

int ThemeShopScreen::currentSelectedIndex() const {
    if (isCommunityTab()) {
        for (int i = 0; i < (int)m_communityEntries.size(); ++i) {
            if (m_communityEntries[i].id == m_communitySelectedId)
                return i;
        }
        return m_communityEntries.empty() ? -1 : 0;
    }
    if (isIconsTab()) {
        for (int i = 0; i < (int)m_iconPackEntries.size(); ++i) {
            if (m_iconPackEntries[i].id == m_iconPackSelectedId)
                return i;
        }
        return m_iconPackEntries.empty() ? -1 : 0;
    }

    for (int i = 0; i < (int)m_themeShopEntries.size(); ++i) {
        if (m_themeShopEntries[i].id == m_themeShopSelectedId)
            return i;
    }
    return m_themeShopEntries.empty() ? -1 : 0;
}

void ThemeShopScreen::setCurrentSelectedIndex(int idx) {
    int count = currentEntryCount();
    if (count <= 0)
        return;

    idx = std::clamp(idx, 0, count - 1);
    if (isCommunityTab())
        m_communitySelectedId = m_communityEntries[(size_t)idx].id;
    else if (isIconsTab())
        m_iconPackSelectedId = m_iconPackEntries[(size_t)idx].id;
    else
        m_themeShopSelectedId = m_themeShopEntries[(size_t)idx].id;
}

int ThemeShopScreen::pageCount() const {
    int count = currentEntryCount();
    return std::max(1, (count + shelfEntriesPerPage() - 1) / shelfEntriesPerPage());
}

int ThemeShopScreen::currentPage() const {
    int count = currentEntryCount();
    if (count <= 0)
        return 0;
    int scrollRow = isCommunityTab() ? m_communityScrollRow
                  : (isIconsTab() ? m_iconPackScrollRow : m_installedScrollRow);
    return std::clamp(scrollRow / shelfVisibleRows(), 0, pageCount() - 1);
}

void ThemeShopScreen::setCurrentPage(int page) {
    int count = currentEntryCount();
    if (count <= 0) {
        currentScrollRowRef() = 0;
        return;
    }

    page = std::clamp(page, 0, pageCount() - 1);
    int target = std::min(count - 1, page * shelfEntriesPerPage());
    setCurrentSelectedIndex(target);
    currentScrollRowRef() = page * shelfVisibleRows();
}

void ThemeShopScreen::stepPage(int delta) {
    int before = currentPage();
    setCurrentPage(before + delta);
    if (currentPage() == before || delta == 0)
        return;
    // Presence, not noise: short lateral settle when flipping shelves.
    m_pageSlideFrom = delta > 0 ? 1.f : -1.f;
    m_pageSlideAnim.setImmediate(1.f);
    m_pageSlideAnim.set(0.f, 0.20f, nxui::Easing::outCubic);
    // Kick decode for the landing page at slide start so cold flips recover faster.
    if (isCommunityTab())
        primeVisibleCommunityPreviews();
    else if (isInstalledTab() || isIconsTab())
        primeVisibleInstalledPreviews();
}

int& ThemeShopScreen::currentScrollRowRef() {
    if (isCommunityTab())
        return m_communityScrollRow;
    if (isIconsTab())
        return m_iconPackScrollRow;
    return m_installedScrollRow;
}

void ThemeShopScreen::ensureSelectionVisible() {
    int count = currentEntryCount();
    if (count <= 0) {
        currentScrollRowRef() = 0;
        return;
    }

    int& scrollRow = currentScrollRowRef();
    int maxPageScroll = std::max(0, (pageCount() - 1) * shelfVisibleRows());
    scrollRow = std::clamp(scrollRow, 0, maxPageScroll);

    int page = std::clamp(scrollRow / shelfVisibleRows(), 0, pageCount() - 1);
    int pageStart = page * shelfEntriesPerPage();
    int pageEnd = std::min(count, pageStart + shelfEntriesPerPage());
    int selected = std::max(0, currentSelectedIndex());
    if (selected < pageStart || selected >= pageEnd)
        setCurrentSelectedIndex(std::min(count - 1, pageStart));
}

void ThemeShopScreen::openDetail() {
    if (currentEntryCount() <= 0)
        return;
    m_detailOpen = true;
    m_detailSheetAnim.setImmediate(0.f);
    m_detailSheetAnim.set(1.f, 0.22f, nxui::Easing::outCubic);
    m_detailFullscreen = false;
    m_detailFullscreenAnim.setImmediate(0.f);
    m_contentFocusArea = ContentFocusArea::Grid;
    m_detailButtonIndex = 0;
    m_detailScreenshotIndex = 0;
    m_detailPreviewButtonIndex = 0;
    // Always land on Apply. Icons: Up → tint, Left → preview. Installed /
    // Community: Up → preview. Down from preview/tint returns here.
    m_detailFocusArea = DetailFocusArea::Buttons;
    m_focusArea = FocusArea::Content;

    beginIconPackTintDraft();

    if (isCommunityTab())
        primeCommunityPreview(currentDetailCommunityPreviewPath());
}

void ThemeShopScreen::closeDetail() {
    m_detailOpen = false;
    m_detailSheetAnim.set(0.f, 0.16f, nxui::Easing::outCubic);
    m_detailFullscreen = false;
    m_detailFullscreenAnim.setImmediate(0.f);
    // Avoid lerping the blue ring from the detail Apply button through the
    // bottom-left card before settling on the real selection.
    m_snapGridFocus = true;
    m_detailFocusArea = DetailFocusArea::Buttons;
    m_detailButtonIndex = 0;
    m_detailPreviewButtonIndex = 0;
    m_detailScreenshotIndex = 0;
    if (!m_packageTransferState.isRunning()) {
        m_packageTransferState.reset();
        m_packageTransferThemeId.clear();
        m_packageTransferInstallMode = false;
    }
    // Keep Community covers warm while a package transfer runs in the background.
    discardIconPackTintDraft();
}

int ThemeShopScreen::detailButtonCount() const {
    if (isCommunityTab())
        return selectedCommunityThemeEntry() ? 2 : 0;

    const auto* entry = selectedThemeShopEntry();
    if (!entry)
        return 0;
    if (isIconsTab()) {
        if (!entry->installed)
            return 2; // Install / Download + Apply
        return entry->removable ? 2 : 1; // Apply [/ Remove]
    }
    return entry->removable ? 2 : 1;
}

void ThemeShopScreen::activateDetailButton(int buttonIndex) {
    auto& i18n = nxui::I18n::instance();

    if (isCommunityTab()) {
        const auto* entry = selectedCommunityThemeEntry();
        if (!entry)
            return;

        if (m_packageTransferState.isRunning()) {
            requestToast(i18n.tr("themeshop.community.transfer_busy",
                                 "Another theme transfer is already running."),
                         2.5f);
            return;
        }

        std::string themeId = entry->id;
        if (buttonIndex == 0) {
            // Plain Install stays one-tap (Replace dialog still gates overwrites).
            if (m_themeShopDownloadCb) {
                m_themeShopDownloadCb(themeId);
            } else {
                requestToast(i18n.tr("themeshop.community.install_pending", "Install flow is not wired yet."), 2.5f);
            }
        } else if (buttonIndex == 1) {
            requestDialog(
                i18n.tr("themeshop.community.download_apply_confirm_title", "Download And Apply"),
                i18n.tr("themeshop.community.download_apply_confirm",
                        "Download this theme and apply it to HOME now?"),
                {{i18n.tr("button.cancel", "Cancel"), {}},
                 {i18n.tr("themeshop.community.download_apply", "Download + Apply"),
                  [this, themeId]() {
                      if (m_themeShopDownloadInstallCb)
                          m_themeShopDownloadInstallCb(themeId);
                      else
                          requestToast(nxui::I18n::instance().tr(
                                           "themeshop.community.download_apply_pending",
                                           "Download + apply flow is not wired yet."),
                                       2.5f);
                  }}});
        }
        return;
    }

    const auto* entry = selectedThemeShopEntry();
    if (!entry)
        return;

    std::string themeId = entry->id;
    bool removable = entry->removable;

    if (isIconsTab()) {
        if (!entry->installed) {
            if (buttonIndex == 0) {
                // Plain Install stays one-tap.
                closeDetail();
                if (m_iconPackDownloadCb)
                    m_iconPackDownloadCb(themeId);
                return;
            }
            requestDialog(
                i18n.tr("themeshop.icons.download_apply_confirm_title", "Download And Apply"),
                i18n.tr("themeshop.icons.download_apply_confirm",
                        "Download this icon pack and apply it now?"),
                {{i18n.tr("button.cancel", "Cancel"), {}},
                 {i18n.tr("themeshop.community.download_apply", "Download + Apply"),
                  [this, themeId]() {
                      closeDetail();
                      if (m_iconPackDownloadApplyCb)
                          m_iconPackDownloadApplyCb(themeId);
                  }}});
            return;
        }
        // Commit draft tint before closing so Apply publishes HSL + HOME chrome.
        if (buttonIndex == 0)
            commitDraftIconPackTint();
        closeDetail();
        if (buttonIndex == 0) {
            if (m_iconPackApplyCb)
                m_iconPackApplyCb(themeId);
        } else if (buttonIndex == 1 && removable && m_iconPackDeleteCb) {
            // App callback already shows a Remove confirm.
            m_iconPackDeleteCb(themeId);
        }
        return;
    }

    if (buttonIndex == 0) {
        closeDetail();
        if (m_themeShopApplyCb)
            m_themeShopApplyCb(themeId);
    } else if (buttonIndex == 1 && removable) {
        // Keep the product sheet up until Remove is confirmed in the app dialog.
        if (m_themeShopDeleteCb)
            m_themeShopDeleteCb(themeId);
    }
}

void ThemeShopScreen::updateCustomContent(float dt) {
    // Track tab changes even on Sounds/Interface. Those tabs early-out below, and
    // skipping this left m_lastCustomTabIndex stuck on Icons — Sounds→Icons then
    // looked like "no change" and kept Icon Shop content under a focused parent.
    if (m_lastCustomTabIndex != m_tabIndex) {
        m_lastCustomTabIndex = m_tabIndex;
        m_contentFocusArea = ContentFocusArea::Grid;
        closeDetail();
        // Theme Shop / Icon Shop stay pinned under Themes/Icons. Default to the
        // parent Installed shelf when landing via generic tab cycling.
        if (isThemesTab() || isIconsTab()) {
            if (!m_shopBranchFocused
                && activeShelfMode() != ShelfMode::Installed)
                setActiveShelfMode(ShelfMode::Installed);
        } else {
            m_shopBranchFocused = false;
        }
    }

    if (!usesCustomContentLayout())
        return;

    // L/R cycle tabs (shoulderCyclesTopTabs). ZL/ZR page shelves in both orients.
    if (m_input && m_showing && !m_detailOpen && pageCount() > 1) {
        if (m_input->isDown(nxui::Button::ZL))
            stepPage(-1);
        else if (m_input->isDown(nxui::Button::ZR))
            stepPage(1);
    }

    m_detailSheetAnim.update(std::min(dt, 0.03f));
    m_detailFullscreenAnim.update(std::min(dt, 0.03f));
    m_pageSlideAnim.update(std::min(dt, 0.03f));

    if (!m_showing) {
        closeDetail();
        // Soft-trim-only left ~10 MB Applet free — Frame Tap needs ~30 MB to
        // remount while SwitchU stays up. Hard-drop preview GPU once on hide;
        // catalog + SD disk cache stay warm for the next open.
        if (!m_previewPausedWhileHidden) {
            pausePreviewWorkForSleep();
            releasePreviewCachesOnHide();
            m_previewPausedWhileHidden = true;
        }
        return;
    }
    m_previewPausedWhileHidden = false;

    // Bootstrap Community catalog while on Installed; neighborhood prefetch only
    // off the Community tab (on-tab priming owns the visible shelf).
    ensureCommunityCatalogWarm();
    (void)pollCommunityCatalog();
    if (!isCommunityTab())
        prefetchCommunityShelfNeighborhood();

    if (isCommunityTab()) {
        if (m_hasPendingCommunityPreviewWork)
            syncFinishedCommunityPreviewLoads();
    } else if (isInstalledTab() || isIconsTab()) {
        if (!m_packageTransferState.isRunning())
            primeVisibleInstalledPreviews();
        syncFinishedInstalledPreviewLoads();
        // Drip one Community warm upload only when installed had nothing to do.
        if (!m_hasPendingInstalledPreviewWork && m_hasPendingCommunityPreviewWork)
            syncFinishedCommunityPreviewLoads();
    } else if (m_hasPendingCommunityPreviewWork) {
        syncFinishedCommunityPreviewLoads();
    }

    const bool showClear = !m_searchQuery.empty();
    const int headerButtonCount = headerActionCount(showsCatalogRefresh(), showClear);
    m_headerButtonIndex = std::clamp(m_headerButtonIndex, 0, std::max(0, headerButtonCount - 1));

    if (currentEntryCount() <= 0) {
        if (m_focusArea == FocusArea::Content)
            m_focusArea = FocusArea::Tabs;
        currentScrollRowRef() = 0;
        closeDetail();
        return;
    }

    ensureSelectionVisible();

    if (isCommunityTab()) {
        // Keep covers during package install — only skip heavy neighbor primes
        // while the transfer is saturating the thread pool / network.
        clampDetailScreenshotIndex();
        int previewButtonCount = detailScreenshotCount() > 0 ? 1 : 0;
        if (previewButtonCount <= 0) {
            m_detailPreviewButtonIndex = 0;
            if (m_detailFocusArea == DetailFocusArea::Preview)
                m_detailFocusArea = DetailFocusArea::Buttons;
        } else {
            m_detailPreviewButtonIndex = 0;
        }
        if (!m_packageTransferState.isRunning()) {
            std::string primeKey = std::to_string(m_communityRevision)
                + "|" + m_communitySelectedId
                + "|" + std::to_string(m_communityScrollRow)
                + "|" + std::to_string(m_detailOpen ? 1 : 0)
                + "|" + std::to_string(m_detailScreenshotIndex);
            if (primeKey != m_lastPreviewPrimeKey) {
                // Trim only when scroll changes - not every detail open/close
                // (open/close was soft-trim thrashing covers <-> screenshots).
                const bool pageChanged = m_lastPreviewPrimeKey.empty()
                    || primeKey.find('|') == std::string::npos
                    || ([&]() {
                           auto field = [](const std::string& s, int idx) -> std::string {
                               std::size_t start = 0;
                               for (int i = 0; i < idx; ++i) {
                                   std::size_t p = s.find('|', start);
                                   if (p == std::string::npos) return {};
                                   start = p + 1;
                               }
                               std::size_t p = s.find('|', start);
                               return s.substr(start, p == std::string::npos ? std::string::npos : p - start);
                           };
                           return field(primeKey, 2) != field(m_lastPreviewPrimeKey, 2);
                       })();
                m_lastPreviewPrimeKey = std::move(primeKey);
                // Never trim on page change — Texture dtor waitIdle hitch fought
                // cold flips. Size-based trim when leaving Community is enough.
                (void)pageChanged;
            }
            // Always re-attempt primes so Idle slots can start when a download slot frees.
            primeVisibleCommunityPreviews();
        }
    } else {
        // Away from Community: soft-trim at most occasionally — Texture dtor
        // waitIdle's, and rebuilding preferred sets every frame was hitchy.
        if (!m_communityPreviewCache.empty()
            && m_pageSlideAnim.value() <= 0.05f
            && m_communityPreviewCache.size() > 36u)
            trimCommunityPreviewCache();
        if (isInstalledTab() || isIconsTab())
            trimInstalledPreviewCache();
    }

    updateTintSliderAnalog(dt);
}

bool ThemeShopScreen::handleCustomPressA() {
    if (m_focusArea == FocusArea::Tabs) {
        if (currentEntryCount() > 0) {
            m_focusArea = FocusArea::Content;
            m_contentFocusArea = ContentFocusArea::Grid;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }

        {
            m_focusArea = FocusArea::Content;
            m_contentFocusArea = ContentFocusArea::Header;
            m_headerButtonIndex = 0;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
    }

    if (!m_detailOpen && m_contentFocusArea == ContentFocusArea::Header) {
        const bool hasRefresh = showsCatalogRefresh();
        const bool showClear = !m_searchQuery.empty();
        int actionIndex = 0;
        const int refreshIndex = hasRefresh ? actionIndex++ : -1;
        const int sortIndex = actionIndex++;
        const int searchIndex = actionIndex++;
        const int clearIndex = showClear ? actionIndex++ : -1;
        if (m_headerButtonIndex == refreshIndex) {
            refreshCommunityCatalog(true);
        } else if (m_headerButtonIndex == sortIndex) {
            cycleCatalogSortMode();
        } else if (m_headerButtonIndex == clearIndex) {
            clearSearchQuery();
        } else if (m_headerButtonIndex == searchIndex) {
            promptSearchQuery();
        }
        if (m_activateSfxCb) m_activateSfxCb();
        return true;
    }

    if (!m_detailOpen && m_contentFocusArea == ContentFocusArea::Pager) {
        int before = currentPage();
        if (m_pageButtonIndex == 0)
            stepPage(-1);
        else
            stepPage(1);
        if (before != currentPage() && m_navSfxCb)
            m_navSfxCb();
        return true;
    }

    if (m_detailOpen) {
        if (m_detailFullscreen) {
            m_detailFullscreen = false;
            m_detailFullscreenAnim.set(0.f, 0.16f, nxui::Easing::outQuad);
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }

        if (m_detailFocusArea == DetailFocusArea::Preview
            && (isCommunityTab() ? detailScreenshotCount() > 0
                                 : (selectedThemeShopEntry() && !selectedThemeShopEntry()->coverPath.empty()))) {
            m_detailFullscreen = true;
            m_detailFullscreenAnim.set(1.f, 0.18f, nxui::Easing::outCubic);
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }

        if (m_detailFocusArea == DetailFocusArea::TintToggle) {
            setIconCustomTintEnabled(!selectedIconCustomTint());
            if (selectedIconCustomTint()) {
                m_detailFocusArea = selectedIconShowsHueSat()
                    ? DetailFocusArea::TintHue : DetailFocusArea::TintLight;
            }
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::MatchThemeToggle) {
            setIconMatchThemeEnabled(!selectedIconPackTint().matchTheme);
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::FlattenToggle) {
            setIconFlattenEnabled(!selectedIconPackTint().flatten);
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::GrayscaleToggle) {
            setIconGrayscaleEnabled(!selectedIconPackTint().grayscale);
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }

        if (m_detailFocusArea == DetailFocusArea::TintHue
            || m_detailFocusArea == DetailFocusArea::TintSat
            || m_detailFocusArea == DetailFocusArea::TintLight) {
            if (m_activateSfxCb) m_activateSfxCb();
            return true;
        }

        activateDetailButton(m_detailButtonIndex);
        if (m_activateSfxCb) m_activateSfxCb();
        return true;
    }

    if (currentEntryCount() > 0) {
        openDetail();
        if (m_activateSfxCb) m_activateSfxCb();
        return true;
    }

    return false;
}

void ThemeShopScreen::currentAccessibilityParts(std::string& context,
                                                std::string& position,
                                                std::string& summary,
                                                bool& forceRepeat) const {
    if (!usesCustomContentLayout()) {
        TabbedOverlayScreen::currentAccessibilityParts(context, position, summary, forceRepeat);
        return;
    }

    context.clear();
    position.clear();
    summary.clear();
    forceRepeat = false;

    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return;

    auto& i18n = nxui::I18n::instance();
    const std::string tabName = m_tabs[(size_t)m_tabIndex].name;
    if (m_focusArea == FocusArea::Tabs) {
        context = i18n.tr("accessibility.context.themes", "Themes");
        if (m_accessibilitySpeakPosition) {
            position = std::to_string(m_tabIndex + 1) + " "
                     + i18n.tr("accessibility.context.of", "of") + " "
                     + std::to_string((int)m_tabs.size());
        }
        if (tabBranchConsumesFocus()) {
            const std::string shopName = isIconsTab()
                ? i18n.tr("themeshop.icons.shop_item", "Icon Shop")
                : i18n.tr("themeshop.themes.shop_item", "Theme Shop");
            summary = shopName;
            if (m_accessibilitySpeakHints)
                summary += ". " + i18n.tr("accessibility.themeshop.shop_branch",
                    "A or right to enter. Up and down to change tab. B to close.");
        } else {
            summary = i18n.tr("accessibility.settings.tab_prefix", "Tab") + " " + tabName;
            if (m_accessibilitySpeakHints)
                summary += ". " + i18n.tr("accessibility.settings.tab_actions",
                    "A or right to enter. Up and down to change tab. B to close.");
        }
        return;
    }

    context = tabName;

    if (m_detailOpen) {
        std::string themeName;
        std::string author;
        if (isCommunityTab()) {
            if (const auto* entry = selectedCommunityThemeEntry()) {
                themeName = entry->name;
                author = entry->author;
            }
        } else if (const auto* entry = selectedThemeShopEntry()) {
            themeName = entry->name;
            author = entry->author;
        }
        if (themeName.empty())
            themeName = i18n.tr("settings.tabs.theme", "Theme");

        if (m_detailFullscreen) {
            summary = i18n.tr("themeshop.accessibility.fullscreen_preview", "Fullscreen preview")
                    + ". " + themeName;
            if (m_accessibilitySpeakHints)
                summary += ". " + i18n.tr("themeshop.accessibility.fullscreen_actions", "B to close the preview.");
            return;
        }

        std::string area = (m_detailFocusArea == DetailFocusArea::Preview)
            ? i18n.tr("themeshop.accessibility.preview_area", "Preview")
            : i18n.tr("themeshop.accessibility.actions_area", "Actions");
        summary = i18n.tr("themeshop.accessibility.detail", "Detail")
                + ". " + themeName + ". " + area;
        if (!author.empty())
            summary += ". " + i18n.tr("themeshop.accessibility.author", "Author") + ": " + author;
        if (m_accessibilitySpeakHints)
            summary += ". " + i18n.tr("themeshop.accessibility.detail_actions", "Left and right to change control. A to confirm. B to go back.");
        return;
    }

    if (m_contentFocusArea == ContentFocusArea::Header) {
        summary = isCommunityTab()
            ? i18n.tr("themeshop.accessibility.search_refresh", "Search and refresh")
            : i18n.tr("themeshop.accessibility.search_bar", "Search bar");
        if (m_accessibilitySpeakHints) {
            summary += ". " + (isCommunityTab()
                ? i18n.tr("themeshop.accessibility.header_actions", "Left and right to choose. A to confirm. Down to the grid.")
                : i18n.tr("themeshop.accessibility.search_actions", "A to search. Down to the grid."));
        }
        return;
    }

    if (m_contentFocusArea == ContentFocusArea::Pager) {
        summary = i18n.tr("themeshop.accessibility.pagination", "Pagination");
        if (m_accessibilitySpeakHints)
            summary += ". " + i18n.tr("themeshop.accessibility.pagination_actions", "Left and right to change button. A to change page. Up to the grid.");
        return;
    }

    std::string themeName;
    std::string detail;
    if (isCommunityTab()) {
        if (const auto* entry = selectedCommunityThemeEntry()) {
            themeName = entry->name;
            detail = entry->author;
        }
    } else if (const auto* entry = selectedThemeShopEntry()) {
        themeName = entry->name;
        detail = entry->source;
        if (entry->active)
            detail = detail.empty() ? "Actif" : detail + ", actif";
    }

    if (themeName.empty())
        themeName = i18n.tr("themeshop.accessibility.no_theme", "No theme");

    summary = themeName;
    if (!detail.empty())
        summary += ". " + detail;
    if (m_accessibilitySpeakPosition) {
        const int count = currentEntryCount();
        const int selected = currentSelectedIndex();
        if (selected >= 0 && count > 0) {
            position = std::to_string(selected + 1) + " "
                     + i18n.tr("accessibility.context.of", "of") + " "
                     + std::to_string(count);
        }
    }
    if (m_accessibilitySpeakHints)
        summary += ". " + i18n.tr("themeshop.accessibility.grid_actions", "Directional pad to navigate. A to open details. B to return to tabs.");
}

std::string ThemeShopScreen::currentAccessibilitySummary() const {
    std::string context;
    std::string position;
    std::string summary;
    bool forceRepeat = false;
    currentAccessibilityParts(context, position, summary, forceRepeat);
    std::string out = context;
    if (!summary.empty())
        out += (out.empty() ? "" : ". ") + summary;
    if (!position.empty())
        out += (out.empty() ? "" : ". ") + position;
    return out;
}

bool ThemeShopScreen::handleCustomPressB() {
    if (m_detailFullscreen) {
        m_detailFullscreen = false;
        m_detailFullscreenAnim.set(0.f, 0.16f, nxui::Easing::outQuad);
        if (m_closeSfxCb) m_closeSfxCb();
        return true;
    }

    if (m_detailOpen) {
        closeDetail();
        if (m_closeSfxCb) m_closeSfxCb();
        return true;
    }

    if (m_focusArea == FocusArea::Content) {
        m_focusArea = FocusArea::Tabs;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    return false;
}

bool ThemeShopScreen::handleCustomPressX() {
    bool handled = promptSearchQuery();
    if (handled && m_activateSfxCb)
        m_activateSfxCb();
    return handled;
}

bool ThemeShopScreen::handleCustomNavUp() {
    if (m_detailFullscreen)
        return true;
    if (m_detailOpen) {
        const bool canFocusPreview = isCommunityTab()
            ? detailScreenshotCount() > 0
            : (selectedThemeShopEntry() && !selectedThemeShopEntry()->coverPath.empty());
        if (showSelectedIconTintControls()) {
            // Apply Up → toggles → sliders (above) → Preview. Sliders sit above
            // toggles so the Apply path does not brush HSL and break Match.
            if (m_detailFocusArea == DetailFocusArea::Buttons) {
                m_detailFocusArea = DetailFocusArea::GrayscaleToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::GrayscaleToggle) {
                m_detailFocusArea = DetailFocusArea::FlattenToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::FlattenToggle) {
                m_detailFocusArea = DetailFocusArea::TintToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintToggle) {
                m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::MatchThemeToggle) {
                if (selectedIconCustomTint())
                    m_detailFocusArea = DetailFocusArea::TintLight;
                else if (canFocusPreview)
                    m_detailFocusArea = DetailFocusArea::Preview;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintLight) {
                m_detailFocusArea = selectedIconShowsHueSat()
                    ? DetailFocusArea::TintSat : (canFocusPreview ? DetailFocusArea::Preview
                                                                  : DetailFocusArea::MatchThemeToggle);
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintSat) {
                m_detailFocusArea = DetailFocusArea::TintHue;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintHue && canFocusPreview) {
                m_detailFocusArea = DetailFocusArea::Preview;
                if (m_navSfxCb) m_navSfxCb();
            }
        } else if (canFocusPreview && m_detailFocusArea == DetailFocusArea::Buttons) {
            m_detailFocusArea = DetailFocusArea::Preview;
            if (m_navSfxCb) m_navSfxCb();
        }
        return true;
    }
    if (m_focusArea == FocusArea::Tabs) {
        // Portrait top rail: Left/Right own the chain. Landscape: Up/Down.
        if (useTopTabRail())
            return false;
        if (!stepRailFocus(-1))
            return false;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }
    // Sounds / Interface / Lock use the normal settings list — don't steal D-pad.
    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;

    if (m_contentFocusArea == ContentFocusArea::Header) {
        m_focusArea = FocusArea::Tabs;
        m_shopBranchFocused = showsShelfBranch() && activeShelfMode() == ShelfMode::Shop;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_contentFocusArea == ContentFocusArea::Pager) {
        if (currentEntryCount() > 0) {
            m_contentFocusArea = ContentFocusArea::Grid;
            int pageStart = currentPage() * shelfEntriesPerPage();
            int target = std::min(currentEntryCount() - 1,
                                  pageStart + (shelfVisibleRows() - 1) * shelfGridCols() + m_pageButtonIndex);
            setCurrentSelectedIndex(target);
            ensureSelectionVisible();
        }
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    int count = currentEntryCount();
    if (count <= 0)
        return true;

    int selected = std::max(0, currentSelectedIndex());
    int pageStart = currentPage() * shelfEntriesPerPage();
    if (selected - shelfGridCols() >= pageStart) {
        setCurrentSelectedIndex(selected - shelfGridCols());
        ensureSelectionVisible();
    } else {
        m_contentFocusArea = ContentFocusArea::Header;
        {
            const int headerButtonCount = headerActionCount(showsCatalogRefresh(), !m_searchQuery.empty());
            m_headerButtonIndex = std::clamp(selected % shelfGridCols(), 0, headerButtonCount - 1);
        }
    }
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool ThemeShopScreen::handleCustomNavDown() {
    if (m_focusArea == FocusArea::Tabs) {
        // Portrait icon rail: Down enters the page (shops are peer Left/Right slots).
        if (useTopTabRail()) {
            if (!usesCustomContentLayout())
                return false; // Sounds / Interface / Lock use the normal list path.
            m_focusArea = FocusArea::Content;
            m_contentFocusArea = (currentEntryCount() > 0)
                ? ContentFocusArea::Grid : ContentFocusArea::Header;
            m_headerButtonIndex = 0;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (!stepRailFocus(+1))
            return false;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (!usesCustomContentLayout())
        return false;

    if (m_detailFullscreen)
        return true;
    if (m_detailOpen) {
        // Preview → toggles → Apply. Sliders sit above toggles; reach them via
        // Custom-tint Right or Up from Match (not on the Apply path).
        if (m_detailFocusArea == DetailFocusArea::Preview) {
            if (showSelectedIconTintControls()) {
                m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
                if (m_navSfxCb) m_navSfxCb();
                return true;
            }
            if (detailButtonCount() > 0) {
                m_detailFocusArea = DetailFocusArea::Buttons;
                if (m_navSfxCb) m_navSfxCb();
                return true;
            }
        }
        if (showSelectedIconTintControls()) {
            if (m_detailFocusArea == DetailFocusArea::TintHue) {
                m_detailFocusArea = selectedIconShowsHueSat()
                    ? DetailFocusArea::TintSat : DetailFocusArea::TintLight;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintSat) {
                m_detailFocusArea = DetailFocusArea::TintLight;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintLight) {
                m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::MatchThemeToggle) {
                m_detailFocusArea = DetailFocusArea::TintToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::TintToggle) {
                m_detailFocusArea = DetailFocusArea::FlattenToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::FlattenToggle) {
                m_detailFocusArea = DetailFocusArea::GrayscaleToggle;
                if (m_navSfxCb) m_navSfxCb();
            } else if (m_detailFocusArea == DetailFocusArea::GrayscaleToggle) {
                if (detailButtonCount() > 0) {
                    m_detailFocusArea = DetailFocusArea::Buttons;
                    if (m_navSfxCb) m_navSfxCb();
                }
            }
        }
        return true;
    }
    if (m_focusArea != FocusArea::Content)
        return false;

    if (m_contentFocusArea == ContentFocusArea::Header) {
        if (currentEntryCount() > 0)
            m_contentFocusArea = ContentFocusArea::Grid;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_contentFocusArea == ContentFocusArea::Pager)
        return true;

    int count = currentEntryCount();
    if (count <= 0)
        return true;

    int selected = std::max(0, currentSelectedIndex());
    int pageEnd = std::min(count, (currentPage() + 1) * shelfEntriesPerPage());
    if (selected + shelfGridCols() < pageEnd) {
        setCurrentSelectedIndex(selected + shelfGridCols());
        ensureSelectionVisible();
        if (m_navSfxCb) m_navSfxCb();
    } else {
        m_contentFocusArea = ContentFocusArea::Pager;
        m_pageButtonIndex = std::clamp(selected % shelfGridCols(), 0, 1);
        if (m_navSfxCb) m_navSfxCb();
    }
    return true;
}

bool ThemeShopScreen::handleCustomNavLeft() {
    if (m_detailFullscreen) {
        int before = m_detailScreenshotIndex;
        stepDetailScreenshot(-1);
        if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_detailOpen) {
        if (isCommunityTab() && m_detailFocusArea == DetailFocusArea::Preview) {
            int before = m_detailScreenshotIndex;
            stepDetailScreenshot(-1);
            if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
            return true;
        }

        if (m_detailFocusArea == DetailFocusArea::TintToggle
            || m_detailFocusArea == DetailFocusArea::MatchThemeToggle
            || m_detailFocusArea == DetailFocusArea::FlattenToggle
            || m_detailFocusArea == DetailFocusArea::GrayscaleToggle) {
            // Prefer returning to the preview; A toggles on/off.
            const bool canPreview = selectedThemeShopEntry()
                && !selectedThemeShopEntry()->coverPath.empty();
            if (canPreview)
                m_detailFocusArea = DetailFocusArea::Preview;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintHue) {
            nudgeIconTintHue(-1.f / 36.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintSat) {
            nudgeIconTintSat(-1.f / 20.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintLight) {
            nudgeIconTintLight(-1.f / 20.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }

        // Icons: Left from Apply → pack preview.
        if (m_detailFocusArea == DetailFocusArea::Buttons
            && m_detailButtonIndex == 0
            && isIconsTab()
            && selectedThemeShopEntry()
            && !selectedThemeShopEntry()->coverPath.empty()) {
            m_detailFocusArea = DetailFocusArea::Preview;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }

        if (m_detailButtonIndex > 0) {
            --m_detailButtonIndex;
            if (m_navSfxCb) m_navSfxCb();
        }
        return true;
    }

    if (m_focusArea == FocusArea::Tabs) {
        if (!useTopTabRail())
            return false;
        if (!stepRailFocus(-1))
            return false;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;

    if (m_contentFocusArea == ContentFocusArea::Header) {
        if (m_headerButtonIndex > 0) {
            --m_headerButtonIndex;
        } else if (!useTopTabRail()) {
            m_focusArea = FocusArea::Tabs;
            m_shopBranchFocused = showsShelfBranch() && activeShelfMode() == ShelfMode::Shop;
        }
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_contentFocusArea == ContentFocusArea::Pager) {
        if (m_pageButtonIndex > 0)
            --m_pageButtonIndex;
        else if (!useTopTabRail()) {
            m_focusArea = FocusArea::Tabs;
            m_shopBranchFocused = showsShelfBranch() && activeShelfMode() == ShelfMode::Shop;
        }
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    int count = currentEntryCount();
    if (count <= 0)
        return true;

    int selected = std::max(0, currentSelectedIndex());
    if (selected % shelfGridCols() > 0) {
        setCurrentSelectedIndex(selected - 1);
    } else if (!useTopTabRail()) {
        m_focusArea = FocusArea::Tabs;
        m_shopBranchFocused = showsShelfBranch() && activeShelfMode() == ShelfMode::Shop;
    }
    if (m_navSfxCb) m_navSfxCb();
    return true;
}

bool ThemeShopScreen::handleCustomNavRight() {
    if (m_detailFullscreen) {
        int before = m_detailScreenshotIndex;
        stepDetailScreenshot(1);
        if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_detailOpen) {
        if (isCommunityTab() && m_detailFocusArea == DetailFocusArea::Preview) {
            int before = m_detailScreenshotIndex;
            stepDetailScreenshot(1);
            if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
            return true;
        }
        // Icons: Preview Right -> Match theme (when the pack supports tint).
        if (isIconsTab() && m_detailFocusArea == DetailFocusArea::Preview
            && showSelectedIconTintControls()) {
            m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        // Icons: Apply Right stays on buttons; colour packs also allow
        // Apply → Match when only one primary action is focused.
        if (isIconsTab() && m_detailFocusArea == DetailFocusArea::Buttons
            && m_detailButtonIndex + 1 >= detailButtonCount()
            && showSelectedIconTintControls()) {
            m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }

        if (m_detailFocusArea == DetailFocusArea::MatchThemeToggle) {
            m_detailFocusArea = DetailFocusArea::TintToggle;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintToggle) {
            setIconCustomTintEnabled(true);
            m_detailFocusArea = selectedIconShowsHueSat()
                ? DetailFocusArea::TintHue : DetailFocusArea::TintLight;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintHue) {
            nudgeIconTintHue(1.f / 36.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintSat) {
            nudgeIconTintSat(1.f / 20.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        if (m_detailFocusArea == DetailFocusArea::TintLight) {
            nudgeIconTintLight(1.f / 20.f);
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }

        if (m_detailButtonIndex + 1 < detailButtonCount()) {
            ++m_detailButtonIndex;
            if (m_navSfxCb) m_navSfxCb();
        }
        return true;
    }

    if (m_focusArea == FocusArea::Tabs) {
        if (useTopTabRail()) {
            if (!stepRailFocus(+1))
                return false;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        // Landscape side rail: Right enters the page.
        if (currentEntryCount() > 0) {
            m_focusArea = FocusArea::Content;
            m_contentFocusArea = ContentFocusArea::Grid;
            if (m_navSfxCb) m_navSfxCb();
            return true;
        }
        m_focusArea = FocusArea::Content;
        m_contentFocusArea = ContentFocusArea::Header;
        m_headerButtonIndex = 0;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (!usesCustomContentLayout() || m_focusArea != FocusArea::Content)
        return false;

    if (m_contentFocusArea == ContentFocusArea::Header) {
        const int headerButtonCount = headerActionCount(showsCatalogRefresh(), !m_searchQuery.empty());
        if (m_headerButtonIndex + 1 < headerButtonCount) {
            ++m_headerButtonIndex;
        } else if (currentEntryCount() > 0) {
            m_contentFocusArea = ContentFocusArea::Grid;
        }
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    if (m_contentFocusArea == ContentFocusArea::Pager) {
        if (m_pageButtonIndex < 1)
            ++m_pageButtonIndex;
        if (m_navSfxCb) m_navSfxCb();
        return true;
    }

    int count = currentEntryCount();
    if (count <= 0)
        return true;

    int selected = std::max(0, currentSelectedIndex());
    if (selected + 1 < count && selected % shelfGridCols() < shelfGridCols() - 1) {
        setCurrentSelectedIndex(selected + 1);
        if (m_navSfxCb) m_navSfxCb();
    }
    return true;
}

int ThemeShopScreen::hitTestGridCard(const nxui::Rect& content, float x, float y) const {
    GridLayout layout = makeGridLayout(content, showsCatalogRefresh(), !m_searchQuery.empty(),
                                       shelfGridCols(), shelfVisibleRows(), useTopTabRail());
    int count = currentEntryCount();
    if (count <= 0 || !layout.grid.contains(x, y))
        return -1;

    int scrollRow = isCommunityTab() ? m_communityScrollRow
                  : (isIconsTab() ? m_iconPackScrollRow : m_installedScrollRow);
    int start = scrollRow * shelfGridCols();
    int end = std::min(count, start + shelfGridCols() * shelfVisibleRows());
    for (int i = start; i < end; ++i) {
        int local = i - start;
        if (gridCardRect(layout, local).contains(x, y))
            return i;
    }

    return -1;
}

bool ThemeShopScreen::handleCustomTouch(nxui::Input& input, const nxui::Rect&, const nxui::Rect& tabs, const nxui::Rect& content) {
    const bool showClear = !m_searchQuery.empty();
    auto headerLayout = [&]() {
        return makeGridLayout(content, showsCatalogRefresh(), showClear,
                              shelfGridCols(), shelfVisibleRows(), useTopTabRail());
    };
    auto searchHit = [&](float x, float y) {
        return headerLayout().searchButton.contains(x, y);
    };
    auto sortHit = [&](float x, float y) {
        return headerLayout().sortButton.contains(x, y);
    };
    auto clearHit = [&](float x, float y) {
        return showClear && headerLayout().clearButton.contains(x, y);
    };
    auto refreshHit = [&](float x, float y) {
        return showsCatalogRefresh()
            && headerLayout().refreshButton.contains(x, y);
    };
    auto pagePrevHit = [&](float x, float y) {
        return pageCount() > 1
            && headerLayout().pagePrevButton.contains(x, y);
    };
    auto pageNextHit = [&](float x, float y) {
        return pageCount() > 1
            && headerLayout().pageNextButton.contains(x, y);
    };
    auto installedHasCover = [&]() {
        const auto* entry = selectedThemeShopEntry();
        return entry && !entry->coverPath.empty();
    };
    auto detailPreviewInteractCount = [&]() {
        if (isCommunityTab())
            return detailScreenshotCount();
        return installedHasCover() ? 1 : 0;
    };
    auto detailPreviewHitIndex = [&](float x, float y) {
        if (!m_detailOpen)
            return -1;
        const int count = detailPreviewInteractCount();
        if (count <= 0)
            return -1;

        nxui::Rect dialog = detailDialogRect(content);
        const bool stackIconTint = isPortraitCanvas();
        nxui::Rect previewRect = isIconsTab() && showSelectedIconTintControls()
            ? colourIconPreviewBounds(dialog, stackIconTint)
            : detailPreviewRect(dialog);
        DetailPreviewControls controls = detailPreviewControls(previewRect);
        auto rects = detailPreviewControlRects(controls, previewRect, count);
        for (int i = 0; i < (int)rects.size(); ++i) {
            if (rects[(size_t)i].contains(x, y))
                return i;
        }
        return -1;
    };
    auto fullscreenHitIndex = [&](float x, float y) {
        FullscreenOverlayLayout overlay = makeFullscreenOverlayLayout(content);
        if (detailScreenshotCount() > 1 && overlay.prev.contains(x, y))
            return 0;
        if (detailScreenshotCount() > 1 && overlay.next.contains(x, y))
            return 1;
        if (overlay.close.contains(x, y) || overlay.preview.contains(x, y) || content.contains(x, y))
            return 2;
        return -1;
    };

    if (input.touchDown()) {
        float x = input.touchX();
        float y = input.touchY();
        m_themeTouchTarget = ThemeTouchTarget::None;
        m_themeTouchIndex = -1;
        m_themeTouchStartX = x;
        m_themeTouchStartY = y;

        if (tabs.contains(x, y))
            return false;
        if (!content.contains(x, y) && !m_detailOpen)
            return false;

        if (m_detailOpen) {
            if (m_detailFullscreen) {
                m_themeTouchTarget = ThemeTouchTarget::FullscreenPreview;
                m_themeTouchIndex = fullscreenHitIndex(x, y);
                return true;
            }

            nxui::Rect dialog = detailDialogRect(content);
            if (!dialog.contains(x, y)) {
                m_themeTouchTarget = ThemeTouchTarget::DetailBackdrop;
                return true;
            }

            int previewHit = detailPreviewHitIndex(x, y);
            if (previewHit >= 0) {
                m_themeTouchTarget = ThemeTouchTarget::DetailPreviewControl;
                m_themeTouchIndex = previewHit;
                return true;
            }

            if (showSelectedIconTintControls()) {
                const bool stackIconTint = isPortraitCanvas();
                nxui::Rect previewRect = colourIconPreviewBounds(dialog, stackIconTint);
                IconTintLayout tintLayout = makeIconTintLayout(
                    colourIconTintBand(dialog, previewRect, selectedIconCustomTint(),
                                       stackIconTint),
                    selectedIconCustomTint(),
                    selectedIconShowsHueSat());
                if (tintLayout.matchPill.expanded(8.f).contains(x, y)) {
                    m_themeTouchTarget = ThemeTouchTarget::DetailMatchThemeToggle;
                    return true;
                }
                if (tintLayout.tintPill.expanded(8.f).contains(x, y)) {
                    m_themeTouchTarget = ThemeTouchTarget::DetailTintToggle;
                    return true;
                }
                if (tintLayout.flattenPill.expanded(8.f).contains(x, y)) {
                    m_themeTouchTarget = ThemeTouchTarget::DetailFlattenToggle;
                    return true;
                }
                if (tintLayout.grayPill.expanded(8.f).contains(x, y)) {
                    m_themeTouchTarget = ThemeTouchTarget::DetailGrayscaleToggle;
                    return true;
                }
                if (selectedIconCustomTint()) {
                    auto hitTrack = [&](const nxui::Rect& track, ThemeTouchTarget target,
                                       auto setter) {
                        if (!track.expanded(8.f).contains(x, y))
                            return false;
                        m_themeTouchTarget = target;
                        const float t = std::clamp((x - track.x) / std::max(1.f, track.width), 0.f, 1.f);
                        setter(t);
                        return true;
                    };
                    if (selectedIconShowsHueSat()) {
                        if (hitTrack(tintLayout.hueTrack, ThemeTouchTarget::DetailTintHue,
                                     [this](float t) { setIconTintHue(t); }))
                            return true;
                        if (hitTrack(tintLayout.satTrack, ThemeTouchTarget::DetailTintSat,
                                     [this](float t) { setIconTintSat(t); }))
                            return true;
                        if (hitTrack(tintLayout.lightTrack, ThemeTouchTarget::DetailTintLight,
                                     [this](float t) { setIconTintLight(t); }))
                            return true;
                    } else if (hitTrack(tintLayout.hueTrack, ThemeTouchTarget::DetailTintLight,
                                        [this](float t) { setIconTintLight(t); })) {
                        return true;
                    }
                }
            }

            auto buttons = detailButtonRects(dialog, detailButtonCount());
            for (int i = 0; i < (int)buttons.size(); ++i) {
                if (buttons[(size_t)i].contains(x, y)) {
                    m_themeTouchTarget = ThemeTouchTarget::DetailButton;
                    m_themeTouchIndex = i;
                    return true;
                }
            }

            return true;
        }

        if (searchHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::Search;
            return true;
        }

        if (sortHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::Sort;
            return true;
        }

        if (clearHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::ClearSearch;
            return true;
        }

        if (refreshHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::Refresh;
            return true;
        }

        if (pagePrevHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::PagePrev;
            return true;
        }

        if (pageNextHit(x, y)) {
            m_themeTouchTarget = ThemeTouchTarget::PageNext;
            return true;
        }

        int hit = hitTestGridCard(content, x, y);
        if (hit >= 0) {
            m_themeTouchTarget = ThemeTouchTarget::GridCard;
            m_themeTouchIndex = hit;
            return true;
        }

        return content.contains(x, y);
    }

    if (input.isTouching() && m_themeTouchTarget != ThemeTouchTarget::None) {
        if ((m_themeTouchTarget == ThemeTouchTarget::DetailTintHue
             || m_themeTouchTarget == ThemeTouchTarget::DetailTintSat
             || m_themeTouchTarget == ThemeTouchTarget::DetailTintLight)
            && showSelectedIconTintControls()) {
            nxui::Rect dialog = detailDialogRect(content);
            const bool stackIconTint = isPortraitCanvas();
            nxui::Rect previewRect = colourIconPreviewBounds(dialog, stackIconTint);
            IconTintLayout tintLayout = makeIconTintLayout(
                colourIconTintBand(dialog, previewRect, selectedIconCustomTint(),
                                   stackIconTint),
                selectedIconCustomTint(),
                selectedIconShowsHueSat());
            const nxui::Rect* track = &tintLayout.hueTrack;
            if (m_themeTouchTarget == ThemeTouchTarget::DetailTintSat)
                track = &tintLayout.satTrack;
            else if (m_themeTouchTarget == ThemeTouchTarget::DetailTintLight)
                track = &tintLayout.lightTrack;
            const float t = std::clamp((input.touchX() - track->x)
                                           / std::max(1.f, track->width),
                                       0.f, 1.f);
            if (m_themeTouchTarget == ThemeTouchTarget::DetailTintHue)
                setIconTintHue(t);
            else if (m_themeTouchTarget == ThemeTouchTarget::DetailTintSat)
                setIconTintSat(t);
            else
                setIconTintLight(t);
            return true;
        }
        float dx = std::abs(input.touchX() - m_themeTouchStartX);
        float dy = std::abs(input.touchY() - m_themeTouchStartY);
        if (dx > 18.f || dy > 18.f) {
            m_themeTouchTarget = ThemeTouchTarget::None;
            m_themeTouchIndex = -1;
        }
        return true;
    }

    if (input.touchUp()) {
        float x = input.touchX();
        float y = input.touchY();
        ThemeTouchTarget target = m_themeTouchTarget;
        int hitIndex = m_themeTouchIndex;
        m_themeTouchTarget = ThemeTouchTarget::None;
        m_themeTouchIndex = -1;

        if (target == ThemeTouchTarget::None)
            return content.contains(x, y);

        switch (target) {
            case ThemeTouchTarget::Search:
                if (searchHit(x, y)) {
                    promptSearchQuery();
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            case ThemeTouchTarget::Sort:
                if (sortHit(x, y)) {
                    cycleCatalogSortMode();
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            case ThemeTouchTarget::ClearSearch:
                if (clearHit(x, y)) {
                    clearSearchQuery();
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            case ThemeTouchTarget::Refresh:
                if (refreshHit(x, y)) {
                    refreshCommunityCatalog(true);
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            case ThemeTouchTarget::PagePrev:
                if (pagePrevHit(x, y)) {
                    m_contentFocusArea = ContentFocusArea::Pager;
                    m_pageButtonIndex = 0;
                    int before = currentPage();
                    stepPage(-1);
                    if (before != currentPage() && m_navSfxCb) m_navSfxCb();
                }
                return true;
            case ThemeTouchTarget::PageNext:
                if (pageNextHit(x, y)) {
                    m_contentFocusArea = ContentFocusArea::Pager;
                    m_pageButtonIndex = 1;
                    int before = currentPage();
                    stepPage(1);
                    if (before != currentPage() && m_navSfxCb) m_navSfxCb();
                }
                return true;
            case ThemeTouchTarget::GridCard:
                if (hitTestGridCard(content, x, y) == hitIndex) {
                    bool alreadyFocused = (m_focusArea == FocusArea::Content
                        && m_contentFocusArea == ContentFocusArea::Grid
                        && currentSelectedIndex() == hitIndex);
                    setCurrentSelectedIndex(hitIndex);
                    m_focusArea = FocusArea::Content;
                    m_contentFocusArea = ContentFocusArea::Grid;
                    ensureSelectionVisible();
                    if (alreadyFocused) {
                        openDetail();
                        if (m_activateSfxCb) m_activateSfxCb();
                    } else if (m_navSfxCb) {
                        m_navSfxCb();
                    }
                }
                return true;
            case ThemeTouchTarget::DetailPreviewControl:
                if (hitIndex == detailPreviewHitIndex(x, y)) {
                    const int shots = detailPreviewInteractCount();
                    if (hitIndex == 0) {
                        if (shots > 1) {
                            int before = m_detailScreenshotIndex;
                            stepDetailScreenshot(-1);
                            if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
                        } else if (shots == 1) {
                            m_detailFocusArea = DetailFocusArea::Preview;
                            m_detailFullscreen = true;
                            m_detailFullscreenAnim.set(1.f, 0.18f, nxui::Easing::outCubic);
                            if (m_activateSfxCb) m_activateSfxCb();
                        }
                    } else if ((hitIndex == 1 && shots > 1)
                            || (hitIndex == 0 && shots == 1)) {
                        m_detailFocusArea = DetailFocusArea::Preview;
                        m_detailFullscreen = true;
                        m_detailFullscreenAnim.set(1.f, 0.18f, nxui::Easing::outCubic);
                        if (m_activateSfxCb) m_activateSfxCb();
                    } else if (hitIndex == 2 && shots > 1) {
                        int before = m_detailScreenshotIndex;
                        stepDetailScreenshot(1);
                        if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
                    }
                }
                return true;
            case ThemeTouchTarget::DetailButton: {
                nxui::Rect dialog = detailDialogRect(content);
                auto buttons = detailButtonRects(dialog, detailButtonCount());
                if (hitIndex >= 0 && hitIndex < (int)buttons.size() && buttons[(size_t)hitIndex].contains(x, y)) {
                    m_detailButtonIndex = hitIndex;
                    activateDetailButton(hitIndex);
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            }
            case ThemeTouchTarget::DetailTintToggle: {
                if (showSelectedIconTintControls()) {
                    setIconCustomTintEnabled(!selectedIconCustomTint());
                    m_detailFocusArea = selectedIconCustomTint()
                        ? (selectedIconShowsHueSat() ? DetailFocusArea::TintHue
                                                     : DetailFocusArea::TintLight)
                        : DetailFocusArea::TintToggle;
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            }
            case ThemeTouchTarget::DetailMatchThemeToggle: {
                if (showSelectedIconTintControls()) {
                    setIconMatchThemeEnabled(!selectedIconPackTint().matchTheme);
                    m_detailFocusArea = DetailFocusArea::MatchThemeToggle;
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            }
            case ThemeTouchTarget::DetailFlattenToggle: {
                if (showSelectedIconTintControls()) {
                    setIconFlattenEnabled(!selectedIconPackTint().flatten);
                    m_detailFocusArea = DetailFocusArea::FlattenToggle;
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            }
            case ThemeTouchTarget::DetailGrayscaleToggle: {
                if (showSelectedIconTintControls()) {
                    setIconGrayscaleEnabled(!selectedIconPackTint().grayscale);
                    m_detailFocusArea = DetailFocusArea::GrayscaleToggle;
                    if (m_activateSfxCb) m_activateSfxCb();
                }
                return true;
            }
            case ThemeTouchTarget::DetailTintHue:
                m_detailFocusArea = DetailFocusArea::TintHue;
                return true;
            case ThemeTouchTarget::DetailTintSat:
                m_detailFocusArea = DetailFocusArea::TintSat;
                return true;
            case ThemeTouchTarget::DetailTintLight:
                m_detailFocusArea = DetailFocusArea::TintLight;
                return true;
            case ThemeTouchTarget::FullscreenPreview:
                if (hitIndex == fullscreenHitIndex(x, y)) {
                    if (hitIndex == 0) {
                        int before = m_detailScreenshotIndex;
                        stepDetailScreenshot(-1);
                        if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
                    } else if (hitIndex == 1) {
                        int before = m_detailScreenshotIndex;
                        stepDetailScreenshot(1);
                        if (before != m_detailScreenshotIndex && m_navSfxCb) m_navSfxCb();
                    } else if (hitIndex == 2) {
                        m_detailFullscreen = false;
                        m_detailFullscreenAnim.set(0.f, 0.16f, nxui::Easing::outQuad);
                        if (m_closeSfxCb) m_closeSfxCb();
                    }
                }
                return true;
            case ThemeTouchTarget::DetailBackdrop:
                if (!detailDialogRect(content).contains(x, y)) {
                    closeDetail();
                    if (m_closeSfxCb) m_closeSfxCb();
                }
                return true;
            case ThemeTouchTarget::None:
                return false;
        }
    }

    return false;
}

void ThemeShopScreen::drawCustomContent(nxui::Renderer& ren, const nxui::Rect&, const nxui::Rect& content, float opacity) {
    auto& i18n = nxui::I18n::instance();
    const bool showClear = !m_searchQuery.empty();
    const bool compactHeader = useTopTabRail();
    GridLayout layout = makeGridLayout(content, showsCatalogRefresh(), showClear,
                                       shelfGridCols(), shelfVisibleRows(), compactHeader);
    float slideT = std::clamp(m_contentSlideAnim.value(), 0.f, 1.f);
    float slideOffset = (1.f - slideT) * 24.f * (float)m_tabSwitchDir;
    float contentOpacity = opacity * slideT;
    int count = currentEntryCount();

    if (m_renderDebugFrames > 0) {
        const ThemeShopEntry* installed = selectedThemeShopEntry();
        const ThemeCatalogClient::Entry* community = selectedCommunityThemeEntry();
        DebugLog::log("[themeshop-render] tab=%d count=%d installedCount=%zu communityCount=%zu selectedInstalled=%s selectedCommunity=%s detail=%d fullscreen=%d focusArea=%d contentFocus=%d active=%d visible=%d opacity=%.2f contentOpacity=%.2f",
                      m_tabIndex,
                      count,
                      m_themeShopEntries.size(),
                      m_communityEntries.size(),
                      installed ? installed->id.c_str() : "<none>",
                      community ? community->id.c_str() : "<none>",
                      m_detailOpen ? 1 : 0,
                      m_detailFullscreen ? 1 : 0,
                      (int)m_focusArea,
                      (int)m_contentFocusArea,
                      isActive() ? 1 : 0,
                      isVisible() ? 1 : 0,
                      opacity,
                      contentOpacity);
        --m_renderDebugFrames;
    }

    layout.header.y += slideOffset;
    layout.refreshButton.y += slideOffset;
    layout.sortButton.y += slideOffset;
    layout.searchButton.y += slideOffset;
    layout.clearButton.y += slideOffset;
    layout.pagePrevButton.y += slideOffset;
    layout.pageCounter.y += slideOffset;
    layout.pageNextButton.y += slideOffset;
    layout.grid.y += slideOffset;

    std::string title;
    std::string subtitle;
    if (isIconsTab()) {
        title = isIconsShopMode()
            ? i18n.tr("themeshop.icons.title_shop", "Icon Shop")
            : i18n.tr("themeshop.icons.title_installed", "Installed Icons");
        subtitle = isIconsShopMode()
            ? i18n.tr("themeshop.icons.subtitle_shop", "Download icon packs from the catalog.")
            : i18n.tr("themeshop.icons.subtitle_installed", "Icon packs on this console.");
    } else if (isCommunityTab()) {
        title = i18n.tr("themeshop.themes.title_shop", "Theme Shop");
        subtitle = i18n.tr("themeshop.themes.subtitle_shop", "Download themes from the catalog.");
    } else {
        title = i18n.tr("themeshop.themes.title_installed", "Installed Themes");
        subtitle = i18n.tr("themeshop.themes.subtitle_installed", "Themes on this console.");
    }

    std::string counterText;
    if (count > 0) {
        const int selected = std::max(0, currentSelectedIndex()) + 1;
        counterText = std::to_string(selected) + "/" + std::to_string(count);
    } else if ((isCommunityTab() || isIconsShopMode())
               && m_searchQuery.empty()
               && !m_communityTransferState.hasFailed()
               && (m_communityTransferState.isRunning() || m_communityRevision == 0)) {
        counterText = i18n.tr("themeshop.community.counter_loading", "Loading");
    } else {
        counterText = "0/0";
    }
    title += " (" + counterText + ")";

    // Keep the title from colliding with header actions.
    float titleMaxWidth = layout.sortButton.x - layout.header.x - 16.f;
    if (showsCatalogRefresh() && layout.refreshButton.width > 0.f)
        titleMaxWidth = layout.refreshButton.x - layout.header.x - 16.f;
    title = ellipsize(m_font, title, std::max(80.f, titleMaxWidth), 1.16f);

    ren.drawText(title, {layout.header.x, layout.header.y + 0.f}, m_font,
                 m_theme->textPrimary.withAlpha(contentOpacity), 1.16f);
    ren.drawText(subtitle, {layout.header.x, layout.header.y + 34.f}, m_smallFont,
                 m_theme->textSecondary.withAlpha(0.78f * contentOpacity), 0.72f);

    const bool hasRefresh = showsCatalogRefresh();
    int actionIndex = 0;
    const int refreshHeaderIndex = hasRefresh ? actionIndex++ : -1;
    const int sortHeaderIndex = actionIndex++;
    const int searchHeaderIndex = actionIndex++;
    const int clearHeaderIndex = showClear ? actionIndex++ : -1;

    std::string searchLabel = m_searchQuery.empty()
        ? i18n.tr("themeshop.search.button", "Search")
        : m_searchQuery;
    searchLabel = ellipsize(m_smallFont, searchLabel, layout.searchButton.width - 28.f, 0.78f);
    bool searchSelected = !m_detailOpen && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header
        && m_headerButtonIndex == searchHeaderIndex;
    drawActionButtonChip(ren,
                         m_smallFont,
                         layout.searchButton,
                         searchLabel,
                         m_theme,
                         m_theme->textPrimary,
                         contentOpacity,
                         searchSelected ? 1.f : 0.f,
                         searchSelected ? 1.f : (m_searchQuery.empty() ? 0.f : 0.72f),
                         0.78f);

    const std::string sortLabel = (m_catalogSortMode == CatalogSortMode::Newest)
        ? i18n.tr("themeshop.sort.newest", "Newest")
        : i18n.tr("themeshop.sort.alpha", "A-Z");
    bool sortSelected = !m_detailOpen && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header
        && m_headerButtonIndex == sortHeaderIndex;
    drawActionButtonChip(ren,
                         m_smallFont,
                         layout.sortButton,
                         sortLabel,
                         m_theme,
                         m_theme->textPrimary,
                         contentOpacity,
                         sortSelected ? 1.f : 0.f,
                         sortSelected ? 1.f : 0.f,
                         0.78f);

    if (showClear) {
        bool clearSelected = !m_detailOpen && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header
            && m_headerButtonIndex == clearHeaderIndex;
        drawActionButtonChip(ren,
                             m_smallFont,
                             layout.clearButton,
                             i18n.tr("button.clear_x", "×"),
                             m_theme,
                             m_theme->textPrimary,
                             contentOpacity,
                             clearSelected ? 1.f : 0.f,
                             clearSelected ? 1.f : 0.72f,
                             0.90f);
    }

    if (!m_packageTransferState.label().empty()) {
        nxui::Color statusFill = m_theme->panelBase.withAlpha(0.18f);
        nxui::Color statusBorder = m_theme->panelBorder.withAlpha(0.28f);
        if (m_packageTransferState.isRunning()) {
            statusFill = m_theme->cursorNormal.withAlpha(0.16f);
            statusBorder = m_theme->cursorNormal.withAlpha(0.42f);
        } else if (m_packageTransferState.isReady()) {
            statusFill = nxui::Color(0.18f, 0.50f, 0.28f, 0.18f);
            statusBorder = nxui::Color(0.34f, 0.92f, 0.52f, 0.42f);
        } else if (m_packageTransferState.hasFailed()) {
            statusFill = nxui::Color(0.52f, 0.18f, 0.16f, 0.20f);
            statusBorder = nxui::Color(0.98f, 0.34f, 0.30f, 0.42f);
        }

        nxui::Rect statusChip = {
            layout.header.x,
            layout.header.bottom() - 6.f,
            std::min(layout.grid.width * 0.64f, 430.f),
            28.f
        };
        drawChip(ren,
                 m_smallFont,
                 statusChip,
                 transferLabel(m_packageTransferState),
                 statusFill,
                 statusBorder,
                 m_theme->textPrimary,
                 contentOpacity,
                 0.70f);
        if (m_packageTransferState.isRunning()) {
            drawSpinner(ren,
                        {statusChip.x + 16.f, statusChip.y + statusChip.height * 0.5f},
                        7.f,
                        m_uiTime,
                        m_theme->cursorNormal,
                        contentOpacity);
            nxui::Rect track = {
                statusChip.x + 10.f,
                statusChip.bottom() + 4.f,
                statusChip.width - 20.f,
                6.f
            };
            drawTransferProgressTrack(ren,
                                      track,
                                      m_packageTransferState.progress01(),
                                      contentOpacity,
                                      m_theme->cursorNormal);
        }
    }

    if (hasRefresh) {
        bool refreshSelected = !m_detailOpen && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header
            && m_headerButtonIndex == refreshHeaderIndex;
        if (compactHeader) {
            // Portrait: icon-only refresh so shelf titles keep room.
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 layout.refreshButton,
                                 {},
                                 m_theme,
                                 m_theme->textPrimary,
                                 contentOpacity,
                                 refreshSelected ? 1.f : 0.f,
                                 refreshSelected ? 1.f : 0.68f,
                                 0.78f);
            const nxui::Vec2 refreshCenter = {
                layout.refreshButton.x + layout.refreshButton.width * 0.5f,
                layout.refreshButton.y + layout.refreshButton.height * 0.5f
            };
            if (m_communityTransferState.isRunning()) {
                drawSpinner(ren,
                            refreshCenter,
                            8.f,
                            m_uiTime,
                            m_theme->cursorNormal,
                            contentOpacity);
            } else {
                drawRefreshIcon(ren,
                                refreshCenter,
                                m_theme->textPrimary.withAlpha(0.96f * contentOpacity),
                                1.05f);
            }
        } else {
            std::string refreshLabel = m_communityTransferState.isRunning()
                ? i18n.tr("themeshop.community.refreshing", "Refreshing")
                : i18n.tr("themeshop.community.refresh", "Refresh");
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 layout.refreshButton,
                                 refreshLabel,
                                 m_theme,
                                 m_theme->textPrimary,
                                 contentOpacity,
                                 refreshSelected ? 1.f : 0.f,
                                 refreshSelected ? 1.f : 0.68f,
                                 0.78f);
            if (m_communityTransferState.isRunning()) {
                drawSpinner(ren,
                            {layout.refreshButton.x + 18.f,
                             layout.refreshButton.y + layout.refreshButton.height * 0.5f},
                            8.f,
                            m_uiTime,
                            m_theme->cursorNormal,
                            contentOpacity);
            }
        }
    }

    const int pages = pageCount();
    const int page = currentPage();
    const bool canPagePrev = page > 0;
    const bool canPageNext = page + 1 < pages;
    const bool pagerFocused = !m_detailOpen
        && m_focusArea == FocusArea::Content
        && m_contentFocusArea == ContentFocusArea::Pager;
    drawActionButtonChip(ren,
                         m_smallFont,
                         layout.pagePrevButton,
                         i18n.tr("themeshop.page.prev", "Previous"),
                         m_theme,
                         canPagePrev ? m_theme->textPrimary : m_theme->textSecondary,
                         contentOpacity,
                         pagerFocused && m_pageButtonIndex == 0 ? 1.f : 0.f,
                         canPagePrev ? (pagerFocused && m_pageButtonIndex == 0 ? 1.f : 0.18f) : 0.f,
                         0.74f);
    drawChip(ren,
             m_smallFont,
             layout.pageCounter,
             std::to_string(page + 1) + " / " + std::to_string(pages),
             m_theme->panelBase.withAlpha(0.16f),
             m_theme->panelBorder.withAlpha(0.24f),
             m_theme->textPrimary,
             contentOpacity,
             0.74f);
    drawActionButtonChip(ren,
                         m_smallFont,
                         layout.pageNextButton,
                         i18n.tr("themeshop.page.next", "Next"),
                         m_theme,
                         canPageNext ? m_theme->textPrimary : m_theme->textSecondary,
                         contentOpacity,
                         pagerFocused && m_pageButtonIndex == 1 ? 1.f : 0.f,
                         canPageNext ? (pagerFocused && m_pageButtonIndex == 1 ? 1.f : 0.18f) : 0.f,
                         0.74f);

    if (pagerFocused) {
        nxui::Rect target = m_pageButtonIndex == 0 ? layout.pagePrevButton : layout.pageNextButton;
        m_focusCursor.moveTo(target.expanded(2.f), 20.f, 0.08f);
    }

    if ((isCommunityTab() || isIconsShopMode())
        && !m_communityTransferState.label().empty()
        && m_packageTransferState.label().empty()) {
        ren.drawText(m_communityTransferState.label(),
                     {layout.header.x, layout.header.bottom() - 6.f},
                     m_smallFont,
                     m_theme->textSecondary.withAlpha(0.78f * contentOpacity),
                     0.72f);
    }

    // Same catalog cube for Theme Shop Community and Icon Shop — including the
    // brief window before the first fetch has started (revision still 0).
    if ((isCommunityTab() || isIconsShopMode())
        && count == 0
        && m_searchQuery.empty()
        && !m_communityTransferState.hasFailed()
        && (m_communityTransferState.isRunning() || m_communityRevision == 0)) {
        // High + roomy gap — breathe peaks ~1.2× and must clear the label.
        nxui::Vec2 center = {layout.grid.x + layout.grid.width * 0.5f,
                             layout.grid.y + layout.grid.height * 0.30f};
        drawCatalogLoadingCube(ren, center, 112.f, m_uiTime, m_theme->cursorNormal, contentOpacity);
        std::string loadingLabel = isIconsShopMode()
            ? i18n.tr("themeshop.icons.loading", "Loading icon catalog...")
            : i18n.tr("themeshop.community.loading", "Loading theme catalog...");
        nxui::Vec2 size = measureTextCached(m_font, loadingLabel);
        ren.drawText(loadingLabel,
                     {center.x - size.x * 0.40f, center.y + 108.f},
                     m_font,
                     m_theme->textPrimary.withAlpha(contentOpacity),
                     0.88f);
        return;
    }

    if (count == 0) {
        nxui::Rect emptyBox = {
            layout.grid.x + layout.grid.width * 0.14f,
            layout.grid.y + layout.grid.height * 0.22f,
            layout.grid.width * 0.72f,
            170.f
        };
        ren.drawRoundedRect(emptyBox, m_theme->panelBase.withAlpha(0.16f * contentOpacity), 20.f);
        ren.drawRoundedRectOutline(emptyBox, m_theme->panelBorder.withAlpha(0.24f * contentOpacity), 20.f, 1.2f);
        bool searchActive = !m_searchQuery.empty();
        std::string emptyTitle = searchActive
            ? i18n.tr("themeshop.search.no_results", "No themes match this search.")
            : (isCommunityTab()
                ? i18n.tr("themeshop.community.catalog_empty", "No published themes are listed in the catalog.")
                : (isIconsShopMode()
                    ? i18n.tr("themeshop.icons.empty_shop", "No icon packs available to download.")
                    : (isIconsTab()
                        ? i18n.tr("themeshop.icons.empty", "No icon packs installed.")
                        : i18n.tr("themeshop.installed.empty", "No installed themes found."))));
        std::string emptySubtitle = searchActive
            ? i18n.tr("themeshop.search.no_results_hint", "Press X or use Search to change or clear the filter.")
            : (((isCommunityTab() || isIconsShopMode()) && m_communityTransferState.hasFailed())
                ? i18n.tr("themeshop.community.catalog_failed", "The catalog could not be fetched. Use Refresh to try again.")
                : (isIconsShopMode()
                    ? i18n.tr("themeshop.icons.empty_shop_hint", "Refresh the catalog, or switch to Installed for packs on this console.")
                    : (isIconsTab()
                        ? i18n.tr("themeshop.icons.empty_hint", "Switch to Shop to download packs, or install a theme that includes icons.")
                        : i18n.tr("themeshop.themes.empty_installed_hint", "Switch to Shop to browse and download themes."))));

        nxui::Vec2 titleSize = measureTextCached(m_font, emptyTitle);
        ren.drawText(emptyTitle,
                     {emptyBox.x + (emptyBox.width - titleSize.x * 0.90f) * 0.5f, emptyBox.y + 40.f},
                     m_font,
                     m_theme->textPrimary.withAlpha(contentOpacity),
                     0.90f);
        nxui::Vec2 subSize = measureTextCached(m_smallFont, emptySubtitle);
        ren.drawText(emptySubtitle,
                     {emptyBox.x + (emptyBox.width - subSize.x * 0.76f) * 0.5f, emptyBox.y + 94.f},
                     m_smallFont,
                     m_theme->textSecondary.withAlpha(0.90f * contentOpacity),
                     0.76f);
        if (!m_detailOpen && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header) {
            auto headerButtons = headerButtonRects(layout, showsCatalogRefresh(), showClear);
            if (!headerButtons.empty()) {
                int headerIndex = std::clamp(m_headerButtonIndex, 0, (int)headerButtons.size() - 1);
                m_focusCursor.moveTo(headerButtons[(size_t)headerIndex].expanded(2.f), 20.f, 0.08f);
            }
        }
        return;
    }

    int scrollRow = currentScrollRowRef();
    int start = scrollRow * shelfGridCols();
    int end = std::min(count, start + shelfGridCols() * shelfVisibleRows());
    int selected = std::max(0, currentSelectedIndex());
    float reveal = std::clamp(m_tabReveal.value(), 0.f, 1.f);
    const float gridDetailT = std::clamp(m_detailSheetAnim.value(), 0.f, 1.f);
    const bool gridFocusLive = !m_detailOpen && gridDetailT <= 0.01f;
    const float pageSlideT = std::clamp(m_pageSlideAnim.value(), 0.f, 1.f);
    const float pageSlideX = m_pageSlideFrom * pageSlideT * (layout.grid.width * 0.18f);

    for (int globalIndex = start; globalIndex < end; ++globalIndex) {
        int localIndex = globalIndex - start;
        nxui::Rect card = gridCardRect(layout, localIndex);
        float delay = std::min(0.42f, localIndex * 0.03f);
        float localReveal = std::clamp((reveal - delay) / 0.30f, 0.f, 1.f);
        float rowOpacity = contentOpacity * localReveal * (1.f - 0.18f * pageSlideT);
        float rise = (1.f - localReveal) * 14.f;
        card.y += rise;
        card.x += pageSlideX;

        bool cardSelected = (globalIndex == selected);
        std::string titleText;
        std::string subtitleText;
        std::string versionText;
        const nxui::Texture* previewTexture = nullptr;
        PreviewPhase previewPhase = PreviewPhase::Failed;
        bool previewRequested = false;
        bool previewAdaptive = false;
        bool activeTheme = false;

        bool showIconsBadge = false;
        bool showMusicBadge = false;
        bool showSoundsBadge = false;
        if (isCommunityTab()) {
            const auto& entry = m_communityEntries[(size_t)globalIndex];
            titleText = entry.name;
            subtitleText = entry.author;
            versionText = entry.version;
            previewTexture = communityPreviewTexture(entry);
            previewPhase = communityPreviewPhase(entry);
            previewRequested = !entry.cover.empty();
            showIconsBadge = entry.hasIcons;
            showMusicBadge = entry.hasMusic;
            showSoundsBadge = entry.hasSounds;
        } else {
            const auto& entry = isIconsTab()
                ? m_iconPackEntries[(size_t)globalIndex]
                : m_themeShopEntries[(size_t)globalIndex];
            titleText = entry.name;
            // Shelf caption: author only (source/version live as chips or detail).
            // Skip empty authors — don't show a placeholder "Unknown".
            subtitleText = entry.author;
            versionText = entry.version;
            activeTheme = entry.active;
            previewRequested = !entry.coverPath.empty() || !entry.coverUrl.empty();
            showIconsBadge = !isIconsTab() && entry.hasIcons;
            showMusicBadge = !isIconsTab() && entry.hasMusic;
            showSoundsBadge = !isIconsTab() && entry.hasSounds;
            if (isIconsShopMode()) {
                // Icon Shop always shows vanilla catalog art (no Tint/Match bake).
                if (!entry.coverUrl.empty()) {
                    primeCommunityPreview(entry.coverUrl);
                    previewTexture = communityPreviewTexture(entry.coverUrl);
                    previewPhase = communityPreviewPhase(entry.coverUrl);
                } else if (!entry.coverPath.empty()) {
                    primeInstalledPreview(entry.coverPath, /*adaptiveLoad=*/false, {},
                                          nullptr, 384);
                    previewTexture = installedPreviewTexture(entry.coverPath, false, {});
                    previewPhase = installedPreviewPhase(entry.coverPath, false, {});
                }
            } else if (previewRequested && !entry.coverPath.empty()) {
                const std::string packId = isIconsTab() ? entry.id : std::string{};
                primeInstalledPreview(entry.coverPath, isIconsTab(), packId, nullptr, 384);
                previewTexture = installedPreviewTexture(entry.coverPath, isIconsTab(), packId);
                previewPhase = installedPreviewPhase(entry.coverPath, isIconsTab(), packId);
                previewAdaptive = isIconsTab()
                    && installedPreviewAdaptive(entry.coverPath, true, packId);
            } else if (previewRequested && !entry.coverUrl.empty()) {
                primeCommunityPreview(entry.coverUrl);
                previewTexture = communityPreviewTexture(entry.coverUrl);
                previewPhase = communityPreviewPhase(entry.coverUrl);
            }
        }

        // Shelf tile: soft plate + cover-forward art (caption lives under the cover).
        nxui::Color cardFill = m_theme->panelBase.withAlpha((cardSelected ? 0.16f : 0.10f) * rowOpacity);
        nxui::Color cardBorder = m_theme->panelBorder.withAlpha((cardSelected ? 0.28f : 0.14f) * rowOpacity);
        ren.drawRoundedRect(card, cardFill, 20.f);
        ren.drawRoundedRectOutline(card, cardBorder, 20.f, 1.0f);

        nxui::Rect previewBounds = {
            card.x + 8.f,
            card.y + 8.f,
            card.width - 16.f,
            card.height - kCardCaptionH - 10.f
        };
        nxui::Rect preview = isIconsTab()
            ? previewBounds
            : fitAspectRect(previewBounds, kPreviewAspect);
        // Idle means "queued but not started yet" (download cap) - still loading, not unavailable.
        bool previewLoading = previewPhase == PreviewPhase::Idle
            || previewPhase == PreviewPhase::Loading
            || previewPhase == PreviewPhase::Downloaded;
        std::string previewLabel = previewRequested
            ? (previewLoading
                ? (isIconsTab()
                    ? i18n.tr("themeshop.icons.preview_loading", "Loading preview...")
                    : i18n.tr("themeshop.preview.loading", "Loading screenshot..."))
                : (isIconsTab()
                    ? i18n.tr("themeshop.icons.preview_unavailable", "Preview unavailable")
                    : i18n.tr("themeshop.preview.unavailable", "Screenshot unavailable")))
            : (isIconsTab()
                ? i18n.tr("themeshop.icons.preview_missing", "No preview")
                : i18n.tr("themeshop.preview.missing", "No screenshot"));
        drawThemePreview(ren,
                         m_smallFont,
                         m_theme,
                         preview,
                         previewTexture,
                         previewLabel,
                         previewLoading,
                         m_uiTime,
                         rowOpacity,
                         previewAdaptive,
                         isIconsTab(),
                         nullptr,
                         nullptr,
                         !isIconsTab());

        // On-card install progress for the transferring Community / Icons pack.
        const bool cardTransferring = !m_packageTransferThemeId.empty()
            && !m_packageTransferState.label().empty()
            && ((isCommunityTab()
                    && m_communityEntries[(size_t)globalIndex].id == m_packageTransferThemeId)
                || (isIconsTab()
                    && m_iconPackEntries[(size_t)globalIndex].id == m_packageTransferThemeId));
        if (cardTransferring) {
            ren.drawRoundedRect({preview.x, preview.bottom() - 44.f, preview.width, 44.f},
                                nxui::Color(0.f, 0.f, 0.f, 0.55f * rowOpacity),
                                12.f);
            nxui::Rect track = {
                preview.x + 12.f,
                preview.bottom() - 18.f,
                preview.width - 24.f,
                8.f
            };
            drawTransferProgressTrack(ren,
                                      track,
                                      m_packageTransferState.progress01(),
                                      rowOpacity,
                                      m_theme->cursorNormal);
            if (m_packageTransferState.isRunning()) {
                drawSpinner(ren,
                            {preview.x + 18.f, preview.bottom() - 32.f},
                            6.f,
                            m_uiTime,
                            m_theme->cursorNormal,
                            rowOpacity);
            }
            const std::string status = ellipsize(m_smallFont,
                                                 transferLabel(m_packageTransferState),
                                                 preview.width - 48.f,
                                                 0.62f);
            ren.drawText(status,
                         {preview.x + 34.f, preview.bottom() - 40.f},
                         m_smallFont,
                         m_theme->textPrimary.withAlpha(rowOpacity),
                         0.62f);
        }

        if (!versionText.empty()) {
            float chipWidth = std::max(74.f, std::min(108.f, 32.f + measureTextCached(m_smallFont, versionText).x * 0.64f));
            nxui::Rect versionChip = {preview.right() - chipWidth - 10.f, preview.y + 10.f, chipWidth, 26.f};
            drawChip(ren,
                     m_smallFont,
                     versionChip,
                     versionText,
                     nxui::Color(0.f, 0.f, 0.f, 0.26f),
                     nxui::Color(1.f, 1.f, 1.f, 0.16f),
                     m_theme->textPrimary,
                     rowOpacity,
                     0.64f);
        }

        if (activeTheme) {
            const std::string activeLabel = i18n.tr("themeshop.installed.status_active", "Active");
            float chipWidth = std::max(82.f, std::min(114.f, 32.f + measureTextCached(m_smallFont, activeLabel).x * 0.66f));
            nxui::Rect activeChip = {preview.x + 10.f, preview.y + 10.f, chipWidth, 26.f};
            drawChip(ren,
                     m_smallFont,
                     activeChip,
                     activeLabel,
                     nxui::Color(0.10f, 0.34f, 0.14f, 0.34f),
                     nxui::Color(0.34f, 0.92f, 0.52f, 0.50f),
                     m_theme->textPrimary,
                     rowOpacity,
                     0.66f);
        } else if (isIconsShopMode() && !isCommunityTab()) {
            // Icon Shop lists installed catalog packs too — mark them clearly.
            const auto& shopEntry = m_iconPackEntries[(size_t)globalIndex];
            if (shopEntry.installed && shopEntry.catalog) {
                const std::string installedLabel =
                    i18n.tr("themeshop.installed.status_installed", "Installed");
                float chipWidth = std::max(82.f, std::min(114.f,
                    32.f + measureTextCached(m_smallFont, installedLabel).x * 0.66f));
                nxui::Rect installedChip = {preview.x + 10.f, preview.y + 10.f, chipWidth, 26.f};
                drawChip(ren,
                         m_smallFont,
                         installedChip,
                         installedLabel,
                         nxui::Color(0.10f, 0.22f, 0.40f, 0.36f),
                         nxui::Color(0.40f, 0.70f, 1.f, 0.48f),
                         m_theme->textPrimary,
                         rowOpacity,
                         0.66f);
            }
        }

        // Tint/Auto chips only on Installed Icons (Icon Shop stays vanilla).
        const auto shelfTint = isIconsInstalledMode()
            ? iconPackTintFor(m_iconPackEntries[(size_t)globalIndex].id)
            : IconPackTintState{};
        const bool showTintBadge = isIconsInstalledMode() && shelfTint.enabled;
        const bool showAutoBadge = isIconsInstalledMode() && shelfTint.matchTheme;
        constexpr float kBadgeGap = 8.f;
        const std::string tintBadgeLabel = i18n.tr("themeshop.badge.tint", "Tint");
        const float tintBadgeW = showTintBadge
            ? std::max(48.f, std::min(72.f, 24.f + measureTextCached(m_smallFont, tintBadgeLabel).x * 0.62f))
            : 0.f;
        const std::string autoBadgeLabel = i18n.tr("themeshop.badge.auto", "Auto");
        const float autoBadgeW = showAutoBadge
            ? std::max(48.f, std::min(72.f, 24.f + measureTextCached(m_smallFont, autoBadgeLabel).x * 0.62f))
            : 0.f;
        constexpr float kAutoBadgeH = 22.f;
        // Icon-only chips so Icons + Music + Sounds fit on one caption row.
        constexpr float kGlyphBadge = 22.f;
        constexpr float kGlyphBadgeGap = 6.f;
        float titleReserve = 0.f;
        if (showTintBadge)
            titleReserve += tintBadgeW + kBadgeGap;
        if (showAutoBadge)
            titleReserve += autoBadgeW + kBadgeGap;
        if (showIconsBadge)
            titleReserve += kGlyphBadge + kGlyphBadgeGap;
        if (showMusicBadge)
            titleReserve += kGlyphBadge + kGlyphBadgeGap;
        if (showSoundsBadge)
            titleReserve += kGlyphBadge + kGlyphBadgeGap;
        const float titleMaxW = titleReserve > 0.f
            ? std::max(40.f, card.width - kCaptionPadX * 2.f - titleReserve)
            : (card.width - kCaptionPadX * 2.f);
        std::string titleFitted = ellipsize(m_font, titleText, titleMaxW, kCaptionTitleScale);
        const float titleY = card.bottom() - kCardCaptionH + kCaptionPadTop;
        const float titleH = measureTextCached(m_font, titleFitted).y * kCaptionTitleScale;
        ren.drawText(titleFitted,
                     {card.x + kCaptionPadX, titleY},
                     m_font,
                     m_theme->textPrimary.withAlpha(rowOpacity),
                     kCaptionTitleScale);
        float badgeX = card.x + kCaptionPadX
            + measureTextCached(m_font, titleFitted).x * kCaptionTitleScale + kBadgeGap;
        auto drawCaptionBadge = [&](float width, const std::string& label,
                                    const ShelfBadgeColors& colors) {
            nxui::Rect chip = {
                badgeX,
                titleY + std::max(0.f, (titleH - kAutoBadgeH) * 0.5f),
                width,
                kAutoBadgeH
            };
            drawChip(ren, m_smallFont, chip, label, colors.fill, colors.border,
                     colors.ink, rowOpacity, 0.62f);
            badgeX = chip.right() + kBadgeGap;
        };
        auto drawGlyphBadge = [&](ShelfBadgeKind kind, const ShelfBadgeColors& colors) {
            nxui::Rect chip = {
                badgeX,
                titleY + std::max(0.f, (titleH - kGlyphBadge) * 0.5f),
                kGlyphBadge,
                kGlyphBadge
            };
            drawIconBadgeChip(ren, chip, kind, colors.fill, colors.border,
                              colors.ink, rowOpacity);
            badgeX = chip.right() + kGlyphBadgeGap;
        };
        const bool darkBadges = m_theme->mode == nxui::ThemeMode::Dark;
        if (showTintBadge)
            drawCaptionBadge(tintBadgeW, tintBadgeLabel,
                             shelfBadgeColors(ShelfBadgeStyle::Tint, darkBadges));
        if (showAutoBadge)
            drawCaptionBadge(autoBadgeW, autoBadgeLabel,
                             shelfBadgeColors(ShelfBadgeStyle::Auto, darkBadges));
        if (showIconsBadge)
            drawGlyphBadge(ShelfBadgeKind::Icons,
                           shelfBadgeColors(ShelfBadgeStyle::Icons, darkBadges));
        if (showMusicBadge)
            drawGlyphBadge(ShelfBadgeKind::Music,
                           shelfBadgeColors(ShelfBadgeStyle::Music, darkBadges));
        if (showSoundsBadge)
            drawGlyphBadge(ShelfBadgeKind::Sounds,
                           shelfBadgeColors(ShelfBadgeStyle::Sounds, darkBadges));
        // Author only — eShop shelves don't dump source/version in the caption.
        if (!subtitleText.empty()) {
            std::string subtitleFitted = ellipsize(
                m_smallFont, subtitleText, card.width - kCaptionPadX * 2.f, kCaptionAuthorScale);
            const float authorH = measureTextCached(m_smallFont, subtitleFitted).y * kCaptionAuthorScale;
            const float authorY = std::min(
                titleY + titleH + kCaptionTitleAuthorGap,
                card.bottom() - kCaptionPadBottom - authorH);
            ren.drawText(subtitleFitted,
                         {card.x + kCaptionPadX, authorY},
                         m_smallFont,
                         m_theme->textSecondary.withAlpha(0.82f * rowOpacity),
                         kCaptionAuthorScale);
        }

        // Hold grid focus until the detail close anim finishes, then snap once.
        // Mid-close updates let the fading sheet steal the ring back to Apply.
        if (gridFocusLive
            && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Grid
            && cardSelected) {
            const float dur = m_snapGridFocus ? 0.f : 0.08f;
            m_focusCursor.moveTo(card.expanded(2.f), 22.f, dur);
            if (m_snapGridFocus)
                m_snapGridFocus = false;
        }
    }

    if (gridFocusLive
        && m_focusArea == FocusArea::Content && m_contentFocusArea == ContentFocusArea::Header) {
        auto headerButtons = headerButtonRects(layout, showsCatalogRefresh(), showClear);
        if (!headerButtons.empty()) {
            int headerIndex = std::clamp(m_headerButtonIndex, 0, (int)headerButtons.size() - 1);
            m_focusCursor.moveTo(headerButtons[(size_t)headerIndex].expanded(2.f), 20.f, 0.08f);
        }
    }

    int firstVisible = start + 1;
    int lastVisible = end;
    std::string footer = std::to_string(firstVisible) + "-" + std::to_string(lastVisible) + " / " + std::to_string(count);
    ren.drawText(footer,
                 {layout.grid.x, layout.grid.bottom() + 15.f},
                 m_smallFont,
                 m_theme->textSecondary.withAlpha(0.84f * contentOpacity),
                 0.76f);

    float detailT = std::clamp(m_detailSheetAnim.value(), 0.f, 1.f);
    if (!m_detailOpen && detailT <= 0.01f)
        return;

    float detailOpacity = contentOpacity * detailT;
    // Soft store scrim — dim the shelf, lift the product sheet.
    ren.drawRoundedRect(content, nxui::Color(0.f, 0.f, 0.f, 0.52f * detailOpacity), 26.f);
    nxui::Rect dialog = detailDialogRect(content);
    // Scale + slight rise so the sheet feels like it settles onto the shelf.
    dialog = scaledRect(dialog, 0.97f + 0.03f * detailT);
    dialog.y += (1.f - detailT) * 26.f;
    drawFrostedInsetPanel(ren, m_theme, dialog, 26.f, detailOpacity, 1.2f);

    // Tint only applies to packs that live on the console.
    const auto* tintEntry = isIconsTab() ? selectedThemeShopEntry() : nullptr;
    const bool showIconTintControls = isIconsTab() && showSelectedIconTintControls()
        && tintEntry && tintEntry->installed;
    const bool stackIconTint = isPortraitCanvas();
    nxui::Rect preview = showIconTintControls
        ? colourIconPreviewBounds(dialog, stackIconTint)
        : detailPreviewRect(dialog);
    std::string detailTitle;
    std::string detailSubtitle;
    std::string detailInfoA;
    std::string detailInfoB;
    std::string detailInfoC;
    // Row 1: status / version. Row 2: Icons / Music / Sounds (shelf colors).
    std::vector<std::string> detailStatusBadges;
    bool detailShowIconsBadge = false;
    bool detailShowMusicBadge = false;
    bool detailShowSoundsBadge = false;
    const nxui::Texture* detailPreviewTexture = nullptr;
    PreviewPhase detailPreviewPhase = PreviewPhase::Failed;
    bool detailPreviewRequested = false;
    int detailScreenshotTotal = 0;
    DetailPreviewControls previewControls = detailPreviewControls(preview);

    if (isCommunityTab()) {
        const auto* entry = selectedCommunityThemeEntry();
        if (!entry)
            return;
        detailTitle = entry->name;
        detailSubtitle = entry->author;
        if (!entry->version.empty())
            detailStatusBadges.push_back(entry->version);
        detailShowIconsBadge = entry->hasIcons;
        detailShowMusicBadge = entry->hasMusic;
        detailShowSoundsBadge = entry->hasSounds;
        detailInfoA = i18n.tr("themeshop.community.version", "Version") + std::string(": ")
            + (entry->version.empty() ? i18n.tr("themeshop.community.version_unknown", "Unknown") : entry->version);
        detailInfoB = i18n.tr("themeshop.community.manifest", "Manifest") + std::string(": ")
            + (entry->manifest.empty() ? i18n.tr("themeshop.community.manifest_missing", "Not provided") : entry->manifest);
        detailScreenshotTotal = std::max(0, (int)entry->screenshots.size());
        std::string detailPreviewPath = currentDetailCommunityPreviewPath();
        detailPreviewTexture = communityPreviewTexture(detailPreviewPath);
        detailPreviewPhase = communityPreviewPhase(detailPreviewPath);
        detailPreviewRequested = !detailPreviewPath.empty();
        if (!detailPreviewRequested) {
            detailInfoC = i18n.tr("themeshop.community.cover_missing", "No screenshot has been declared for this theme yet.");
        } else if (detailPreviewTexture) {
            detailInfoC = detailScreenshotTotal > 1
                ? i18n.tr("themeshop.community.cover_present", "Use Left/Right to browse screenshots and A for fullscreen.")
                : i18n.tr("themeshop.community.cover_single", "Press A to open this screenshot in fullscreen.");
        } else if (detailPreviewPhase == PreviewPhase::Loading || detailPreviewPhase == PreviewPhase::Downloaded) {
            detailInfoC = i18n.tr("themeshop.community.cover_loading", "Loading theme screenshot...");
        } else {
            detailInfoC = i18n.tr("themeshop.community.cover_unavailable", "The screenshot could not be loaded. Placeholder shown instead.");
        }
    } else {
        const auto* entry = selectedThemeShopEntry();
        if (!entry)
            return;
        detailTitle = entry->name;
        if (!entry->author.empty() && !entry->source.empty())
            detailSubtitle = entry->author + " - " + entry->source;
        else if (!entry->author.empty())
            detailSubtitle = entry->author;
        else
            detailSubtitle = entry->source;
        const std::string statusText = entry->active
            ? i18n.tr("themeshop.installed.status_active", "Active")
            : (entry->installed
                ? i18n.tr("themeshop.installed.status_available", "Available")
                : i18n.tr("themeshop.icons.status_online", "Available online"));
        detailStatusBadges.push_back(statusText);
        if (!entry->version.empty())
            detailStatusBadges.push_back(entry->version);
        if (!isIconsTab()) {
            detailShowIconsBadge = entry->hasIcons;
            detailShowMusicBadge = entry->hasMusic;
            detailShowSoundsBadge = entry->hasSounds;
        }
        detailInfoA = i18n.tr("themeshop.installed.status", "Status") + std::string(": ")
            + statusText;
        if (isIconsTab()) {
            detailInfoB = entry->description.empty()
                ? i18n.tr("themeshop.icons.fallback", "Missing icons fall back to Default.")
                : entry->description;
            if (!entry->installed) {
                detailInfoC = i18n.tr("themeshop.icons.download_hint",
                    "Shop pack: Download or Download + Apply to install it on this console.");
            } else if (entry->removable) {
                detailInfoC = i18n.tr("themeshop.icons.remove_hint",
                    "Installed pack: Apply to use it, or Remove to delete it from the console.");
            } else if (entry->builtin) {
                detailInfoC = i18n.tr("themeshop.icons.builtin_hint",
                    "Built-in pack: Apply to use it. Built-ins cannot be removed.");
            } else if (!entry->coverPath.empty()) {
                detailInfoC = i18n.tr("themeshop.icons.cover_single", "Press A for a closer look, then Apply to switch icons.");
            } else {
                detailInfoC = i18n.tr("themeshop.icons.apply_hint", "Apply to switch sidebar icons immediately.");
            }
        } else {
            detailInfoB = i18n.tr("themeshop.installed.sound", "Bundled Sound Pack") + std::string(": ")
                + (entry->soundPreset.empty() ? i18n.tr("themeshop.installed.sound_none", "None") : entry->soundPreset);
            detailInfoC = entry->removable
                ? i18n.tr("themeshop.installed.remove_hint", "This theme can be removed from the console.")
                : i18n.tr("themeshop.installed.builtin_hint", "This is part of the built-in theme set.");
            if (!entry->coverPath.empty())
                detailInfoC = i18n.tr("themeshop.installed.cover_single", "Press A to open this screenshot in fullscreen.");
        }
        detailPreviewRequested = !entry->coverPath.empty() || !entry->coverUrl.empty();
        if (isIconsShopMode()) {
            if (!entry->coverUrl.empty()) {
                primeCommunityPreview(entry->coverUrl);
                detailPreviewTexture = communityPreviewTexture(entry->coverUrl);
                detailPreviewPhase = communityPreviewPhase(entry->coverUrl);
            } else if (!entry->coverPath.empty()) {
                primeInstalledPreview(entry->coverPath, /*adaptiveLoad=*/false, {},
                                      nullptr, 384);
                detailPreviewTexture = installedPreviewTexture(entry->coverPath, false, {});
                detailPreviewPhase = installedPreviewPhase(entry->coverPath, false, {});
            }
        } else if (detailPreviewRequested && !entry->coverPath.empty()) {
            const std::string packId = isIconsTab() ? entry->id : std::string{};
            // Detail uses the draft HSL slot while Installed tint controls are up.
            switchu::icons::HslAdjust draftHsl;
            const switchu::icons::HslAdjust* hslOverride = nullptr;
            if (isIconsTab() && showSelectedIconTintControls()) {
                draftHsl = hslAdjustFromTint(selectedIconPackTint());
                hslOverride = &draftHsl;
            }
            primeInstalledPreview(entry->coverPath, isIconsTab(), packId, hslOverride, 384);
            detailPreviewTexture =
                installedPreviewTexture(entry->coverPath, isIconsTab(), packId, hslOverride);
            detailPreviewPhase =
                installedPreviewPhase(entry->coverPath, isIconsTab(), packId, hslOverride);
        } else if (detailPreviewRequested && !entry->coverUrl.empty()) {
            primeCommunityPreview(entry->coverUrl);
            detailPreviewTexture = communityPreviewTexture(entry->coverUrl);
            detailPreviewPhase = communityPreviewPhase(entry->coverUrl);
        }
    }

    const bool detailPreviewAdaptive = [&]() {
        if (!isIconsTab() || !detailPreviewRequested || !selectedThemeShopEntry())
            return false;
        const std::string packId = selectedThemeShopEntry()->id;
        switchu::icons::HslAdjust draftHsl;
        const switchu::icons::HslAdjust* hslOverride = nullptr;
        if (showSelectedIconTintControls()) {
            draftHsl = hslAdjustFromTint(selectedIconPackTint());
            hslOverride = &draftHsl;
        }
        return installedPreviewAdaptive(selectedThemeShopEntry()->coverPath, true, packId,
                                        hslOverride);
    }();

    // Never flash the spinner over a still-valid draft frame (Idle / Loading /
    // Downloaded all keep the previous texture during HSL scrub).
    bool detailPreviewLoading = !detailPreviewTexture
        && (detailPreviewPhase == PreviewPhase::Idle
            || detailPreviewPhase == PreviewPhase::Loading
            || detailPreviewPhase == PreviewPhase::Downloaded);
    std::string detailPreviewLabel = detailPreviewRequested
        ? (detailPreviewLoading
            ? i18n.tr("themeshop.preview.loading", "Loading screenshot...")
            : i18n.tr("themeshop.preview.unavailable", "Screenshot unavailable"))
        : i18n.tr("themeshop.preview.missing", "No screenshot");
    // Custom tint is baked into the preview texture via HSL adjust on load.
    drawThemePreview(ren,
                     m_smallFont,
                     m_theme,
                     preview,
                     detailPreviewTexture,
                     detailPreviewLabel,
                     detailPreviewLoading,
                     m_uiTime,
                     detailOpacity,
                     detailPreviewAdaptive,
                     isIconsTab(),
                     nullptr,
                     nullptr,
                     !isIconsTab());

    // Tint / Auto chips on the product preview tile (same language as the shelf caption).
    if (showIconTintControls) {
        const bool tileTint = selectedIconCustomTint();
        const bool tileAuto = selectedIconPackTint().matchTheme;
        if (tileTint || tileAuto) {
            const bool darkBadges = m_theme->mode == nxui::ThemeMode::Dark;
            const std::string tintLabel = i18n.tr("themeshop.badge.tint", "Tint");
            const std::string autoLabel = i18n.tr("themeshop.badge.auto", "Auto");
            float chipX = preview.x + 10.f;
            const float chipY = preview.y + 10.f;
            if (tileTint) {
                const auto c = shelfBadgeColors(ShelfBadgeStyle::Tint, darkBadges);
                const float tintW = std::max(48.f,
                    std::min(72.f, 24.f + measureTextCached(m_smallFont, tintLabel).x * 0.62f));
                nxui::Rect tintChip = {chipX, chipY, tintW, 22.f};
                drawChip(ren, m_smallFont, tintChip, tintLabel,
                         c.fill, c.border, c.ink, detailOpacity, 0.62f);
                chipX = tintChip.right() + 8.f;
            }
            if (tileAuto) {
                const auto c = shelfBadgeColors(ShelfBadgeStyle::Auto, darkBadges);
                const float autoW = std::max(48.f,
                    std::min(72.f, 24.f + measureTextCached(m_smallFont, autoLabel).x * 0.62f));
                nxui::Rect autoChip = {chipX, chipY, autoW, 22.f};
                drawChip(ren, m_smallFont, autoChip, autoLabel,
                         c.fill, c.border, c.ink, detailOpacity, 0.62f);
            }
        }
    }

    if (detailPreviewRequested) {
        auto previewButtons = detailPreviewControlRects(previewControls, preview, detailScreenshotTotal);
        if (isCommunityTab() && detailScreenshotTotal > 1) {
            bool canGoPrev = m_detailScreenshotIndex > 0;
            bool canGoNext = m_detailScreenshotIndex + 1 < detailScreenshotTotal;
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 previewControls.prev,
                                 i18n.tr("themeshop.preview.prev", "Prev"),
                                 m_theme,
                                 canGoPrev ? m_theme->textPrimary : m_theme->textSecondary,
                                 detailOpacity,
                                 0.f,
                                 canGoPrev ? 0.24f : 0.f,
                                 0.78f);
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 previewControls.next,
                                 i18n.tr("themeshop.preview.next", "Next"),
                                 m_theme,
                                 canGoNext ? m_theme->textPrimary : m_theme->textSecondary,
                                 detailOpacity,
                                 0.f,
                                 canGoNext ? 0.24f : 0.f,
                                 0.78f);
            drawChip(ren,
                     m_smallFont,
                     previewControls.counter,
                     std::to_string(m_detailScreenshotIndex + 1) + " / " + std::to_string(detailScreenshotTotal),
                     nxui::Color(0.f, 0.f, 0.f, 0.22f),
                     m_theme->panelBorder.withAlpha(0.20f),
                     m_theme->textPrimary,
                     detailOpacity,
                     0.68f);
        }

        if (m_detailOpen && m_detailFocusArea == DetailFocusArea::Preview) {
            m_focusCursor.moveTo(preview.expanded(4.f), 20.f, 0.08f);
        }
    }

    if (showIconTintControls) {
        // Header above the preview; Tint/Auto live on the preview tile itself.
        const float headerX = dialog.x + 36.f;
        const float headerW = dialog.width - 72.f;
        ren.drawText(ellipsize(m_font, detailTitle, headerW * 0.62f, 1.10f),
                     {headerX, dialog.y + 22.f},
                     m_font,
                     m_theme->textPrimary.withAlpha(detailOpacity),
                     1.10f);
        if (!detailSubtitle.empty()) {
            ren.drawText(ellipsize(m_smallFont, detailSubtitle, headerW * 0.55f, 0.84f),
                         {headerX, dialog.y + 56.f},
                         m_smallFont,
                         m_theme->textSecondary.withAlpha(0.90f * detailOpacity),
                         0.84f);
        }
        ren.drawText(ellipsize(m_smallFont, detailInfoA, headerW * 0.40f, 0.78f),
                     {headerX + headerW * 0.58f, dialog.y + 28.f},
                     m_smallFont,
                     m_theme->textPrimary.withAlpha(detailOpacity),
                     0.78f);

        IconTintLayout tintLayout = makeIconTintLayout(
            colourIconTintBand(dialog, preview, selectedIconCustomTint(), stackIconTint),
            selectedIconCustomTint(),
            selectedIconShowsHueSat());
        auto drawToggleRow = [&](const nxui::Rect& labelRow, const nxui::Rect& pill,
                                 const std::string& label, bool enabled, bool focused) {
            ren.drawText(ellipsize(m_smallFont, label, pill.x - labelRow.x - 12.f, 0.86f),
                         {labelRow.x, labelRow.y + 6.f},
                         m_smallFont,
                         m_theme->textPrimary.withAlpha(detailOpacity),
                         0.86f);
            drawTintTogglePill(ren, m_smallFont, pill, enabled, detailOpacity, focused);
        };
        drawToggleRow(tintLayout.matchLabelRow, tintLayout.matchPill,
                      i18n.tr("themeshop.icons.match_theme", "Match theme"),
                      selectedIconPackTint().matchTheme,
                      m_detailFocusArea == DetailFocusArea::MatchThemeToggle);
        drawToggleRow(tintLayout.tintLabelRow, tintLayout.tintPill,
                      i18n.tr("themeshop.icons.custom_tint", "Custom tint"),
                      selectedIconCustomTint(),
                      m_detailFocusArea == DetailFocusArea::TintToggle);
        drawToggleRow(tintLayout.flattenLabelRow, tintLayout.flattenPill,
                      i18n.tr("themeshop.icons.flatten", "Solid"),
                      selectedIconPackTint().flatten,
                      m_detailFocusArea == DetailFocusArea::FlattenToggle);
        drawToggleRow(tintLayout.grayLabelRow, tintLayout.grayPill,
                      i18n.tr("themeshop.icons.grayscale", "Grayscale"),
                      selectedIconPackTint().grayscale,
                      m_detailFocusArea == DetailFocusArea::GrayscaleToggle);

        if (selectedIconCustomTint()) {
            constexpr float kLabelScale = 0.80f;
            if (selectedIconShowsHueSat()) {
                ren.drawText(i18n.tr("themeshop.icons.tint_hue", "Hue"),
                             {tintLayout.hueLabel.x, tintLayout.hueLabel.y},
                             m_smallFont,
                             m_theme->textPrimary.withAlpha(0.92f * detailOpacity),
                             kLabelScale);
                drawHueSpectrumTrack(ren,
                                     tintLayout.hueTrack,
                                     selectedIconPackTint().hue,
                                     detailOpacity,
                                     m_detailFocusArea == DetailFocusArea::TintHue);
                ren.drawText(i18n.tr("themeshop.icons.tint_saturation", "Saturation"),
                             {tintLayout.satLabel.x, tintLayout.satLabel.y},
                             m_smallFont,
                             m_theme->textPrimary.withAlpha(0.92f * detailOpacity),
                             kLabelScale);
                drawGradientValueTrack(ren, tintLayout.satTrack, selectedIconPackTint().sat, detailOpacity,
                                       m_detailFocusArea == DetailFocusArea::TintSat,
                                       [](float t) {
                                           return nxui::Color::fromHSL(0.58f, t, 0.55f, 1.f);
                                       });
            }
            // Lightness uses dedicated slots (or the hue slots when H/S are hidden).
            const nxui::Rect lightLabel = selectedIconShowsHueSat()
                ? tintLayout.lightLabel : tintLayout.hueLabel;
            const nxui::Rect lightTrack = selectedIconShowsHueSat()
                ? tintLayout.lightTrack : tintLayout.hueTrack;
            ren.drawText(i18n.tr("themeshop.icons.tint_lightness", "Lightness"),
                         {lightLabel.x, lightLabel.y},
                         m_smallFont,
                         m_theme->textPrimary.withAlpha(0.92f * detailOpacity),
                         kLabelScale);
            drawGradientValueTrack(ren, lightTrack, selectedIconPackTint().light, detailOpacity,
                                   m_detailFocusArea == DetailFocusArea::TintLight,
                                   [](float t) {
                                       return nxui::Color::fromHSL(0.58f, 0.35f, t, 1.f);
                                   });
            if (m_detailOpen && m_detailFocusArea == DetailFocusArea::TintLight)
                m_focusCursor.moveTo(lightTrack.expanded(8.f), 18.f, 0.08f);
        }

        if (m_detailOpen && m_detailFocusArea == DetailFocusArea::TintToggle) {
            m_focusCursor.moveTo(tintLayout.tintPill.expanded(6.f), 18.f, 0.08f);
        } else if (m_detailOpen && m_detailFocusArea == DetailFocusArea::MatchThemeToggle) {
            m_focusCursor.moveTo(tintLayout.matchPill.expanded(6.f), 18.f, 0.08f);
        } else if (m_detailOpen && m_detailFocusArea == DetailFocusArea::FlattenToggle) {
            m_focusCursor.moveTo(tintLayout.flattenPill.expanded(6.f), 18.f, 0.08f);
        } else if (m_detailOpen && m_detailFocusArea == DetailFocusArea::GrayscaleToggle) {
            m_focusCursor.moveTo(tintLayout.grayPill.expanded(6.f), 18.f, 0.08f);
        } else if (m_detailOpen && m_detailFocusArea == DetailFocusArea::TintHue
                   && selectedIconCustomTint() && selectedIconShowsHueSat()) {
            m_focusCursor.moveTo(tintLayout.hueTrack.expanded(8.f), 18.f, 0.08f);
        } else if (m_detailOpen && m_detailFocusArea == DetailFocusArea::TintSat
                   && selectedIconCustomTint() && selectedIconShowsHueSat()) {
            m_focusCursor.moveTo(tintLayout.satTrack.expanded(8.f), 18.f, 0.08f);
        } else if ((m_detailFocusArea == DetailFocusArea::TintHue
                    || m_detailFocusArea == DetailFocusArea::TintSat)
                   && !(selectedIconCustomTint() && selectedIconShowsHueSat())) {
            m_detailFocusArea = selectedIconCustomTint()
                ? DetailFocusArea::TintLight : DetailFocusArea::TintToggle;
        } else if (m_detailFocusArea == DetailFocusArea::TintLight
                   && !selectedIconCustomTint()) {
            m_detailFocusArea = DetailFocusArea::TintToggle;
        }
    } else {
        // Full-width title above the screenshot — long theme names fit here.
        const float titleX = dialog.x + 28.f;
        const float titleW = dialog.width - 56.f;
        ren.drawText(ellipsize(m_font, detailTitle, titleW, 1.18f),
                     {titleX, dialog.y + 22.f},
                     m_font,
                     m_theme->textPrimary.withAlpha(detailOpacity),
                     1.18f);

        // Meta column on the left: author, status/version, content badges, hint.
        nxui::Rect infoBounds = {
            dialog.x + 28.f,
            preview.y,
            std::max(80.f, preview.x - dialog.x - 56.f),
            std::max(80.f, preview.height)
        };
        if (!detailSubtitle.empty()) {
            ren.drawText(ellipsize(m_smallFont, detailSubtitle, infoBounds.width, 0.86f),
                         {infoBounds.x, infoBounds.y + 2.f},
                         m_smallFont,
                         m_theme->textSecondary.withAlpha(0.88f * detailOpacity),
                         0.86f);
        }

        float badgeY = infoBounds.y + (detailSubtitle.empty() ? 2.f : 42.f);
        float badgeX = infoBounds.x;
        constexpr float kBadgeH = 30.f;
        constexpr float kBadgeGap = 8.f;
        constexpr float kBadgeScale = 0.70f;
        auto placeChip = [&](float chipW) -> nxui::Rect {
            if (badgeX > infoBounds.x
                && badgeX + chipW > infoBounds.right() + 0.5f) {
                badgeX = infoBounds.x;
                badgeY += kBadgeH + kBadgeGap;
            }
            nxui::Rect chip = {badgeX, badgeY, chipW, kBadgeH};
            badgeX = chip.right() + kBadgeGap;
            return chip;
        };
        for (const auto& label : detailStatusBadges) {
            if (badgeY + kBadgeH > infoBounds.bottom() - 56.f)
                break;
            const float chipW = std::max(72.f,
                std::min(infoBounds.width,
                         28.f + measureTextCached(m_smallFont, label).x * kBadgeScale));
            drawChip(ren,
                     m_smallFont,
                     placeChip(chipW),
                     label,
                     m_theme->panelBase.withAlpha(0.22f),
                     m_theme->panelBorder.withAlpha(0.28f),
                     m_theme->textPrimary,
                     detailOpacity,
                     kBadgeScale);
        }
        // Icons / Music / Sounds on the next row — text labels, shelf colors
        // (shelf itself stays glyph-only for caption space).
        if (detailShowIconsBadge || detailShowMusicBadge || detailShowSoundsBadge) {
            badgeX = infoBounds.x;
            badgeY += kBadgeH + kBadgeGap;
            auto drawContentText = [&](const std::string& label,
                                       const ShelfBadgeColors& colors) {
                if (badgeY + kBadgeH > infoBounds.bottom() - 56.f)
                    return;
                const float chipW = std::max(72.f,
                    std::min(infoBounds.width,
                             28.f + measureTextCached(m_smallFont, label).x * kBadgeScale));
                drawChip(ren,
                         m_smallFont,
                         placeChip(chipW),
                         label,
                         colors.fill,
                         colors.border,
                         colors.ink,
                         detailOpacity,
                         kBadgeScale);
            };
            const bool darkBadges = m_theme->mode == nxui::ThemeMode::Dark;
            if (detailShowIconsBadge) {
                drawContentText(i18n.tr("themeshop.badge.icons", "Icons"),
                                shelfBadgeColors(ShelfBadgeStyle::Icons, darkBadges));
            }
            if (detailShowMusicBadge) {
                drawContentText(i18n.tr("themeshop.badge.music", "Music"),
                                shelfBadgeColors(ShelfBadgeStyle::Music, darkBadges));
            }
            if (detailShowSoundsBadge) {
                drawContentText(i18n.tr("themeshop.badge.sounds", "Sounds"),
                                shelfBadgeColors(ShelfBadgeStyle::Sounds, darkBadges));
            }
        }

        const float hintY = std::max(badgeY + kBadgeH + 16.f, infoBounds.y + 96.f);
        const float hintMaxH = std::max(0.f, infoBounds.bottom() - hintY);
        const int hintLines = std::max(1, (int)(hintMaxH / 22.f));
        drawWrappedText(ren,
                        m_smallFont,
                        detailInfoC,
                        {infoBounds.x, hintY},
                        infoBounds.width,
                        m_theme->textSecondary.withAlpha(0.80f * detailOpacity),
                        0.76f,
                        4.f,
                        hintLines);
    }

    if ((isCommunityTab() || isIconsTab()) && !m_packageTransferState.label().empty()
        && (m_packageTransferThemeId.empty()
            || (isCommunityTab()
                    && selectedCommunityThemeEntry()
                    && selectedCommunityThemeEntry()->id == m_packageTransferThemeId)
            || (isIconsTab()
                    && selectedThemeShopEntry()
                    && selectedThemeShopEntry()->id == m_packageTransferThemeId))) {
        // Thin progress sheet under the product copy — stay on the eShop sheet
        // instead of a modal that nukes focus / covers.
        nxui::Rect sheet = {
            dialog.x + 28.f,
            dialog.bottom() - 132.f,
            std::max(120.f, preview.x - dialog.x - 56.f),
            50.f
        };
        ren.drawRoundedRect(sheet, m_theme->panelBase.withAlpha(0.22f * detailOpacity), 14.f);
        ren.drawRoundedRectOutline(sheet, m_theme->panelBorder.withAlpha(0.16f * detailOpacity), 14.f, 1.f);

        nxui::Color statusColor = m_theme->textSecondary;
        if (m_packageTransferState.isRunning())
            statusColor = m_theme->textPrimary;
        else if (m_packageTransferState.isReady())
            statusColor = nxui::Color(0.62f, 0.96f, 0.72f, 1.f);
        else if (m_packageTransferState.hasFailed())
            statusColor = nxui::Color(1.f, 0.56f, 0.52f, 1.f);

        if (m_packageTransferState.isRunning()) {
            drawSpinner(ren,
                        {sheet.x + 18.f, sheet.y + 18.f},
                        7.f,
                        m_uiTime,
                        m_theme->cursorNormal,
                        detailOpacity);
        }
        ren.drawText(ellipsize(m_smallFont, transferLabel(m_packageTransferState), sheet.width - 44.f, 0.74f),
                     {sheet.x + (m_packageTransferState.isRunning() ? 34.f : 14.f), sheet.y + 10.f},
                     m_smallFont,
                     statusColor.withAlpha(detailOpacity),
                     0.74f);
        drawTransferProgressTrack(ren,
                                  {sheet.x + 14.f, sheet.bottom() - 16.f, sheet.width - 28.f, 7.f},
                                  m_packageTransferState.progress01(),
                                  detailOpacity,
                                  m_theme->cursorNormal);
    }

    float fullscreenT = std::clamp(m_detailFullscreenAnim.value(), 0.f, 1.f);
    bool fullscreenVisible = m_detailFullscreen || fullscreenT > 0.01f;
    if (fullscreenVisible) {
        FullscreenOverlayLayout fullscreen = makeFullscreenOverlayLayout(content);
        nxui::Rect animatedPreview = lerpRect(preview, fullscreen.preview, fullscreenT);
        ren.drawRoundedRect(content, nxui::Color(0.f, 0.f, 0.f, 0.58f * detailOpacity * fullscreenT), 26.f);
        drawThemePreview(ren,
                         m_smallFont,
                         m_theme,
                         animatedPreview,
                         detailPreviewTexture,
                         detailPreviewLabel,
                         detailPreviewLoading,
                         m_uiTime,
                         detailOpacity,
                         detailPreviewAdaptive,
                         isIconsTab(),
                         nullptr,
                         nullptr,
                         !isIconsTab());

        drawActionButtonChip(ren,
                             m_smallFont,
                             fullscreen.close,
                             i18n.tr("button.close", "Close"),
                             m_theme,
                             m_theme->textPrimary,
                             detailOpacity * fullscreenT,
                             0.f,
                             0.38f,
                             0.84f);

        if (detailScreenshotTotal > 1) {
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 fullscreen.prev,
                                 i18n.tr("themeshop.preview.prev", "Prev"),
                                 m_theme,
                                 m_theme->textPrimary,
                                 detailOpacity * fullscreenT,
                                 0.f,
                                 0.32f,
                                 0.84f);
            drawActionButtonChip(ren,
                                 m_smallFont,
                                 fullscreen.next,
                                 i18n.tr("themeshop.preview.next", "Next"),
                                 m_theme,
                                 m_theme->textPrimary,
                                 detailOpacity * fullscreenT,
                                 0.f,
                                 0.32f,
                                 0.84f);
            drawChip(ren,
                     m_smallFont,
                     fullscreen.counter,
                     std::to_string(m_detailScreenshotIndex + 1) + " / " + std::to_string(detailScreenshotTotal),
                     nxui::Color(0.f, 0.f, 0.f, 0.50f),
                     nxui::Color(1.f, 1.f, 1.f, 0.24f),
                     m_theme->textPrimary,
                     detailOpacity * fullscreenT,
                     0.70f);
        }

        if (m_detailOpen)
            m_focusCursor.moveTo(fullscreen.close.expanded(2.f), 20.f, 0.08f);
        return;
    }

    std::vector<std::string> buttonLabels;
    if (isCommunityTab()) {
        buttonLabels.push_back(i18n.tr("themeshop.community.install", "Install"));
        buttonLabels.push_back(i18n.tr("themeshop.community.download_apply", "Download + Apply"));
    } else if (isIconsTab()) {
        const auto* entry = selectedThemeShopEntry();
        if (entry && !entry->installed) {
            buttonLabels.push_back(i18n.tr("themeshop.community.install", "Install"));
            buttonLabels.push_back(i18n.tr("themeshop.community.download_apply", "Download + Apply"));
        } else {
            buttonLabels.push_back(i18n.tr("themeshop.icons.apply", "Apply Icon Pack"));
            if (entry && entry->removable)
                buttonLabels.push_back(i18n.tr("themeshop.icons.remove", "Remove Icon Pack"));
        }
    } else {
        buttonLabels.push_back(i18n.tr("themeshop.installed.apply", "Apply Theme"));
        const auto* entry = selectedThemeShopEntry();
        if (entry && entry->removable)
            buttonLabels.push_back(i18n.tr("themeshop.installed.remove", "Remove Theme"));
    }

    auto buttons = detailButtonRects(dialog, (int)buttonLabels.size());
    bool disableCommunityButtons = isCommunityTab() && m_packageTransferState.isRunning();
    for (int i = 0; i < (int)buttons.size(); ++i) {
        bool selectedButton = !disableCommunityButtons && (i == m_detailButtonIndex);
        // Primary CTA (Apply / Install) reads stronger — eShop "Get" energy.
        const bool primary = (i == 0);
        nxui::Color textColor = disableCommunityButtons ? m_theme->textSecondary : m_theme->textPrimary;
        const float fill = disableCommunityButtons
            ? 0.f
            : (selectedButton ? 1.f : (primary ? 0.38f : 0.14f));
        drawActionButtonChip(ren,
                             m_smallFont,
                             buttons[(size_t)i],
                             buttonLabels[(size_t)i],
                             m_theme,
                             textColor,
                             contentOpacity,
                             selectedButton ? 1.f : 0.f,
                             fill,
                             primary ? 0.88f : 0.80f);
    }

    const bool tintFocus = m_detailFocusArea == DetailFocusArea::TintToggle
        || m_detailFocusArea == DetailFocusArea::MatchThemeToggle
        || m_detailFocusArea == DetailFocusArea::FlattenToggle
        || m_detailFocusArea == DetailFocusArea::GrayscaleToggle
        || m_detailFocusArea == DetailFocusArea::TintHue
        || m_detailFocusArea == DetailFocusArea::TintSat
        || m_detailFocusArea == DetailFocusArea::TintLight;
    // Only drive the ring while detail is actually open - during the close
    // anim the grid snap (above) owns focus so we don't jump Apply -> card.
    if (m_detailOpen
        && !(m_detailFocusArea == DetailFocusArea::Preview && detailPreviewRequested)
        && !tintFocus
        && !buttons.empty() && !disableCommunityButtons) {
        m_focusCursor.moveTo(buttons[(size_t)std::clamp(m_detailButtonIndex, 0, (int)buttons.size() - 1)].expanded(2.f),
                             20.f,
                             0.08f);
    }
}
