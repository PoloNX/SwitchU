#pragma once
#include <nxui/core/Types.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/Theme.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/widgets/Widget.hpp>
#include "widgets/SelectionCursor.hpp"
#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <algorithm>

class OverlayDialog;

namespace settings::tabs {
class SystemTab;
class AudioTab;
class DisplayTab;
class InternetTab;
class ControllersTab;
class BluetoothTab;
class SleepTab;
class ThemeShopInstalledTab;
class ThemeShopCommunityTab;
class AboutTab;
}

class TabbedOverlayScreen : public nxui::GlassWidget {
public:
    friend class settings::tabs::SystemTab;

    enum class ScreenMode {
        Settings,
        ThemeShop,
        GameOptions,
        FolderOptions,
    };

    explicit TabbedOverlayScreen(ScreenMode mode = ScreenMode::Settings);
    virtual ~TabbedOverlayScreen();

    void setFont(nxui::Font* f)      { m_font = f; }
    void setSmallFont(nxui::Font* f)  { m_smallFont = f; }
    // Material Icons (or similar) for Settings / Theme Shop tab glyphs.
    void setIconFont(nxui::Font* f)  { m_iconFont = f; }
    void setTheme(const nxui::Theme* t);
    void setInstantCursorMotion(bool instant) { m_focusCursor.setInstantMotion(instant); }
    // Logical canvas (1280×720 landscape, 720×1280 portrait). Settings /
    // Game/Folder options use a top tab rail + full-width pages when portrait.
    void setCanvasSize(float width, float height);

    // Tab glyphs: portrait icon-only rail, and landscape icon+label side rail.
    enum class TabGlyph : std::uint8_t {
        None = 0,
        System,
        Accessibility,
        Storage,
        Audio,
        Display,
        Internet,
        SteamGridDb,
        Controllers,
        Bluetooth,
        Sleep,
        About,
        // Theme Shop rail (peer icons, including shop slots).
        Themes,
        ThemeShop,
        ThemeIcons,
        IconShop,
        Sounds,
        Interface,
        LockScreen,
        Customize,
        // Two stacked wide bars (Material view_agenda) — tile footprint picker.
        TileSize,
        // Material folder — multi-folder title membership.
        Folders,
    };

    // When iconFont is set, draws a Material Icon codepoint; else line-art fallback.
    static void drawTabGlyph(nxui::Renderer& ren,
                             TabGlyph glyph,
                             nxui::Vec2 center,
                             const nxui::Color& color,
                             float scale,
                             nxui::Font* iconFont = nullptr);
    static std::uint32_t tabGlyphCodepoint(TabGlyph glyph);

    virtual void show();
    void hide();
    bool isActive() const { return m_active || m_animating; }
    /// Applied on the next show() (clamped to tab count). -1 = start at tab 0.
    void setPreferredTabIndex(int index) { m_preferredTabIndex = index; }
    int currentTabIndex() const { return m_tabIndex; }
    /// Fired from hide() with the last active tab (for remember-position).
    void onTabRemember(std::function<void(int)> cb) { m_tabRememberCb = std::move(cb); }
    /// Content-column band for the in-window legend (~chip height + air).
    virtual float overlayFooterHeight() const { return 36.f; }
    /// Animated panel footer band (legend lives here).
    nxui::Rect footerRect() const;
    float overlayInnerPad() const { return kInnerPad; }
    bool isFullyVisible() const { return m_active && !m_animating; }

    void rebuildCurrentTab();
    void refreshCurrentTabWidgets(); // place: keeps the other tabs loaded and the in-flight loaders untouched.
    void handleTouch(nxui::Input& input);
    void warmup();

    struct DialogButtonDef {
        std::string label;
        std::function<void()> onPress;
    };
    using DialogRequestCb = std::function<void(const std::string& title,
                                               const std::string& msg,
                                               std::vector<DialogButtonDef> buttons)>;
    void onDialogRequest(DialogRequestCb cb) { m_dialogRequestCb = std::move(cb); }
    void requestDialog(const std::string& title, const std::string& msg,
                       std::vector<DialogButtonDef> buttons);

