#pragma once

#include <nxui/widgets/GlassWidget.hpp>
#include <nxui/core/Animation.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/Theme.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// On-screen keyboard.
//
// The production menu is a library applet, and swkbdShow() never returns from
// one: it froze the console when Create folder called it, proven by a
// "[keyboard] folder-name show" line in menu.log with no matching "returned".
// Every applet this menu offers is launched by the daemon over SMI instead, and
// that protocol has no keyboard command, so text entry is drawn here rather
// than delegated. This has no applet to wait on and works in both build shapes.
//
// Layout mirrors qlaunch: letter grid + wide Space row, with a tall right rail
// for Backspace / Return / OK.
class TextEntryScreen final : public nxui::GlassWidget {
public:
    using AcceptCallback = std::function<void(const std::string&)>;
    using VoidCallback = std::function<void()>;
    using StringCallback = std::function<void(const std::string&)>;
    using LayoutCallback = std::function<void(bool fullLayout)>;

    struct Request {
        std::string title;
        std::string guide;
        std::string initial;
        int maxLength = 64;
        bool password = false;
    };

    TextEntryScreen();

    void setFont(nxui::Font* font) { m_font = font; }
    void setSmallFont(nxui::Font* font) { m_smallFont = font; }
    void setIconFont(nxui::Font* font) { m_iconFont = font; }
    void setTheme(const nxui::Theme* theme);

    void setFullLayout(bool full);
    bool fullLayout() const { return m_fullLayout; }
    void setGlassStyle(bool glass);
    bool glassStyle() const { return m_glassStyle; }

    void onAccept(AcceptCallback cb) { m_acceptCb = std::move(cb); }
    void onCancel(VoidCallback cb) { m_cancelCb = std::move(cb); }
    void onKeySfx(VoidCallback cb) { m_keySfxCb = std::move(cb); }
    void onNavigateSfx(VoidCallback cb) { m_navigateSfxCb = std::move(cb); }
    void onCloseSfx(VoidCallback cb) { m_closeSfxCb = std::move(cb); }
    void onAccessibilityAnnouncement(StringCallback cb) { m_accessibilityCb = std::move(cb); }
    void onLayoutModeChanged(LayoutCallback cb) { m_layoutCb = std::move(cb); }
    void onGlassStyleChanged(LayoutCallback cb) { m_styleCb = std::move(cb); }

    void show(const Request& request);
    void hide(bool accepted);
    bool isActive() const { return m_active || m_animatingOut; }
    bool fieldFocused() const { return m_focusField; }
    bool isPassword() const { return m_request.password; }
    const std::string& text() const { return m_text; }
    // Reserved band under the key grid for the universal legend (1–2 rows).
    nxui::Rect legendFooterRect() const;
    // Logical canvas (1280×720 landscape, 720×1280 portrait).
    void setCanvasSize(float width, float height);

    void handleTouch(nxui::Input& input);

protected:
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& ren) override;
    void onContentRender(nxui::Renderer& ren) override;

