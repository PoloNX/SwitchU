#pragma once

#include "core/ThemePreset.hpp"

#include <nxui/Theme.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/widgets/GlassWidget.hpp>

#include <functional>
#include <string>

/// Tabbed theme-colour editor (Customize → Palette). Tabs = Cursor / Accent / …
/// HSL tracks match Icon Pack tint controls; Save commits, Cancel restores.
/// Controller flow mirrors wallpaper crop: A enters the colour pane (Locked
/// Left/Right nudge sliders); A/B leaves adjust back to pane / menu nav.
class PaletteCustomizeScreen final : public nxui::GlassWidget {
public:
    static constexpr int kColorCount = 5;

    PaletteCustomizeScreen();

    void setFont(nxui::Font* font) { m_font = font; }
    void setSmallFont(nxui::Font* font) { m_smallFont = font; }
    void setTheme(const nxui::Theme* theme) { m_theme = theme; }
    void setCanvasSize(float width, float height);

    /// Opens with a draft copy of `colors`. initialIndex selects the first tab.
    void show(const ThemeColorSet& colors, int initialIndex);
    void hide();
    bool isActive() const { return m_active; }
    bool isAdjusting() const { return m_adjusting; }
    nxui::Rect legendFooterRect() const;

    void onClosed(std::function<void()> cb) { m_closedCb = std::move(cb); }
    /// Fired while editing (live preview) and once more on Save with the draft.
    void onChanged(std::function<void(const ThemeColorSet&)> cb) {
        m_changedCb = std::move(cb);
    }
    void onSaved(std::function<void(const ThemeColorSet&)> cb) {
        m_savedCb = std::move(cb);
    }
    /// Fired on Cancel after restoring the original palette via onChanged.
    void onCancelled(std::function<void()> cb) { m_cancelledCb = std::move(cb); }

    void handleFrame(nxui::Input& input);

protected:
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& renderer) override;

private:
    /// Outer nav: Tabs / Editor / Save / Cancel. Hue/Sat/Light only while adjusting.
    enum class FocusItem { Tabs, Editor, Hue, Sat, Light, Save, Cancel };

    void setColorIndex(int index);
    void cycleColor(int delta);
    void readActive(float& h, float& s, float& l) const;
    void writeActive(float h, float s, float l);
    void emitChanged();
    void saveAndClose();
    void cancelAndClose();
    void enterAdjust();
    void endAdjustKeep();
    void activateFocused();
    void moveFocus(int dx, int dy);
    void nudgeFocused(float delta);

    nxui::Rect panelRect() const;
    nxui::Rect tabsRect(const nxui::Rect& panel) const;
    nxui::Rect contentRect(const nxui::Rect& panel) const;
    /// Icon-tint style: swatch column (left / top) vs HSL tracks (right / below).
    nxui::Rect previewColumn(const nxui::Rect& content) const;
    nxui::Rect controlsColumn(const nxui::Rect& content) const;
    /// Chip + sliders frame (excludes Save/Cancel) — the A-enter adjust target.
    nxui::Rect editorFrameRect(const nxui::Rect& content) const;
    nxui::Rect previewSceneRect(const nxui::Rect& content) const;
    nxui::Rect hueTrackRect(const nxui::Rect& content) const;
    nxui::Rect satTrackRect(const nxui::Rect& content) const;
    nxui::Rect lightTrackRect(const nxui::Rect& content) const;
    nxui::Rect sliderLabelRect(const nxui::Rect& track) const;
    nxui::Rect saveButtonRect(const nxui::Rect& content) const;
    nxui::Rect cancelButtonRect(const nxui::Rect& content) const;
    nxui::Rect tabRect(const nxui::Rect& tabs, int index, bool topRail) const;
    void drawTab(nxui::Renderer& ren, const nxui::Rect& r, const std::string& label,
                 bool selected, bool focused) const;
    void drawActionButton(nxui::Renderer& ren, const nxui::Rect& r, const std::string& label,
                          bool focused, bool primary) const;
    void drawHueTrack(nxui::Renderer& ren, const nxui::Rect& track, float hue01,
                      bool focused) const;
    void drawValueTrack(nxui::Renderer& ren, const nxui::Rect& track, float value01,
                        bool focused, bool saturation) const;
    /// Tiny HOME-ish postcard tinted from the draft palette (no theme rebuild).
    void drawSchematicPreview(nxui::Renderer& ren, const nxui::Rect& bounds) const;

    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    const nxui::Theme* m_theme = nullptr;

    bool m_active = false;
    bool m_adjusting = false;
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;
    float m_uiTime = 0.f;

    ThemeColorSet m_original{};
    ThemeColorSet m_draft{};
    int m_colorIndex = 0;
    FocusItem m_focus = FocusItem::Editor;

    bool m_dragTrack = false;
    FocusItem m_dragWhich = FocusItem::Hue;

    std::function<void()> m_closedCb;
    std::function<void(const ThemeColorSet&)> m_changedCb;
    std::function<void(const ThemeColorSet&)> m_savedCb;
    std::function<void()> m_cancelledCb;
};
