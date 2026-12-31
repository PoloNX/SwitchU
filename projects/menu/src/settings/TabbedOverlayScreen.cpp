#include "TabbedOverlayScreen.hpp"
#include "SettingItemWidgets.hpp"
#include "core/DebugLog.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/widgets/GlassBox.hpp>
#include <nxui/widgets/Label.hpp>
#include <switch.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>
static constexpr float kSettingsBlurRadius = 6.0f;
static constexpr int kSettingsBlurIter = 1;

namespace {

static constexpr float kTabCardGap = 10.f;
static constexpr float kContentCardInsetX = 16.f;
static constexpr float kContentCardInsetY = 1.f;

static bool isListChromeFree(TabbedOverlayScreen::ItemType type) {
    return type == TabbedOverlayScreen::ItemType::Section
        || type == TabbedOverlayScreen::ItemType::InfoDeck
        || type == TabbedOverlayScreen::ItemType::Loading;
}

static float contentRowInsetY(const TabbedOverlayScreen::SettingItem& item) {
    if (item.type == TabbedOverlayScreen::ItemType::Section)
        return 1.f;
    if (item.type == TabbedOverlayScreen::ItemType::InfoDeck
        || (item.recessedWell && !item.compactRow))
        return item.compactRow ? 2.f : 4.f;
    if (item.type == TabbedOverlayScreen::ItemType::Loading)
        return 8.f;
    if (item.compactRow)
        return 0.f;
    return kContentCardInsetY;
}

static float contentRowShrink(const TabbedOverlayScreen::SettingItem& item) {
    if (item.type == TabbedOverlayScreen::ItemType::Section)
        return 2.f;
    if (item.type == TabbedOverlayScreen::ItemType::InfoDeck
        || (item.recessedWell && !item.compactRow))
        return item.compactRow ? 4.f : 8.f;
    if (item.type == TabbedOverlayScreen::ItemType::Loading)
        return 0.f;
    if (item.compactRow)
        return 6.f;
    return 2.f;
}

constexpr size_t kWrapHeightCacheLimit = 256;
std::unordered_map<std::string, float> g_wrapHeightCache;

std::string wrapHeightCacheKey(nxui::Font* font, const std::string& label, float labelWidth) {
    return std::to_string((std::uintptr_t)font)
         + "\n" + std::to_string(font ? font->revision() : 0)
         + "\n" + std::to_string((int)std::lround(labelWidth * 4.f))
         + "\n" + label;
}

class SettingsTabWidget final : public nxui::GlassBox {
public:
    explicit SettingsTabWidget(const std::string& text)
        : nxui::GlassBox(nxui::Axis::ROW) {
        setCornerRadius(18.f);
        setBorderWidth(1.f);
        setWireframeEnabled(false);

        m_label = std::make_shared<nxui::Label>(text);
        m_label->setHAlign(nxui::Label::HAlign::Left);
        m_label->setVAlign(nxui::Label::VAlign::Center);
        addChild(m_label);
    }

    void setTopRail(bool topRail) { m_topRail = topRail; }
    void setIconOnly(bool iconOnly) { m_iconOnly = iconOnly; }
    void setGlyph(TabbedOverlayScreen::TabGlyph glyph) { m_glyph = glyph; }
    void setIconFont(nxui::Font* font) { m_iconFont = font; }

    void sync(const std::string& text,
              nxui::Font* font,
              const nxui::Theme* theme,
              bool selected,
              bool focused,
              float uiTime,
              float accentWidth) {
        (void)accentWidth;
        m_selected = selected;
        m_focused = focused;
        m_accentColor = theme ? theme->cursorNormal : nxui::Color::white();
        m_iconColor = theme
            ? (selected ? theme->textPrimary : theme->textSecondary)
            : nxui::Color::white();

        // Tab widgets are render-synced (not in the update tree) — advance the
        // accent reveal/pulse from the screen uiTime here.
        if (m_lastUiTime < 0.f)
            m_lastUiTime = uiTime;
        const float dt = std::clamp(uiTime - m_lastUiTime, 0.f, 0.05f);
        m_lastUiTime = uiTime;
        m_accentTime = uiTime;
        const float accentTarget = (selected && !focused && !m_topRail) ? 1.f : 0.f;
        constexpr float kRevealDur = 0.18f;
        const float step = (kRevealDur > 0.001f) ? (dt / kRevealDur) : 1.f;
        if (m_accentReveal < accentTarget)
            m_accentReveal = std::min(accentTarget, m_accentReveal + step);
        else if (m_accentReveal > accentTarget)
            m_accentReveal = std::max(accentTarget, m_accentReveal - step);

        if (font != m_cachedFont) {
            m_cachedFont = font;
            if (font) {
                m_label->setFont(font);
            }
        }
        if (m_cachedText != text) {
            m_cachedText = text;
            m_label->setText(m_cachedText);
        }

        if (m_iconOnly) {
            m_label->setOpacity(0.f);
            m_label->setRect({rect().x, rect().y, 0.f, 0.f});
        } else {
            m_label->setHAlign(m_topRail ? nxui::Label::HAlign::Center
                                         : nxui::Label::HAlign::Left);

            const bool sideIcon = !m_topRail
                && m_glyph != TabbedOverlayScreen::TabGlyph::None;
            // Landscape: icon column + label. Portrait text rail keeps old pad.
            // Landscape: room for a larger Material icon + gap before the label.
            const float padLeft = m_topRail ? 10.f : (sideIcon ? 58.f : 22.f);
            const float padRight = m_topRail ? 10.f : 16.f;
            const float padTotal = padLeft + padRight;
            float textScale = selected ? 0.91f : 0.87f;
            if (font && rect().width > padTotal + 4.f) {
                const float measured = font->measure(text).x;
                if (measured > 0.f)
                    textScale = std::min(textScale, (rect().width - padTotal) / measured);
                textScale = std::max(0.55f, textScale);
            }
            if (std::abs(m_cachedTextScale - textScale) > 0.001f) {
                m_cachedTextScale = textScale;
                m_label->setScale(textScale);
            }
            m_label->setOpacity(opacity());
            m_label->setRect({rect().x + padLeft, rect().y,
                              std::max(0.f, rect().width - padTotal), rect().height});
        }

        if (theme) {
            // Same list language as content rows: wash when selected, no tile outline.
            nxui::Color textColor = selected ? theme->textPrimary : theme->textSecondary;
            const bool dark = theme->mode == nxui::ThemeMode::Dark;
            nxui::Color baseColor = selected
                ? theme->panelBase.withAlpha(dark ? 0.50f : 0.56f)
                : theme->panelBase.withAlpha(0.f);
            nxui::Color hiColor = theme->panelHighlight.withAlpha(selected ? 0.08f : 0.f);

            setBaseColor(baseColor);
            setBorderColor(theme->panelBorder.withAlpha(0.f));
            setHighlightColor(hiColor);
            setBorderWidth(0.f);
            setCornerRadius(m_iconOnly ? 14.f : 14.f);
            setScale(1.f);

            m_label->setTextColor(textColor);
        }
    }

protected:
    void onRender(nxui::Renderer& ren) override {
        nxui::GlassBox::onRender(ren);

        nxui::Rect r = rect();
        if (m_glyph != TabbedOverlayScreen::TabGlyph::None && opacity() > 0.01f) {
            const nxui::Color iconCol = m_iconColor.withAlpha(m_iconColor.a * opacity());
            if (m_iconOnly) {
                const float iconScale = std::clamp(
                    std::min(r.width, r.height) / 36.f, 0.80f, 1.18f);
                TabbedOverlayScreen::drawTabGlyph(
                    ren, m_glyph,
                    {r.x + r.width * 0.5f, r.y + r.height * 0.48f},
                    iconCol, iconScale, m_iconFont);
            } else if (!m_topRail) {
                // Landscape side rail: icon left of label.
                const float iconScale = std::clamp(r.height / 42.f, 0.80f, 1.12f);
                TabbedOverlayScreen::drawTabGlyph(
                    ren, m_glyph,
                    {r.x + 30.f, r.y + r.height * 0.48f},
                    iconCol, iconScale, m_iconFont);
            }
        }

        if (opacity() <= 0.01f)
            return;

        if (m_topRail) {
            if (!m_selected)
                return;
            const float underlineW = m_iconOnly
                ? std::max(14.f, r.width * 0.42f)
                : std::max(20.f, r.width * 0.55f);
            nxui::Rect underline = {
                r.x + (r.width - underlineW) * 0.5f,
                r.bottom() - 5.f,
                underlineW,
                3.f
            };
            ren.drawRoundedRect(underline, m_accentColor.withAlpha(0.92f * opacity()), 1.5f);
            return;
        }

        if (m_accentReveal <= 0.01f)
            return;

        // Fill the dissected focus-ring left edge: draw the same rounded body the
        // cursor uses, clipped to a narrow left cap that grows from center.
        constexpr float kCornerR = 16.f; // matches moveTo(..., 16.f, ...) on tabs
        constexpr float kCapW = 8.f;
        constexpr float kWaveSpeed = 3.5f;
        const float reveal = m_accentReveal;
        const float grow = 1.f - (1.f - reveal) * (1.f - reveal) * (1.f - reveal); // outCubic
        const float wave = std::sin(m_accentTime * kWaveSpeed) * 0.5f + 0.5f;
        const float softAlpha = (0.28f + 0.22f * wave) * opacity() * grow;
        const float fillAlpha = (0.72f + 0.20f * wave) * opacity() * grow;

        nxui::Rect base = r.expanded(1.f);
        nxui::Rect softR = base.expanded(5.f);
        nxui::Rect fillR = base.expanded(2.f);

        const float fullH = fillR.height;
        const float bandH = std::max(1.f, fullH * grow);
        const float bandY = fillR.y + (fullH - bandH) * 0.5f;
        const float capW = std::max(2.f, kCapW * std::max(0.35f, grow));

        ren.pushClipRect({softR.x - 2.f, bandY - 2.f, capW + 4.f, bandH + 4.f});
        ren.drawRoundedRect(softR, m_accentColor.withAlpha(softAlpha * 0.45f), kCornerR + 5.f);
        ren.drawRoundedRect(fillR, m_accentColor.withAlpha(fillAlpha), kCornerR + 2.f);
        ren.popClipRect();
    }

private:
    std::shared_ptr<nxui::Label> m_label;
    bool m_selected = false;
    bool m_focused = false;
    bool m_topRail = false;
    bool m_iconOnly = false;
    TabbedOverlayScreen::TabGlyph m_glyph = TabbedOverlayScreen::TabGlyph::None;
    nxui::Font* m_iconFont = nullptr;
    float m_accentReveal = 0.f;
    float m_accentTime = 0.f;
    float m_lastUiTime = -1.f;
    nxui::Color m_accentColor = nxui::Color::white();
    nxui::Color m_iconColor = nxui::Color::white();
    nxui::Font* m_cachedFont = nullptr;
    std::string m_cachedText;
    float m_cachedTextScale = -1.f;
};

class SettingsItemCard final : public nxui::GlassBox {
public:
    SettingsItemCard(TabbedOverlayScreen::SettingItem& item,
                     std::shared_ptr<nxui::Box> content)
        : nxui::GlassBox(nxui::Axis::ROW)
        , m_item(item)
        , m_content(std::move(content)) {
        setAlignItems(nxui::AlignItems::CENTER);
        setJustifyContent(nxui::JustifyContent::FLEX_START);
        setWireframeEnabled(false);
        addChild(m_content);
    }

