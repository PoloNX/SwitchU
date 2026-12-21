#pragma once
#include "SidebarAnimation.hpp"
#include "core/SideRail.hpp"
#include "widgets/AdaptiveIconLoad.hpp"
#include "widgets/AppletButton.hpp"
#include <nxui/core/Texture.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/Theme.hpp>
#include <nxui/widgets/Widget.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class SidebarManager {
public:
    struct Actions {
        std::function<void()> onAlbum;
        std::function<void()> onMiiEditor;
        std::function<void()> onControllers;
        std::function<void()> onSleep;
        std::function<void()> onSettings;
        std::function<void()> onMiiverse;
        std::function<void(std::uint64_t titleId)> onTitle;
    };

    struct ButtonSlotMeta {
        /// Index in the 5-slot rail array (not the compact button list index).
        int slotIndex = 0;
        switchu::siderail::SlotKind kind = switchu::siderail::SlotKind::Empty;
        switchu::siderail::SystemId systemId = switchu::siderail::SystemId::Album;
        std::uint64_t titleId = 0;

        bool isSystem() const { return kind == switchu::siderail::SlotKind::System; }
        bool isTitle() const { return kind == switchu::siderail::SlotKind::Title; }
    };

    void build(nxui::GpuDevice& gpu, nxui::Renderer& ren,
               const std::string& assetsBase, const Actions& actions);

    void setState(const switchu::siderail::State& state);
    const switchu::siderail::State& state() const { return m_state; }

    /// Title-pin chrome icon (set after async icon load).
    /// contrastMask: Adaptive icon contrast twin (nullptr = no adapt for this face).
    void setTitleIcon(std::uint64_t titleId, nxui::Texture* texture,
                      nxui::Texture* contrastMask = nullptr);
    /// Custom SGDB/local face for a system button (nullptr restores pack glyph).
    void setSystemIcon(switchu::siderail::SystemId id, nxui::Texture* texture);

    void reloadAssets(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                      const std::string& assetsBase,
                      const std::string& customIconsBase = std::string(),
                      const std::string& iconPackId = std::string());
    void invalidateAssetsCache();

    void update(float dt, nxui::Widget* focusedWidget);

    // Logical canvas size (1280x720 landscape, 720x1280 portrait). Column
    // placement uses these instead of hardcoded FB dimensions.
    void setCanvasSize(float width, float height);

    // The dynamic-line HOME layout turns the two side columns into one
    // horizontal control strip between the profile bar and the applications.
    // Pass animate=false to snap (e.g. splash handoff / return from title).
    void setDynamicLineLayout(bool enabled, bool animate = true);
    /// Center left/right strip groups inside these X ranges (single-row HUD).
    /// Pass leftMax<=leftMin to fall back to legacy fixed anchors.
    void setDynamicLineGutters(float leftMinX, float leftMaxX,
                               float rightMinX, float rightMaxX);
    void setDynamicLineDownAction(std::function<void()> action);
    void setDynamicLineUpTarget(nxui::Widget* target);
    void setDynamicLineProfileTarget(nxui::Widget* profile);

    /// During move mode: render empty rail holes so they are drop targets.
    void setShowEmptySlots(bool show);
    /// Set the empties flag without rebuilding (pair with setState).
    void setShowEmptySlotsFlag(bool show) { m_showEmptySlots = show; }
    bool showEmptySlots() const { return m_showEmptySlots; }
    bool assetsLoaded() const { return m_assetsLoaded; }

    void applyTheme(const nxui::Theme& theme);
    // Colour icon contrast adapt: follow HOME chrome while a single-row hero
    // is on screen (same light/dark flip as the rest of the UI).
    void setColourIconContrast(bool enabled);
    bool colourIconContrast() const { return m_colourContrastAdapt; }
    // Photoshop-style HSL adjust baked into colour glyphs on the next reload.
    void setIconHslAdjust(const switchu::icons::HslAdjust& adj);
    const switchu::icons::HslAdjust& iconHslAdjust() const { return m_hslAdjust; }

    std::vector<std::shared_ptr<AppletButton>>& leftButtons()  { return m_leftButtons; }
    std::vector<std::shared_ptr<AppletButton>>& rightButtons() { return m_rightButtons; }
    const std::vector<std::shared_ptr<AppletButton>>& leftButtons() const  { return m_leftButtons; }
    const std::vector<std::shared_ptr<AppletButton>>& rightButtons() const { return m_rightButtons; }

    const ButtonSlotMeta* leftButtonMeta(std::size_t index) const;
    const ButtonSlotMeta* rightButtonMeta(std::size_t index) const;

    AppletButton* findButtonForSystem(switchu::siderail::SystemId id) const;
    AppletButton* findButtonForTitle(std::uint64_t titleId) const;
    AppletButton* findButtonForSlot(int side, int slotIndex) const;
    void setTitleLabel(std::uint64_t titleId, const std::string& label);
    nxui::Texture* systemIcon(switchu::siderail::SystemId id);
    /// Fire the stored rail action for a system id (works even when hidden).
    void invokeSystem(switchu::siderail::SystemId id);
    /// Absolute canvas rect for a logical slot (matches arrangeButtonLayouts).
    /// Prefer this for edit-ghost targeting — live button widgets can be mid-rebuild.
    nxui::Rect slotScreenRect(int side, int slotIndex) const;

    AppletButton*  albumButton()    const { return m_albumButton; }
    nxui::Widget*  settingsButton() const { return m_settingsButton; }
    nxui::Widget*  themeShopButton() const { return m_themeShopButton; }