    struct DateTimeEditorValue {
        int year = 2000;
        int month = 1;
        int day = 1;
        int hour = 0;
        int minute = 0;
    };
    using DateTimeCommitCb = std::function<bool(const DateTimeEditorValue&)>;
    using DateTimeEditorRequestCb =
        std::function<void(const DateTimeEditorValue&, DateTimeCommitCb)>;
    void onDateTimeEditorRequest(DateTimeEditorRequestCb cb) {
        m_dateTimeEditorRequestCb = std::move(cb);
    }
    void requestDateTimeEditor(const DateTimeEditorValue& initial,
                               DateTimeCommitCb onCommit);
    void requestToast(const std::string& msg, float holdSeconds = 2.5f);

    using TimezoneSelectCb = std::function<void(const std::string& zone)>;
    using TimezoneSearchCb = std::function<void()>;
    using TimezonePickerRequestCb = std::function<void(
        const std::vector<std::string>& zones,
        int selectedIndex,
        TimezoneSelectCb onSelect,
        TimezoneSearchCb onSearch)>;
    void onTimezonePickerRequest(TimezonePickerRequestCb cb) {
        m_timezonePickerRequestCb = std::move(cb);
    }
    void requestTimezonePicker(const std::vector<std::string>& zones,
                               int selectedIndex,
                               TimezoneSelectCb onSelect,
                               TimezoneSearchCb onSearch);

    using TextEntryAcceptCb = std::function<void(const std::string&)>;
    using TextEntryRequestCb = std::function<void(const std::string& title,
                                                  const std::string& guide,
                                                  const std::string& initial,
                                                  int maxLength,
                                                  TextEntryAcceptCb onAccept)>;
    void onTextEntryRequest(TextEntryRequestCb cb) { m_textEntryRequestCb = std::move(cb); }
    void requestTextEntry(const std::string& title, const std::string& guide,
                          const std::string& initial, int maxLength,
                          TextEntryAcceptCb onAccept);

    using BoolCb = std::function<void(bool)>;
    using FloatCb = std::function<void(float)>;
    using IntCb = std::function<void(int)>;
    using VoidCb = std::function<void()>;
    using StringCb = std::function<void(const std::string&)>;
    using AccessibilityStructuredCb = std::function<void(const std::string& context,
                                                         const std::string& position,
                                                         const std::string& summary,
                                                         bool forceRepeat,
                                                         bool forceContext)>;
    void onNavigateSfx(VoidCb cb)        { m_navSfxCb = std::move(cb); }
    void onActivateSfx(VoidCb cb)        { m_activateSfxCb = std::move(cb); }
    void onCloseSfx(VoidCb cb)           { m_closeSfxCb = std::move(cb); }
    void onToggleSfx(BoolCb cb)          { m_toggleSfxCb = std::move(cb); }
    void onSliderSfx(BoolCb cb)          { m_sliderSfxCb = std::move(cb); }
    void onClosed(VoidCb cb)             { m_closedCb = std::move(cb); }
    void onAccessibilityAnnouncement(StringCb cb) { m_accessibilityCb = std::move(cb); }
    void onAccessibilityStructuredAnnouncement(AccessibilityStructuredCb cb) {
        m_accessibilityStructuredCb = std::move(cb);
    }
    void setAccessibilitySpeechPreferences(bool speakHints, bool speakPosition) {
        m_accessibilitySpeakHints = speakHints;
        m_accessibilitySpeakPosition = speakPosition;
    }
    void setAccessibilityVoiceEnabled(bool enabled) {
        m_accessibilityVoiceEnabled = enabled;
    }
    void refreshTranslations();
    ScreenMode screenMode() const { return m_mode; }

    enum class ItemType {
        Info, InfoDeck, Loading, Toggle, Slider, Progress, Selector, Action, Section,
        // Radio row with optional span wireframe (tile-size picker, etc.).
        Choice
    };

    struct InfoDeckEntry {
        std::string label;
        std::string value;
        // Full-width section title inside the deck (optional thin progress bar).
        bool  header = false;
        float progress = -1.f; // 0..1 when >= 0 and header
    };

