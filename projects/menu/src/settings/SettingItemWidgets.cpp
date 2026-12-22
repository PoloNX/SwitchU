#include "SettingItemWidgets.hpp"
#include "widgets/ActionButton.hpp"
#include "widgets/LoadingCube.hpp"
#include "widgets/MaterialIcon.hpp"

#include <nxui/core/Renderer.hpp>
#include <nxui/widgets/Label.hpp>
#include <nxui/widgets/GlassBox.hpp>
#include <nxui/widgets/GlassWidget.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace settings::widgets {

namespace {

constexpr size_t kFitCacheLimit = 512;

std::unordered_map<std::string, std::string> g_fitCache;

std::string fitCacheKey(nxui::Font* font, const std::string& text, float scale, float maxWidth) {
    return std::to_string((std::uintptr_t)font)
         + "\n" + std::to_string(font ? font->revision() : 0)
         + "\n" + std::to_string((int)std::lround(maxWidth * 4.f))
         + "\n" + std::to_string((int)std::lround(scale * 1000.f))
         + "\n" + text;
}

void popCodepoint(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = (unsigned char)s.back();
        s.pop_back();
        if ((c & 0xC0) != 0x80)
            break;
    }
}

std::string fitTextToWidthUncached(nxui::Font* font, const std::string& text,
                                   float scale, float maxWidth) {
    if (font->measure(text).x * scale <= maxWidth)
        return text;

    constexpr const char* kEllipsis = "...";
    std::string out = text;
    while (!out.empty()) {
        popCodepoint(out); // remove one codepoint at a time
        std::string candidate = out + kEllipsis;
        if (font->measure(candidate).x * scale <= maxWidth)
            return candidate;
    }
    return kEllipsis;
}

// Returns a fitted string, using a cache to avoid repeated measurements of the same text.
std::string fitTextToWidth(nxui::Font* font, const std::string& text, float scale, float maxWidth) {
    if (!font || text.empty() || maxWidth <= 4.f)
        return {};

    std::string key = fitCacheKey(font, text, scale, maxWidth);
    auto cached = g_fitCache.find(key);
    if (cached != g_fitCache.end())
        return cached->second;

    std::string result = fitTextToWidthUncached(font, text, scale, maxWidth);
    if (g_fitCache.size() >= kFitCacheLimit)
        g_fitCache.clear();
    g_fitCache.emplace(std::move(key), result);
    return result;
}

// Settings secondary copy — keep at/above the prior scale; wrap at most two lines.
constexpr float kDescScale = 0.78f;
constexpr float kDescLineSpacing = 1.15f;

float descriptionTwoLineMaxHeight(nxui::Font* font) {
    if (!font)
        return 30.f;
    const float lineH = font->measure("Ag").y * kDescScale;
    return lineH + lineH * kDescLineSpacing;
}

std::string fitTextToTwoLinesUncached(nxui::Font* font, const std::string& text, float maxWidth) {
    nxui::Label probe(text);
    probe.setFont(font);
    probe.setScale(kDescScale);
    probe.setMultiline(true);
    probe.setLineSpacing(kDescLineSpacing);
    const float maxH = descriptionTwoLineMaxHeight(font) + 0.5f;
    if (probe.measureWrappedText(maxWidth).y <= maxH)
        return text;

    constexpr const char* kEllipsis = "...";
    std::string out = text;
    while (!out.empty()) {
        popCodepoint(out);
        probe.setText(out + kEllipsis);
        if (probe.measureWrappedText(maxWidth).y <= maxH)
            return out + kEllipsis;
    }
    return kEllipsis;
}

std::string fitTextToTwoLines(nxui::Font* font, const std::string& text, float maxWidth) {
    if (!font || text.empty() || maxWidth <= 4.f)
        return {};

    std::string key = fitCacheKey(font, text, kDescScale, maxWidth) + "\n2L";
    auto cached = g_fitCache.find(key);
    if (cached != g_fitCache.end())
        return cached->second;

    std::string result = fitTextToTwoLinesUncached(font, text, maxWidth);
    if (g_fitCache.size() >= kFitCacheLimit)
        g_fitCache.clear();
    g_fitCache.emplace(std::move(key), result);
    return result;
}

class LoadingSpinnerWidget final : public nxui::Box {
public:
    explicit LoadingSpinnerWidget(const SettingWidgetContext& ctx)
        : nxui::Box(nxui::Axis::ROW)
        , m_ctx(ctx) {
    }

protected:
    void onUpdate(float dt) override {
        m_angle += dt * 5.4f;
        constexpr float kTwoPi = 6.28318530718f;
        if (m_angle >= kTwoPi)
            m_angle = std::fmod(m_angle, kTwoPi);
    }

    void onRender(nxui::Renderer& ren) override {
        if (!isVisible() || opacity() <= 0.01f)
            return;

        const nxui::Theme* theme = (m_ctx.theme && *m_ctx.theme) ? *m_ctx.theme : nullptr;
        nxui::Color accent = theme ? theme->cursorNormal : nxui::Color::white();
        nxui::Color trail = theme ? theme->textSecondary : nxui::Color(0.8f, 0.8f, 0.8f, 1.f);

        nxui::Rect r = rect();
        nxui::Vec2 center = {r.x + r.width * 0.5f, r.y + r.height * 0.5f};
        float outerRadius = std::max(6.f, std::min(r.width, r.height) * 0.5f - 1.5f);
        float innerRadius = outerRadius * 0.42f;
        constexpr int kSpokes = 10;
        constexpr float kStep = 6.28318530718f / (float)kSpokes;

        for (int i = 0; i < kSpokes; ++i) {
            float angle = m_angle + kStep * (float)i;
            float weight = 1.f - ((float)i / (float)kSpokes);
            nxui::Color spoke(
                trail.r + (accent.r - trail.r) * weight,
                trail.g + (accent.g - trail.g) * weight,
                trail.b + (accent.b - trail.b) * weight,
                (0.16f + 0.72f * weight) * opacity());

            nxui::Vec2 inner = {
                center.x + std::cos(angle) * innerRadius,
                center.y + std::sin(angle) * innerRadius,
            };
            nxui::Vec2 outer = {
                center.x + std::cos(angle) * outerRadius,
                center.y + std::sin(angle) * outerRadius,
            };

            ren.drawLine(inner, outer, spoke, 2.2f - 0.9f * ((float)i / (float)kSpokes));
        }

        ren.drawCircle(center, std::max(1.8f, innerRadius * 0.16f), accent.withAlpha(0.30f * opacity()), 18);
    }

private:
    SettingWidgetContext m_ctx;
    float m_angle = 0.f;
};

// Same tumble cube as Theme Shop / Icon Shop catalog loading.
class LoadingPanelWidget final : public nxui::Box {
public:
    LoadingPanelWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : nxui::Box(nxui::Axis::COLUMN)
        , m_item(item)
        , m_ctx(ctx) {
        setWireframeEnabled(false);
    }

protected:
    void onUpdate(float dt) override {
        m_time += dt;
    }

    void onRender(nxui::Renderer& ren) override {
        if (!isVisible() || opacity() <= 0.01f)
            return;

        const nxui::Theme* theme = (m_ctx.theme && *m_ctx.theme) ? *m_ctx.theme : nullptr;
        const nxui::Color accent = theme ? theme->cursorNormal : nxui::Color::white();
        const nxui::Color text = theme ? theme->textPrimary : nxui::Color::white();
        nxui::Font* font = (m_ctx.font && *m_ctx.font) ? *m_ctx.font : nullptr;

        const nxui::Rect r = rect();
        constexpr float kCube = 112.f;
        constexpr float kCaptionGap = 28.f;
        constexpr float kCaptionScale = 0.88f;
        const std::string& caption = !m_item.infoText.empty() ? m_item.infoText : m_item.label;
        float captionH = 0.f;
        float captionW = 0.f;
        if (font && !caption.empty()) {
            const nxui::Vec2 size = font->measure(caption);
            captionW = size.x * kCaptionScale;
            captionH = size.y * kCaptionScale;
        }
        // Center the cube+caption stack in the pane (cube was frozen because
        // settings overlays never ticked widget onUpdate until now).
        const float stackH = kCube + (captionH > 0.f ? kCaptionGap + captionH : 0.f);
        const float stackTop = r.y + std::max(0.f, (r.height - stackH) * 0.5f);
        const nxui::Vec2 center = {
            r.x + r.width * 0.5f,
            stackTop + kCube * 0.5f
        };
        switchu::ui::drawLoadingCube(ren, center, kCube, m_time, accent, opacity());

        if (font && !caption.empty()) {
            ren.drawText(caption,
                         {center.x - captionW * 0.5f, stackTop + kCube + kCaptionGap},
                         font,
                         text.withAlpha(opacity()),
                         kCaptionScale);
        }
    }

private:
    SettingsScreen::SettingItem& m_item;
    SettingWidgetContext m_ctx;
    float m_time = 0.f;
};