    void sync(const nxui::Theme* theme, bool selected, float alpha) {
        const bool isSection = (m_item.type == TabbedOverlayScreen::ItemType::Section);
        const bool isDeck = (m_item.type == TabbedOverlayScreen::ItemType::InfoDeck);
        const bool isWell = isDeck || m_item.recessedWell;
        const bool isLoading = (m_item.type == TabbedOverlayScreen::ItemType::Loading);
        const bool isHalf = m_item.gridCell();
        const bool compact = m_item.compactRow;

        // List rows: no per-item outline. Focus wash only when selected.
        // Info deck / recessedWell: recessed well vs the content sheet.
        // Sections / loading: invisible. Half-width cards: subtle pill card.
        setCornerRadius(isWell ? (compact ? 14.f : 18.f)
                               : (isHalf ? 14.f : (isSection || isLoading ? 14.f : 12.f)));
        setBorderWidth((isWell || isHalf) ? 1.f : 0.f);
        setScale(1.f);

        if (theme) {
            if (isWell) {
                // Recessed well: readable vs the sheet, without the old black slab.
                const bool dark = theme->mode == nxui::ThemeMode::Dark;
                const nxui::Color well = nxui::Color::lerp(
                    theme->panelBase,
                    dark ? nxui::Color::black()
                         : nxui::Color(0.52f, 0.55f, 0.62f, 1.f),
                    dark ? 0.24f : 0.20f);
                setBaseColor(well.withAlpha(dark ? 0.80f : 0.84f));
                setBorderColor(theme->panelBorder.withAlpha(dark ? 0.24f : 0.16f));
                setHighlightColor(theme->panelHighlight.withAlpha(
                    selected ? (dark ? 0.14f : 0.28f) : (dark ? 0.08f : 0.22f)));
            } else if (isLoading) {
                setBaseColor(theme->panelBase.withAlpha(0.f));
                setBorderColor(theme->panelBorder.withAlpha(0.f));
                setHighlightColor(theme->panelHighlight.withAlpha(0.f));
            } else if (isHalf) {
                const bool dark = theme->mode == nxui::ThemeMode::Dark;
                const nxui::Color pill = m_item.boolVal
                    ? nxui::Color::lerp(theme->panelBase, theme->cursorNormal,
                                        selected ? 0.20f : 0.12f)
                    : nxui::Color::lerp(
                        theme->panelBase,
                        dark ? nxui::Color::white() : nxui::Color::black(),
                        selected ? 0.10f : 0.05f);
                setBaseColor(pill.withAlpha(selected ? (dark ? 0.58f : 0.68f)
                                                     : (dark ? 0.34f : 0.42f)));
                const nxui::Color borderCol = m_item.boolVal
                    ? theme->cursorNormal.withAlpha(selected ? 0.55f : 0.30f)
                    : theme->panelBorder.withAlpha(selected ? 0.38f : 0.18f);
                setBorderColor(borderCol);
                setHighlightColor(theme->panelHighlight.withAlpha(selected ? 0.08f : 0.03f));
            } else {
                float baseAlpha = selected
                    ? (theme->mode == nxui::ThemeMode::Dark ? 0.42f : 0.50f)
                    : 0.f;
                float hiAlpha = selected ? 0.06f : 0.f;
                setBaseColor(theme->panelBase.withAlpha(baseAlpha));
                setBorderColor(theme->panelBorder.withAlpha(0.f));
                setHighlightColor(theme->panelHighlight.withAlpha(hiAlpha));
            }
        }

        // Artwork custom size: well chrome only — inner padding matches other rows.
        const bool compactArtWell = isWell && compact && !isDeck;
        float insetX = isSection ? 6.f
            : (isWell ? (compactArtWell ? 8.f : (compact ? 12.f : 18.f))
                      : (isLoading ? 0.f : (isHalf ? 6.f : (compact ? 8.f : 10.f))));
        float insetY = isSection ? 4.f
            : (isWell ? (compactArtWell ? 2.f : (compact ? 8.f : 16.f))
                      : (isLoading ? 0.f : (isHalf ? 3.f : (compact ? 2.f : 4.f))));
        m_content->setRect({
            rect().x + insetX,
            rect().y + insetY,
            std::max(0.f, rect().width - insetX * 2.f),
            std::max(0.f, rect().height - insetY * 2.f)
        });
        m_content->setOpacity(alpha);
    }

private:
    TabbedOverlayScreen::SettingItem& m_item;
    std::shared_ptr<nxui::Box> m_content;
};

} // namespace

std::uint32_t TabbedOverlayScreen::tabGlyphCodepoint(TabGlyph glyph) {
    // Material Icons Private Use Area (MaterialIcons-Regular.ttf).
    switch (glyph) {
    case TabGlyph::System:        return 0xE8B8; // settings
    case TabGlyph::Accessibility: return 0xE84E; // accessibility
    case TabGlyph::Storage:       return 0xE322; // memory (chip)
    case TabGlyph::Audio:         return 0xE050; // volume_up
    case TabGlyph::Display:       return 0xE333; // tv
    case TabGlyph::Internet:      return 0xE63E; // wifi
    case TabGlyph::SteamGridDb:   return 0xE9B0; // grid_view
    case TabGlyph::Controllers:   return 0xE30F; // gamepad
    case TabGlyph::Bluetooth:     return 0xE1A7; // bluetooth
    case TabGlyph::Sleep:         return 0xE3A8; // brightness_3 (moon)
    case TabGlyph::About:         return 0xE88E; // info
    case TabGlyph::Themes:        return 0xE40A; // palette
    case TabGlyph::ThemeShop:     return 0xEA12; // storefront
    case TabGlyph::ThemeIcons:    return 0xE1BD; // widgets (was Icon Shop)
    case TabGlyph::IconShop:      return 0xEA12; // storefront (same shop mark)
    case TabGlyph::Sounds:        return 0xE3A1; // music_note
    case TabGlyph::Interface:     return 0xE871; // dashboard
    case TabGlyph::LockScreen:    return 0xE897; // lock
    case TabGlyph::Customize:     return 0xE3C9; // edit / tune
    case TabGlyph::TileSize:      return 0xE8E9; // view_agenda (two stacked wide tiles)
    case TabGlyph::Folders:       return 0xE2C7; // folder
    case TabGlyph::None:
    default:                      return 0;
    }
}

static std::string utf8FromCodepoint(std::uint32_t cp) {
    std::string out;
    if (cp == 0) return out;
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

void TabbedOverlayScreen::drawTabGlyph(nxui::Renderer& ren,
                                       TabGlyph glyph,
                                       nxui::Vec2 c,
                                       const nxui::Color& color,
                                       float scale,
                                       nxui::Font* iconFont) {
    using Glyph = TabGlyph;
    if (glyph == Glyph::None)
        return;

    if (iconFont && iconFont->valid()) {
        const std::uint32_t cp = tabGlyphCodepoint(glyph);
        if (cp != 0) {
            const std::string text = utf8FromCodepoint(cp);
            const nxui::Vec2 size = iconFont->measure(text);
            if (size.x > 1.f && size.y > 1.f) {
                // Slightly larger than the old vector doodles (~24px at scale 1).
                const float target = 24.f * scale;
                const float s = std::clamp(target / size.y, 0.55f, 1.45f);
                ren.drawText(text,
                             {c.x - size.x * s * 0.5f, c.y - size.y * s * 0.5f},
                             iconFont, color, s);
                return;
            }
        }
    }

    const float s = scale;
    const float t = 1.7f * s;
    switch (glyph) {
    case Glyph::System: {
        ren.drawCircle(c, 7.2f * s, color.withAlpha(color.a * 0.18f));
        ren.drawCircle(c, 3.2f * s, color);
        for (int i = 0; i < 6; ++i) {
            const float a = (float)i * (3.14159265f / 3.f);
            const nxui::Vec2 a0 = {c.x + std::cos(a) * 5.2f * s, c.y + std::sin(a) * 5.2f * s};
            const nxui::Vec2 a1 = {c.x + std::cos(a) * 9.0f * s, c.y + std::sin(a) * 9.0f * s};
            ren.drawLine(a0, a1, color, t);
        }
        break;
    }
    case Glyph::Accessibility: {
        ren.drawCircle({c.x, c.y - 6.0f * s}, 2.4f * s, color);
        ren.drawLine({c.x, c.y - 3.2f * s}, {c.x, c.y + 2.5f * s}, color, t);
        ren.drawLine({c.x - 5.5f * s, c.y - 0.5f * s}, {c.x + 5.5f * s, c.y - 0.5f * s}, color, t);
        ren.drawLine({c.x, c.y + 2.5f * s}, {c.x - 4.0f * s, c.y + 8.5f * s}, color, t);
        ren.drawLine({c.x, c.y + 2.5f * s}, {c.x + 4.0f * s, c.y + 8.5f * s}, color, t);
        break;
    }
    case Glyph::Storage: {
        ren.drawRoundedRect({c.x - 8.5f * s, c.y - 7.5f * s, 17.f * s, 5.2f * s}, color, 1.6f * s);
        ren.drawRoundedRect({c.x - 8.5f * s, c.y - 1.6f * s, 17.f * s, 5.2f * s},
                            color.withAlpha(color.a * 0.78f), 1.6f * s);
        ren.drawRoundedRect({c.x - 8.5f * s, c.y + 4.3f * s, 17.f * s, 5.2f * s},
                            color.withAlpha(color.a * 0.55f), 1.6f * s);
        break;
    }
    case Glyph::Audio: {
        ren.drawRoundedRect({c.x - 8.0f * s, c.y - 2.8f * s, 4.8f * s, 5.6f * s}, color, 1.2f * s);
        ren.drawTriangle({c.x - 3.4f * s, c.y - 6.2f * s},
                         {c.x + 2.8f * s, c.y},
                         {c.x - 3.4f * s, c.y + 6.2f * s}, color);
        for (float r : {5.5f * s, 8.5f * s}) {
            ren.drawLine({c.x + 3.5f * s, c.y - r * 0.55f},
                         {c.x + 3.5f * s + r * 0.35f, c.y - r}, color, t);
            ren.drawLine({c.x + 3.5f * s, c.y + r * 0.55f},
                         {c.x + 3.5f * s + r * 0.35f, c.y + r}, color, t);
        }
        break;
    }
    case Glyph::Display: {
        ren.drawRoundedRect({c.x - 9.0f * s, c.y - 6.5f * s, 18.f * s, 12.5f * s},
                            color.withAlpha(color.a * 0.22f), 2.2f * s);
        ren.drawRoundedRectOutline({c.x - 9.0f * s, c.y - 6.5f * s, 18.f * s, 12.5f * s},
                                   color, 2.2f * s, t);
        ren.drawLine({c.x - 3.5f * s, c.y + 8.0f * s}, {c.x + 3.5f * s, c.y + 8.0f * s}, color, t);
        ren.drawLine({c.x, c.y + 6.0f * s}, {c.x, c.y + 8.0f * s}, color, t);
        break;
    }
    case Glyph::Internet: {
        ren.drawCircle(c, 1.6f * s, color);
        for (float r : {5.0f * s, 8.5f * s}) {
            constexpr int steps = 7;
            nxui::Vec2 prev;
            for (int i = 0; i <= steps; ++i) {
                const float deg = 225.f + (90.f * (float)i / (float)steps);
                const float rad = deg * (3.14159265f / 180.f);
                const nxui::Vec2 pt = {c.x + r * std::cos(rad), c.y + r * std::sin(rad)};
                if (i > 0) ren.drawLine(prev, pt, color, t);
                prev = pt;
            }
        }
        break;
    }
    case Glyph::SteamGridDb: {
        const float cell = 5.2f * s;
        const float gap = 1.6f * s;
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 2; ++col) {
                ren.drawRoundedRect({
                    c.x - cell - gap * 0.5f + (float)col * (cell + gap),
                    c.y - cell - gap * 0.5f + (float)row * (cell + gap),
                    cell, cell
                }, color, 1.2f * s);
            }
        }
        break;
    }
    case Glyph::TileSize: {
        // Two stacked wide tiles (view_agenda silhouette).
        const float w = 16.f * s;
        const float h = 5.2f * s;
        const float gap = 2.2f * s;
        ren.drawRoundedRect({c.x - w * 0.5f, c.y - h - gap * 0.5f, w, h}, color, 1.4f * s);
        ren.drawRoundedRect({c.x - w * 0.5f, c.y + gap * 0.5f, w, h},
                            color.withAlpha(color.a * 0.78f), 1.4f * s);
        break;
    }
    case Glyph::Controllers: {
        const nxui::Rect body = {c.x - 10.f * s, c.y - 5.5f * s, 20.f * s, 11.f * s};
        ren.drawRoundedRect(body, color.withAlpha(color.a * 0.18f), 4.5f * s);
        ren.drawRoundedRectOutline(body, color, 4.5f * s, t);
        ren.drawCircle({c.x - 4.2f * s, c.y}, 1.7f * s, color);
        ren.drawCircle({c.x + 3.6f * s, c.y - 1.8f * s}, 1.2f * s, color);
        ren.drawCircle({c.x + 5.6f * s, c.y}, 1.2f * s, color);
        ren.drawCircle({c.x + 3.6f * s, c.y + 1.8f * s}, 1.2f * s, color);
        break;
    }
    case Glyph::Bluetooth: {
        ren.drawLine({c.x, c.y - 8.5f * s}, {c.x, c.y + 8.5f * s}, color, t);
        ren.drawLine({c.x, c.y - 8.5f * s}, {c.x + 5.5f * s, c.y - 3.5f * s}, color, t);
        ren.drawLine({c.x + 5.5f * s, c.y - 3.5f * s}, {c.x - 5.0f * s, c.y + 3.0f * s}, color, t);
        ren.drawLine({c.x - 5.0f * s, c.y - 3.0f * s}, {c.x + 5.5f * s, c.y + 3.5f * s}, color, t);
        ren.drawLine({c.x + 5.5f * s, c.y + 3.5f * s}, {c.x, c.y + 8.5f * s}, color, t);
        break;
    }
    case Glyph::Sleep: {
        const int R = (int)std::round(7.0f * s);
        const float r = 5.8f * s;
        const float dx = 2.4f * s;
        for (int yOff = -R; yOff <= R; ++yOff) {
            const float valOut = (float)(R * R - yOff * yOff);
            if (valOut < 0.f) continue;
            const float xOutL = -std::sqrt(valOut);
            const float xOutR = std::sqrt(valOut);
            const float valIn = r * r - (float)(yOff * yOff);
            const float xInL = (valIn >= 0.f) ? (dx - std::sqrt(valIn)) : xOutR;
            const float x1 = c.x + xOutL;
            const float x2 = c.x + std::min(xOutR, xInL);
            if (x2 > x1)
                ren.drawLine({x1, c.y + (float)yOff}, {x2, c.y + (float)yOff}, color, 1.f);
        }
        break;
    }
    case Glyph::About: {
        ren.drawCircle(c, 9.0f * s, color.withAlpha(color.a * 0.16f));
        ren.drawRoundedRectOutline({c.x - 9.0f * s, c.y - 9.0f * s, 18.f * s, 18.f * s},
                                   color, 9.0f * s, t);
        ren.drawCircle({c.x, c.y - 4.2f * s}, 1.5f * s, color);
        ren.drawRoundedRect({c.x - 1.2f * s, c.y - 0.8f * s, 2.4f * s, 7.2f * s}, color, 1.1f * s);
        break;
    }
    case Glyph::Themes: {
        ren.drawCircle({c.x - 3.2f * s, c.y - 1.5f * s}, 5.2f * s, color.withAlpha(color.a * 0.55f));
        ren.drawCircle({c.x + 3.2f * s, c.y - 1.5f * s}, 5.2f * s, color.withAlpha(color.a * 0.75f));
        ren.drawCircle({c.x, c.y + 3.2f * s}, 5.2f * s, color);
        break;
    }
    case Glyph::ThemeShop: {
        ren.drawRoundedRect({c.x - 7.5f * s, c.y - 2.0f * s, 15.f * s, 9.5f * s},
                            color.withAlpha(color.a * 0.22f), 2.0f * s);
        ren.drawRoundedRectOutline({c.x - 7.5f * s, c.y - 2.0f * s, 15.f * s, 9.5f * s},
                                   color, 2.0f * s, t);
        ren.drawLine({c.x - 4.5f * s, c.y - 2.0f * s}, {c.x - 2.5f * s, c.y - 7.0f * s}, color, t);
        ren.drawLine({c.x + 4.5f * s, c.y - 2.0f * s}, {c.x + 2.5f * s, c.y - 7.0f * s}, color, t);
        ren.drawLine({c.x - 2.5f * s, c.y - 7.0f * s}, {c.x + 2.5f * s, c.y - 7.0f * s}, color, t);
        break;
    }
    case Glyph::ThemeIcons: {
        const float cell = 4.6f * s;
        const float gap = 1.5f * s;
        for (int row = 0; row < 2; ++row) {
            for (int col = 0; col < 2; ++col) {
                ren.drawRoundedRect({
                    c.x - cell - gap * 0.5f + (float)col * (cell + gap),
                    c.y - cell - gap * 0.5f + (float)row * (cell + gap),
                    cell, cell
                }, color, 1.1f * s);
            }
        }
        break;
    }
    case Glyph::IconShop: {
        ren.drawRoundedRect({c.x - 7.5f * s, c.y - 1.2f * s, 15.f * s, 8.8f * s},
                            color.withAlpha(color.a * 0.20f), 2.0f * s);
        ren.drawRoundedRectOutline({c.x - 7.5f * s, c.y - 1.2f * s, 15.f * s, 8.8f * s},
                                   color, 2.0f * s, t);
        ren.drawRoundedRect({c.x - 3.2f * s, c.y - 7.8f * s, 6.4f * s, 6.4f * s}, color, 1.2f * s);
        break;
    }
    case Glyph::Sounds: {
        ren.drawRoundedRect({c.x - 8.0f * s, c.y - 2.8f * s, 4.8f * s, 5.6f * s}, color, 1.2f * s);
        ren.drawTriangle({c.x - 3.4f * s, c.y - 6.2f * s},
                         {c.x + 2.8f * s, c.y},
                         {c.x - 3.4f * s, c.y + 6.2f * s}, color);
        for (float r : {5.5f * s, 8.5f * s}) {
            ren.drawLine({c.x + 3.5f * s, c.y - r * 0.55f},
                         {c.x + 3.5f * s + r * 0.35f, c.y - r}, color, t);
            ren.drawLine({c.x + 3.5f * s, c.y + r * 0.55f},
                         {c.x + 3.5f * s + r * 0.35f, c.y + r}, color, t);
        }
        break;
    }
    case Glyph::Interface: {
        ren.drawRoundedRect({c.x - 8.5f * s, c.y - 6.5f * s, 17.f * s, 3.2f * s}, color, 1.4f * s);
        ren.drawRoundedRect({c.x - 8.5f * s, c.y - 1.6f * s, 11.f * s, 3.2f * s},
                            color.withAlpha(color.a * 0.75f), 1.4f * s);
        ren.drawRoundedRect({c.x - 8.5f * s, c.y + 3.3f * s, 14.f * s, 3.2f * s},
                            color.withAlpha(color.a * 0.55f), 1.4f * s);
        break;
    }
    case Glyph::LockScreen: {
        ren.drawRoundedRect({c.x - 6.5f * s, c.y - 1.0f * s, 13.f * s, 9.5f * s},
                            color.withAlpha(color.a * 0.22f), 2.0f * s);
        ren.drawRoundedRectOutline({c.x - 6.5f * s, c.y - 1.0f * s, 13.f * s, 9.5f * s},
                                   color, 2.0f * s, t);
        ren.drawRoundedRectOutline({c.x - 3.5f * s, c.y - 7.5f * s, 7.f * s, 7.f * s},
                                   color, 3.5f * s, t);
        ren.drawCircle({c.x, c.y + 3.2f * s}, 1.4f * s, color);
        break;
    }
    case Glyph::None:
    default:
        break;
    }
}