private:
    enum class Action { None, Shift, Page, Space, Backspace, Return, Accept, Cancel };
    struct Key {
        std::string lower;
        std::string upper;
        Action action = Action::None;
        int span = 1;
    };
    struct RailKey {
        Action action = Action::None;
        int startRow = 0;
        int rowSpan = 1;
        bool enabled = true;
    };

    struct Metrics {
        float panelX = 96.f;
        float panelY = 84.f;
        float panelW = 1088.f;
        float panelH = 552.f;
        float inset = 16.f;
        float keyGap = 2.f;
        float rowHeight = 72.f;
        float fieldTop = 86.f;
        float fieldHeight = 58.f;
        float keyboardTop = 156.f;
        float keyRadius = 6.f;
        float boardPad = 6.f;
    };

    void buildLayout();
    void buildRail();
    void setupActions();
    void applyPanelRect();
    Metrics metrics() const;
    const std::vector<std::vector<Key>>& rows() const;
    float mainUnitWidth(const Metrics& m, const nxui::Rect& panel) const;
    float railWidth(const Metrics& m, const nxui::Rect& panel) const;
    nxui::Rect keyRect(int row, int column) const;
    nxui::Rect railRect(int railIndex) const;
    int railIndexForRow(int row) const;
    int gridRowForRail(int railIndex) const;
    void setGridFocus(int row, int column);
    void setRailFocus(int railIndex);
    nxui::Rect styleToggleRect() const;
    nxui::Rect sizeToggleRect() const;
    nxui::Rect cancelChipRect() const;
    nxui::Rect keyboardBoardRect() const;
    nxui::Rect textFieldRect() const;
    nxui::Rect clearButtonRect() const;
    nxui::Rect revealButtonRect() const;
    float fieldTrailingReserve() const;
    float counterScale() const;
    float hintScale() const;
    float guideScale() const;
    void moveSelection(int dx, int dy);
    void togglePage();
    void toggleSizeMode();
    void toggleGlassStyle();
    void togglePasswordReveal();
    void pressSelected();
    void pressKey(const Key& key);
    void pressAction(Action action);
    void appendText(const std::string& utf8);
    void backspace();
    void clearText();
    void deleteSelection();
    void beginBackspaceHold();
    void updateBackspaceHold(float dt, bool held);
    void announceSelection();
    void enterTextField();
    void leaveTextField();
    void moveCaret(int delta, bool extendSelection);
    void setCaret(int codepointIndex, bool extendSelection);
    void clearSelection();
    bool hasSelection() const;
    int selectionStart() const;
    int selectionEnd() const;
    void selectAll();
    int caretFromFieldX(float x) const;
    std::string displayText() const;
    std::string displayPrefix(int codepoints) const;
    std::string keyLabel(Action action) const;
    std::string keyLabel(const Key& key) const;
    std::uint32_t actionIconCodepoint(Action action) const;
    void drawKeyFace(nxui::Renderer& ren, const nxui::Rect& r, Action action,
                     const std::string& label, bool selected, bool lit,
                     bool enabled, float alpha, float radius) const;
    int textLength() const;

    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    nxui::Font* m_iconFont = nullptr;
    const nxui::Theme* m_theme = nullptr;

    bool m_active = false;
    bool m_animatingOut = false;
    bool m_backdropReady = false;
    bool m_accepted = false;
    bool m_fullLayout = true;
    bool m_glassStyle = true;
    nxui::AnimatedFloat m_alpha;

    Request m_request;
    std::string m_text;
    bool m_shift = false;
    bool m_shiftLock = false;
    bool m_passwordRevealed = false;
    bool m_focusField = false;
    int m_caret = 0;          // codepoint index into m_text
    int m_selAnchor = -1;     // -1 = no selection; else codepoint anchor
    int m_page = 0;           // 0 letters, 1 symbols and accented vowels
    int m_row = 0;
    int m_column = 0;
    bool m_railFocus = false;
    int m_railIndex = 0;
    float m_caretTime = 0.f;
    int m_touchRow = -1;
    int m_touchColumn = -1;
    int m_touchRail = -1;
    bool m_waitingForTouchRelease = false;
    bool m_touchOnStyleToggle = false;
    bool m_touchOnSizeToggle = false;
    bool m_touchOnCancelChip = false;
    bool m_touchOnClear = false;
    bool m_touchOnReveal = false;
    bool m_touchOnField = false;
    bool m_fieldSelecting = false;
    bool m_backspaceHeld = false;
    float m_backspaceHoldTime = 0.f;
    float m_backspaceRepeatLeft = 0.f;

    std::vector<std::vector<Key>> m_letters;
    std::vector<std::vector<Key>> m_symbols;
    std::vector<RailKey> m_rail;

    AcceptCallback m_acceptCb;
    VoidCallback m_cancelCb;
    VoidCallback m_keySfxCb;
    VoidCallback m_navigateSfxCb;
    VoidCallback m_closeSfxCb;
    StringCallback m_accessibilityCb;
    LayoutCallback m_layoutCb;
    LayoutCallback m_styleCb;

    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;
    bool isPortraitCanvas() const { return m_canvasH > m_canvasW + 0.5f; }

    // qlaunch letter grid is 11 wide (10 alnum + edge punctuation).
    static constexpr int kColumns = 11;
};