class SettingRowBase : public nxui::Box {
public:
    SettingRowBase(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : nxui::Box(nxui::Axis::ROW)
        , m_item(item)
        , m_ctx(ctx) {
        m_left = std::make_shared<nxui::Box>(nxui::Axis::COLUMN);
        addChild(m_left);

        m_label = std::make_shared<nxui::Label>(item.label);
        m_label->setMultiline(item.wrapLabel
            || item.label.find('\n') != std::string::npos);
        m_label->setScale(0.94f);
        m_label->setHAlign(nxui::Label::HAlign::Left);
        m_label->setVAlign(nxui::Label::VAlign::Top);
        m_left->addChild(m_label);

        m_desc = std::make_shared<nxui::Label>(item.description);
        m_desc->setScale(kDescScale);
        m_desc->setMultiline(true);
        m_desc->setLineSpacing(kDescLineSpacing);
        m_desc->setHAlign(nxui::Label::HAlign::Left);
        m_desc->setVAlign(nxui::Label::VAlign::Top);
        m_left->addChild(m_desc);

        m_preview = std::make_shared<nxui::Label>("");
        m_preview->setScale(1.f);
        m_preview->setHAlign(nxui::Label::HAlign::Right);
        m_preview->setVAlign(nxui::Label::VAlign::Center);
        m_preview->setVisible(false);
        addChild(m_preview);

        m_right = std::make_shared<nxui::Box>(nxui::Axis::ROW);
        addChild(m_right);
    }

protected:
    void onUpdate(float dt) override {
        (void)dt;
    }

    void onRender(nxui::Renderer& ren) override {
        prepareLayout();
        nxui::Box::onRender(ren);
    }

    virtual float preferredRightWidth(float rowWidth) const {
        (void)rowWidth;
        return 0.f;
    }

    virtual void syncRight(const nxui::Rect& rightRect) {
        (void)rightRect;
    }

    nxui::Font* font() const {
        return (m_ctx.font && *m_ctx.font) ? *m_ctx.font : nullptr;
    }

    nxui::Font* smallFont() const {
        return (m_ctx.smallFont && *m_ctx.smallFont) ? *m_ctx.smallFont : nullptr;
    }

    const nxui::Theme* theme() const {
        return (m_ctx.theme && *m_ctx.theme) ? *m_ctx.theme : nullptr;
    }

    void prepareLayout() {
        syncCommon();

        nxui::Rect row = rect();
        const float hInset = m_item.gridCell() ? 10.f : kHorizontalInset;
        const float colGap = m_item.gridCell() ? 10.f : kColumnGap;
        const float indent = std::max(0, m_item.indentLevel) * kIndentStep;
        float innerX = row.x + hInset + indent;
        float innerW = std::max(0.f, row.width - hInset * 2.f - indent);
        m_thumbRect = {};
        if ((m_item.showPreviewThumb || m_item.showPreviewColor)
            && m_item.previewThumbSize > 0.f) {
            const float thumb = std::min(m_item.previewThumbSize,
                                         std::max(0.f, row.height - 8.f));
            if (thumb > 8.f && thumb + colGap < innerW) {
                m_thumbRect = {innerX, row.y + (row.height - thumb) * 0.5f, thumb, thumb};
                innerX += thumb + colGap;
                innerW -= thumb + colGap;
            }
        }
        // Keep the selector pill at a normal width even when a preview sits beside it.
        float rightW = m_right->isVisible()
            ? std::clamp(preferredRightWidth(row.width), 0.f, innerW)
            : 0.f;
        if (m_item.previewFont && !m_item.previewText.empty() && rightW > 0.f)
            rightW = std::min(rightW, 178.f);

        // Inline sample before the control: [label] [12:34] [dropdown]
        const bool showPreview = m_item.previewFont && !m_item.previewText.empty();
        float previewW = 0.f;
        if (showPreview) {
            if (m_item.previewFont != m_cachedPreviewFont) {
                m_cachedPreviewFont = m_item.previewFont;
                m_preview->setFont(m_item.previewFont);
            }
            if (m_cachedPreviewText != m_item.previewText) {
                m_cachedPreviewText = m_item.previewText;
                m_preview->setText(m_cachedPreviewText);
            }
            const nxui::Vec2 psz = m_item.previewFont->measure(m_item.previewText);
            previewW = std::clamp(psz.x + 8.f, 88.f, 140.f);
        }

        float usedTrailing = 0.f;
        if (previewW > 0.f) usedTrailing += previewW;
        if (rightW > 0.f) usedTrailing += rightW;
        if (previewW > 0.f && rightW > 0.f) usedTrailing += colGap;
        if (usedTrailing > 0.f) usedTrailing += colGap;

        float leftW = std::max(0.f, innerW - usedTrailing);

        nxui::Rect leftRect = {innerX, row.y, leftW, row.height};
        float cursorX = innerX + leftW;
        if (usedTrailing > 0.f)
            cursorX += colGap;

        nxui::Rect previewRect = {cursorX, row.y, previewW, row.height};
        if (previewW > 0.f)
            cursorX += previewW + colGap;
        nxui::Rect rightRect = {cursorX, row.y, rightW, row.height};

        m_left->setRect(leftRect);
        m_right->setRect(rightRect);

        const bool singleLineDesc = (m_item.indentLevel > 0 || m_item.gridCell()
                                     || m_item.compactRow);
        if (m_cachedShowDesc && smallFont()) {
            // Indented tree children & half-width cards stay one line so more options fit on screen.
            const std::string fitted = m_item.wrapDescription
                ? m_item.description
                : (singleLineDesc
                    ? fitTextToWidth(smallFont(), m_item.description, kDescScale,
                                     std::max(1.f, leftRect.width))
                    : fitTextToTwoLines(smallFont(), m_item.description, leftRect.width));
            if (fitted != m_displayedDescription) {
                m_displayedDescription = fitted;
                m_desc->setText(m_displayedDescription);
            }
            m_descMeasure = (singleLineDesc && !m_item.wrapDescription)
                ? m_desc->measureText()
                : m_desc->measureWrappedText(std::max(1.f, leftRect.width));
        }

        if (m_item.gridCell() && !m_item.wrapLabel && font()) {
            const std::string fittedLabel = fitTextToWidth(
                font(), m_item.label, 0.94f, std::max(1.f, leftRect.width));
            if (fittedLabel != m_label->text()) {
                m_label->setText(fittedLabel);
                m_labelMeasure = m_label->measureText();
            }
        } else if (m_item.wrapLabel || m_item.label.find('\n') != std::string::npos)
            m_labelMeasure = m_label->measureWrappedText(std::max(1.f, leftRect.width));

        float totalTextH = m_labelMeasure.y;
        if (m_cachedShowDesc)
            totalTextH += kLabelGap + m_descMeasure.y;
        // Section titles are vertically centered from the measured ink box.
        // Live labels such as "Folder color · Gray" grow when a descender
        // appears, which would otherwise nudge the title up and down.
        if (m_item.type == SettingsScreen::ItemType::Section && font()) {
            totalTextH = std::max(totalTextH,
                                  font()->measure("Ag").y * m_label->scale());
        }
        // Keep a little air above/below the title+subtitle stack inside the row.
        const float vPad = m_cachedShowDesc ? kTextPadY : 0.f;
        float textTop = leftRect.y + vPad
            + std::max(0.f, (leftRect.height - vPad * 2.f - totalTextH) * 0.5f);

        const float labelH = (m_item.type == SettingsScreen::ItemType::Section)
            ? totalTextH : m_labelMeasure.y;
        m_label->setRect({leftRect.x, textTop, leftRect.width, labelH});
        if (m_cachedShowDesc) {
            m_desc->setRect({leftRect.x, textTop + m_labelMeasure.y + kLabelGap,
                             leftRect.width, m_descMeasure.y});
        } else {
            m_desc->setRect({leftRect.x, textTop, leftRect.width, 0.f});
        }

        if (showPreview) {
            m_preview->setVisible(true);
            m_preview->setOpacity(contentOpacity());
            if (const nxui::Theme* rowTheme = theme())
                m_preview->setTextColor(rowTheme->textPrimary);
            m_preview->setRect(previewRect);
        } else {
            m_preview->setVisible(false);
            m_preview->setRect({innerX, row.y, 0.f, 0.f});
        }

        syncRight(rightRect);
    }

    void syncCommon() {
        nxui::Font* rowFont = font();
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();
        const bool isSection = (m_item.type == SettingsScreen::ItemType::Section);
        const bool showDesc = !m_item.description.empty() && !isSection;
        const float labelScale = isSection ? 0.82f : 0.94f;

        if (rowFont != m_cachedFont) {
            m_cachedFont = rowFont;
            if (rowFont)
                m_label->setFont(rowFont);
            m_labelMeasure = m_label->measureText();
        }
        if (rowSmallFont != m_cachedSmallFont) {
            m_cachedSmallFont = rowSmallFont;
            if (rowSmallFont)
                m_desc->setFont(rowSmallFont);
            m_descMeasure = m_desc->measureText();
        }

        if (m_cachedLabelText != m_item.label) {
            m_cachedLabelText = m_item.label;
            m_label->setText(m_cachedLabelText);
            m_labelMeasure = m_label->measureText();
        }
        if (m_cachedDescText != m_item.description) {
            m_cachedDescText = m_item.description;
            m_displayedDescription.clear();
            m_desc->setText(m_cachedDescText);
            m_descMeasure = m_desc->measureText();
        }
        if (m_cachedShowDesc != showDesc) {
            m_cachedShowDesc = showDesc;
            m_desc->setVisible(showDesc);
        }
        if (std::abs(m_cachedLabelScale - labelScale) > 0.001f) {
            m_cachedLabelScale = labelScale;
            m_label->setScale(labelScale);
            m_labelMeasure = m_label->measureText();
        }

        if (rowTheme != m_cachedTheme || isSection != m_cachedIsSection
            || m_item.enabled != m_cachedEnabled
            || m_item.descriptionAlert != m_cachedDescAlert) {
            m_cachedTheme = rowTheme;
            m_cachedIsSection = isSection;
            m_cachedEnabled = m_item.enabled;
            m_cachedDescAlert = m_item.descriptionAlert;
            if (rowTheme) {
                const bool muted = isSection || !m_item.enabled;
                m_label->setTextColor(muted ? rowTheme->textSecondary : rowTheme->textPrimary);
                // Alert red for performance / risk notes (e.g. High hero quality).
                m_desc->setTextColor(m_item.descriptionAlert
                    ? nxui::Color(0.95f, 0.34f, 0.32f, 1.f)
                    : rowTheme->textSecondary);
            }
        }

        const float contentAlpha = opacity() * (m_item.enabled ? 1.f : 0.42f);
        m_label->setOpacity(contentAlpha);
        m_desc->setOpacity(contentAlpha);
    }

    float contentOpacity() const {
        return opacity() * (m_item.enabled ? 1.f : 0.42f);
    }

    SettingsScreen::SettingItem& m_item;
    SettingWidgetContext m_ctx;

    std::shared_ptr<nxui::Box> m_left;
    std::shared_ptr<nxui::Box> m_right;
    std::shared_ptr<nxui::Label> m_label;
    std::shared_ptr<nxui::Label> m_desc;
    std::shared_ptr<nxui::Label> m_preview;
    nxui::Rect m_thumbRect{};

private:
    static constexpr float kHorizontalInset = 14.f;
    static constexpr float kColumnGap = 12.f;
    static constexpr float kLabelGap = 6.f;
    static constexpr float kTextPadY = 6.f;
    static constexpr float kIndentStep = 28.f;

    nxui::Font* m_cachedFont = nullptr;
    nxui::Font* m_cachedSmallFont = nullptr;
    nxui::Font* m_cachedPreviewFont = nullptr;
    const nxui::Theme* m_cachedTheme = nullptr;
    std::string m_cachedLabelText;
    std::string m_cachedDescText;
    std::string m_cachedPreviewText;
    std::string m_displayedDescription;
    float m_cachedLabelScale = -1.f;
    bool m_cachedShowDesc = false;
    bool m_cachedIsSection = false;
    bool m_cachedEnabled = true;
    bool m_cachedDescAlert = false;
    nxui::Vec2 m_labelMeasure = {0.f, 0.f};
    nxui::Vec2 m_descMeasure = {0.f, 0.f};
};

class SectionRowWidget final : public SettingRowBase {
public:
    using SettingRowBase::SettingRowBase;
protected:
    void syncRight(const nxui::Rect&) override {
        m_right->setVisible(false);
    }

