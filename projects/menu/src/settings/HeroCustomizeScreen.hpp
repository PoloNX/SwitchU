#pragma once

#include "steamgriddb/SteamGridDbManager.hpp"

#include <nxui/Theme.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/widgets/GlassWidget.hpp>

#include <cstdint>
#include <functional>
#include <string>

/// Crop editor: hero backdrop (landscape + portrait slots) or one tile-size slot.
class HeroCustomizeScreen final : public nxui::GlassWidget {
public:
    using Presentation = SteamGridDbManager::HeroPresentation;

    HeroCustomizeScreen(nxui::GpuDevice& gpu, nxui::Renderer& renderer);

    void setFont(nxui::Font* font) { m_font = font; }
    void setSmallFont(nxui::Font* font) { m_smallFont = font; }
    void setTheme(const nxui::Theme* theme) { m_theme = theme; }
    void setCanvasSize(float width, float height);
    /// Live HOME cell metrics so slot crop frames match on-shelf tile size.
    void setHomeTileMetrics(float cellW, float cellH, float padX, float padY);

    void show(std::uint64_t titleId, const std::string& title);
    /// Adjust the crop of one tile size (override or parent art). False when no art.
    bool showForSlot(std::uint64_t titleId, const std::string& title, int cols, int rows);
    /// Crop a parent asset (Icon / Poster / GridWide). Source is always that file;
    /// presentation is stored on the family's crop key. False when the file is missing.
    bool showForParent(std::uint64_t titleId, const std::string& title,
                       SteamGridDbManager::ArtworkKind kind);
    void hide();
    bool isActive() const { return m_active; }
    bool isAdjusting() const { return m_adjusting; }
    std::uint64_t titleId() const { return m_titleId; }
    /// Content-column band under the preview for the universal legend.
    nxui::Rect legendFooterRect() const;

    void onClosed(std::function<void()> cb) { m_closedCb = std::move(cb); }
    /// Second arg is true when the saved crop is single-row Poster presentation
    /// (not a tall/wide tile slot or hero backdrop).
    void onSaved(std::function<void(std::uint64_t, bool posterPresentation)> cb) {
        m_savedCb = std::move(cb);
    }

    /// Touch + adjust-mode analog (left pan, right zoom). Call every frame while active.
    void handleFrame(nxui::Input& input);

protected:
    void onUpdate(float dt) override;
    void onRender(nxui::Renderer& renderer) override;

private:
    enum class FocusItem { Tabs, Preview, Save, Cancel };

    Presentation& activeSlot();
    const Presentation& activeSlot() const;
    enum class Mode { Hero, Slot };

    void loadSourceTexture();
    void enterAdjust();
    void endAdjustKeep();
    void activateFocused();
    void moveFocus(int dx, int dy);
    void setPortraitSlot(bool portrait);
    void toggleFit();
    void resetActiveSlot();
    void saveAndClose();
    void cancelAndClose();
    bool isPortraitCanvas() const { return m_canvasH > m_canvasW + 0.5f; }
    nxui::Rect panelRect() const;
    nxui::Rect tabsRect(const nxui::Rect& panel) const;
    nxui::Rect contentRect(const nxui::Rect& panel) const;
    nxui::Rect previewFrame(const nxui::Rect& content) const;
    nxui::Rect saveButtonRect(const nxui::Rect& content) const;
    nxui::Rect cancelButtonRect(const nxui::Rect& content) const;
    nxui::Rect focusRectFor(FocusItem item) const;
    void drawTab(nxui::Renderer& ren, const nxui::Rect& r, const std::string& label,
                 bool selected, bool focused) const;
    void drawActionButton(nxui::Renderer& ren, const nxui::Rect& r, const std::string& label,
                          bool focused, bool primary) const;
    static nxui::Rect mappedRect(const nxui::Texture& texture, const nxui::Rect& area,
                                 bool fill, float focusX, float focusY, float zoom);

    nxui::GpuDevice& m_gpu;
    nxui::Renderer& m_renderer;
    nxui::Font* m_font = nullptr;
    nxui::Font* m_smallFont = nullptr;
    const nxui::Theme* m_theme = nullptr;

    Mode m_mode = Mode::Hero;
    int m_slotCols = 0;
    int m_slotRows = 0;
    /// When set, UI label + save target for parent crops (e.g. "Poster").
    std::string m_slotLabel;
    bool m_savePosterPresentation = false;
    std::string m_sourcePath;
    bool m_active = false;
    bool m_portraitSlot = false;
    bool m_adjusting = false;
    FocusItem m_focus = FocusItem::Preview;
    std::uint64_t m_titleId = 0;
    std::string m_title;
    Presentation m_landscape{};
    Presentation m_portrait{};
    nxui::Texture m_source;
    bool m_sourceReady = false;
    float m_canvasW = 1280.f;
    float m_canvasH = 720.f;
    float m_homeCellW = 150.f;
    float m_homeCellH = 150.f;
    float m_homePadX = 20.f;
    float m_homePadY = 16.f;
    float m_uiTime = 0.f;

    // Adjust-mode touch: one-finger drag pan, two-finger pinch zoom.
    bool m_touchPanActive = false;
    bool m_pinchActive = false;
    float m_touchLastX = 0.f;
    float m_touchLastY = 0.f;
    float m_pinchLastDist = 0.f;

    std::function<void()> m_closedCb;
    std::function<void(std::uint64_t, bool)> m_savedCb;
};