void TabbedOverlayScreen::setCanvasSize(float width, float height) {
    m_canvasW = width > 1.f ? width : 1280.f;
    m_canvasH = height > 1.f ? height : 720.f;
    applyCanvasChrome();
    if (m_tabBar) {
        rebuildTabBar();
        rebuildContentItems();
    }
}

void TabbedOverlayScreen::applyCanvasChrome() {
    if (useTopTabRail()) {
        constexpr float kMarginX = 16.f;
        constexpr float kMarginY = 28.f;
        setRect({kMarginX, kMarginY,
                 m_canvasW - 2.f * kMarginX,
                 m_canvasH - 2.f * kMarginY});
        return;
    }
    if (m_mode == ScreenMode::GameOptions || m_mode == ScreenMode::FolderOptions) {
        constexpr float kWidth = 920.f;
        const float width = std::min(kWidth, m_canvasW - 2.f * kPanelMargin);
        const float height = std::min(656.f, m_canvasH - 64.f);
        setRect({(m_canvasW - width) * 0.5f, 32.f, width, height});
        return;
    }
    setRect({kPanelMargin, kPanelMargin,
             m_canvasW - 2.f * kPanelMargin,
             m_canvasH - 2.f * kPanelMargin});
}

void TabbedOverlayScreen::layoutTabChildren(const nxui::Rect& tr) {
    auto& tabChildren = m_tabBar->children();
    const bool iconOnly = useIconOnlyTopTabs();
    const float rowH = iconOnly ? 52.f : kTabRowHeight;
    const float tabH = rowH - kTabCardGap;
    if (useTopTabRail()) {
        const int n = std::max(1, (int)tabChildren.size());
        const float gap = iconOnly ? 4.f : 8.f;
        const float avail = std::max(0.f, tr.width - kTabRailInset * 2.f
            - gap * static_cast<float>(n - 1));
        const float tabW = avail / static_cast<float>(n);
        float x = tr.x + kTabRailInset;
        const float y = tr.y + kTabRailInset;
        for (int i = 0; i < (int)tabChildren.size(); ++i) {
            tabChildren[i]->setRect({x, y, tabW, tabH});
            x += tabW + gap;
        }
        return;
    }

    float tabY = tr.y + kTabRailInset - m_tabScrollY;
    const float tabW = std::max(0.f, tr.width - kTabRailInset * 2.f);
    const bool peerSlots = railUsesPeerSlots();
    for (int i = 0; i < (int)tabChildren.size(); ++i) {
        tabChildren[i]->setRect({tr.x + kTabRailInset, tabY, tabW, tabH});
        tabY += tabH + kTabCardGap + (peerSlots ? 0.f : tabBranchExtraHeight(i));
    }
}

TabbedOverlayScreen::TabbedOverlayScreen(ScreenMode mode)
    : m_mode(mode) {
    setFrameworkTouchEnabled(false);
    setRect({kPanelMargin, kPanelMargin,
             1280.f - 2.f * kPanelMargin, 720.f - 2.f * kPanelMargin});
    setVisible(false);
    setOpacity(0.001f);
    setScale(0.92f);
    setCornerRadius(kPanelRadius);
    setLiquidGlassEnabled(false);
    setForceLiquidGlass(false);
    setBlurEnabled(false);
    setBlurRadius(kSettingsBlurRadius);
    setBlurPasses(kSettingsBlurIter);
    setPanelOpacity(0.96f);

    m_focusCursor.setBorderWidth(2.6f);
    m_focusCursor.setCornerRadius(10.f);
    m_tabReveal.setImmediate(1.f);
    m_dropdownAnim.setImmediate(0.f);
    m_trackToastAnim.setImmediate(0.f);
    m_backgroundPeek.setImmediate(0.f);
    m_trackToastHold = 0.f;
    m_trackToastFading = false;
    m_contentSlideAnim.setImmediate(1.f);
    m_tabAccentW.setImmediate(3.f);

    m_tabBar = std::make_shared<nxui::GlassBox>(nxui::Axis::COLUMN);
    m_tabBar->setTag("tabBar");
    m_tabBar->setWireframeEnabled(false);

    m_tabContent = std::make_shared<nxui::GlassBox>(nxui::Axis::COLUMN);
    m_tabContent->setTag("tabContent");
    m_tabContent->setWireframeEnabled(false);

    rebuildTabBar();
    rebuildContentItems();

    m_i18nListenerId = nxui::I18n::instance().addLanguageChangedListener([this]() {
        m_deferredRefresh = true;
    });
}
TabbedOverlayScreen::~TabbedOverlayScreen() {
    nxui::I18n::instance().removeLanguageChangedListener(m_i18nListenerId);
}