    void onRender(nxui::Renderer& ren) override {
        // Empty label = hairline divider (Artwork "standard art" break).
        if (m_item.label.empty()) {
            prepareLayout();
            m_label->setVisible(false);
            m_desc->setVisible(false);
            const nxui::Rect row = rect();
            constexpr float kInset = 14.f;
            const float y = row.y + row.height * 0.5f - 0.75f;
            const float a = contentOpacity();
            const nxui::Theme* rowTheme = theme();
            const nxui::Color line = rowTheme
                ? rowTheme->textSecondary.withAlpha(0.38f * a)
                : nxui::Color(1.f, 1.f, 1.f, 0.28f * a);
            ren.drawRect({row.x + kInset, y,
                          std::max(0.f, row.width - kInset * 2.f), 1.5f}, line);
            return;
        }
        SettingRowBase::onRender(ren);
    }
};

class InfoRowWidget final : public SettingRowBase {
public:
    InfoRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        m_value = std::make_shared<nxui::Label>(item.infoText);
        m_value->setScale(0.84f);
        m_value->setHAlign(nxui::Label::HAlign::Right);
        m_value->setVAlign(nxui::Label::VAlign::Center);
        m_right->addChild(m_value);
    }
protected:
    float preferredRightWidth(float rowWidth) const override {
        if (m_item.infoText.empty()) return 0.f;
        return std::max(120.f, rowWidth * 0.42f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();

        if (rowSmallFont != m_cachedValueFont) {
            m_cachedValueFont = rowSmallFont;
            if (rowSmallFont)
                m_value->setFont(rowSmallFont);
        }
        if (rowTheme != m_cachedValueTheme && rowTheme) {
            m_cachedValueTheme = rowTheme;
            m_value->setTextColor(rowTheme->textSecondary);
        }
        std::string fitted = fitTextToWidth(rowSmallFont, m_item.infoText, 0.84f, rightRect.width);
        if (m_cachedValueText != fitted) {
            m_cachedValueText = fitted;
            m_value->setText(m_cachedValueText);
        }
        m_value->setOpacity(opacity());
        m_value->setRect(rightRect);
    }
private:
    std::shared_ptr<nxui::Label> m_value;
    nxui::Font* m_cachedValueFont = nullptr;
    const nxui::Theme* m_cachedValueTheme = nullptr;
    std::string m_cachedValueText;
};

// Compact status grid — section headers + 2/3-column value rows.
class InfoDeckWidget final : public nxui::Box {
public:
    InfoDeckWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : nxui::Box(nxui::Axis::COLUMN)
        , m_item(item)
        , m_ctx(ctx) {
        setWireframeEnabled(false);
    }

protected:
    void onRender(nxui::Renderer& ren) override {
        if (!isVisible() || opacity() <= 0.01f)
            return;

        nxui::Font* labelFont = (m_ctx.smallFont && *m_ctx.smallFont) ? *m_ctx.smallFont : nullptr;
        nxui::Font* valueFont = (m_ctx.font && *m_ctx.font) ? *m_ctx.font : labelFont;
        const nxui::Theme* theme = (m_ctx.theme && *m_ctx.theme) ? *m_ctx.theme : nullptr;
        if (!labelFont || !theme || m_item.deckEntries.empty())
            return;

        const nxui::Rect r = rect();
        const nxui::Color labelCol = theme->textSecondary.withAlpha(theme->textSecondary.a * opacity());
        const nxui::Color valueCol = theme->textPrimary.withAlpha(0.96f * opacity());
        const nxui::Color hair = theme->panelBorder.withAlpha(
            (theme->mode == nxui::ThemeMode::Dark ? 0.16f : 0.12f) * opacity());
        const nxui::Color barTrack = theme->panelBorder.withAlpha(0.18f * opacity());
        const nxui::Color barFill = theme->cursorNormal.withAlpha(0.72f * opacity());

        if (m_item.deckSideBySide) {
            renderSideBySide(ren, labelFont, valueFont, r, labelCol, valueCol, hair, barTrack, barFill);
            return;
        }

        const int cols = std::clamp(m_item.deckColumns, 1, 4);
        constexpr float kGapX = 16.f;
        constexpr float kGapY = 8.f;
        constexpr float kCellH = 44.f;
        constexpr float kHeaderH = 30.f;
        const float cellW = std::max(36.f, (r.width - kGapX * (float)(cols - 1)) / (float)cols);

        float y = r.y;
        int col = 0;
        auto flushRowGap = [&]() {
            if (col > 0) {
                y += kCellH + kGapY;
                col = 0;
            }
        };

        for (size_t i = 0; i < m_item.deckEntries.size(); ++i) {
            const auto& entry = m_item.deckEntries[i];
            if (entry.header) {
                flushRowGap();
                constexpr float kHeaderScale = 0.78f;
                const std::string title = fitTextToWidth(labelFont, entry.label, kHeaderScale, r.width);
                ren.drawText(title, {r.x, y + 2.f}, labelFont, valueCol, kHeaderScale);
                y += kHeaderH;
                if (entry.progress >= 0.f) {
                    const float p = std::clamp(entry.progress, 0.f, 1.f);
                    const nxui::Rect track = {r.x, y, r.width, 5.f};
                    ren.drawRoundedRect(track, barTrack, 2.5f);
                    ren.drawRoundedRect({track.x, track.y, track.width * p, track.height},
                                       barFill, 2.5f);
                    y += 10.f;
                }
                y += kGapY;
                continue;
            }

            const nxui::Rect cell = {
                r.x + (float)col * (cellW + kGapX),
                y,
                cellW,
                kCellH
            };
            if (col > 0) {
                ren.drawRect({cell.x - kGapX * 0.5f - 0.5f, cell.y + 6.f, 1.f, cell.height - 12.f},
                             hair);
            }

            constexpr float kLabelScale = 0.68f;
            constexpr float kValueScale = 0.78f;
            const std::string label = fitTextToWidth(labelFont, entry.label, kLabelScale, cell.width);
            const std::string value = fitTextToWidth(valueFont, entry.value, kValueScale, cell.width);
            const float labelH = labelFont->measure(label).y * kLabelScale;
            const float valueH = valueFont->measure(value).y * kValueScale;
            const float stackH = labelH + 2.f + valueH;
            const float ty = cell.y + std::max(0.f, (cell.height - stackH) * 0.5f);
            ren.drawText(label, {cell.x, ty}, labelFont, labelCol, kLabelScale);
            ren.drawText(value, {cell.x, ty + labelH + 2.f}, valueFont, valueCol, kValueScale);

            ++col;
            if (col >= cols)
                flushRowGap();
        }
    }

private:
    void renderSideBySide(nxui::Renderer& ren,
                          nxui::Font* labelFont,
                          nxui::Font* valueFont,
                          const nxui::Rect& r,
                          const nxui::Color& labelCol,
                          const nxui::Color& valueCol,
                          const nxui::Color& hair,
                          const nxui::Color& barTrack,
                          const nxui::Color& barFill) {
        struct Section {
            size_t header = 0;
            size_t firstValue = 0;
            size_t valueCount = 0;
        };
        std::vector<Section> sections;
        sections.reserve(4);
        for (size_t i = 0; i < m_item.deckEntries.size(); ++i) {
            if (m_item.deckEntries[i].header) {
                sections.push_back({i, i + 1, 0});
                continue;
            }
            if (!sections.empty())
                ++sections.back().valueCount;
        }
        if (sections.empty())
            return;

        constexpr float kColGap = 22.f;
        constexpr float kHeaderH = 30.f;
        constexpr float kRowH = 30.f;
        constexpr float kGapY = 8.f;
        const int n = (int)sections.size();
        const float colW = std::max(80.f, (r.width - kColGap * (float)(n - 1)) / (float)n);

        for (int s = 0; s < n; ++s) {
            const Section& sec = sections[(size_t)s];
            const auto& header = m_item.deckEntries[sec.header];
            const float x = r.x + (float)s * (colW + kColGap);
            float y = r.y;

            if (s > 0) {
                ren.drawRect({x - kColGap * 0.5f - 0.5f, r.y + 4.f, 1.f, r.height - 8.f}, hair);
            }

            constexpr float kHeaderScale = 0.78f;
            const std::string title = fitTextToWidth(labelFont, header.label, kHeaderScale, colW);
            ren.drawText(title, {x, y + 2.f}, labelFont, valueCol, kHeaderScale);
            y += kHeaderH;

            if (header.progress >= 0.f) {
                const float p = std::clamp(header.progress, 0.f, 1.f);
                const nxui::Rect track = {x, y, colW, 5.f};
                ren.drawRoundedRect(track, barTrack, 2.5f);
                ren.drawRoundedRect({track.x, track.y, track.width * p, track.height},
                                   barFill, 2.5f);
                y += 10.f;
            }
            y += kGapY;

            constexpr float kLabelScale = 0.66f;
            constexpr float kValueScale = 0.76f;
            for (size_t v = 0; v < sec.valueCount; ++v) {
                const auto& entry = m_item.deckEntries[sec.firstValue + v];
                const std::string label = fitTextToWidth(labelFont, entry.label, kLabelScale, colW * 0.48f);
                const std::string value = fitTextToWidth(valueFont, entry.value, kValueScale, colW * 0.52f);
                const float valueW = valueFont->measure(value).x * kValueScale;
                const float rowMid = y + kRowH * 0.5f;
                const float labelH = labelFont->measure(label).y * kLabelScale;
                const float valueH = valueFont->measure(value).y * kValueScale;
                ren.drawText(label,
                             {x, rowMid - labelH * 0.5f},
                             labelFont, labelCol, kLabelScale);
                ren.drawText(value,
                             {x + colW - valueW, rowMid - valueH * 0.5f},
                             valueFont, valueCol, kValueScale);
                y += kRowH;
            }
        }
    }

