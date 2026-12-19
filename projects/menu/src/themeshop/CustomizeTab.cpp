#include "ThemeShopTabBuilders.hpp"

#include "ThemeCustomize.hpp"

#include <nxui/core/I18n.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace themeshop::tabs {

ThemeShopScreen::Tab CustomizeTab::build(ThemeShopScreen& screen) {
    using Slot = themeshop::customize::WallpaperSlot;
    constexpr std::uint32_t kIconImage = 0xE3F4;
    constexpr std::uint32_t kIconEdit = 0xE3C9;
    constexpr std::uint32_t kIconDelete = 0xE872;
    constexpr float kThumbSize = 64.f;

    auto applyWallpaperChips = [](ThemeShopScreen::SettingItem& row, bool canEdit, bool canClear) {
        row.primaryIconCp = kIconImage;
        row.buttonLabel = "Select";
        row.tertiaryIconCp = kIconEdit;
        row.tertiaryButtonLabel = "Edit";
        row.tertiaryEnabled = canEdit;
        row.secondaryIconCp = kIconDelete;
        row.secondaryButtonLabel = "Clear";
        row.secondaryEnabled = canClear;
    };

    auto appendWallpaperRow = [&](ThemeShopScreen::Tab& t,
                                  const std::string& label,
                                  const std::string& desc,
                                  Slot slot,
                                  nxui::Texture* thumb,
                                  bool hasArt) {
        using SettingItem = ThemeShopScreen::SettingItem;
        using ItemType = ThemeShopScreen::ItemType;

        SettingItem row;
        row.label = label;
        row.description = desc;
        row.type = ItemType::Action;
        row.showPreviewThumb = true;
        row.previewThumbSize = kThumbSize;
        row.previewThumb = thumb;
        row.extraHeight = 4.f;
        row.compactRow = true;
        // Edit: any preview (custom or inherited). Clear: only owned custom art.
        applyWallpaperChips(row, thumb != nullptr, hasArt);
        row.onChange = [&screen, slot](SettingItem&) {
            if (screen.m_customizeWallpaperSelectCb)
                screen.m_customizeWallpaperSelectCb(static_cast<int>(slot));
        };
        row.onTertiary = [&screen, slot](SettingItem&) {
            if (screen.m_customizeWallpaperAdjustCb)
                screen.m_customizeWallpaperAdjustCb(static_cast<int>(slot));
        };
        row.onSecondary = [&screen, slot](SettingItem&) {
            if (screen.m_customizeWallpaperClearCb)
                screen.m_customizeWallpaperClearCb(static_cast<int>(slot));
        };
        t.items.push_back(std::move(row));
    };

    using Tab = ThemeShopScreen::Tab;
    using SettingItem = ThemeShopScreen::SettingItem;
    using ItemType = ThemeShopScreen::ItemType;
    auto& i18n = nxui::I18n::instance();

    Tab t;
    t.name = i18n.tr("themeshop.tabs.customize", "Customize");
    t.glyph = ThemeShopScreen::TabGlyph::Customize;

    // Sub-pages ("Wallpaper & Font" / "Palette") are sticky chips above the
    // list; ZL/ZR flip them like Themes shelf pages.
    const bool backgroundPage = screen.m_customizePage == 0;

    if (backgroundPage) {
        {
            SettingItem it;
            it.label = i18n.tr("themeshop.customize.override_background",
                               "Override current theme");
            it.description = i18n.tr(
                "themeshop.customize.override_background_desc",
                "Use your wallpapers on top of the active theme. Applying a theme turns this off.");
            it.type = ItemType::Toggle;
            it.boolVal = screen.m_customizeBackgroundOverride;
            it.anim01 = it.boolVal ? 1.f : 0.f;
            it.onChange = [&screen](SettingItem& self) {
                screen.m_customizeBackgroundOverride = self.boolVal;
                if (screen.m_customizeBackgroundOverrideCb)
                    screen.m_customizeBackgroundOverrideCb(self.boolVal);
            };
            t.items.push_back(std::move(it));
        }

        {
            SettingItem sec;
            sec.type = ItemType::Section;
            sec.label = i18n.tr("themeshop.customize.wallpaper", "Wallpaper");
            t.items.push_back(std::move(sec));
        }

        appendWallpaperRow(
            t,
            i18n.tr("themeshop.customize.home_landscape", "Homescreen (Landscape)"),
            i18n.tr("themeshop.customize.home_landscape_desc",
                    "Master wallpaper. Other slots inherit until customized."),
            Slot::HomeLandscape,
            screen.m_customizeThumbs[0],
            screen.m_customizeHasImage[0]);
        appendWallpaperRow(
            t,
            i18n.tr("themeshop.customize.home_portrait", "Homescreen (Portrait)"),
            i18n.tr("themeshop.customize.home_portrait_desc",
                    "Inherits Homescreen Landscape when empty."),
            Slot::HomePortrait,
            screen.m_customizeThumbs[1],
            screen.m_customizeHasImage[1]);
        appendWallpaperRow(
            t,
            i18n.tr("themeshop.customize.lock_landscape", "Lockscreen (Landscape)"),
            i18n.tr("themeshop.customize.lock_landscape_desc",
                    "Inherits Homescreen Landscape when empty."),
            Slot::LockLandscape,
            screen.m_customizeThumbs[2],
            screen.m_customizeHasImage[2]);
        appendWallpaperRow(
            t,
            i18n.tr("themeshop.customize.lock_portrait", "Lockscreen (Portrait)"),
            i18n.tr("themeshop.customize.lock_portrait_desc",
                    "Inherits Lock Landscape, then Homescreen."),
            Slot::LockPortrait,
            screen.m_customizeThumbs[3],
            screen.m_customizeHasImage[3]);

        {
            SettingItem it;
            it.label = i18n.tr("themeshop.customize.ui_font", "UI Font");
            it.description = i18n.tr(
                "themeshop.customize.ui_font_desc",
                "HOME menus and labels. Empty follows the active theme.");
            it.type = ItemType::Selector;
            it.options = screen.m_customizeFontLabels;
            if (it.options.empty())
                it.options = { i18n.tr("themeshop.customize.font_theme", "Theme default") };
            it.intVal = std::clamp(screen.m_customizeFontIndex, 0,
                                   std::max(0, (int)it.options.size() - 1));
            it.onChange = [&screen](SettingItem& self) {
                screen.m_customizeFontIndex = std::clamp(
                    self.intVal, 0, std::max(0, (int)screen.m_customizeFontIds.size() - 1));
                if (screen.m_customizeUiFontCb && !screen.m_customizeFontIds.empty()) {
                    const std::string& id =
                        screen.m_customizeFontIds[(size_t)screen.m_customizeFontIndex];
                    screen.m_customizeUiFontCb(id, id);
                }
            };
            t.items.push_back(std::move(it));
        }
    } else {
        {
            SettingItem it;
            it.label = i18n.tr("themeshop.customize.override_palette",
                               "Override current theme");
            it.description = i18n.tr(
                "themeshop.customize.override_palette_desc",
                "Use your colors and light/dark on top of the active theme. Applying a theme turns this off.");
            it.type = ItemType::Toggle;
            it.boolVal = screen.m_customizePaletteOverride;
            it.anim01 = it.boolVal ? 1.f : 0.f;
            it.onChange = [&screen](SettingItem& self) {
                screen.m_customizePaletteOverride = self.boolVal;
                if (screen.m_customizePaletteOverrideCb)
                    screen.m_customizePaletteOverrideCb(self.boolVal);
            };
            t.items.push_back(std::move(it));
        }

        {
            SettingItem it;
            it.label = i18n.tr("themeshop.customize.theme_mode", "Theme mode");
            it.description = i18n.tr(
                "themeshop.customize.theme_mode_desc",
                "Light or dark chrome for your custom palette.");
            it.type = ItemType::Selector;
            it.options = {
                i18n.tr("themeshop.customize.mode_dark", "Dark"),
                i18n.tr("themeshop.customize.mode_light", "Light"),
            };
            it.intVal = screen.m_customizeModeIndex ? 1 : 0;
            it.onChange = [&screen](SettingItem& self) {
                screen.m_customizeModeIndex = self.intVal ? 1 : 0;
                if (screen.m_customizeModeCb)
                    screen.m_customizeModeCb(screen.m_customizeModeIndex);
            };
            t.items.push_back(std::move(it));
        }

        {
            SettingItem sec;
            sec.type = ItemType::Section;
            sec.label = i18n.tr("themeshop.customize.palette", "Colors");
            t.items.push_back(std::move(sec));
        }

        auto resolveHsl = [](const ThemeColorSet& c, int index,
                             float& h, float& s, float& l) {
            switch (std::clamp(index, 0, 4)) {
            case 0:
                if (c.cursorH >= 0.f && c.cursorS >= 0.f && c.cursorL >= 0.f) {
                    h = c.cursorH; s = c.cursorS; l = c.cursorL;
                } else {
                    h = c.accentH; s = c.accentS; l = c.accentL;
                }
                break;
            case 1: h = c.accentH; s = c.accentS; l = c.accentL; break;
            case 2: h = c.bgH; s = c.bgS; l = c.bgL; break;
            case 3: h = c.bgAccH; s = c.bgAccS; l = c.bgAccL; break;
            default: h = c.shapeH; s = c.shapeS; l = c.shapeL; break;
            }
        };
        auto hexFor = [&](int index) {
            float h = 0.f, s = 0.f, l = 0.f;
            resolveHsl(screen.m_customizePalette, index, h, s, l);
            const nxui::Color col = nxui::Color::fromHSL(h, s, l, 1.f);
            char buf[16];
            std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                          (int)std::lround(std::clamp(col.r, 0.f, 1.f) * 255.f),
                          (int)std::lround(std::clamp(col.g, 0.f, 1.f) * 255.f),
                          (int)std::lround(std::clamp(col.b, 0.f, 1.f) * 255.f));
            return std::string(buf);
        };

        struct ColorRow {
            const char* key;
            const char* fallback;
            const char* descKey;
            const char* descFb;
        };
        const ColorRow rows[5] = {
            {"themeshop.customize.color_cursor", "Cursor",
             "themeshop.customize.color_cursor_desc", "Focus ring and selection."},
            {"themeshop.customize.color_accent", "Accent",
             "themeshop.customize.color_accent_desc", "Highlights and accents."},
            {"themeshop.customize.color_background", "Background",
             "themeshop.customize.color_background_desc", "Main panel background."},
            {"themeshop.customize.color_bg_accent", "Background Accent",
             "themeshop.customize.color_bg_accent_desc", "Secondary background tint."},
            {"themeshop.customize.color_shapes", "Shapes",
             "themeshop.customize.color_shapes_desc", "Animated background shapes."},
        };

        for (int i = 0; i < 5; ++i) {
            float h = 0.f, s = 0.f, l = 0.f;
            resolveHsl(screen.m_customizePalette, i, h, s, l);

            SettingItem row;
            row.label = i18n.tr(rows[i].key, rows[i].fallback);
            row.description = hexFor(i) + "  ·  "
                + i18n.tr(rows[i].descKey, rows[i].descFb);
            row.type = ItemType::Action;
            row.showPreviewColor = true;
            row.previewThumbSize = kThumbSize;
            row.previewColor = nxui::Color::fromHSL(h, s, l, 1.f);
            row.extraHeight = 4.f;
            row.compactRow = true;
            row.primaryIconCp = kIconEdit;
            row.buttonLabel = "Edit";
            row.onChange = [&screen, i](SettingItem&) {
                if (screen.m_customizePaletteAdjustCb)
                    screen.m_customizePaletteAdjustCb(i);
            };
            t.items.push_back(std::move(row));
        }

        {
            SettingItem it;
            it.label = i18n.tr("themeshop.customize.reset_palette", "Reset palette");
            it.description = i18n.tr(
                "themeshop.customize.reset_palette_desc",
                "Clear saved colors and use the active theme.");
            it.type = ItemType::Action;
            it.onChange = [&screen](SettingItem&) {
                if (screen.m_customizePaletteResetCb)
                    screen.m_customizePaletteResetCb();
            };
            t.items.push_back(std::move(it));
        }
    }

    t.onUpdate = [&screen](Tab&, TabbedOverlayScreen&) {
        // Thumbs / override flags refresh when the app pushes state.
        (void)screen;
    };

    return t;
}

} // namespace themeshop::tabs