float TabbedOverlayScreen::infoDeckHeight(const SettingItem& item) {
    const int count = (int)item.deckEntries.size();
    if (count <= 0)
        return kSectionHeight;

    if (item.deckSideBySide) {
        // Tallest section column: header (+ bar) + stacked value rows.
        float maxSection = 0.f;
        float cur = 0.f;
        int values = 0;
        auto endSection = [&]() {
            if (values > 0 || cur > 0.f) {
                cur += (float)values * kInfoDeckSideRowH;
                maxSection = std::max(maxSection, cur);
            }
            cur = 0.f;
            values = 0;
        };
        for (int i = 0; i < count; ++i) {
            const auto& e = item.deckEntries[(size_t)i];
            if (e.header) {
                endSection();
                cur = kInfoDeckHeaderH;
                if (e.progress >= 0.f)
                    cur += 10.f;
                cur += kInfoDeckGapY;
                continue;
            }
            ++values;
        }
        endSection();
        return maxSection + kInfoDeckPadY * 2.f + 8.f;
    }

    const int cols = std::clamp(item.deckColumns, 1, 4);
    float body = 0.f;
    int valueInRow = 0;
    for (int i = 0; i < count; ++i) {
        const auto& e = item.deckEntries[(size_t)i];
        if (e.header) {
            if (valueInRow > 0) {
                body += kInfoDeckCellH + kInfoDeckGapY;
                valueInRow = 0;
            }
            body += kInfoDeckHeaderH;
            if (e.progress >= 0.f)
                body += 10.f;
            body += kInfoDeckGapY;
            continue;
        }
        ++valueInRow;
        if (valueInRow >= cols) {
            body += kInfoDeckCellH + kInfoDeckGapY;
            valueInRow = 0;
        }
    }
    if (valueInRow > 0)
        body += kInfoDeckCellH + kInfoDeckGapY;
    if (body > kInfoDeckGapY)
        body -= kInfoDeckGapY;
    // Pad matches SettingsItemCard deck insets; +8 matches contentRowShrink(InfoDeck).
    return body + kInfoDeckPadY * 2.f + 8.f;
}

float TabbedOverlayScreen::itemHeight(const SettingItem& item, float contentWidth) const {
    if (item.hidden) return 0.f;
    // Empty section label = hairline divider between Artwork groups.
    if (item.type == ItemType::Section)
        return item.label.empty() ? 22.f : kSectionHeight;
    if (item.type == ItemType::InfoDeck) return infoDeckHeight(item);
    if (item.type == ItemType::Loading) {
        // Fill the content pane so the cube can sit in true vertical center.
        return std::max(kLoadingHeight, contentRect().height - 4.f);
    }

    // Tree children & 2-column cards: shorter rows so more fit in view.
    const bool compactChild = item.indentLevel > 0 || item.gridCell() || item.compactRow;
    // Choice rows need room for radio + wireframe beside the title stack.
    // Compact radios without a span preview (Album defaults) use the short row.
    const bool choicePreview = item.type == ItemType::Choice
        && item.previewSpanCols > 0 && item.previewSpanRows > 0;
    const bool compactChoice = item.type == ItemType::Choice
        && item.compactRow && !choicePreview;
    float height = item.type == ItemType::Choice ? (compactChoice ? 54.f : 78.f)
        : (compactChild ? (item.compactRow ? 58.f : 54.f) : kRowHeight);
    const float trailingReserve = item.type == ItemType::Choice
        ? (choicePreview ? 148.f : 72.f) : 104.f;
    const float labelWidth = std::max(1.f, contentWidth - trailingReserve
        - static_cast<float>(std::max(0, item.indentLevel)) * 28.f);
    if (item.wrapLabel || item.label.find('\n') != std::string::npos) {
        // Content card inset (36), card content inset (28), row inset (40).
        std::string key = wrapHeightCacheKey(m_font, item.label, labelWidth);
        auto cached = g_wrapHeightCache.find(key);
        if (cached != g_wrapHeightCache.end()) {
            height = cached->second;
        } else {
            nxui::Label probe(item.label);
            if (m_font) probe.setFont(m_font);
            probe.setScale(0.94f);
            probe.setMultiline(true);
            height = std::max(height, probe.measureWrappedText(labelWidth).y + 34.f);

            if (g_wrapHeightCache.size() >= kWrapHeightCacheLimit)
                g_wrapHeightCache.clear();
            g_wrapHeightCache.emplace(std::move(key), height);
        }
    }
    if (!item.description.empty()) {
        // Title + subtitle need gap + vertical padding.
        // Compact children: one desc line; top-level: up to two.
        constexpr float kDescScale = 0.78f;
        constexpr float kDescGap = 4.f;
        const float textPadY = compactChild ? 4.f : 6.f;
        const float chromePad = compactChild ? 16.f : 28.f;
        nxui::Label dprobe(item.description);
        if (m_smallFont) dprobe.setFont(m_smallFont);
        dprobe.setScale(kDescScale);
        dprobe.setMultiline(!compactChild);
        dprobe.setLineSpacing(1.15f);
        float descH = compactChild
            ? (m_smallFont ? m_smallFont->measure("Ag").y * kDescScale
                           : dprobe.measureText().y)
            : dprobe.measureWrappedText(labelWidth).y;
        if (!compactChild && m_smallFont && !item.wrapDescription) {
            const float lineH = m_smallFont->measure("Ag").y * kDescScale;
            descH = std::min(descH, lineH + lineH * 1.15f);
        }
        float labelH = 18.f;
        if (item.wrapLabel && m_font) {
            nxui::Label lprobe(item.label);
            lprobe.setFont(m_font);
            lprobe.setScale(0.94f);
            lprobe.setMultiline(true);
            labelH = lprobe.measureWrappedText(labelWidth).y;
        } else if (m_font) {
            labelH = m_font->measure(item.label).y * 0.94f;
        }
        height = std::max(height, labelH + kDescGap + descH + textPadY * 2.f + chromePad);
    }
    if (item.type == ItemType::Choice && item.showPreviewColor)
        height = 44.f;
    return height + std::max(0.f, item.extraHeight);
}

void TabbedOverlayScreen::setTheme(const nxui::Theme* t) {
    m_theme = t;
    if (!m_theme)
        return;

    setBaseColor(m_theme->panelBase.withAlpha(m_theme->mode == nxui::ThemeMode::Dark ? 0.95f : 0.96f));
    setBorderColor(m_theme->panelBorder.withAlpha(0.28f));
    setHighlightColor(m_theme->panelHighlight.withAlpha(0.08f));
    setLiquidGlassShade(m_theme->mode == nxui::ThemeMode::Dark ? 0.08f : -0.03f);
    invalidateBackdropCache();

    // Row widgets cache the colours they took from the theme (label/description
    // text, values), and they key that cache on the theme pointer. The menu
    // recolours one and the same Theme object in place, so those colours would
    // otherwise survive a theme switch: Theme Shop -> Sounds / Interface kept
    // black text over a black theme (or white on white). Drop the cache for
    // every tab, including the ones a custom layout renders itself, so the
    // settings-style tabs rebuild on next use.
    m_cachedTabContentWidgets.clear();
    m_cachedTabContentWidgets.resize(m_tabs.size());

    if (!usesCustomContentLayout() && isActive())
        rebuildContentItems();
}

void TabbedOverlayScreen::show() {
    if (m_active) return;
    DebugLog::log("[settings] show()");
    if (m_tabs.empty())
        warmup();
    m_active    = true;
    m_animating = true;
    m_showing   = true;
    m_animT     = 0.f;
    m_focusArea  = FocusArea::Tabs;
    m_tabIndex   = 0;
    if (m_preferredTabIndex >= 0 && !m_tabs.empty())
        m_tabIndex = std::clamp(m_preferredTabIndex, 0, (int)m_tabs.size() - 1);
    m_contentIdx = 0;
    m_scrollY    = 0.f;
    m_scrollTarget = 0.f;
    m_tabScrollY = 0.f;
    m_tabScrollTarget = 0.f;
    m_tabReveal.setImmediate(0.f);
    m_tabReveal.set(1.f, 0.24f, nxui::Easing::outCubic);
    m_dropdownOpen = false;
    m_dropdownClosing = false;
    m_dropdownRawIdx = -1;
    m_dropdownHover = 0;
    m_dropdownPreviewBase = 0;
    m_dropdownPreviewing = false;
    m_dropdownAnim.setImmediate(0.f);
    m_touchDirectControl = false;
    m_ignoreInitialTouchRelease = true;
    m_trackToastAnim.setImmediate(0.f);
    m_trackToastHold = 0.f;
    m_trackToastFading = false;
    m_contentSlideAnim.setImmediate(1.f);
    // Opening the panel already fades the content in via m_tabReveal; the
    // cascade is reserved for tab switches.
    m_contentStaggerT = kContentStaggerDone;
    m_tabAccentW.setImmediate(3.f);
    if (m_tabBar) rebuildTabBar();
    if (m_tabContent) rebuildContentItems();
    invalidateBackdropCache();

    setVisible(true);
    syncPanelState(0.f);
    setFocusable(true);
    setupActions();
    announceCurrentFocus();
}

void TabbedOverlayScreen::hide() {
    if (!m_active) return;
    DebugLog::log("[settings] hide()");
    if (m_tabRememberCb)
        m_tabRememberCb(m_tabIndex);
    if (m_closeSfxCb) m_closeSfxCb();
    closeDropdown(false);
    m_trackToastAnim.setImmediate(0.f);
    m_trackToastHold = 0.f;
    m_trackToastFading = false;
    m_animating = true;
    m_showing   = false;
    m_animT     = 0.f;

    setFocusable(false);
    clearActions();
}

TabbedOverlayScreen::DropdownGeom TabbedOverlayScreen::layoutDropdown(const nxui::Rect& cr) const {
    DropdownGeom geom;
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size() || m_dropdownRawIdx < 0)
        return geom;

    auto& items = m_tabs[m_tabIndex].items;
    if (m_dropdownRawIdx >= (int)items.size())
        return geom;

    auto& item = items[m_dropdownRawIdx];
    if (item.type != ItemType::Selector || item.options.empty())
        return geom;

    constexpr float kGap = 6.f;
    constexpr float kListPad = 16.f;
    constexpr float kEdgePad = 4.f;
    constexpr int kMaxVisible = 6;

    float rowY = cr.y + contentListTopPad() - m_scrollY;
    for (int i = 0; i < m_dropdownRawIdx; ++i)
        rowY += itemHeight(items[i], cr.width);
    float rowH = itemHeight(item, cr.width);

    geom.ctrlX = cr.x + cr.width * 0.40f;
    geom.ctrlW = cr.width * 0.60f;
    geom.optH = 46.f;

    int total = (int)item.options.size();
    float topLimit = cr.y + kEdgePad;
    float bottomLimit = cr.bottom() - kEdgePad;
    float spaceBelow = bottomLimit - (rowY + rowH + kGap);
    float spaceAbove = (rowY - kGap) - topLimit;
    float avail = std::max(0.f, bottomLimit - topLimit);

    auto heightFor = [&](int vis) {
        return (float)vis * geom.optH + kListPad;
    };

    int visible = std::min(total, kMaxVisible);
    float fitSpace = std::max(spaceBelow, spaceAbove);
    while (visible > 1 && heightFor(visible) > fitSpace + 0.5f)
        --visible;
    if (heightFor(visible) > avail + 0.5f)
        visible = std::max(1, (int)std::floor((avail - kListPad) / geom.optH));
    visible = std::clamp(visible, 1, std::min(total, kMaxVisible));

    geom.visible = visible;
    geom.listH = heightFor(visible);

    bool placeBelow = spaceBelow >= geom.listH || spaceBelow >= spaceAbove;
    geom.dy = placeBelow ? (rowY + rowH + kGap) : (rowY - geom.listH - kGap);
    if (geom.dy + geom.listH > bottomLimit)
        geom.dy = bottomLimit - geom.listH;
    if (geom.dy < topLimit)
        geom.dy = topLimit;

    geom.valid = true;
    return geom;
}

int TabbedOverlayScreen::dropdownVisibleCount(int optionCount) const {
    if (!m_dropdownOpen && !m_dropdownClosing)
        return std::min(optionCount, 6);
    if (m_dropdownVisible > 0)
        return std::min(optionCount, m_dropdownVisible);
    return std::min(optionCount, 6);
}

void TabbedOverlayScreen::openDropdown(int rawIdx) {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size())
        return;

    auto& items = m_tabs[m_tabIndex].items;
    if (rawIdx < 0 || rawIdx >= (int)items.size())
        return;

    auto& item = items[rawIdx];
    if (item.type != ItemType::Selector || item.options.empty())
        return;

    m_dropdownOpen = true;
    m_dropdownClosing = false;
    m_dropdownRawIdx = rawIdx;
    m_dropdownHover = std::clamp(item.intVal, 0, std::max(0, (int)item.options.size() - 1));
    m_dropdownPreviewBase = m_dropdownHover;
    m_dropdownPreviewing = item.previewDropdownHover;

    DropdownGeom geom = layoutDropdown(contentRect());
    int visible = geom.valid ? geom.visible : std::min((int)item.options.size(), 6);
    m_dropdownVisible = visible;
    m_dropdownVisualStart = (item.options.size() > (size_t)visible)
        ? (float)std::clamp(m_dropdownHover - visible / 2, 0, (int)item.options.size() - visible)
        : 0.f;
    m_dropdownAnim.set(1.f, 0.18f, nxui::Easing::outCubic);
}