    SettingsScreen::SettingItem& m_item;
    SettingWidgetContext m_ctx;
};

class ChoiceRowWidget final : public nxui::Box {
public:
    ChoiceRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : nxui::Box(nxui::Axis::ROW)
        , m_item(item)
        , m_ctx(ctx) {
        m_label = std::make_shared<nxui::Label>(item.label);
        m_label->setScale(0.94f);
        m_label->setHAlign(nxui::Label::HAlign::Left);
        m_label->setVAlign(nxui::Label::VAlign::Top);
        addChild(m_label);

        m_desc = std::make_shared<nxui::Label>(item.description);
        m_desc->setScale(kDescScale);
        m_desc->setMultiline(true);
        m_desc->setLineSpacing(kDescLineSpacing);
        m_desc->setHAlign(nxui::Label::HAlign::Left);
        m_desc->setVAlign(nxui::Label::VAlign::Top);
        addChild(m_desc);
    }

protected:
    void onUpdate(float) override { layoutChildren(); }

    void onRender(nxui::Renderer& ren) override {
        layoutChildren();
        drawChrome(ren);
        nxui::Box::onRender(ren);
    }

private:
    static constexpr float kPadX = 20.f;
    static constexpr float kRadio = 22.f;
    static constexpr float kRadioGap = 14.f;
    static constexpr float kPreviewW = 72.f;
    static constexpr float kPreviewH = 54.f;
    static constexpr float kPreviewGap = 14.f;

    nxui::Font* font() const {
        return (m_ctx.font && *m_ctx.font) ? *m_ctx.font : nullptr;
    }
    nxui::Font* smallFont() const {
        return (m_ctx.smallFont && *m_ctx.smallFont) ? *m_ctx.smallFont : nullptr;
    }
    const nxui::Theme* theme() const {
        return (m_ctx.theme && *m_ctx.theme) ? *m_ctx.theme : nullptr;
    }
    float alpha() const { return opacity(); }

    bool colorSwatch() const { return m_item.showPreviewColor; }

    void layoutChildren() {
        const nxui::Rect row = rect();
        const float indent = std::max(0, m_item.indentLevel) * 28.f;
        const float padX = colorSwatch() ? 6.f : kPadX;
        float x = row.x + padX + indent;
        const float midY = row.y + row.height * 0.5f;

        if (colorSwatch()) {
            // Disc-only chips: names stay on the item for accessibility.
            m_label->setVisible(false);
            m_desc->setVisible(false);
            m_label->setRect({row.x, row.y, 0.f, 0.f});
            m_desc->setRect({row.x, row.y, 0.f, 0.f});
            return;
        }
        m_label->setVisible(true);

        x += kRadio + kRadioGap;
        const bool showPreview = m_item.previewSpanCols > 0 && m_item.previewSpanRows > 0;
        if (showPreview)
            x += kPreviewW + kPreviewGap;

        const float textW = std::max(1.f, row.right() - kPadX - x);
        if (font())
            m_label->setFont(font());
        if (smallFont())
            m_desc->setFont(smallFont());
        m_label->setScale(0.94f);
        m_label->setHAlign(nxui::Label::HAlign::Left);
        m_label->setText(m_item.label);
        m_label->setOpacity(alpha());
        m_desc->setOpacity(alpha() * 0.92f);
        if (const nxui::Theme* t = theme()) {
            m_label->setTextColor(t->textPrimary);
            m_desc->setTextColor(t->textSecondary);
        }

        const bool showDesc = !m_item.description.empty();
        if (showDesc && smallFont()) {
            const std::string fitted =
                fitTextToTwoLines(smallFont(), m_item.description, textW);
            if (fitted != m_descText) {
                m_descText = fitted;
                m_desc->setText(m_descText);
            }
        }
        m_desc->setVisible(showDesc);

        const nxui::Vec2 labelSz = m_label->measureText();
        const nxui::Vec2 descSz = showDesc
            ? m_desc->measureWrappedText(textW)
            : nxui::Vec2{0.f, 0.f};
        float stackH = labelSz.y + (showDesc ? 4.f + descSz.y : 0.f);
        float textTop = midY - stackH * 0.5f;
        m_label->setRect({x, textTop, textW, labelSz.y});
        if (showDesc)
            m_desc->setRect({x, textTop + labelSz.y + 4.f, textW, descSz.y});
        else
            m_desc->setRect({x, textTop, textW, 0.f});
    }