    struct SettingItem {
        std::string label;
        std::string buttonLabel;
        // Optional second action drawn beside the primary button (e.g. Select + ×).
        std::string secondaryButtonLabel;
        // Optional third action between Select and × (e.g. Edit / pencil).
        std::string tertiaryButtonLabel;
        // Optional Material Icons codepoints for the three chips (0 = text label).
        std::uint32_t primaryIconCp = 0;
        std::uint32_t secondaryIconCp = 0;
        std::uint32_t tertiaryIconCp = 0;
        // When a chip label is set but this is false, the chip stays visible and dimmed
        // (Artwork rhythm) but is skipped for focus / activation.
        bool secondaryEnabled = true;
        bool tertiaryEnabled = true;
        ItemType    type = ItemType::Info;
        std::string description;
        // Compact status grid (System / Storage / Internet). Non-focusable.
        std::vector<InfoDeckEntry> deckEntries;
        int deckColumns = 2; // 2 or 3 value cells per row
        // Storage-style: each header+cells block is a side-by-side column.
        bool deckSideBySide = false;

        bool                     boolVal   = false;
        bool                     suppressToggleSfx = false;
        bool                     enabled   = true;
        // When true, the row takes no height and is skipped for focus.
        bool                     hidden    = false;
        int                      indentLevel = 0;
        // Pair consecutive halfWidth items into a 2-column compact grid.
        bool                     halfWidth = false;
        // Pack consecutive items with the same value >= 2 into an N-column grid.
        int                      gridColumns = 0;
        float                    floatVal  = 0.f;
        int                      intVal    = 0;
        int                      sliderSteps = 20;
        std::vector<std::string> options;
        std::string              infoText;
        float                    anim01 = 0.f;
        bool                     wrapLabel = false;
        // Let a description use its full wrapped height instead of the two-line cap.
        bool                     wrapDescription = false;
        // Optional large sample under the row (Theme Shop lock clock fonts).
        float                    extraHeight = 0.f;
        nxui::Font*              previewFont = nullptr;
        std::string              previewText;
        // Destructive actions (delete/uninstall/wipe) — red link, no chevron.
        bool                     destructive = false;
        // When true, description draws in alert red (e.g. High hero quality cost).
        bool                     descriptionAlert = false;

        // Choice (radio) group id — activating one clears boolVal on siblings
        // that share the same non-empty group.
        std::string              choiceGroup;
        // Mini grid wireframe for Choice rows (0 span = radio+text only).
        int                      previewSpanCols = 0;
        int                      previewSpanRows = 0;
        int                      previewGridCols = 4;
        int                      previewGridRows = 3;

        std::function<void(SettingItem&)> onChange;
        // Live look while a selector list is open. Commit still uses onChange.
        std::function<void(SettingItem&)> onPreview;
        std::function<void(SettingItem&)> onSecondary;
        std::function<void(SettingItem&)> onTertiary;

        // Optional square preview on the left of Action rows (non-owning texture).
        nxui::Texture* previewThumb = nullptr;
        float previewThumbSize = 56.f;
        // Reserve the thumb slot (placeholder drawn) even without a texture.
        bool showPreviewThumb = false;
        // Solid colour chip (Customize Palette) — drawn when no previewThumb.
        bool showPreviewColor = false;
        nxui::Color previewColor{};
        // Recessed well chrome (InfoDeck-like) for a highlighted group row.
        bool recessedWell = false;
        // Consecutive items with the same wellGroup > 0 share one recessed well.
        int wellGroup = 0;
        // Tighter row height / card insets (Artwork list density).
        bool compactRow = false;
        // Left/Right on the closed selector cycles and applies immediately.
        bool cycleOnLeftRight = false;
        // Hovering a dropdown option previews it; B restores the open-time value.
        bool previewDropdownHover = false;

        // 0 = primary (Select), 1 = secondary (×), 2 = tertiary (Edit).
        // Visual order is primary, tertiary, secondary.
        int actionButtonFocus = 0;
        // Set each frame by the overlay when this row owns content focus.
        bool contentFocused = false;
        // Fade the rest of the panel so HOME (e.g. a hero) shows through
        // while this row is focused. Used by the hero blur slider.
        bool peekBackground = false;
        // With peekBackground: keep sibling rows faintly visible (Tile Size preview).
        bool peekRetainSiblings = false;

        // Filled by ActionRowWidget for touch hit-testing.
        nxui::Rect primaryHit{};
        nxui::Rect secondaryHit{};
        nxui::Rect tertiaryHit{};

        const std::string& effectiveButtonLabel() const {
            return buttonLabel.empty() ? label : buttonLabel;
        }

        bool focusable() const {
            if (hidden || !enabled)
                return false;
            return type == ItemType::Toggle || type == ItemType::Slider
                || type == ItemType::Selector || type == ItemType::Action
                || type == ItemType::Choice;
        }