void TabbedOverlayScreen::closeDropdown(bool animated) {
    if (m_dropdownPreviewing)
        restoreDropdownPreview();
    m_dropdownPreviewing = false;
    m_dropdownOpen = false;
    m_dropdownClosing = animated && m_dropdownRawIdx >= 0;
    if (animated && m_dropdownRawIdx >= 0) {
        m_dropdownAnim.set(0.f, 0.16f, nxui::Easing::outCubic);
    } else {
        m_dropdownClosing = false;
        m_dropdownRawIdx = -1;
        m_dropdownAnim.setImmediate(0.f);
    }
}

void TabbedOverlayScreen::setDropdownHover(int hover) {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size() || m_dropdownRawIdx < 0)
        return;
    auto& items = m_tabs[m_tabIndex].items;
    if (m_dropdownRawIdx >= (int)items.size())
        return;
    auto& item = items[m_dropdownRawIdx];
    if (item.type != ItemType::Selector || item.options.empty())
        return;
    const int count = (int)item.options.size();
    m_dropdownHover = std::clamp(hover, 0, count - 1);
    applyDropdownHoverPreview();
}

void TabbedOverlayScreen::applyDropdownHoverPreview() {
    if (!m_dropdownPreviewing || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()
        || m_dropdownRawIdx < 0)
        return;
    auto& items = m_tabs[m_tabIndex].items;
    if (m_dropdownRawIdx >= (int)items.size())
        return;
    auto& item = items[m_dropdownRawIdx];
    if (item.type != ItemType::Selector || item.options.empty())
        return;
    const int count = (int)item.options.size();
    item.intVal = std::clamp(m_dropdownHover, 0, count - 1);
    if (item.onPreview) item.onPreview(item);
    else if (item.onChange) item.onChange(item);
}

void TabbedOverlayScreen::restoreDropdownPreview() {
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size() || m_dropdownRawIdx < 0)
        return;
    auto& items = m_tabs[m_tabIndex].items;
    if (m_dropdownRawIdx >= (int)items.size())
        return;
    auto& item = items[m_dropdownRawIdx];
    if (item.type != ItemType::Selector || item.options.empty())
        return;
    const int count = (int)item.options.size();
    item.intVal = std::clamp(m_dropdownPreviewBase, 0, count - 1);
    m_dropdownHover = item.intVal;
    if (item.onPreview) item.onPreview(item);
    else if (item.onChange) item.onChange(item);
}

bool TabbedOverlayScreen::cycleFocusedSelector(int dir) {
    if (m_focusArea != FocusArea::Content || m_tabIndex < 0
        || m_tabIndex >= (int)m_tabs.size() || dir == 0)
        return false;
    const int rawIdx = rawIndexFromFocusable(m_contentIdx);
    auto& items = m_tabs[m_tabIndex].items;
    if (rawIdx < 0 || rawIdx >= (int)items.size())
        return false;
    auto& item = items[rawIdx];
    if (item.type != ItemType::Selector || !item.cycleOnLeftRight
        || item.options.empty() || !item.enabled)
        return false;
    const int count = (int)item.options.size();
    item.intVal = (std::clamp(item.intVal, 0, count - 1) + count + (dir > 0 ? 1 : -1)) % count;
    if (item.onChange) item.onChange(item);
    if (m_navSfxCb) m_navSfxCb();
    announceCurrentValue();
    return true;
}


float TabbedOverlayScreen::tabRailContentHeight() const {
    if (railUsesPeerSlots())
        return kTabRailInset * 2.f + kTabRowHeight * (float)topRailSlotCount();
    float height = kTabRailInset * 2.f + kTabRowHeight * (float)m_tabs.size();
    for (int i = 0; i < (int)m_tabs.size(); ++i)
        height += tabBranchExtraHeight(i);
    return height;
}

void TabbedOverlayScreen::activateTopRailSlot(int slot) {
    if (slot < 0 || slot >= (int)m_tabs.size())
        return;
    m_focusArea = FocusArea::Tabs;
    if (m_tabIndex != slot) {
        m_tabSwitchDir = (slot > m_tabIndex) ? 1 : -1;
        m_tabIndex = slot;
        m_contentIdx = 0;
        m_scrollY = 0.f;
        m_scrollTarget = 0.f;
        // Keep the tab rail static for L/R / shoulder flicks — no drop/fade/accent bounce.
        m_tabReveal.setImmediate(1.f);
        m_tabAccentW.setImmediate(3.f);
        m_contentSlideAnim.setImmediate(0.f);
        m_contentSlideAnim.set(1.f, 0.20f, nxui::Easing::outCubic);
        m_contentStaggerT = 0.f;
        closeDropdown(false);
        rebuildContentItems();
        ensureSelectedTabVisible();
    }
    onTabRailParentActivated(slot);
}

void TabbedOverlayScreen::rebuildTabBar() {
    m_tabBar->clearChildren();
    nxui::Rect tr = tabsRect();
    m_tabBar->setRect(tr);

    const bool topRail = useTopTabRail();
    const bool peerSlots = railUsesPeerSlots();
    const bool iconOnly = useIconOnlyTopTabs();
    const int slotCount = peerSlots ? topRailSlotCount() : (int)m_tabs.size();
    for (int i = 0; i < slotCount; ++i) {
        const std::string title = peerSlots ? topRailSlotTitle(i)
            : (i < (int)m_tabs.size() ? m_tabs[(size_t)i].name : std::string{});
        auto tabBox = std::make_shared<SettingsTabWidget>(title);
        tabBox->setTag(title);
        tabBox->setTopRail(topRail);
        tabBox->setIconOnly(iconOnly);
        tabBox->setIconFont(m_iconFont);
        tabBox->setGlyph(peerSlots ? topRailSlotGlyph(i)
            : (i < (int)m_tabs.size() ? m_tabs[(size_t)i].glyph : TabGlyph::None));
        m_tabBar->addChild(tabBox);
    }
    layoutTabChildren(tr);
}

void TabbedOverlayScreen::computeContentLayout(const nxui::Rect& cr,
                                               std::vector<ContentItemLayout>& out,
                                               float* outTotalHeight) const {
    out.clear();
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) {
        if (outTotalHeight) *outTotalHeight = 0.f;
        return;
    }

    const auto& items = m_tabs[m_tabIndex].items;
    const int n = static_cast<int>(items.size());
    out.resize(static_cast<std::size_t>(n));

    constexpr float kHalfColGap = 10.f;
    constexpr float kHalfRowGap = 8.f;
    const float fullW = std::max(0.f, cr.width - kContentCardInsetX * 2.f);
    const float halfW = std::max(0.f, (fullW - kHalfColGap) * 0.5f);

    float y = 0.f;
    int rowIdx = 0;
    for (int i = 0; i < n; ) {
        if (items[i].hidden) {
            out[i] = {};
            out[i].rowTop = y;
            out[i].rowIdx = rowIdx;
            ++i;
            continue;
        }

        if (items[i].wellGroup > 0) {
            const int group = items[i].wellGroup;
            int end = i;
            while (end + 1 < n && items[end + 1].wellGroup == group)
                ++end;
            constexpr float kWellPadX = 8.f;
            constexpr float kWellPadY = 6.f;
            constexpr float kWellGap = 8.f;
            y += kWellGap;
            y += kWellPadY;
            const float innerW = std::max(0.f, fullW - kWellPadX * 2.f);
            for (int k = i; k <= end; ++k) {
                if (items[k].hidden) {
                    out[k] = {};
                    out[k].rowTop = y;
                    out[k].rowIdx = rowIdx;
                    continue;
                }
                const float h = itemHeight(items[k], cr.width - kWellPadX * 2.f);
                out[k].rect = {cr.x + kContentCardInsetX + kWellPadX, y, innerW, h};
                out[k].rowTop = y;
                out[k].rowHeight = h;
                out[k].col = 0;
                out[k].cols = 1;
                out[k].rowIdx = rowIdx;
                y += h;
                ++rowIdx;
            }
            y += kWellPadY;
            y += kWellGap;
            i = end + 1;
            continue;
        }

        if (items[i].gridColumns >= 2) {
            const int cols = std::clamp(items[i].gridColumns, 2, 6);
            constexpr float kGridGap = 8.f;
            const float cellW = std::max(0.f,
                (fullW - kGridGap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
            int cursor = i;
            float rowCardH = 0.f;
            std::vector<int> rowItems;
            rowItems.reserve(static_cast<std::size_t>(cols));
            auto flushRow = [&]() {
                if (rowItems.empty())
                    return;
                const float cardH = std::max(0.f, rowCardH - contentRowShrink(items[rowItems.front()]));
                const float rowH = cardH + kHalfRowGap;
                for (int c = 0; c < static_cast<int>(rowItems.size()); ++c) {
                    const int idx = rowItems[static_cast<std::size_t>(c)];
                    out[idx].rect = {
                        cr.x + kContentCardInsetX + static_cast<float>(c) * (cellW + kGridGap),
                        y + kHalfRowGap * 0.5f, cellW, cardH};
                    out[idx].rowTop = y;
                    out[idx].rowHeight = rowH;
                    out[idx].col = c;
                    out[idx].cols = cols;
                    out[idx].rowIdx = rowIdx;
                }
                y += rowH;
                ++rowIdx;
                rowItems.clear();
                rowCardH = 0.f;
            };
            while (cursor < n) {
                if (items[cursor].hidden) {
                    out[cursor] = {};
                    out[cursor].rowTop = y;
                    out[cursor].rowIdx = rowIdx;
                    ++cursor;
                    continue;
                }
                if (items[cursor].gridColumns != items[i].gridColumns)
                    break;
                rowItems.push_back(cursor);
                rowCardH = std::max(rowCardH, itemHeight(items[cursor], cellW));
                ++cursor;
                if (static_cast<int>(rowItems.size()) >= cols)
                    flushRow();
            }
            flushRow();
            i = cursor;
            continue;
        }

        if (items[i].halfWidth) {
            int j = i + 1;
            while (j < n && items[j].hidden) {
                out[j] = {};
                out[j].rowTop = y;
                out[j].rowIdx = rowIdx;
                ++j;
            }
            const bool hasPair = (j < n && items[j].halfWidth);
            const float h0 = itemHeight(items[i], halfW);
            const float h1 = hasPair ? itemHeight(items[j], halfW) : 0.f;
            const float cardH = std::max(0.f, std::max(h0, h1) - contentRowShrink(items[i]));
            const float rowH = cardH + kHalfRowGap;

            out[i].rect = {cr.x + kContentCardInsetX, y + kHalfRowGap * 0.5f, halfW, cardH};
            out[i].rowTop = y;
            out[i].rowHeight = rowH;
            out[i].col = 0;
            out[i].cols = 2;
            out[i].rowIdx = rowIdx;

            if (hasPair) {
                out[j].rect = {cr.x + kContentCardInsetX + halfW + kHalfColGap,
                               y + kHalfRowGap * 0.5f, halfW, cardH};
                out[j].rowTop = y;
                out[j].rowHeight = rowH;
                out[j].col = 1;
                out[j].cols = 2;
                out[j].rowIdx = rowIdx;
                i = j + 1;
            } else {
                i = j;
            }
            y += rowH;
            ++rowIdx;
        } else {
            const float h = itemHeight(items[i], cr.width);
            const float insetY = contentRowInsetY(items[i]);
            const float cardH = std::max(0.f, h - contentRowShrink(items[i]));
            out[i].rect = {cr.x + kContentCardInsetX, y + insetY, fullW, cardH};
            out[i].rowTop = y;
            out[i].rowHeight = h;
            out[i].col = 0;
            out[i].cols = 1;
            out[i].rowIdx = rowIdx;
            y += h;
            ++rowIdx;
            ++i;
        }
    }

    if (outTotalHeight)
        *outTotalHeight = y;
}

void TabbedOverlayScreen::rebuildContentItems() {
    m_tabContent->clearChildren();
    nxui::Rect cr = contentRect();
    m_tabContent->setRect(cr);

    if (usesCustomContentLayout())
        return;

    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return;
    // Screens that build tabs after setTheme() can leave this cache at size 0
    // while m_tabs is already populated (Theme Shop Sounds/Interface path).
    if (m_cachedTabContentWidgets.size() != m_tabs.size())
        m_cachedTabContentWidgets.resize(m_tabs.size());
    ensureTabLoaded(m_tabIndex);
    auto& items = m_tabs[m_tabIndex].items;
    auto& cache = m_cachedTabContentWidgets[(size_t)m_tabIndex];

    if (cache.empty()) {
        cache.reserve(items.size());
        std::vector<ContentItemLayout> layout;
        computeContentLayout(cr, layout);
        for (int i = 0; i < (int)items.size(); ++i) {
            auto itemBox = makeItemWidget(items[i]);
            itemBox->setTag(items[i].label);
            nxui::Rect r = layout[i].rect;
            r.y += cr.y;
            itemBox->setRect(r);
            cache.push_back(itemBox);
        }
    }

    for (auto& itemBox : cache) {
        m_tabContent->addChild(itemBox);
    }
}

std::shared_ptr<nxui::Box> TabbedOverlayScreen::makeItemWidget(SettingItem& item) {
    settings::widgets::SettingWidgetContext ctx;
    ctx.font = &m_font;
    ctx.smallFont = &m_smallFont;
    ctx.iconFont = &m_iconFont;
    ctx.theme = &m_theme;
    auto content = settings::widgets::createSettingItemWidget(item, ctx);
    return std::make_shared<SettingsItemCard>(item, content);
}

void TabbedOverlayScreen::onRender(nxui::Renderer& ren) {
    if (!m_active && !m_animating)
        return;

    float opacity = visibilityProgress();
    nxui::Rect p = panelRect(scale());

    if (m_theme)
        m_focusCursor.setColor(m_theme->cursorNormal);
    m_focusCursor.setOpacity(opacity);

    if (m_tabBar) m_tabBar->setRect(tabsRect(p));
    if (m_tabContent) m_tabContent->setRect(contentRect(p));

    const float peek = backgroundPeekAmount();
    const float chrome = 1.f - peek;
    drawBackground(ren, p, opacity * 0.72f * chrome);

    if (opacity > 0.01f && chrome > 0.01f) {
        const nxui::Color panel = m_theme ? m_theme->panelBase : m_base;
        const nxui::Color border = m_theme
            ? m_theme->panelBorder
            : nxui::Color::white().withAlpha(0.18f);
        ren.drawRoundedRect({p.x, p.y + 7.f, p.width, p.height},
                            nxui::Color(0.f, 0.f, 0.f, 0.16f * opacity * chrome),
                            kPanelRadius);
        ren.drawRoundedRect(p, panel.withAlpha(0.98f * opacity * chrome), kPanelRadius);
        // Single quiet edge — nested tab/content boxes already frame the interior.
        ren.drawRoundedRectOutline(p, border.withAlpha(0.42f * opacity * chrome),
                                   kPanelRadius, 1.15f);
    }

    onContentRender(ren);

    if (ren.boxWireframeEnabled()) {
        syncDebugWireframeRects(p);
        if (m_tabBar) m_tabBar->render(ren);
        if (m_tabContent) m_tabContent->render(ren);
    }

    // Clip the focus ring to the rail / content / panel. Side-rail tabs can
    // scroll the selected row out of view; without a scissor the blue ring
    // keeps drawing above the dialog.
    ren.pushClipRect(focusCursorClipRect(p));
    m_focusCursor.render(ren);
    ren.popClipRect();
}

nxui::Rect TabbedOverlayScreen::focusCursorClipRect(const nxui::Rect& panel) const {
    if (m_focusArea == FocusArea::Tabs && !useTopTabRail())
        return tabsRect(panel);
    if (m_focusArea == FocusArea::Content)
        return contentRect(panel);
    return panel;
}

void TabbedOverlayScreen::onContentRender(nxui::Renderer& ren) {
    float opacity = visibilityProgress();
    nxui::Rect p = panelRect(scale());
    float textOp = m_showing ? opacity : opacity * opacity;
    const float peek = backgroundPeekAmount();
    const float chrome = 1.f - peek;
    // Tabs stay faintly readable so you can still see which page you are on.
    const float tabOp = textOp * (0.18f + 0.82f * chrome);

    ren.pushClipRect(p);
    drawOverlayHeader(ren, p, textOp * chrome);
    drawTabs(ren, p, tabOp);
    drawContent(ren, p, textOp);
    drawDropdown(ren, p, textOp);
    drawTrackChangedToast(ren, p, textOp);
    ren.popClipRect();
}

void TabbedOverlayScreen::syncDebugWireframeRects(const nxui::Rect& panel) {
    if (!m_tabBar || !m_tabContent) return;

    nxui::Rect tr = tabsRect(panel);
    nxui::Rect cr = contentRect(panel);

    m_tabBar->setRect(tr);
    layoutTabChildren(tr);

    m_tabContent->setRect(cr);
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return;

    auto& items = m_tabs[m_tabIndex].items;
    auto& itemChildren = m_tabContent->children();

    float slideT = std::clamp(m_contentSlideAnim.value(), 0.f, 1.f);
    float slideOffset = (1.f - slideT) * 24.f * (float)m_tabSwitchDir;

    std::vector<ContentItemLayout> layout;
    computeContentLayout(cr, layout);
    int n = std::min((int)itemChildren.size(), (int)items.size());
    for (int i = 0; i < n; ++i) {
        nxui::Rect r = layout[i].rect;
        r.y += cr.y - m_scrollY + slideOffset;
        itemChildren[i]->setRect(r);
    }
}

void TabbedOverlayScreen::drawBackground(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_theme || opacity <= 0.01f)
        return;

    nxui::Rect screen = {0.f, 0.f, (float)ren.width(), (float)ren.height()};
    nxui::Color scrim = nxui::Color::lerp(m_theme->background, nxui::Color::black(),
                                          m_theme->mode == nxui::ThemeMode::Dark ? 0.72f : 0.28f)
        .withAlpha((m_theme->mode == nxui::ThemeMode::Dark ? 0.14f : 0.10f) * opacity);

    ren.drawRect(screen, scrim);
}