    void drawChrome(nxui::Renderer& ren) {
        const nxui::Rect row = rect();
        const float indent = std::max(0, m_item.indentLevel) * 28.f;
        const float a = alpha();
        const nxui::Theme* t = theme();
        const nxui::Color accent = t ? t->cursorNormal : nxui::Color(0.35f, 0.55f, 0.95f, 1.f);
        const nxui::Color muted = t
            ? t->textSecondary.withAlpha(0.55f * a)
            : nxui::Color(0.55f, 0.55f, 0.6f, 0.55f * a);
        const float midY = row.y + row.height * 0.5f;
        float x = row.x + kPadX + indent;

        if (colorSwatch()) {
            const float radioT = std::clamp(m_item.anim01, 0.f, 1.f);
            const float radius = std::min(12.5f, std::min(row.width, row.height) * 0.30f);
            const nxui::Vec2 center{row.x + row.width * 0.5f, row.y + row.height * 0.5f};
            const nxui::Color gap = t
                ? t->panelBase.withAlpha(0.96f * a)
                : nxui::Color(0.08f, 0.10f, 0.14f, 0.96f * a);
            ren.drawCircle(center, radius + 1.4f, nxui::Color(0.f, 0.f, 0.f, 0.34f * a), 32);
            ren.drawCircle(center, radius, m_item.previewColor.withAlpha(a), 32);
            if (radioT > 0.01f) {
                const float ringR = radius + 4.2f;
                ren.drawCircle(center, ringR, accent.withAlpha(a * radioT), 32);
                ren.drawCircle(center, ringR - 2.0f, gap, 32);
                ren.drawCircle(center, radius, m_item.previewColor.withAlpha(a), 32);
            }
            return;
        }

        // Radio (rounded-rect ring — Renderer has no circle stroke helper).
        const float radioT = std::clamp(m_item.anim01, 0.f, 1.f);
        const nxui::Rect radioRect = {
            x, midY - kRadio * 0.5f, kRadio, kRadio
        };
        const nxui::Color ring = nxui::Color::lerp(
            muted, accent.withAlpha(a), radioT);
        ren.drawRoundedRectOutline(radioRect, ring, kRadio * 0.5f, 2.f);
        if (radioT > 0.01f) {
            const float inner = kRadio * 0.42f * radioT;
            ren.drawCircle(
                {x + kRadio * 0.5f, midY},
                inner,
                accent.withAlpha(a * radioT));
        }
        x += kRadio + kRadioGap;

        if (m_item.previewSpanCols <= 0 || m_item.previewSpanRows <= 0)
            return;

        const nxui::Rect frame = {
            x,
            midY - kPreviewH * 0.5f,
            kPreviewW,
            kPreviewH
        };
        const nxui::Color frameFill = t
            ? t->panelBase.withAlpha((t->mode == nxui::ThemeMode::Dark ? 0.35f : 0.55f) * a)
            : nxui::Color(0.92f, 0.92f, 0.94f, 0.55f * a);
        const nxui::Color frameBorder = t
            ? t->panelBorder.withAlpha(0.45f * a)
            : nxui::Color(0.7f, 0.7f, 0.75f, 0.45f * a);
        ren.drawRoundedRect(frame, frameFill, 6.f);
        ren.drawRoundedRectOutline(frame, frameBorder, 6.f, 1.2f);

        const int gridC = std::clamp(m_item.previewGridCols, 1, 8);
        const int gridR = std::clamp(m_item.previewGridRows, 1, 8);
        const int spanC = std::clamp(m_item.previewSpanCols, 1, gridC);
        const int spanR = std::clamp(m_item.previewSpanRows, 1, gridR);
        constexpr float kInset = 5.f;
        // Match HOME cell+pad ratios (150 / 20 / 16) so span blocks stay to scale.
        constexpr float kPadX = 20.f / 150.f;
        constexpr float kPadY = 16.f / 150.f;
        const float innerW = frame.width - kInset * 2.f;
        const float innerH = frame.height - kInset * 2.f;
        const float unitW = static_cast<float>(gridC)
            + kPadX * static_cast<float>(gridC - 1);
        const float unitH = static_cast<float>(gridR)
            + kPadY * static_cast<float>(gridR - 1);
        const float cell = std::min(innerW / std::max(0.01f, unitW),
                                    innerH / std::max(0.01f, unitH));
        const float padX = kPadX * cell;
        const float padY = kPadY * cell;
        const float gridW = cell * static_cast<float>(gridC)
            + padX * static_cast<float>(gridC - 1);
        const float gridH = cell * static_cast<float>(gridR)
            + padY * static_cast<float>(gridR - 1);
        const float originX = frame.x + kInset + (innerW - gridW) * 0.5f;
        const float originY = frame.y + kInset + (innerH - gridH) * 0.5f;
        const nxui::Color empty = t
            ? t->textSecondary.withAlpha(0.18f * a)
            : nxui::Color(0.6f, 0.6f, 0.65f, 0.18f * a);
        const nxui::Color filled = nxui::Color::lerp(
            muted.withAlpha(0.35f * a),
            accent.withAlpha(0.85f * a),
            radioT);

        for (int gy = 0; gy < gridR; ++gy) {
            for (int gx = 0; gx < gridC; ++gx) {
                const bool inSpan = gx < spanC && gy < spanR;
                if (inSpan)
                    continue; // solid span block drawn below
                const nxui::Rect cellRect = {
                    originX + gx * (cell + padX),
                    originY + gy * (cell + padY),
                    cell,
                    cell
                };
                ren.drawRoundedRect(cellRect, empty, 2.f);
            }
        }
        // One HOME-accurate span silhouette (includes internal pads).
        const nxui::Rect spanRect = {
            originX,
            originY,
            cell * static_cast<float>(spanC) + padX * static_cast<float>(spanC - 1),
            cell * static_cast<float>(spanR) + padY * static_cast<float>(spanR - 1)
        };
        ren.drawRoundedRect(spanRect, filled, 3.f);
    }

    SettingsScreen::SettingItem& m_item;
    SettingWidgetContext m_ctx;
    std::shared_ptr<nxui::Label> m_label;
    std::shared_ptr<nxui::Label> m_desc;
    std::string m_descText;
};

class ToggleRowWidget final : public SettingRowBase {
public:
    ToggleRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        m_track = std::make_shared<nxui::GlassBox>(nxui::Axis::ROW);
        m_track->setSize(64.f, 32.f);
        m_track->setPadding(4.f);
        m_track->setAlignItems(nxui::AlignItems::CENTER);
        m_track->setJustifyContent(nxui::JustifyContent::FLEX_START);
        m_track->setCornerRadius(16.f);
        m_track->setBorderWidth(0.f);

        m_knob = std::make_shared<nxui::GlassBox>();
        m_knob->setSize(24.f, 24.f);
        m_knob->setCornerRadius(12.f);
        m_knob->setBorderWidth(0.f);

        m_track->addChild(m_knob);
        m_right->addChild(m_track);
    }
protected:
    float preferredRightWidth(float rowWidth) const override {
        if (m_item.halfWidth)
            return 52.f;
        return std::max(120.f, rowWidth * 0.42f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        const nxui::Theme* rowTheme = theme();
        const float trackW = m_item.halfWidth ? 50.f : 64.f;
        const float trackH = m_item.halfWidth ? 26.f : 32.f;
        const float knobSz = m_item.halfWidth ? 20.f : 24.f;
        const float pad    = m_item.halfWidth ? 3.f  : 4.f;
        m_track->setCornerRadius(trackH * 0.5f);
        m_knob->setCornerRadius(knobSz * 0.5f);

        float t = std::clamp(m_item.anim01, 0.f, 1.f);
        if (rowTheme) {
            nxui::Color offC = nxui::Color(0.45f, 0.45f, 0.5f, 1.f);
            nxui::Color onC = rowTheme->cursorNormal;
            nxui::Color bg = nxui::Color(
                offC.r + (onC.r - offC.r) * t,
                offC.g + (onC.g - offC.g) * t,
                offC.b + (onC.b - offC.b) * t,
                1.f
            );
            const float a = contentOpacity();
            m_track->setBaseColor(bg.withAlpha(a));
            m_knob->setBaseColor(nxui::Color(1.f, 1.f, 1.f, a));
        }
        float travel = trackW - pad * 2.f - knobSz;
        nxui::Rect trackRect = {
            rightRect.right() - trackW,
            rightRect.y + (rightRect.height - trackH) * 0.5f,
            trackW,
            trackH
        };
        m_track->setRect(trackRect);
        m_knob->setRect({
            trackRect.x + pad + travel * t,
            trackRect.y + pad,
            knobSz,
            knobSz
        });
    }
private:
    std::shared_ptr<nxui::GlassBox> m_track;
    std::shared_ptr<nxui::GlassBox> m_knob;
};

class SliderRowWidget final : public SettingRowBase {
public:
    SliderRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        m_track = std::make_shared<nxui::GlassBox>(nxui::Axis::ROW);
        m_track->setAlignItems(nxui::AlignItems::CENTER);
        m_track->setJustifyContent(nxui::JustifyContent::FLEX_START);
        m_track->setGap(0.f);
        m_track->setPadding(0.f);
        m_track->setCornerRadius(6.f);
        m_track->setBorderWidth(0.f);