        bool hasSecondaryAction() const {
            return enabled && secondaryEnabled && onSecondary
                && !secondaryButtonLabel.empty();
        }

        bool hasTertiaryAction() const {
            return enabled && tertiaryEnabled && onTertiary
                && !tertiaryButtonLabel.empty();
        }

        bool showsSecondaryChip() const {
            return !secondaryButtonLabel.empty();
        }

        bool showsTertiaryChip() const {
            return !tertiaryButtonLabel.empty();
        }

        bool gridCell() const { return halfWidth || gridColumns >= 2; }

        bool hasExtraActions() const {
            return hasSecondaryAction() || hasTertiaryAction();
        }

        bool hasActionFocus(int focus) const {
            if (focus == 1) return hasSecondaryAction();
            if (focus == 2) return hasTertiaryAction();
            return focus == 0;
        }

        // Which extra chip a touch landed on (1 = ×, 2 = Edit); 0 = primary / none.
        int actionFocusAtPoint(float x, float y) const {
            if (hasTertiaryAction() && tertiaryHit.contains(x, y)) return 2;
            if (hasSecondaryAction() && secondaryHit.contains(x, y)) return 1;
            return 0;
        }

        // dir < 0 = left, dir > 0 = right; returns the same focus at the ends.
        int stepActionFocus(int dir) const {
            int order[3];
            int count = 0;
            order[count++] = 0;
            if (hasTertiaryAction()) order[count++] = 2;
            if (hasSecondaryAction()) order[count++] = 1;
            int at = 0;
            for (int i = 0; i < count; ++i)
                if (order[i] == actionButtonFocus) at = i;
            at = std::clamp(at + (dir < 0 ? -1 : 1), 0, count - 1);
            return order[at];
        }
    };

    struct Tab {
        std::string              name;
        TabGlyph                 glyph = TabGlyph::None;
        std::vector<SettingItem> items;
        std::function<void(Tab&, TabbedOverlayScreen&)> onUpdate;
    };

protected:
    virtual void buildTabs() = 0;
    virtual void ensureTabLoaded(int tabIndex) { (void)tabIndex; }
    virtual bool usesCustomContentLayout() const { return false; }
    virtual void drawCustomContent(nxui::Renderer&, const nxui::Rect&, const nxui::Rect&, float) {}
    virtual void updateCustomContent(float) {}
    virtual bool handleCustomPressA() { return false; }
    virtual bool handleCustomPressB() { return false; }
    virtual bool handleCustomPressX() { return false; }
    virtual bool handleCustomPressY() { return false; }
    virtual bool handleCustomPressMinus() { return false; }
    virtual bool handleCustomPressPlus() { return false; }
    virtual bool handleCustomPressZL() { return false; }
    virtual bool handleCustomPressZR() { return false; }
    virtual nxui::Rect focusCursorClipRect(const nxui::Rect& panel) const;
    virtual bool handleCustomNavUp() { return false; }
    virtual bool handleCustomNavDown() { return false; }
    virtual bool handleCustomNavLeft() { return false; }
    virtual bool handleCustomNavRight() { return false; }
    // Full-screen modal owned by a subclass (Adjust Screen Size). While active,
    // buttons, directions, and touch go to it instead of the tabs.
    virtual bool modalActive() const { return false; }
    virtual void handleModalButton(nxui::Button) {}
    virtual void handleModalDirection(nxui::FocusDirection) {}
    virtual bool handleModalTouch(nxui::Input&) { return false; }
    virtual bool handleCustomTouch(nxui::Input&, const nxui::Rect&, const nxui::Rect&, const nxui::Rect&) { return false; }
    virtual float overlayHeaderHeight() const { return 0.f; }
    virtual float overlayTabWidth() const { return kTabWidth; }
    virtual void drawOverlayHeader(nxui::Renderer&, const nxui::Rect&, float) {}
    /// Fixed band at the top of the settings list (does not scroll). Theme Shop
    /// Customize uses this for Wallpaper & Font / Palette chips.
    virtual float contentStickyHeaderHeight() const { return 0.f; }
    virtual void drawContentStickyHeader(nxui::Renderer&, const nxui::Rect& content,
                                         float opacity) {
        (void)content;
        (void)opacity;
    }
    virtual bool handleContentStickyHeaderTouch(nxui::Input&, const nxui::Rect& content) {
        (void)content;
        return false;
    }
    /// When false, list rows do not claim the focus ring (sticky header owns it).
    virtual bool contentItemFocusActive() const {
        return m_focusArea == FocusArea::Content;
    }
    float contentListTopPad() const {
        return 16.f + contentStickyHeaderHeight();
    }