void TabbedOverlayScreen::drawTabs(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_font || !m_theme || !m_tabBar) return;
    nxui::Rect tr = tabsRect(panel);
    auto* tabPanel = static_cast<nxui::GlassBox*>(m_tabBar.get());
    const bool topRail = useTopTabRail();

    tabPanel->setRect(tr);
    tabPanel->setOpacity(opacity);
    tabPanel->setCornerRadius(topRail ? 20.f : 24.f);
    tabPanel->setBorderWidth(0.f);
    tabPanel->setBaseColor(m_theme->panelBase.withAlpha(0.f));
    tabPanel->setBorderColor(m_theme->panelBorder.withAlpha(0.f));
    tabPanel->setHighlightColor(m_theme->panelHighlight.withAlpha(0.f));
    tabPanel->setPanelOpacity(1.f);

    auto& tabChildren = m_tabBar->children();
    float reveal = std::clamp(m_tabReveal.value(), 0.f, 1.f);
    float tabH = kTabRowHeight - kTabCardGap;
    float rowOpacity = opacity * reveal;
    float rowYOffset = (1.f - reveal) * 6.f;
    struct BranchDraw {
        int index = -1;
        nxui::Rect rect;
    };
    std::vector<BranchDraw> branchDraws;

    if (topRail) {
        const bool iconOnly = useIconOnlyTopTabs();
        const int focusSlot = topRailFocusIndex();
        layoutTabChildren(tr);
        for (int i = 0; i < (int)tabChildren.size() && i < topRailSlotCount(); ++i) {
            auto* tab = static_cast<SettingsTabWidget*>(tabChildren[i].get());
            nxui::Rect r = tab->rect();
            r.y += rowYOffset;
            tab->setRect(r);
            tab->setTopRail(true);
            tab->setIconOnly(iconOnly);
            tab->setIconFont(m_iconFont);
            tab->setGlyph(topRailSlotGlyph(i));
            tab->setOpacity(rowOpacity);
            tab->sync(topRailSlotTitle(i),
                      m_font,
                      m_theme,
                      i == focusSlot,
                      m_focusArea == FocusArea::Tabs && i == focusSlot,
                      m_uiTime,
                      m_tabAccentW.value());
        }
    } else if (railUsesPeerSlots()) {
        const int focusSlot = topRailFocusIndex();
        layoutTabChildren(tr);
        for (int i = 0; i < (int)tabChildren.size() && i < topRailSlotCount(); ++i) {
            auto* tab = static_cast<SettingsTabWidget*>(tabChildren[i].get());
            nxui::Rect r = tab->rect();
            r.y += rowYOffset;
            tab->setRect(r);
            tab->setTopRail(false);
            tab->setIconOnly(false);
            tab->setIconFont(m_iconFont);
            tab->setGlyph(topRailSlotGlyph(i));
            tab->setOpacity(rowOpacity);
            tab->sync(topRailSlotTitle(i),
                      m_font,
                      m_theme,
                      i == focusSlot,
                      m_focusArea == FocusArea::Tabs && i == focusSlot,
                      m_uiTime,
                      m_tabAccentW.value());
        }
    } else {
        float tabY = tr.y + kTabRailInset - m_tabScrollY;
        float tabW = std::max(0.f, tr.width - kTabRailInset * 2.f);

        for (int i = 0; i < (int)tabChildren.size() && i < (int)m_tabs.size(); ++i) {
            auto* tab = static_cast<SettingsTabWidget*>(tabChildren[i].get());
            tab->setTopRail(false);
            tab->setIconOnly(false);
            tab->setIconFont(m_iconFont);
            tab->setGlyph(i < (int)m_tabs.size() ? m_tabs[(size_t)i].glyph
                                                : TabbedOverlayScreen::TabGlyph::None);
            tab->setRect({tr.x + kTabRailInset, tabY + rowYOffset, tabW, tabH});
            tab->setOpacity(rowOpacity);
            const bool branchFocus = (i == m_tabIndex) && tabBranchConsumesFocus();
            // When a nested shop child owns focus, the parent is not the active tab.
            tab->sync(m_tabs[i].name,
                      m_font,
                      m_theme,
                      i == m_tabIndex && !branchFocus,
                      m_focusArea == FocusArea::Tabs && i == m_tabIndex && !branchFocus,
                      m_uiTime,
                      m_tabAccentW.value());
            tabY += tabH + kTabCardGap;
            const float extra = tabBranchExtraHeight(i);
            if (extra > 0.5f) {
                const float branchH = std::max(0.f, std::min(tabH, extra - kTabCardGap));
                branchDraws.push_back({
                    i,
                    {
                        tr.x + kTabRailInset,
                        tabY + rowYOffset,
                        tabW,
                        branchH
                    }
                });
                tabY += extra;
            }
        }
    }

    if (m_focusArea == FocusArea::Tabs) {
        const int focusSlot = (topRail || railUsesPeerSlots())
            ? topRailFocusIndex() : m_tabIndex;
        if (focusSlot >= 0 && focusSlot < (int)tabChildren.size()) {
            nxui::Rect focusRect = tabChildren[focusSlot]->rect().expanded(1.f);
            (void)tabFocusCursorRect(focusRect);
            m_focusCursor.moveTo(focusRect, 16.f, 0.08f);
        }
    }

    ren.pushClipRect(tr);
    m_tabBar->render(ren);
    for (const auto& branch : branchDraws)
        drawTabBranch(ren, branch.index, branch.rect, rowOpacity);

    // Hairline separators between tabs (same language as content dividers).
    if (m_theme && tabChildren.size() > 1) {
        const nxui::Color div = m_theme->panelBorder.withAlpha(
            (m_theme->mode == nxui::ThemeMode::Dark ? 0.16f : 0.12f) * rowOpacity);
        const int slotCount = (topRail || railUsesPeerSlots())
            ? std::min((int)tabChildren.size(), topRailSlotCount())
            : std::min((int)tabChildren.size(), (int)m_tabs.size());
        if (topRail) {
            for (int i = 0; i + 1 < slotCount; ++i) {
                const nxui::Rect a = tabChildren[i]->rect();
                const nxui::Rect b = tabChildren[i + 1]->rect();
                if (a.width <= 1.f || b.width <= 1.f)
                    continue;
                const float x = (a.right() + b.x) * 0.5f;
                const float y0 = a.y + 10.f;
                const float h = std::max(0.f, a.height - 20.f);
                if (h > 4.f)
                    ren.drawRect({x - 0.5f, y0, 1.f, h}, div);
            }
        } else if (railUsesPeerSlots()) {
            for (int i = 0; i + 1 < slotCount; ++i) {
                const nxui::Rect a = tabChildren[i]->rect();
                const nxui::Rect b = tabChildren[i + 1]->rect();
                if (a.width <= 1.f || b.width <= 1.f)
                    continue;
                const float y = (a.bottom() + b.y) * 0.5f;
                const float x0 = a.x + 14.f;
                const float w = std::max(0.f, a.width - 28.f);
                if (w > 8.f)
                    ren.drawRect({x0, y - 0.5f, w, 1.f}, div);
            }
        } else {
            // Visual peer rows: parent tabs + any legacy nested branch.
            std::vector<nxui::Rect> rows;
            rows.reserve((size_t)slotCount + branchDraws.size());
            for (int i = 0; i < slotCount; ++i) {
                const nxui::Rect a = tabChildren[i]->rect();
                if (a.width > 1.f)
                    rows.push_back(a);
                for (const auto& branch : branchDraws) {
                    if (branch.index == i && branch.rect.width > 1.f)
                        rows.push_back(branch.rect);
                }
            }
            for (size_t i = 0; i + 1 < rows.size(); ++i) {
                const nxui::Rect& a = rows[i];
                const nxui::Rect& b = rows[i + 1];
                const float y = (a.bottom() + b.y) * 0.5f;
                const float x0 = a.x + 14.f;
                const float w = std::max(0.f, a.width - 28.f);
                if (w > 8.f)
                    ren.drawRect({x0, y - 0.5f, w, 1.f}, div);
            }
        }
    }
    ren.popClipRect();

    if (topRail) {
        if (useIconOnlyTopTabs() && m_font && opacity > 0.01f)
            drawSelectedTabTitle(ren, tr, opacity);
        return;
    }

    const float totalHeight = tabRailContentHeight();
    const float maxScroll = std::max(0.f, totalHeight - tr.height);
    if (maxScroll > 0.f) {
        const float trackH = std::max(34.f, tr.height * tr.height / totalHeight);
        const float travel = std::max(0.f, tr.height - trackH - 16.f);
        const float thumbY = tr.y + 8.f + travel * std::clamp(m_tabScrollY / maxScroll, 0.f, 1.f);
        ren.drawRoundedRect({tr.right() - 7.f, thumbY, 3.f, trackH},
                            m_theme->cursorNormal.withAlpha(0.42f * opacity), 1.5f);
    }
}

