#pragma once

#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/Theme.hpp>

#include <functional>
#include <string>
#include <vector>

/// Compact HOME layout menu anchored to the clock. Toggles stay open.
class HomeLayoutMenu final : public nxui::GlassWidget {
public:
    enum class Kind { Toggle, Stepper, DualStepper, IconRow };

    struct IconChip {
        std::string label;
        nxui::Texture* icon = nullptr;
        std::function<void()> onActivate;
        std::function<void()> onOptions;
    };

    struct Item {
        Kind kind = Kind::Toggle;
        std::string label;
        /// DualStepper: second label (e.g. "Rows").
        std::string label2;
        bool boolVal = false;
        bool enabled = true;
        int intVal = 0;
        int intMin = 0;
        int intMax = 1;
        int intVal2 = 0;
        int intMin2 = 0;
        int intMax2 = 1;
        std::function<void(Item&)> onChange;
        /// IconRow: hidden system buttons as rail-style glyphs.
        std::vector<IconChip> icons;
    };

    using VoidCallback = std::function<void()>;

    HomeLayoutMenu();

    void setFont(nxui::Font* font) { m_font = font; }
    void setSmallFont(nxui::Font* font) { m_smallFont = font; }
    void setTheme(const nxui::Theme* theme) { m_theme = theme; }
    void setCanvasSize(float width, float height) {
        m_canvasW = width > 1.f ? width : 1280.f;
        m_canvasH = height > 1.f ? height : 720.f;
    }
    void onNavigate(VoidCallback callback) { m_onNavigate = std::move(callback); }
    void onActivate(VoidCallback callback) { m_onActivate = std::move(callback); }
    void onClose(VoidCallback callback) { m_onClose = std::move(callback); }

    void show(const nxui::Rect& anchor, std::string title, std::vector<Item> items);
    void hide(bool notify = true);
    bool isActive() const { return m_active; }
    void refreshItems(std::vector<Item> items);
    /// Focused hidden-system chip label, or empty when that row is not focused.
    std::string focusedIconCaption() const;

    void handleTouch(nxui::Input& input);
    void update(float dt) override;
    void render(nxui::Renderer& renderer) override;
    /// Columns/Rows: A locks the focused half; left/right then adjust.
    bool dualStepperFocused() const;
    bool stepperLocked() const;

private:
    int columnCount() const;
    int rowCount() const;
    float panelWidth() const;
    /// Visual row index accounting for DualStepper spanning full width.
    int visualRowForIndex(int index) const;
    int visualRowCount() const;
    /// Column 0/1 for a paired cell, or -1 when the item spans the row.
    int columnForIndex(int index) const;
    /// Item on `row` in `preferredCol`, or the row's only item when that column is empty.
    int indexOnRow(int row, int preferredCol) const;
    void focusGridItem(int index, int preferredCol);
    bool itemSpansFullWidth(int index) const;
    float itemHeightFor(int index) const;
    nxui::Rect itemRect(int index) const;
    /// Chips centered in [regionLeft, row.right); regionLeft sits past the inline label.
    nxui::Rect iconChipRect(const nxui::Rect& row, int chipIndex, int chipCount,
                            float regionLeft) const;
    float iconChipsRegionLeft(const nxui::Rect& row, const std::string& label) const;
    nxui::Rect dualLeftWell(const nxui::Rect& row) const;
    nxui::Rect dualRightWell(const nxui::Rect& row) const;
    nxui::Rect stepperMinusRect(const nxui::Rect& row) const;
    nxui::Rect stepperPlusRect(const nxui::Rect& row) const;
    nxui::Rect toggleTrackRect(const nxui::Rect& row) const;
    void layoutPanel(const nxui::Rect& anchor);
    void moveSelection(int direction);
    void moveSelectionHorizontal(int direction);
    void activateSelected();
    void adjustStepper(int delta);
    void adjustDualStepper(int which, int delta);
    void cancel();
    void applyItemChange(int index);
    void setStepperLocked(bool locked);

    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    const nxui::Theme* m_theme = nullptr;
    std::string m_title;
    std::vector<Item> m_items;
    int m_selected = 0;
    /// DualStepper: 0 = left well focused, 1 = right.
    /// IconRow: focused chip index.
    int m_dualHalf = 0;
    /// Last grid column, kept while focus is on a full-width row.
    int m_navCol = 0;
    bool m_stepperLocked = false;
    bool m_active = false;
    int m_touchItem = -1;
    int m_touchStepperDir = 0;
    int m_touchDualHalf = 0;
    bool m_suppressOpenTouch = false;
    nxui::Rect m_anchor{};
    VoidCallback m_onNavigate;
    VoidCallback m_onActivate;
    VoidCallback m_onClose;
    nxui::AnimatedFloat m_reveal{0.f};
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;

    static constexpr float kPanelWidthSingle = 360.f;
    static constexpr float kPanelWidthDouble = 640.f;
    static constexpr float kPanelPadding = 14.f;
    static constexpr float kTitleHeight = 40.f;
    static constexpr float kItemHeight = 52.f;
    static constexpr float kItemGap = 8.f;
    static constexpr float kColGap = 10.f;
    static constexpr int kTwoColThreshold = 7;
};
