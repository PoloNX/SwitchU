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
    enum class Kind { Toggle, Stepper };

    struct Item {
        Kind kind = Kind::Toggle;
        std::string label;
        bool boolVal = false;
        int intVal = 0;
        int intMin = 0;
        int intMax = 1;
        std::function<void(Item&)> onChange;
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

    void handleTouch(nxui::Input& input);
    void update(float dt) override;
    void render(nxui::Renderer& renderer) override;

private:
    nxui::Rect itemRect(int index) const;
    nxui::Rect stepperMinusRect(const nxui::Rect& row) const;
    nxui::Rect stepperPlusRect(const nxui::Rect& row) const;
    nxui::Rect toggleTrackRect(const nxui::Rect& row) const;
    void layoutPanel(const nxui::Rect& anchor);
    void moveSelection(int direction);
    void activateSelected();
    void adjustStepper(int delta);
    void cancel();
    void applyItemChange(int index);

    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    const nxui::Theme* m_theme = nullptr;
    std::string m_title;
    std::vector<Item> m_items;
    int m_selected = 0;
    bool m_active = false;
    int m_touchItem = -1;
    int m_touchStepperDir = 0;
    bool m_suppressOpenTouch = false;
    nxui::Rect m_anchor{};
    VoidCallback m_onNavigate;
    VoidCallback m_onActivate;
    VoidCallback m_onClose;
    nxui::AnimatedFloat m_reveal{0.f};
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;

    static constexpr float kPanelWidth = 360.f;
    static constexpr float kPanelPadding = 14.f;
    static constexpr float kTitleHeight = 40.f;
    static constexpr float kItemHeight = 52.f;
    static constexpr float kItemGap = 8.f;
};