void TabbedOverlayScreen::drawSelectedTabTitle(nxui::Renderer& ren,
                                               const nxui::Rect& tabsRect,
                                               float opacity) {
    if (!m_font || !m_theme || opacity < 0.01f)
        return;
    const std::string title = selectedOverlayTabTitle();
    if (title.empty())
        return;

    const float titleH = selectedTabTitleHeight();
    const float scale = 0.88f;
    const nxui::Vec2 ts = m_font->measure(title);
    const float tw = ts.x * scale;
    const float th = std::max(18.f, ts.y * scale);
    constexpr float kPillPadX = 28.f;
    constexpr float kPillH = 44.f;
    const float pillW = std::clamp(tw + kPillPadX * 2.f, 120.f,
                                   std::max(120.f, tabsRect.width));
    const float pillX = tabsRect.x + (tabsRect.width - pillW) * 0.5f;
    const float pillY = tabsRect.bottom() + std::max(6.f, (titleH - kPillH) * 0.42f);
    const nxui::Rect pill = {pillX, pillY, pillW, kPillH};

    ren.drawRoundedRect(pill, m_theme->panelBase.withAlpha(0.94f * opacity), 18.f);
    ren.drawRoundedRectOutline(pill, m_theme->cursorNormal.withAlpha(0.34f * opacity),
                               18.f, 1.1f);

    constexpr float kUnderlineReserve = 7.f;
    const float textBandH = std::max(th, pill.height - kUnderlineReserve);
    const float tx = pill.x + (pill.width - tw) * 0.5f;
    const float ty = pill.y + (textBandH - th) * 0.5f;
    ren.drawText(title, {tx, ty}, m_font,
                 m_theme->textPrimary.withAlpha(0.96f * opacity), scale);

    const float underlineW = std::max(28.f, pillW * 0.42f);
    ren.drawRoundedRect(
        {pill.x + (pill.width - underlineW) * 0.5f, pill.bottom() - 6.f,
         underlineW, 3.f},
        m_theme->cursorNormal.withAlpha(0.90f * opacity), 1.5f);
}

void TabbedOverlayScreen::drawContent(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_font || !m_smallFont || !m_theme) return;
    if (m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return;
    if (!m_tabContent) return;

    nxui::Rect cr = contentRect(panel);
    const float peek = backgroundPeekAmount();
    const float chrome = 1.f - peek;
    const float stickyH = contentStickyHeaderHeight();
    // Glass list sits under the sticky chips so they stay readable (not under glass).
    nxui::Rect listCr = cr;
    if (stickyH > 0.5f) {
        listCr.y += stickyH;
        listCr.height = std::max(0.f, listCr.height - stickyH);
    }
    auto* contentPanel = static_cast<nxui::GlassBox*>(m_tabContent.get());
    contentPanel->setRect(listCr);
    contentPanel->setOpacity(opacity);
    contentPanel->setCornerRadius(26.f);
    contentPanel->setBorderWidth(chrome > 0.01f ? 1.f : 0.f);
    contentPanel->setBaseColor(m_theme->panelBase.withAlpha(
        (m_theme->mode == nxui::ThemeMode::Dark ? 0.94f : 0.96f) * chrome));
    contentPanel->setBorderColor(m_theme->panelBorder.withAlpha(0.12f * chrome));
    contentPanel->setHighlightColor(m_theme->panelHighlight.withAlpha(0.05f * chrome));
    contentPanel->setPanelOpacity(chrome);

    if (usesCustomContentLayout()) {
        contentPanel->setRect(cr);
        contentPanel->render(ren);
        ren.pushClipRect(cr);
        drawCustomContent(ren, panel, cr, opacity);
        ren.popClipRect();
        return;
    }

    auto& items = m_tabs[m_tabIndex].items;
    auto& itemChildren = m_tabContent->children();
    int focusedRawIdx = (contentItemFocusActive() && focusableCount() > 0)
        ? rawIndexFromFocusable(m_contentIdx) : -1;

    const float reveal = opacity * std::clamp(m_tabReveal.value(), 0.f, 1.f);

    std::vector<ContentItemLayout> layout;
    computeContentLayout(cr, layout);
    const float baseY = cr.y + 16.f + stickyH - m_scrollY;
    int visibleRank = 0;
    int lastVisibleRowIdx = -1;
    int n = std::min((int)itemChildren.size(), (int)items.size());
    struct DividerLine {
        float y = 0.f;
        float x = 0.f;
        float w = 0.f;
        float a = 1.f;
    };
    std::vector<DividerLine> dividers;
    dividers.reserve((size_t)std::max(0, n));

    for (int i = 0; i < n; ++i) {
        if (items[i].hidden || layout[i].rowHeight <= 0.f) {
            items[i].contentFocused = false;
            itemChildren[i]->setVisible(false);
            continue;
        }
        nxui::Rect itemRect = layout[i].rect;
        itemRect.y += baseY;
        bool visible = itemRect.bottom() >= cr.y - 8.f && itemRect.y <= cr.bottom() + 8.f;
        const bool selected = (i == focusedRawIdx);
        items[i].contentFocused = selected;

        itemChildren[i]->setVisible(visible);
        if (!visible) {
            continue;
        }

        // Rows cascade in one after another, top to bottom. Items sharing a
        // 2-column row share the same cascade rank so pairs enter together.
        if (layout[i].rowIdx != lastVisibleRowIdx) {
            lastVisibleRowIdx = layout[i].rowIdx;
            ++visibleRank;
        }
        const int rank = std::max(0, visibleRank - 1);
        const float rowT = std::clamp(
            (m_contentStaggerT - (float)rank * kRowStaggerDelay) / kRowRevealDur,
            0.f, 1.f);
        const float rowEase = nxui::Easing::outCubic(rowT);

        itemRect.y += (1.f - rowEase) * 18.f * (float)m_tabSwitchDir;
        float rowOpacity = reveal * rowEase;
        if (!selected) {
            // Tile Size preview keeps the size grid readable while chrome peeks.
            // Full peek used to leave siblings at 68%; doubled and capped at 100%.
            if (peek > 0.01f && items[i].peekRetainSiblings)
                rowOpacity *= std::min(1.f, 2.f * (0.68f + 0.32f * chrome));
            else
                rowOpacity *= chrome;
        }

        itemChildren[i]->setRect(itemRect);
        itemChildren[i]->setOpacity(rowOpacity);

        auto* card = static_cast<SettingsItemCard*>(itemChildren[i].get());
        // Dual-button action rows (Select + ×): suppress the full-row card
        // highlight so L/R focus on the buttons themselves stays readable.
        const bool multiButton = selected
            && items[i].type == ItemType::Action
            && items[i].hasExtraActions();
        card->sync(m_theme, multiButton ? false : selected, rowOpacity);

        // Hairline between list rows (not under decks / wells / sections / half-width).
        // Shared wells keep a hairline between their own rows.
        if (items[i].wellGroup > 0) {
            int next = i + 1;
            while (next < n && items[next].hidden)
                ++next;
            if (next < n && items[next].wellGroup == items[i].wellGroup) {
                dividers.push_back({
                    itemRect.bottom() + 0.5f,
                    itemRect.x + 8.f,
                    std::max(0.f, itemRect.width - 16.f),
                    rowOpacity
                });
            }
        } else if (!isListChromeFree(items[i].type) && !items[i].gridCell() && !items[i].recessedWell) {
            int next = i + 1;
            while (next < n && items[next].hidden)
                ++next;
            if (next < n && !isListChromeFree(items[next].type) && !items[next].gridCell()
                && !items[next].recessedWell && items[next].wellGroup <= 0) {
                dividers.push_back({
                    itemRect.bottom() + 0.5f,
                    itemRect.x + 8.f,
                    std::max(0.f, itemRect.width - 16.f),
                    rowOpacity
                });
            }
        }

        if (selected) {
            if (multiButton) {
                const nxui::Rect& hit = items[i].actionButtonFocus == 1
                    ? items[i].secondaryHit
                    : (items[i].actionButtonFocus == 2 ? items[i].tertiaryHit
                                                       : items[i].primaryHit);
                if (hit.width > 1.f && hit.height > 1.f)
                    m_focusCursor.moveTo(hit.expanded(3.f), 12.f, 0.08f);
                else
                    m_focusCursor.moveTo(itemChildren[i]->rect().expanded(1.f), 14.f, 0.08f);
            } else {
                const float r = items[i].gridCell() ? 14.f
                    : (items[i].type == ItemType::Section ? 14.f : 12.f);
                m_focusCursor.moveTo(itemChildren[i]->rect().expanded(1.f), r, 0.08f);
            }
        }
    }

    ren.pushClipRect(listCr);
    // Paint the list sheet first. GlassBox::render would fill the sheet again
    // and cover a well drawn before it.
    if (contentPanel->isVisible() && contentPanel->opacity() > 0.f) {
        const nxui::Rect sheet = contentPanel->rect();
        const float sheetOp = contentPanel->opacity() * contentPanel->panelOpacity();
        const float sheetRadius = contentPanel->cornerRadius();
        const nxui::Color sheetBase = contentPanel->baseColor();
        ren.drawRoundedRect(sheet, sheetBase.withAlpha(sheetBase.a * sheetOp), sheetRadius);
        const nxui::Rect sheetInner = sheet.shrunk(1.f);
        ren.drawRoundedRect(sheetInner,
                            sheetBase.withAlpha(sheetBase.a * 0.25f * sheetOp),
                            std::max(0.f, sheetRadius - 1.f));
        const nxui::Color sheetHi = contentPanel->highlightColor();
        if (sheetHi.a > 0.01f) {
            ren.drawRoundedRectOutline(sheetInner,
                                       sheetHi.withAlpha(sheetHi.a * 0.45f * sheetOp),
                                       std::max(0.f, sheetRadius - 1.f), 1.f);
        }
        if (contentPanel->borderWidth() > 0.f) {
            const nxui::Color sheetBorder = contentPanel->borderColor();
            ren.drawRoundedRectOutline(sheet,
                                       sheetBorder.withAlpha(sheetBorder.a * sheetOp),
                                       sheetRadius, contentPanel->borderWidth());
        }
    }
    if (m_theme) {
        const bool dark = m_theme->mode == nxui::ThemeMode::Dark;
        const nxui::Color well = nxui::Color::lerp(
            m_theme->panelBase,
            dark ? nxui::Color::black()
                 : nxui::Color(0.52f, 0.55f, 0.62f, 1.f),
            dark ? 0.24f : 0.20f);
        const nxui::Color wellBorder = m_theme->panelBorder.withAlpha(dark ? 0.24f : 0.16f);
        for (int i = 0; i < n; ++i) {
            if (items[i].hidden || items[i].wellGroup <= 0 || layout[i].rowHeight <= 0.f)
                continue;
            if (i > 0 && items[i - 1].wellGroup == items[i].wellGroup && !items[i - 1].hidden)
                continue;
            const int group = items[i].wellGroup;
            float top = 0.f;
            float bottom = 0.f;
            float wellAlpha = 0.f;
            bool any = false;
            for (int k = i; k < n && items[k].wellGroup == group; ++k) {
                if (items[k].hidden || layout[k].rowHeight <= 0.f)
                    continue;
                nxui::Rect r = layout[k].rect;
                r.y += baseY;
                if (itemChildren[k]->isVisible())
                    r = itemChildren[k]->rect();
                if (!any) {
                    top = r.y;
                    bottom = r.bottom();
                    any = true;
                } else {
                    top = std::min(top, r.y);
                    bottom = std::max(bottom, r.bottom());
                }
                wellAlpha = std::max(wellAlpha, itemChildren[k]->opacity());
            }
            if (!any || wellAlpha <= 0.01f)
                continue;
            constexpr float kWellPadX = 8.f;
            constexpr float kWellPadY = 6.f;
            const nxui::Rect wellRect{
                cr.x + kContentCardInsetX,
                top - kWellPadY,
                std::max(0.f, cr.width - kContentCardInsetX * 2.f),
                (bottom - top) + kWellPadY * 2.f
            };
            ren.drawRoundedRect(wellRect, well.withAlpha((dark ? 0.80f : 0.84f) * wellAlpha), 18.f);
            ren.drawRoundedRectOutline(wellRect, wellBorder.withAlpha(wellBorder.a * wellAlpha),
                                       18.f, 1.f);
        }
    }
    for (auto& child : m_tabContent->children())
        child->render(ren);
    if (m_theme) {
        const nxui::Color div = m_theme->panelBorder.withAlpha(
            (m_theme->mode == nxui::ThemeMode::Dark ? 0.16f : 0.12f));
        for (const auto& d : dividers) {
            if (d.w <= 1.f || d.a <= 0.01f)
                continue;
            ren.drawRect({d.x, d.y, d.w, 1.f}, div.withAlpha(div.a * d.a * chrome));
        }
    }
    ren.popClipRect();

    // Sticky chips above the glass list (full opacity — not peek-dimmed).
    if (stickyH > 0.5f)
        drawContentStickyHeader(ren, cr, opacity);

    float totalH = contentTotalHeight() + contentListTopPad();
    const float viewH = std::max(1.f, cr.height - stickyH);
    if (totalH > viewH + 1.f) {
        float maxScroll = std::max(1.f, totalH - viewH + 20.f);
        float trackH = std::max(42.f, viewH * std::clamp(viewH / totalH, 0.12f, 1.f));
        float trackX = cr.right() - 8.f;
        float trackY = cr.y + 16.f + stickyH;
        float trackAreaH = std::max(1.f, viewH - 32.f);
        float thumbY = trackY + (trackAreaH - trackH) * std::clamp(m_scrollY / maxScroll, 0.f, 1.f);
        nxui::Rect rail = {trackX, trackY, 3.f, trackAreaH};
        nxui::Rect thumb = {trackX - 0.5f, thumbY, 4.f, trackH};
        ren.drawRoundedRect(rail, m_theme->panelBorder.withAlpha(0.16f * opacity * chrome), 1.5f);
        ren.drawRoundedRect(thumb, m_theme->cursorNormal.withAlpha(0.46f * opacity * chrome), 2.f);
    }
}