private:
    void rebuildButtons(const Actions& actions);
    void arrangeButtonLayouts(bool animate);
    float stackTotalHeight(int occupied, float btnSize, float gap) const;
    /// Single-row strip metrics. Landscape centers each group in its HUD
    /// gutter. Portrait sits under the HUD and centers each group in its half.
    void dynamicStripLayout(int leftShown, int rightShown,
                            float& btn, float& gap, float& stripY,
                            float& leftGroupX, float& rightGroupX) const;
    std::function<void()> systemAction(switchu::siderail::SystemId id,
                                       const Actions& actions) const;

    void loadAssets(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                    const std::string& assetsBase,
                    const std::string& customIconsBase,
                    const std::string& iconPackId);
    void tryLoadAnimation(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                          const std::string& webpPath, AppletButton* button,
                          nxui::Texture* staticIcon);

    // Chrome glide for a layout flip: each side button travels from its grid
    // column to the single-row strip (and back) on the same easing/duration as
    // the tile morph, so the buttons never snap ahead of the icons.
    struct ButtonGlide {
        AppletButton* button  = nullptr;
        nxui::Rect    from{};
        nxui::Rect    to{};
        float         elapsed = 0.f;
        float         delay   = 0.f;
        bool          active  = false;
    };
    void glideButtonTo(AppletButton* button, const nxui::Rect& target,
                       float delay);
    void updateButtonGlides(float dt);

    switchu::siderail::State m_state = switchu::siderail::makeDefaultState();
    Actions m_storedActions{};
    bool m_buttonsBuilt = false;

    std::vector<nxui::Texture> m_icons;
    // White×alpha twins for colour glyphs (empty/invalid when icon is mono).
    std::vector<nxui::Texture> m_iconContrastMasks;
    std::vector<float> m_iconMeanLumas;
    std::array<bool, static_cast<std::size_t>(switchu::siderail::SystemId::Count)> m_iconAdaptive{};
    bool m_colourContrastAdapt = true;
    switchu::icons::HslAdjust m_hslAdjust;
    std::vector<std::shared_ptr<AppletButton>> m_leftButtons;
    std::vector<std::shared_ptr<AppletButton>> m_rightButtons;
    std::vector<ButtonSlotMeta> m_leftMeta;
    std::vector<ButtonSlotMeta> m_rightMeta;
    AppletButton*  m_albumButton    = nullptr;
    nxui::Widget*  m_settingsButton = nullptr;
    nxui::Widget*  m_themeShopButton = nullptr;

    struct AnimEntry {
        SidebarAnimation anim;
        AppletButton*    button    = nullptr;
        nxui::Texture*   staticTex = nullptr;
    };
    std::vector<AnimEntry> m_anims;
    std::vector<ButtonGlide> m_buttonGlides;
    // The first arrangement (boot / first build) snaps into place; only later
    // layout flips glide.
    bool m_layoutArranged = false;
    std::string m_loadedAssetsBase;
    std::string m_loadedCustomIconsBase;
    std::string m_loadedIconPackId;
    bool m_assetsLoaded = false;
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;
    bool m_dynamicLine = false;
    bool m_showEmptySlots = false;
    float m_dynLeftMinX = -1.f;
    float m_dynLeftMaxX = -1.f;
    float m_dynRightMinX = -1.f;
    float m_dynRightMaxX = -1.f;
};