        m_fill = std::make_shared<nxui::GlassBox>();
        m_fill->setCornerRadius(4.f);
        m_fill->setBorderWidth(0.f);
        m_track->addChild(m_fill);

        m_knob = std::make_shared<nxui::GlassBox>();
        m_knob->setSize(kKnobW, kKnobW);
        m_knob->setCornerRadius(kKnobW * 0.5f);
        m_knob->setBorderWidth(0.f);
        m_track->addChild(m_knob);

        m_pct = std::make_shared<nxui::Label>("0%");
        m_pct->setScale(0.84f);
        m_pct->setHAlign(nxui::Label::HAlign::Right);
        m_pct->setVAlign(nxui::Label::VAlign::Center);
        m_pct->setMarginLeft(10.f);

        m_right->addChild(m_track);
        m_right->addChild(m_pct);
    }

protected:
    float preferredRightWidth(float rowWidth) const override {
        return std::max(170.f, rowWidth * 0.42f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();

        float t = std::clamp(m_item.anim01, 0.f, 1.f);

        int pct = (int)std::round(t * 100.f);
        std::string pctText = m_item.infoText.empty() ? (std::to_string(pct) + "%") : m_item.infoText;
        if (pctText != m_cachedPctText) {
            m_cachedPctText = pctText;
            m_pct->setText(m_cachedPctText);
        }
        if (rowSmallFont != m_cachedPctFont) {
            m_cachedPctFont = rowSmallFont;
            if (rowSmallFont)
                m_pct->setFont(rowSmallFont);
        }

        // Size the value column to the label ("100%" or "190 wpm") so long
        // suffixes never paint over the track.
        constexpr float kValueScale = 0.84f;
        constexpr float kGap = 10.f;
        float pctW = 44.f;
        if (rowSmallFont && !m_cachedPctText.empty())
            pctW = std::max(44.f, rowSmallFont->measure(m_cachedPctText).x * kValueScale + 2.f);
        pctW = std::min(pctW, std::max(44.f, rightRect.width * 0.45f));
        float trackW = std::clamp(rightRect.width - pctW - kGap, 80.f, 260.f);

        float fillW = (trackW - kKnobW) * t;

        nxui::Rect pctRect = {
            rightRect.right() - pctW,
            rightRect.y,
            pctW,
            rightRect.height
        };
        nxui::Rect trackRect = {
            pctRect.x - kGap - trackW,
            rightRect.y + (rightRect.height - 14.f) * 0.5f,
            trackW,
            14.f
        };

        if (rowTheme) {
            m_track->setBaseColor(nxui::Color(0.3f, 0.3f, 0.35f, 0.5f * opacity()));
            m_fill->setBaseColor(rowTheme->cursorNormal.withAlpha(0.9f * opacity()));
            m_knob->setBaseColor(nxui::Color(1.f, 1.f, 1.f, opacity()));
            m_pct->setTextColor(rowTheme->textPrimary);
        }

        m_track->setRect(trackRect);
        m_fill->setRect({trackRect.x, trackRect.y + (trackRect.height - kFillH) * 0.5f, fillW, kFillH});
        m_knob->setRect({trackRect.x + fillW, trackRect.y + (trackRect.height - kKnobW) * 0.5f, kKnobW, kKnobW});
        m_pct->setOpacity(opacity());
        m_pct->setRect(pctRect);
    }

private:
    static constexpr float kKnobW = 18.f;
    static constexpr float kFillH = 10.f;

    std::shared_ptr<nxui::GlassBox> m_track;
    std::shared_ptr<nxui::GlassBox> m_fill;
    std::shared_ptr<nxui::GlassBox> m_knob;
    std::shared_ptr<nxui::Label> m_pct;
    nxui::Font* m_cachedPctFont = nullptr;
    std::string m_cachedPctText;
};

class ProgressRowWidget final : public SettingRowBase {
public:
    ProgressRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        m_spinner = std::make_shared<LoadingSpinnerWidget>(ctx);
        m_spinner->setSize(26.f, 26.f);

        m_track = std::make_shared<nxui::GlassBox>(nxui::Axis::ROW);
        m_track->setAlignItems(nxui::AlignItems::CENTER);
        m_track->setJustifyContent(nxui::JustifyContent::FLEX_START);
        m_track->setGap(0.f);
        m_track->setPadding(0.f);
        m_track->setCornerRadius(6.f);
        m_track->setBorderWidth(0.f);

        m_fill = std::make_shared<nxui::GlassBox>();
        m_fill->setCornerRadius(4.f);
        m_fill->setBorderWidth(0.f);
        m_track->addChild(m_fill);

        m_pct = std::make_shared<nxui::Label>("0%");
        m_pct->setScale(0.78f);
        m_pct->setHAlign(nxui::Label::HAlign::Right);
        m_pct->setVAlign(nxui::Label::VAlign::Center);
        m_pct->setMarginLeft(10.f);

        m_right->addChild(m_spinner);
        m_right->addChild(m_track);
        m_right->addChild(m_pct);
    }
protected:
    float preferredRightWidth(float rowWidth) const override {
        return std::max(170.f, rowWidth * 0.42f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();

        bool indeterminate = m_item.floatVal < 0.f;
        m_spinner->setVisible(indeterminate);
        m_track->setVisible(!indeterminate);
        m_pct->setVisible(!indeterminate);

        if (indeterminate) {
            m_spinner->setRect({
                rightRect.right() - 26.f,
                rightRect.y + (rightRect.height - 26.f) * 0.5f,
                26.f,
                26.f
            });
            return;
        }

        float t = std::clamp(m_item.floatVal, 0.f, 1.f);
        float pctW = 44.f;
        float trackW = std::clamp(rightRect.width - pctW - 10.f, 110.f, 260.f);
        float fillW = trackW * t;

        nxui::Rect pctRect = {
            rightRect.right() - pctW,
            rightRect.y,
            pctW,
            rightRect.height
        };
        nxui::Rect trackRect = {
            pctRect.x - 10.f - trackW,
            rightRect.y + (rightRect.height - 12.f) * 0.5f,
            trackW,
            12.f
        };

        if (rowTheme) {
            m_track->setBaseColor(nxui::Color(0.3f, 0.3f, 0.35f, 0.5f * opacity()));
            m_fill->setBaseColor(rowTheme->cursorNormal.withAlpha(0.9f * opacity()));
            m_pct->setTextColor(rowTheme->textPrimary);
        }

        int pct = (int)std::round(t * 100.f);
        std::string pctText = std::to_string(pct) + "%";
        if (pctText != m_cachedPctText) {
            m_cachedPctText = pctText;
            m_pct->setText(m_cachedPctText);
        }
        if (rowSmallFont != m_cachedPctFont) {
            m_cachedPctFont = rowSmallFont;
            if (rowSmallFont)
                m_pct->setFont(rowSmallFont);
        }

        m_track->setRect(trackRect);
        m_fill->setRect({trackRect.x, trackRect.y, fillW, trackRect.height});
        m_pct->setOpacity(opacity());
        m_pct->setRect(pctRect);
    }

private:
    std::shared_ptr<LoadingSpinnerWidget> m_spinner;
    std::shared_ptr<nxui::GlassBox> m_track;
    std::shared_ptr<nxui::GlassBox> m_fill;
    std::shared_ptr<nxui::Label> m_pct;
    nxui::Font* m_cachedPctFont = nullptr;
    std::string m_cachedPctText;
};

class SelectorRowWidget final : public SettingRowBase {
public:
    SelectorRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        m_pill = std::make_shared<nxui::GlassBox>(nxui::Axis::ROW);
        m_pill->setPadding(8.f, 12.f, 8.f, 12.f);
        m_pill->setAlignItems(nxui::AlignItems::CENTER);
        m_pill->setJustifyContent(nxui::JustifyContent::SPACE_BETWEEN);
        m_pill->setCornerRadius(16.f);