    // Optional nested row under a tab (e.g. Theme Shop "Shop" under Themes/Icons).
    virtual float tabBranchExtraHeight(int tabIndex) const { (void)tabIndex; return 0.f; }
    // Portrait top rail: extra strip under the parent row for inset shop children.
    virtual float topTabRailBranchStripHeight() const { return 0.f; }
    virtual void drawTabBranch(nxui::Renderer&, int tabIndex, const nxui::Rect& branchRect, float opacity) {
        (void)tabIndex; (void)branchRect; (void)opacity;
    }
    virtual bool tabBranchConsumesFocus() const { return false; }
    virtual bool tabBranchHitTest(float x, float y, int& outTabIndex) const {
        (void)x; (void)y; (void)outTabIndex;
        return false;
    }
    virtual bool tabFocusCursorRect(nxui::Rect& outRect) const { (void)outRect; return false; }
    virtual void onTabRailParentActivated(int tabIndex) { (void)tabIndex; }
    virtual bool onTabRailBranchActivated(int parentTabIndex) {
        (void)parentTabIndex;
        return false;
    }
    // When true, the tab rail builds peer slots via topRailSlot* (Theme Shop /
    // Icon Shop sit beside Themes / Icons with identical chrome — no child rows).
    virtual bool railUsesPeerSlots() const { return useTopTabRail(); }
    // Portrait icon rails may expose more slots than m_tabs (Theme Shop + Icon Shop).
    virtual int topRailSlotCount() const {
        return std::max(1, (int)m_tabs.size());
    }
    virtual TabGlyph topRailSlotGlyph(int slot) const {
        if (slot < 0 || slot >= (int)m_tabs.size())
            return TabGlyph::None;
        return m_tabs[(size_t)slot].glyph;
    }
    virtual std::string topRailSlotTitle(int slot) const {
        if (slot < 0 || slot >= (int)m_tabs.size())
            return {};
        return m_tabs[(size_t)slot].name;
    }
    virtual int topRailFocusIndex() const { return m_tabIndex; }
    virtual std::string selectedOverlayTabTitle() const {
        return topRailSlotTitle(topRailFocusIndex());
    }
    /// Title band under icon-only top rails (Theme Shop Customize dual chips).
    virtual float selectedTabTitleHeight() const {
        return useIconOnlyTopTabs() ? 62.f : 0.f;
    }
    virtual void drawSelectedTabTitle(nxui::Renderer& ren, const nxui::Rect& tabsRect,
                                      float opacity);
    virtual void activateTopRailSlot(int slot);
    float tabRailContentHeight() const;

    void onRender(nxui::Renderer& ren) override;
    void onContentRender(nxui::Renderer& ren) override;
    void onContentUpdate(float dt) override;
    bool wantsFastNavRepeat() const override;

protected:
    void setupActions();
    void onPressB();
    void onPressA();
    void onPressX();
    void onNavUp();
    void onNavDown();
    void onNavLeft();
    void onNavRight();
    void scrollToFocused();
    // Bring the selected side-rail tab into view after a tab change (D-pad /
    // tap). Not called every frame — that fought touch-drag scrolling.
    void ensureSelectedTabVisible();
    void announceCurrentFocus();
    void announceCurrentValue();
    virtual void currentAccessibilityParts(std::string& context,
                                           std::string& position,
                                           std::string& summary,
                                           bool& forceRepeat) const;
    virtual std::string currentAccessibilitySummary() const;

    std::shared_ptr<nxui::Box> m_tabBar;
    std::shared_ptr<nxui::Box> m_tabContent;
    std::vector<std::vector<std::shared_ptr<nxui::Box>>> m_cachedTabContentWidgets;

    void rebuildTabBar();
    void rebuildContentItems();
    std::shared_ptr<nxui::Box> makeItemWidget(SettingItem& item);

    bool  m_active    = false;
    bool  m_animating = false;
    bool  m_showing   = false;
    float m_animT     = 0.f;

    static constexpr float kAnimDuration = 0.22f;