void TabbedOverlayScreen::drawDropdown(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_theme || !m_smallFont || m_tabIndex < 0 || m_tabIndex >= (int)m_tabs.size()) return;

    float open = m_dropdownAnim.value();
    if (open <= 0.01f) return;

    auto& items = m_tabs[m_tabIndex].items;
    if (m_dropdownRawIdx < 0 || m_dropdownRawIdx >= (int)items.size()) return;
    auto& item = items[m_dropdownRawIdx];
    if (item.type != ItemType::Selector || item.options.empty()) return;

    nxui::Rect cr = contentRect(panel);
    DropdownGeom geom = layoutDropdown(cr);
    if (!geom.valid) return;

    int total = (int)item.options.size();
    int visible = geom.visible;
    float optH = geom.optH;
    float listH = geom.listH;
    float ctrlX = geom.ctrlX;
    float ctrlW = geom.ctrlW;
    float dy = geom.dy;
    m_dropdownVisible = visible;

    float visualStart = 0.f;
    if (total > visible)
        visualStart = std::clamp(m_dropdownVisualStart, 0.f, (float)(total - visible));
    int start = std::clamp((int)std::floor(visualStart), 0, std::max(0, total - visible));
    float rowOffset = (float)start - visualStart;

    float scale = 0.965f + 0.035f * open;
    float w = ctrlW * scale;
    float h = listH * scale;
    float dx = ctrlX + (ctrlW - w) * 0.5f;
    float fy = dy + (listH - h) * 0.5f + (1.f - open) * 8.f;

    nxui::Rect pop = { dx, fy, w, h };

    float a = opacity * open;
    nxui::Color bg = m_theme->mode == nxui::ThemeMode::Dark
        ? nxui::Color::lerp(m_theme->panelBase, nxui::Color(0.055f, 0.060f, 0.075f, 1.f), 0.36f).withAlpha(0.95f * a)
        : nxui::Color::lerp(m_theme->panelBase, nxui::Color(0.98f, 0.985f, 1.f, 1.f), 0.30f).withAlpha(0.96f * a);
    float radius = 15.f;

    nxui::Rect contact = pop;
    contact.y += 6.f;
    ren.drawRoundedRect(contact.expanded(3.f), nxui::Color::black().withAlpha(0.12f * a), radius + 3.f);
    ren.drawRoundedRect(pop.expanded(1.f), m_theme->panelHighlight.withAlpha(0.08f * a), radius + 1.f);
    ren.drawRoundedRect(pop, bg, radius);
    ren.drawRoundedRectOutline(pop,
                               m_theme->panelBorder.withAlpha(0.70f * a),
                               radius, 1.4f);
    ren.drawRoundedRectOutline(pop.shrunk(2.f),
                               m_theme->panelHighlight.withAlpha(0.10f * a),
                               std::max(0.f, radius - 2.f), 1.f);

    nxui::Rect listClip = pop.shrunk(6.f);
    ren.pushClipRect(listClip);

    for (int i = 0; i < visible + 1; ++i) {
        int idx = start + i;
        if (idx < 0 || idx >= total)
            continue;
        float rowReveal = std::clamp((open - i * 0.025f) / 0.25f, 0.f, 1.f);
        float ry = listClip.y + 3.f + (rowOffset + (float)i) * optH + (1.f - rowReveal) * 5.f;
        nxui::Rect rr = { listClip.x + 3.f, ry, listClip.width - 6.f, optH - 2.f };
        if (rr.bottom() < listClip.y || rr.y > listClip.bottom())
            continue;

        bool hovered = idx == m_dropdownHover;
        bool active = idx == item.intVal;
        float rowAlpha = a * rowReveal;
        if (active) {
            ren.drawRoundedRect(rr,
                                m_theme->panelHighlight.withAlpha(0.065f * rowAlpha),
                                10.f);
            ren.drawRoundedRectOutline(rr.shrunk(1.f),
                                       m_theme->panelHighlight.withAlpha(0.075f * rowAlpha),
                                       9.f,
                                       1.f);
        }
        if (hovered) {
            float pulse = 0.9f + 0.1f * (std::sin(m_uiTime * 5.2f) * 0.5f + 0.5f);
            nxui::Color hi = m_theme->cursorNormal.withAlpha(0.20f * pulse * rowAlpha);
            ren.drawRoundedRect(rr, hi, 10.f);
            ren.drawRoundedRectOutline(rr,
                                       m_theme->cursorNormal.withAlpha(0.42f * rowAlpha),
                                       10.f,
                                       1.2f);
            if (m_dropdownOpen)
                m_focusCursor.moveTo(rr.shrunk(0.5f), 10.f, 0.08f);
        }

        nxui::Color tc = active ? m_theme->textPrimary : m_theme->textSecondary;
        std::string displayText = item.options[idx];
        float maxWidth = std::max(0.f, rr.width - 16.f);
        if (!displayText.empty()) {
            nxui::Vec2 tsz = m_smallFont->measure(displayText);
            if (tsz.x > maxWidth) {
                std::string ellipsis = "...";
                while (!displayText.empty()) {
                    displayText.pop_back();
                    tsz = m_smallFont->measure(displayText + ellipsis);
                    if (tsz.x <= maxWidth || displayText.empty())
                        break;
                }
                displayText += ellipsis;
            }
        }
        nxui::Vec2 tsz = m_smallFont->measure(displayText);
        float tx = rr.x + 14.f;
        float ty = rr.y + (rr.height - tsz.y * 0.84f) * 0.5f;
        ren.drawText(displayText, {tx, ty}, m_smallFont, tc.withAlpha(rowAlpha), 0.84f);
    }

    ren.popClipRect();

    if (total > visible) {
        float railH = std::max(1.f, pop.height - 24.f);
        float thumbH = std::max(24.f, railH * ((float)visible / (float)total));
        float maxStart = (float)std::max(1, total - visible);
        float thumbY = pop.y + 12.f + (railH - thumbH) * (visualStart / maxStart);
        nxui::Rect rail = {pop.right() - 10.f, pop.y + 12.f, 3.f, railH};
        nxui::Rect thumb = {pop.right() - 10.5f, thumbY, 4.f, thumbH};
        ren.drawRoundedRect(rail, m_theme->panelBorder.withAlpha(0.22f * a), 1.5f);
        ren.drawRoundedRect(thumb, m_theme->cursorNormal.withAlpha(0.56f * a), 2.f);
    }
}

void TabbedOverlayScreen::drawTrackChangedToast(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_smallFont || !m_theme) return;
    float t = m_trackToastAnim.value();
    if (t <= 0.01f || m_toastText.empty()) return;

    std::string displayText = m_toastText;
    float maxTextWidth = 420.f - 40.f;
    nxui::Vec2 tsz = m_smallFont->measure(displayText);
    if (tsz.x * 0.78f > maxTextWidth) {
        while (!displayText.empty() && m_smallFont->measure(displayText + "...").x * 0.78f > maxTextWidth)
            displayText.pop_back();
        displayText += "...";
        tsz = m_smallFont->measure(displayText);
    }

    float textWidth = std::min(maxTextWidth, tsz.x * 0.78f);
    float scale = 0.96f + 0.04f * t;
    float w = std::clamp(textWidth + 40.f, 220.f, 420.f) * scale;
    float h = 40.f * scale;
    float x = panel.right() - 24.f - w;
    float y = panel.y + 18.f;
    nxui::Rect r = {x, y, w, h};

    nxui::Color bg = (m_theme->mode == nxui::ThemeMode::Dark)
        ? nxui::Color(0.10f, 0.14f, 0.20f, 0.92f * t * opacity)
        : nxui::Color(0.90f, 0.95f, 1.00f, 0.94f * t * opacity);
    nxui::Color bd = m_theme->cursorNormal.withAlpha(0.65f * t * opacity);

    ren.drawRoundedRect(r, bg, 10.f);
    ren.drawRoundedRectOutline(r, bd, 10.f, 1.5f);

    float tx = r.x + 12.f;
    float ty = r.y + (r.height - tsz.y * 0.72f) * 0.5f;
    ren.drawText(displayText, {tx, ty}, m_smallFont, m_theme->textPrimary.withAlpha(t * opacity), 0.78f);
}