        m_value = std::make_shared<nxui::Label>("");
        m_value->setScale(0.78f);
        m_value->setGrow(1.f);
        m_value->setHAlign(nxui::Label::HAlign::Left);
        m_value->setVAlign(nxui::Label::VAlign::Center);

        m_pill->addChild(m_value);
        m_right->addChild(m_pill);
    }
protected:
    float preferredRightWidth(float rowWidth) const override {
        return std::max(170.f, rowWidth * 0.38f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();

        int idx = std::clamp(m_item.intVal, 0, std::max(0, (int)m_item.options.size() - 1));
        float w = std::max(170.f, rightRect.width);
        // Fixed height — tall description rows must not inflate the pill.
        constexpr float kPillH = 46.f;
        float h = kPillH;
        nxui::Rect pillRect = {
            rightRect.right() - w,
            rightRect.y + (rightRect.height - h) * 0.5f,
            w,
            h
        };

        std::string text = m_item.options.empty() ? std::string() : m_item.options[idx];
        text = fitTextToWidth(rowSmallFont, text, 0.78f, std::max(0.f, pillRect.width - 24.f));
        if (text != m_cachedValueText) {
            m_cachedValueText = text;
            m_value->setText(m_cachedValueText);
        }
        if (rowSmallFont != m_cachedFont) {
            m_cachedFont = rowSmallFont;
            if (rowSmallFont)
                m_value->setFont(rowSmallFont);
        }
        if (rowTheme) {
            m_pill->setBaseColor(rowTheme->panelBase.withAlpha(0.42f * opacity()));
            m_pill->setBorderColor(rowTheme->panelBorder.withAlpha(0.5f * opacity()));
            m_value->setTextColor(rowTheme->textPrimary);
        }
        m_pill->setRect(pillRect);
        m_value->setOpacity(opacity());
        m_value->setRect({pillRect.x + 12.f, pillRect.y, std::max(0.f, pillRect.width - 24.f), pillRect.height});
    }
private:
    std::shared_ptr<nxui::GlassBox> m_pill;
    std::shared_ptr<nxui::Label> m_value;
    nxui::Font* m_cachedFont = nullptr;
    std::string m_cachedValueText;
};

class ActionRowWidget final : public SettingRowBase {
public:
    ActionRowWidget(SettingsScreen::SettingItem& item, const SettingWidgetContext& ctx)
        : SettingRowBase(item, ctx) {
        // Match Theme Shop Refresh / Newest / Search chips (46h, r16).
        constexpr float kChipRadius = 16.f;
        auto makeChip = [&](std::shared_ptr<ActionButton>& btn,
                            std::shared_ptr<nxui::Label>& label, const std::string& text) {
            btn = std::make_shared<ActionButton>();
            btn->setCornerRadius(kChipRadius);
            label = std::make_shared<nxui::Label>(text);
            label->setScale(0.78f);
            label->setHAlign(nxui::Label::HAlign::Center);
            label->setVAlign(nxui::Label::VAlign::Center);
            label->setGrow(1.f);
            btn->addChild(label);
            m_right->addChild(btn);
        };
        // Visual order: [Select][Edit][×]
        makeChip(m_btn, m_btnLabel, item.effectiveButtonLabel());
        makeChip(m_tertiaryBtn, m_tertiaryLabel, item.tertiaryButtonLabel);
        makeChip(m_secondaryBtn, m_secondaryLabel, item.secondaryButtonLabel);
    }
protected:
    // Box::render draws onRender then children (ActionButton chrome). Icons must
    // paint after that chrome or they sit under a translucent fill and look dim.
    void render(nxui::Renderer& ren) override {
        nxui::Box::render(ren);
        drawChipIcons(ren);
    }

    void onRender(nxui::Renderer& ren) override {
        SettingRowBase::onRender(ren);
        drawThumb(ren);
    }

    nxui::Font* iconFont() const {
        return (m_ctx.iconFont && *m_ctx.iconFont && (*m_ctx.iconFont)->valid())
            ? *m_ctx.iconFont : nullptr;
    }

    // Hide chip text whenever a glyph is requested — even if the icon font is
    // briefly unavailable (otherwise Select/Edit/Clear paints over the icon).
    bool iconMode(std::uint32_t cp) const { return cp != 0; }

    void drawChipIcons(nxui::Renderer& ren) {
        nxui::Font* icons = iconFont();
        if (!icons) return;
        const float alpha = contentOpacity();
        auto drawIcon = [&](std::uint32_t cp, const nxui::Rect& hit, bool chipEnabled) {
            if (cp == 0 || hit.width < 4.f) return;
            // Near-white when active; dim when reserved-but-disabled for rhythm.
            const float a = alpha * (chipEnabled ? 1.f : 0.34f);
            const nxui::Color color{1.f, 1.f, 1.f, a};
            switchu::material::drawCentered(
                ren, icons, cp, {hit.x + hit.width * 0.5f, hit.y + hit.height * 0.5f},
                color, 28.f);
        };
        drawIcon(m_item.primaryIconCp, m_item.primaryHit, true);
        drawIcon(m_item.tertiaryIconCp, m_item.tertiaryHit, m_item.tertiaryEnabled);
        drawIcon(m_item.secondaryIconCp, m_item.secondaryHit, m_item.secondaryEnabled);
    }

    void drawThumb(nxui::Renderer& ren) {
        if (m_thumbRect.width < 1.f) return;
        const float alpha = contentOpacity();
        if (m_item.showPreviewColor
            && (!m_item.previewThumb || !m_item.previewThumb->valid())) {
            const float r = m_thumbRect.width * 0.5f;
            const nxui::Vec2 c = m_thumbRect.center();
            ren.drawCircle(c, r, nxui::Color(0.f, 0.f, 0.f, 0.32f * alpha), 28);
            ren.drawCircle(c, std::max(2.f, r - 2.f),
                           m_item.previewColor.withAlpha(alpha), 28);
            if (const nxui::Theme* th = theme()) {
                ren.drawRoundedRectOutline(m_thumbRect,
                                           th->panelBorder.withAlpha(0.55f * alpha),
                                           r, 1.5f);
            }
            return;
        }
        const nxui::Texture* tex = m_item.previewThumb;
        if (!tex || !tex->valid() || tex->width() <= 0 || tex->height() <= 0)
            return;
        // Fit (contain) so poster/hero keep real proportions — no crop, no frame.
        const float scale = std::min(m_thumbRect.width / static_cast<float>(tex->width()),
                                     m_thumbRect.height / static_cast<float>(tex->height()));
        const float w = static_cast<float>(tex->width()) * scale;
        const float h = static_cast<float>(tex->height()) * scale;
        const nxui::Rect dest = {m_thumbRect.x + (m_thumbRect.width - w) * 0.5f,
                                 m_thumbRect.y + (m_thumbRect.height - h) * 0.5f, w, h};
        ren.drawTextureRounded(tex, dest, 8.f, nxui::Color::white().withAlpha(alpha));
    }

    float extraChipWidth(std::uint32_t cp, const std::string& text) const {
        constexpr float kIconChipW = 46.f;
        if (iconMode(cp)) return kIconChipW;
        float w = 44.f;
        if (nxui::Font* f = smallFont())
            w = f->measure(text).x * 0.78f + 16.f;
        return std::clamp(w, 44.f, 72.f);
    }

    float primaryChipWidth(float rowWidth, float cap) const {
        constexpr float kIconChipW = 46.f;
        if (iconMode(m_item.primaryIconCp)) return kIconChipW;
        constexpr float kLabelPadX = 12.f;
        constexpr float kBtnMinW = 88.f;
        constexpr float kBtnMaxW = 220.f;
        float textW = kBtnMinW - kLabelPadX * 2.f;
        if (nxui::Font* f = smallFont())
            textW = f->measure(m_item.effectiveButtonLabel()).x * 0.78f;
        return std::clamp(textW + kLabelPadX * 2.f, kBtnMinW,
                          std::min(kBtnMaxW, std::max(kBtnMinW, cap > 0.f ? cap : rowWidth * 0.42f)));
    }

    float preferredRightWidth(float rowWidth) const override {
        constexpr float kGap = 8.f;
        const bool hasSecondary = m_item.showsSecondaryChip();
        const bool hasTertiary = m_item.showsTertiaryChip();
        const bool anyIcon = iconMode(m_item.primaryIconCp) || iconMode(m_item.tertiaryIconCp)
            || iconMode(m_item.secondaryIconCp);
        if (hasTertiary || (hasSecondary && anyIcon)) {
            float w = primaryChipWidth(rowWidth, 0.f);
            if (hasTertiary)
                w += kGap + extraChipWidth(m_item.tertiaryIconCp, m_item.tertiaryButtonLabel);
            if (hasSecondary)
                w += kGap + extraChipWidth(m_item.secondaryIconCp, m_item.secondaryButtonLabel);
            return w;
        }
        if (hasSecondary)
            return std::max(180.f, std::min(220.f, rowWidth * 0.40f));
        return primaryChipWidth(rowWidth, 0.f);
    }