    enum class FocusArea { Tabs, Content };
    FocusArea m_focusArea   = FocusArea::Tabs;
    int       m_tabIndex    = 0;
    int       m_preferredTabIndex = -1;
    std::function<void(int)> m_tabRememberCb;
    int       m_contentIdx  = 0;
    float     m_scrollY     = 0.f;
    float     m_scrollTarget = 0.f;
    float     m_tabScrollY = 0.f;
    float     m_tabScrollTarget = 0.f;
    bool      m_backdropCacheValid = false;
    float     m_cachedPreBlurRadius = -1.f;
    int       m_cachedBlurIterations = -1;

    int rawIndexFromFocusable(int focIdx) const;
    int focusableCount() const;
    bool itemFocusable(const SettingItem& item) const;
    bool focusedItemPeeksBackground() const;
    float backgroundPeekAmount() const;
    bool tabIsTextOnly() const;
    void clampContentIdx();
    float visibilityProgress() const;
    void syncPanelState(float eased);
    void invalidateBackdropCache();

    static constexpr float kPanelMargin   = 32.f;
    static constexpr float kTabWidth      = 260.f;
    float itemHeight(const SettingItem& item, float contentWidth) const;
    static float infoDeckHeight(const SettingItem& item);
    static constexpr float kRowHeight     = 68.f;
    static constexpr float kSectionHeight = 48.f;
    // Room for the shared tumble cube + caption (Theme Shop catalog loader).
    static constexpr float kLoadingHeight = 280.f;
    static constexpr float kInfoDeckPadY  = 16.f;
    static constexpr float kInfoDeckCellH = 44.f;
    static constexpr float kInfoDeckHeaderH = 30.f;
    static constexpr float kInfoDeckGapY  = 8.f;
    // Stacked Cap/Used/Available rows inside a side-by-side storage column.
    static constexpr float kInfoDeckSideRowH = 30.f;
    static constexpr float kTabRowHeight  = 58.f;
    static constexpr float kTabRailInset  = 14.f;
    static constexpr float kPanelRadius   = 26.f;
    static constexpr float kInnerPad      = 30.f;

    // Staggered reveal of the content rows after a tab switch.
    static constexpr float kRowStaggerDelay = 0.035f;   // between two rows
    static constexpr float kRowRevealDur    = 0.24f;    // per row
    static constexpr float kContentStaggerDone = 99.f;

    nxui::Rect panelRect() const;
    nxui::Rect panelRect(float scale) const;
    nxui::Rect tabsRect() const;
    nxui::Rect tabsRect(const nxui::Rect& panel) const;
    nxui::Rect contentRect() const;
    nxui::Rect contentRect(const nxui::Rect& panel) const;
    struct ContentItemLayout {
        nxui::Rect rect{};
        float      rowTop = 0.f;
        float      rowHeight = 0.f;
        int        col = 0;
        int        cols = 1;
        int        rowIdx = 0;
    };
    void       computeContentLayout(const nxui::Rect& cr,
                                    std::vector<ContentItemLayout>& out,
                                    float* outTotalHeight = nullptr) const;
    float      contentTotalHeight() const;
    bool isPortraitCanvas() const {
        return m_canvasH > m_canvasW + 0.5f;
    }
    // Portrait Settings / Game / Folder / Theme Shop: horizontal tabs under the header.
    bool useTopTabRail() const {
        return isPortraitCanvas()
            && (m_mode == ScreenMode::Settings
                || m_mode == ScreenMode::ThemeShop
                || m_mode == ScreenMode::GameOptions
                || m_mode == ScreenMode::FolderOptions);
    }
    // Portrait Settings / Theme Shop: icon glyphs + title pill under the rail.
    bool useIconOnlyTopTabs() const {
        return useTopTabRail()
            && (m_mode == ScreenMode::Settings || m_mode == ScreenMode::ThemeShop);
    }
    // L/R cycle tabs in portrait and landscape. Theme Shop keeps ZL/ZR for pages.
    bool shoulderCyclesTopTabs() const {
        return m_mode == ScreenMode::Settings
            || m_mode == ScreenMode::ThemeShop
            || m_mode == ScreenMode::GameOptions
            || m_mode == ScreenMode::FolderOptions;
    }
    void layoutTabChildren(const nxui::Rect& tr);
    void applyCanvasChrome();
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;

