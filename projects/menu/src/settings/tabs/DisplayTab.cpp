#include "TabBuilders.hpp"
#include "screen_fit.hpp"
#include "smi_commands.hpp"
#include <nxui/core/I18n.hpp>
#include <switch.h>
#include <algorithm>

SettingsScreen::Tab settings::tabs::DisplayTab::build(SettingsScreen& screen) {
    using Tab = SettingsScreen::Tab;
    using SettingItem = SettingsScreen::SettingItem;
    using ItemType = SettingsScreen::ItemType;
    auto& i18n = nxui::I18n::instance();
    Tab t;
    t.name = i18n.tr("settings.tabs.display", "Display");

    {
        SettingItem it; it.label = i18n.tr("settings.display.brightness", "Brightness"); it.type = ItemType::Slider;
        float val = 0.5f;
        lblLoadCurrentSetting();
        if (R_FAILED(lblGetBrightnessSettingAppliedToBacklight(&val)))
            lblGetCurrentBrightnessSetting(&val);
        it.floatVal = val;
        it.anim01 = std::clamp(val, 0.f, 1.f);
        it.onChange = [](SettingItem& self) {
            // Library-applet lbl Apply is unreliable; daemon owns the panel.
            switchu::menu::smi_cmd::setBrightness(self.floatVal);
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.display.auto_brightness", "Auto-Brightness"); it.type = ItemType::Toggle;
        it.description = i18n.tr("settings.display.auto_brightness_desc", "Adjust brightness automatically based on ambient light.");
        bool val = false;
        lblIsAutoBrightnessControlEnabled(&val);
        it.boolVal = val;
        it.anim01 = val ? 1.f : 0.f;
        it.onChange = [](SettingItem& self) {
            if (self.boolVal)
                lblEnableAutoBrightnessControl();
            else
                lblDisableAutoBrightnessControl();
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.display.burn_in", "Screen Burn-In Reduction"); it.type = ItemType::Toggle;
        it.description = i18n.tr("settings.display.burn_in_desc", "Reduce screen burn-in during long usage.");
        bool val = false;
        SetSysBacklightSettings bl{};
        if (R_SUCCEEDED(setsysGetBacklightSettings(&bl)))
            val = (bl.auto_brightness_flags & 1) != 0;
        it.boolVal = val;
        it.anim01 = val ? 1.f : 0.f;
        it.onChange = [](SettingItem& self) {
            SetSysBacklightSettings bl{};
            if (R_SUCCEEDED(setsysGetBacklightSettings(&bl))) {
                if (self.boolVal)
                    bl.auto_brightness_flags |= 1;
                else
                    bl.auto_brightness_flags &= ~1u;
                setsysSetBacklightSettings(&bl);
            }
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.audio.tv_resolution", "TV Resolution"); it.type = ItemType::Selector;
        it.description = i18n.tr("settings.audio.tv_resolution_desc", "Adjust HDMI resolution. Auto uses recommended value.");
        it.options = {
            i18n.tr("common.auto", "Auto"),
            i18n.tr("settings.audio.res_720p", "720p"),
            i18n.tr("settings.audio.res_1080p", "1080p")
        };
        SetSysTvSettings tv{};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv)))
            it.intVal = std::clamp((int)tv.tv_resolution, 0, 2);
        it.onChange = [](SettingItem& self) {
            SetSysTvSettings tv{};
            if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
                tv.tv_resolution = (s32)self.intVal;
                setsysSetTvSettings(&tv);
            }
            // TV settings only apply docked — pass Console so a stale handheld
            // appletGetOperationMode() cache cannot no-op the resize (#214).
            switchu::menu::applyScreenUnderscan(
                static_cast<int>(AppletOperationMode_Console));
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.audio.hdmi_rgb_range", "HDMI RGB Range"); it.type = ItemType::Selector;
        it.description = i18n.tr("settings.audio.hdmi_rgb_range_desc", "Full for PC monitors, Limited for most TVs.");
        it.options = {
            i18n.tr("common.auto", "Auto"),
            i18n.tr("settings.audio.full", "Full"),
            i18n.tr("settings.audio.limited", "Limited")
        };
        SetSysTvSettings tv{};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv)))
            it.intVal = std::clamp((int)tv.rgb_range, 0, 2);
        it.onChange = [](SettingItem& self) {
            SetSysTvSettings tv{};
            if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
                tv.rgb_range = (s32)self.intVal;
                setsysSetTvSettings(&tv);
            }
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.display.tv_screen_size", "TV Screen Size"); it.type = ItemType::Slider;
        it.description = i18n.tr("settings.display.tv_screen_size_desc", "Adjust overscan so the full image is visible.");
        // The slider spans 80%..100% in 1% steps: 21 positions, 20 steps.
        constexpr u32 kMinUnderscan = 80;
        constexpr u32 kMaxUnderscan = 100;
        constexpr u32 kUnderscanRange = kMaxUnderscan - kMinUnderscan;
        u32 underscan = kMaxUnderscan;
        SetSysTvSettings tv{};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv)))
            underscan = std::clamp(tv.underscan, kMinUnderscan, kMaxUnderscan);
        it.floatVal = static_cast<float>(underscan - kMinUnderscan) / static_cast<float>(kUnderscanRange);
        it.anim01 = std::clamp(it.floatVal, 0.f, 1.f);
        it.sliderSteps = static_cast<int>(kUnderscanRange);
        it.onChange = [=](SettingItem& self) {
            const u32 percent = kMinUnderscan
                + std::clamp(static_cast<u32>(self.floatVal * static_cast<float>(kUnderscanRange) + 0.5f),
                             0u, kUnderscanRange);
            SetSysTvSettings tv{};
            if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
                tv.underscan = percent;
                setsysSetTvSettings(&tv);
            }
            // Resize layer + display magnification live (stock Adjust Screen
            // Size). Force Console — TV Screen Size is meaningless handheld,
            // and the library-applet mode cache is often stuck there (#214).
            switchu::menu::applyScreenUnderscan(
                static_cast<int>(AppletOperationMode_Console));
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.display.album_storage", "Primary Album Storage"); it.type = ItemType::Selector;
        it.description = i18n.tr("settings.display.album_storage_desc", "Where screenshots and videos are saved.");
        it.options = {
            i18n.tr("settings.display.album_sd", "SD Card"),
            i18n.tr("settings.display.album_nand", "NAND")
        };
        SetSysPrimaryAlbumStorage storage = SetSysPrimaryAlbumStorage_SdCard;
        setsysGetPrimaryAlbumStorage(&storage);
        it.intVal = (storage == SetSysPrimaryAlbumStorage_SdCard) ? 0 : 1;
        it.onChange = [](SettingItem& self) {
            SetSysPrimaryAlbumStorage s = (self.intVal == 0)
                ? SetSysPrimaryAlbumStorage_SdCard
                : SetSysPrimaryAlbumStorage_Nand;
            setsysSetPrimaryAlbumStorage(s);
        };
        t.items.push_back(std::move(it));
    }

    // UI Wireframe kept as a field/callback for debug builds; no Config
    // developer flag exists, so hide the setting from the Display list.

    {
        SettingItem it;
        it.label = i18n.tr("settings.display.performance", "Performance Boost");
        it.description = i18n.tr("settings.display.performance_desc",
            "Off matches original art pacing. High adds adaptive frame pacing with full neighbor warming. Balanced also trims background art for steadier scrolling.");
        it.type = ItemType::Selector;
        it.options = {
            i18n.tr("settings.display.performance_off", "Off"),
            i18n.tr("settings.display.performance_high", "High"),
            i18n.tr("settings.display.performance_balanced", "Balanced"),
        };
        it.intVal = std::clamp(screen.m_uiPerformanceMode, 0, 2);
        it.onChange = [&screen](SettingItem& self) {
            const int mode = std::clamp(self.intVal, 0, 2);
            if (mode == screen.m_uiPerformanceMode)
                return;
            screen.m_uiPerformanceMode = mode;
            if (screen.m_uiPerformanceModeCb)
                screen.m_uiPerformanceModeCb(mode);
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it;
        it.label = i18n.tr("settings.display.orientation", "HOME Orientation");
        it.description = i18n.tr("settings.display.orientation_desc",
            "Rotate the HOME menu. Useful for TATE or Flip-Grip setups.");
        it.type = ItemType::Selector;
        it.options = {
            i18n.tr("settings.display.cycle_landscape", "Landscape"),
            i18n.tr("settings.display.cycle_rot90", "Portrait (90°)"),
            i18n.tr("settings.display.cycle_rot180", "Landscape Flipped (180°)"),
            i18n.tr("settings.display.cycle_rot270", "Portrait Flipped (270°)"),
        };
        it.intVal = std::clamp(static_cast<int>(screen.m_homeOrientation), 0, 3);
        it.onChange = [&screen](SettingItem& self) {
            const auto orient = static_cast<HomeOrientation>(
                std::clamp(self.intVal, 0, 3));
            if (orient == screen.m_homeOrientation)
                return;
            screen.m_homeOrientation = orient;
            screen.m_homeOrientationCycle = sanitizeHomeOrientationCycle(
                screen.m_homeOrientationCycle,
                screen.m_homeOrientation,
                screen.m_homeOrientationButton);
            if (screen.m_homeOrientationCb)
                screen.m_homeOrientationCb(orient);
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it;
        it.label = i18n.tr("settings.display.orientation_button", "HOME Orientation Button");
        it.description = i18n.tr("settings.display.orientation_button_desc",
            "Cycle orientation button next to Change View on HOME.");
        it.type = ItemType::Toggle;
        it.boolVal = screen.m_homeOrientationButton;
        it.anim01 = it.boolVal ? 1.f : 0.f;
        it.onChange = [&screen](SettingItem& self) {
            screen.m_homeOrientationButton = self.boolVal;
            screen.m_homeOrientationCycle = sanitizeHomeOrientationCycle(
                screen.m_homeOrientationCycle,
                screen.m_homeOrientation,
                screen.m_homeOrientationButton);
            if (screen.m_homeOrientationButtonCb)
                screen.m_homeOrientationButtonCb(self.boolVal);
            // No rebuild: indented cycle rows stay put and onUpdate enables them
            // (same pattern as SteamGridDB artwork children).
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it;
        it.label = i18n.tr("settings.display.page_arrows", "Page arrows");
        it.description = i18n.tr("settings.display.page_arrows_desc",
            "Show the arrows beside HOME pages. ZL/ZR still turn pages.");
        it.type = ItemType::Toggle;
        it.boolVal = screen.m_showPageArrows;
        it.anim01 = it.boolVal ? 1.f : 0.f;
        it.onChange = [&screen](SettingItem& self) {
            screen.m_showPageArrows = self.boolVal;
            if (screen.m_showPageArrowsCb)
                screen.m_showPageArrowsCb(self.boolVal);
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it;
        it.label = i18n.tr("settings.display.separate_portrait_layout",
                           "Separate Portrait Layout");
        it.description = i18n.tr(
            "settings.display.separate_portrait_layout_desc",
            "Organize HOME tiles independently in portrait.");
        it.type = ItemType::Toggle;
        it.boolVal = screen.m_separatePortraitLayout;
        it.anim01 = it.boolVal ? 1.f : 0.f;
        it.onChange = [&screen](SettingItem& self) {
            screen.m_separatePortraitLayout = self.boolVal;
            if (screen.m_separatePortraitLayoutCb)
                screen.m_separatePortraitLayoutCb(self.boolVal);
        };
        t.items.push_back(std::move(it));
    }

    auto addCycleToggle = [&](HomeOrientation orient, const char* key,
                              const char* fallback) {
        SettingItem it;
        it.label = i18n.tr(key, fallback);
        it.type = ItemType::Toggle;
        it.indentLevel = 1;
        it.enabled = screen.m_homeOrientationButton;
        const bool on = homeOrientationCycleIncludes(
            screen.m_homeOrientationCycle, orient);
        it.boolVal = on;
        it.anim01 = on ? 1.f : 0.f;
        it.onChange = [&screen, orient](SettingItem& self) {
            if (!screen.m_homeOrientationButton)
                return;
            std::uint8_t mask = screen.m_homeOrientationCycle;
            const std::uint8_t bit = homeOrientationBit(orient);
            if (self.boolVal)
                mask |= bit;
            else
                mask = static_cast<std::uint8_t>(mask & ~bit);
            mask = sanitizeHomeOrientationCycle(
                mask, screen.m_homeOrientation, true);
            screen.m_homeOrientationCycle = mask;
            // Reflect sanitize forcing bits back on.
            self.boolVal = homeOrientationCycleIncludes(mask, orient);
            self.anim01 = self.boolVal ? 1.f : 0.f;
            if (screen.m_homeOrientationCycleCb)
                screen.m_homeOrientationCycleCb(mask);
        };
        t.items.push_back(std::move(it));
    };

    addCycleToggle(HomeOrientation::Landscape0,
                   "settings.display.cycle_landscape", "Landscape");
    addCycleToggle(HomeOrientation::Rot90,
                   "settings.display.cycle_rot90", "Portrait (90°)");
    addCycleToggle(HomeOrientation::Rot180,
                   "settings.display.cycle_rot180", "Landscape Flipped (180°)");
    addCycleToggle(HomeOrientation::Rot270,
                   "settings.display.cycle_rot270", "Portrait Flipped (270°)");

    // Live-enable indented cycle rows when the parent toggle changes — no tab
    // rebuild, so scroll/focus stay put (including early exit from Settings).
    t.onUpdate = [](SettingsScreen::Tab& current, TabbedOverlayScreen& base) {
        auto& owner = static_cast<SettingsScreen&>(base);
        // … orientation selector, orientation button, then 4 cycle toggles.
        if (current.items.size() < 6)
            return;
        for (std::size_t i = current.items.size() - 4; i < current.items.size(); ++i) {
            current.items[i].enabled = owner.m_homeOrientationButton;
            current.items[i].indentLevel = 1;
            const auto orient = static_cast<HomeOrientation>(
                static_cast<int>(i - (current.items.size() - 4)));
            const bool on = homeOrientationCycleIncludes(
                owner.m_homeOrientationCycle, orient);
            current.items[i].boolVal = on;
            current.items[i].anim01 = on ? 1.f : 0.f;
        }
        (void)base;
    };

    return t;
}