    void syncRight(const nxui::Rect& rightRect) override {
        nxui::Font* rowSmallFont = smallFont();
        const nxui::Theme* rowTheme = theme();
        const float alpha = contentOpacity();
        const bool hasSecondary = m_item.showsSecondaryChip();
        const bool hasTertiary = m_item.showsTertiaryChip();
        const bool hasExtra = hasSecondary || hasTertiary;
        const bool destructive = m_item.destructive;

        if (rowSmallFont != m_cachedLabelFont) {
            m_cachedLabelFont = rowSmallFont;
            if (rowSmallFont) {
                m_btnLabel->setFont(rowSmallFont);
                m_secondaryLabel->setFont(rowSmallFont);
                m_tertiaryLabel->setFont(rowSmallFont);
            }
        }

        // Icon chips draw their glyph from onRender; the label stays empty.
        const std::string buttonText = iconMode(m_item.primaryIconCp)
            ? std::string() : m_item.effectiveButtonLabel();
        if (m_cachedButtonText != buttonText) {
            m_cachedButtonText = buttonText;
            m_btnLabel->setText(m_cachedButtonText);
        }
        const std::string secondaryText = iconMode(m_item.secondaryIconCp)
            ? std::string() : m_item.secondaryButtonLabel;
        if (m_cachedSecondaryText != secondaryText) {
            m_cachedSecondaryText = secondaryText;
            m_secondaryLabel->setText(m_cachedSecondaryText);
        }
        const std::string tertiaryText = iconMode(m_item.tertiaryIconCp)
            ? std::string() : m_item.tertiaryButtonLabel;
        if (m_cachedTertiaryText != tertiaryText) {
            m_cachedTertiaryText = tertiaryText;
            m_tertiaryLabel->setText(m_cachedTertiaryText);
        }

        m_secondaryBtn->setVisible(hasSecondary);
        m_secondaryLabel->setVisible(hasSecondary);
        m_tertiaryBtn->setVisible(hasTertiary);
        m_tertiaryLabel->setVisible(hasTertiary);

        // Cap height to Theme Shop chips — never grow with two-line descriptions.
        // Width follows the label (+ padding) so long chips like Automatic Theme fit.
        constexpr float kBtnH = 46.f;
        constexpr float kBtnGap = 8.f;
        const float btnH = kBtnH;
        const bool legacyPair = hasSecondary && !hasTertiary
            && !iconMode(m_item.primaryIconCp) && !iconMode(m_item.secondaryIconCp);
        float primaryW = primaryChipWidth(rightRect.width,
            rightRect.width * (hasExtra ? 0.58f : 1.f));
        float tertiaryW = hasTertiary
            ? extraChipWidth(m_item.tertiaryIconCp, m_item.tertiaryButtonLabel) : 0.f;
        float secondaryW = 0.f;
        if (hasSecondary) {
            secondaryW = legacyPair
                ? std::max(44.f, std::min(56.f, rightRect.width * 0.20f))
                : extraChipWidth(m_item.secondaryIconCp, m_item.secondaryButtonLabel);
        }
        int gaps = (hasTertiary ? 1 : 0) + (hasSecondary ? 1 : 0);
        float totalW = primaryW + tertiaryW + secondaryW + kBtnGap * static_cast<float>(gaps);
        if (totalW > rightRect.width) {
            const float scale = rightRect.width / std::max(1.f, totalW);
            primaryW *= scale;
            tertiaryW *= scale;
            secondaryW *= scale;
            totalW = rightRect.width;
        }

        // [Select][Edit][×] packed to the right edge.
        const float rowY = rightRect.y + (rightRect.height - btnH) * 0.5f;
        float cursor = rightRect.right();
        nxui::Rect secondaryRect{};
        nxui::Rect tertiaryRect{};
        if (hasSecondary) {
            cursor -= secondaryW;
            secondaryRect = {cursor, rowY, secondaryW, btnH};
            cursor -= kBtnGap;
        }
        if (hasTertiary) {
            cursor -= tertiaryW;
            tertiaryRect = {cursor, rowY, tertiaryW, btnH};
            cursor -= kBtnGap;
        }
        nxui::Rect primaryRect = {hasExtra ? cursor - primaryW : rightRect.right() - primaryW,
                                  rowY, primaryW, btnH};

        // Single-button rows keep the normal full-row focus treatment (card +
        // cursor). Multi-button rows light only the focused chip.
        const bool primaryFocused = hasExtra && m_item.contentFocused
            && m_item.actionButtonFocus == 0;
        const bool secondaryFocused = hasSecondary && m_item.contentFocused
            && m_item.actionButtonFocus == 1;
        const bool tertiaryFocused = hasTertiary && m_item.contentFocused
            && m_item.actionButtonFocus == 2;

        m_btn->setTheme(rowTheme);
        m_btn->setDanger(destructive);
        m_btn->setVisualState(alpha, primaryFocused ? 1.f : 0.f, 1.f);
        m_btn->setRect(primaryRect);
        m_btnLabel->setOpacity(iconMode(m_item.primaryIconCp) ? 0.f : alpha);
        // Destructive uses red chrome; keep white/primary label like normal buttons.
        if (rowTheme)
            m_btnLabel->setTextColor(rowTheme->textPrimary);
        m_btnLabel->setRect({primaryRect.x + 12.f, primaryRect.y,
                             std::max(0.f, primaryRect.width - 24.f),
                             primaryRect.height});
        m_item.primaryHit = primaryRect;

        auto syncExtra = [&](std::shared_ptr<ActionButton>& btn,
                             std::shared_ptr<nxui::Label>& label,
                             const nxui::Rect& rect, bool focused, bool present,
                             bool chipEnabled, nxui::Rect& hit, std::uint32_t iconCp) {
            if (!present) {
                hit = {};
                return;
            }
            const float chipA = alpha * (chipEnabled ? 1.f : 0.42f);
            btn->setTheme(rowTheme);
            btn->setVisualState(chipA, (focused && chipEnabled) ? 1.f : 0.f,
                                chipEnabled ? 1.f : 0.f);
            btn->setRect(rect);
            label->setOpacity(iconMode(iconCp) ? 0.f : chipA);
            if (rowTheme)
                label->setTextColor(rowTheme->textPrimary);
            label->setRect({rect.x + 4.f, rect.y, std::max(0.f, rect.width - 8.f),
                            rect.height});
            hit = rect;
        };
        syncExtra(m_tertiaryBtn, m_tertiaryLabel, tertiaryRect, tertiaryFocused, hasTertiary,
                  m_item.tertiaryEnabled, m_item.tertiaryHit, m_item.tertiaryIconCp);
        syncExtra(m_secondaryBtn, m_secondaryLabel, secondaryRect, secondaryFocused,
                  hasSecondary, m_item.secondaryEnabled, m_item.secondaryHit,
                  m_item.secondaryIconCp);
    }
private:
    std::shared_ptr<ActionButton> m_btn;
    std::shared_ptr<nxui::Label> m_btnLabel;
    std::shared_ptr<ActionButton> m_tertiaryBtn;
    std::shared_ptr<nxui::Label> m_tertiaryLabel;
    std::shared_ptr<ActionButton> m_secondaryBtn;
    std::shared_ptr<nxui::Label> m_secondaryLabel;
    nxui::Font* m_cachedLabelFont = nullptr;
    std::string m_cachedButtonText;
    std::string m_cachedSecondaryText;
    std::string m_cachedTertiaryText;
};

}
std::shared_ptr<nxui::Box> createSettingItemWidget(SettingsScreen::SettingItem& item,
                                                    const SettingWidgetContext& ctx) {
    using IT = SettingsScreen::ItemType;
    switch (item.type) {
        case IT::Section:     return std::make_shared<SectionRowWidget>(item, ctx);
        case IT::Info:        return std::make_shared<InfoRowWidget>(item, ctx);
        case IT::InfoDeck:    return std::make_shared<InfoDeckWidget>(item, ctx);
        case IT::Loading:     return std::make_shared<LoadingPanelWidget>(item, ctx);
        case IT::Toggle:      return std::make_shared<ToggleRowWidget>(item, ctx);
        case IT::Slider:      return std::make_shared<SliderRowWidget>(item, ctx);
        case IT::Progress:    return std::make_shared<ProgressRowWidget>(item, ctx);
        case IT::Selector:    return std::make_shared<SelectorRowWidget>(item, ctx);
        case IT::Choice:      return std::make_shared<ChoiceRowWidget>(item, ctx);
        case IT::Action:      return std::make_shared<ActionRowWidget>(item, ctx);
        default:              return std::make_shared<InfoRowWidget>(item, ctx);
    }
}

}