    void drawBackground(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    void drawTabs(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    void drawContent(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    void drawDropdown(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    void drawTrackChangedToast(nxui::Renderer& ren, const nxui::Rect& panel, float opacity);
    void syncDebugWireframeRects(const nxui::Rect& panel);
    void openDropdown(int rawIdx);
    void closeDropdown(bool animated);
    void setDropdownHover(int hover);
    void applyDropdownHoverPreview();
    void restoreDropdownPreview();
    bool cycleFocusedSelector(int dir);

    struct DropdownGeom {
        float ctrlX = 0.f;
        float ctrlW = 0.f;
        float dy = 0.f;
        float listH = 0.f;
        int visible = 0;
        float optH = 46.f;
        bool valid = false;
    };
    DropdownGeom layoutDropdown(const nxui::Rect& cr) const;
    int dropdownVisibleCount(int optionCount) const;

    // Language refresh rebuilds tabs asynchronously; restore focus/scroll after load.
    void stashFocusForLanguageRestore();
    bool applyStashedFocusRestore();
    virtual bool canApplyStashedFocusRestore() const { return true; }

    std::vector<Tab> m_tabs;
    ScreenMode m_mode = ScreenMode::Settings;
    nxui::Font*       m_font      = nullptr;
    nxui::Font*       m_smallFont = nullptr;
    nxui::Font*       m_iconFont  = nullptr;
    const nxui::Theme* m_theme    = nullptr;

    SelectionCursor m_focusCursor;
    nxui::AnimatedFloat m_tabReveal;
    nxui::AnimatedFloat m_dropdownAnim;
    nxui::AnimatedFloat m_trackToastAnim;
    nxui::AnimatedFloat m_backgroundPeek;
    float m_trackToastHold = 0.f;
    bool  m_trackToastFading = false;
    std::string m_toastText;
    float m_uiTime = 0.f;

    int   m_tabSwitchDir    = 0;
    nxui::AnimatedFloat m_contentSlideAnim;
    nxui::AnimatedFloat m_tabAccentW;
    // Seconds since the last tab switch, driving the staggered row reveal.
    // Starts finished so rows are never hidden outside a switch.
    float m_contentStaggerT = kContentStaggerDone;

    bool m_dropdownOpen = false;
    bool m_dropdownClosing = false;
    int  m_dropdownRawIdx = -1;
    int  m_dropdownHover = 0;
    int  m_dropdownPreviewBase = 0;
    bool m_dropdownPreviewing = false;
    float m_dropdownVisualStart = 0.f;
    float m_touchStartDropdownVisualStart = 0.f;
    int  m_dropdownVisible = 6;

    bool m_stashFocusRestore = false;
    int  m_stashTabIndex = 0;
    int  m_stashContentIdx = 0;
    float m_stashScrollY = 0.f;
    FocusArea m_stashFocusArea = FocusArea::Content;

    VoidCb  m_navSfxCb;
    VoidCb  m_activateSfxCb;
    VoidCb  m_closeSfxCb;
    VoidCb  m_closedCb;
    DialogRequestCb m_dialogRequestCb;
    DateTimeEditorRequestCb m_dateTimeEditorRequestCb;
    TimezonePickerRequestCb m_timezonePickerRequestCb;
    TextEntryRequestCb m_textEntryRequestCb;
    BoolCb  m_toggleSfxCb;
    BoolCb  m_sliderSfxCb;
    StringCb m_accessibilityCb;
    AccessibilityStructuredCb m_accessibilityStructuredCb;
    bool m_accessibilityVoiceEnabled = true;
    bool m_accessibilitySpeakHints = true;
    bool m_accessibilitySpeakPosition = true;
    int m_i18nListenerId = -1;
    bool m_deferredRefresh = false;

    // Touch tracking
    enum class TouchTarget { None, Tab, Content, Dropdown };
    TouchTarget m_touchTarget = TouchTarget::None;
    int   m_touchHitIndex = -1;
    bool  m_touchTabBranch = false;
    bool  m_touchOnSelected = false;
    bool  m_touchDirectControl = false;
    float m_touchStartX = 0.f;
    float m_touchStartY = 0.f;
    float m_touchStartScroll = 0.f;
    bool  m_touchScrolling = false;
    bool  m_touchDraggingSlider = false;
    bool  m_ignoreInitialTouchRelease = false;
};
