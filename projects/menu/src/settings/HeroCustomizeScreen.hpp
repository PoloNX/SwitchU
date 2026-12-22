#pragma once

#include "steamgriddb/SteamGridDbManager.hpp"

#include <nxui/Theme.hpp>
#include <nxui/core/Font.hpp>
#include <nxui/core/Input.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/widgets/GlassWidget.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/// Crop editor: hero backdrop (landscape + portrait slots) or one tile-size slot.
class HeroCustomizeScreen final : public nxui::GlassWidget {
public:
    using Presentation = SteamGridDbManager::HeroPresentation;

    static constexpr int kWallpaperSlotCount = 4;
    static constexpr int kArtSlotMax = 8;

    struct WallpaperSlotInfo {
        std::string path;       // resolved image to crop (custom or inherited)
        std::string label;      // tab label
        std::string detail;     // subtitle under heading
        bool portraitAspect = false;
        bool owned = false;     // true when this slot already has custom art
        Presentation presentation{};
    };

    /// One croppable title/folder art kind (Icon / Poster / Hero / tile span…).
    struct ArtSlotInfo {
        std::string path;
        std::string label;
        std::string detail;
        int cols = 0;
        int rows = 0;
        bool posterPresentation = false;
        bool wideParent = false;
        bool railPresentation = false;
        bool hero = false;
        Presentation presentation{};
        Presentation heroPortrait{}; // used only when hero == true
    };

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
    /// Crop Theme Shop Customize wallpapers. Tabs cover all four slots; only slots
    /// with a path are adjustable. False when the initial slot has no art.
    bool showForWallpapers(const std::array<WallpaperSlotInfo, kWallpaperSlotCount>& slots,
                           int initialSlot);
    /// Crop title/folder artwork with tabs for every available kind. False when empty.
    bool showForArtBundle(std::uint64_t titleId, const std::string& title,
                          const std::vector<ArtSlotInfo>& slots, int initialSlot);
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
    /// Fired once on Save for wallpaper mode: index + draft presentation for each
    /// slot that had art and was edited (dirty). Empty dirty set still closes.
    void onWallpaperSlotsSaved(
        std::function<void(const std::array<Presentation, kWallpaperSlotCount>& drafts,
                           const std::array<bool, kWallpaperSlotCount>& dirty)> cb) {
        m_wallpaperSlotsSavedCb = std::move(cb);
    }
    /// Fired once on Save for art-bundle mode. drafts/dirty sized to slot count.
    void onArtSlotsSaved(
        std::function<void(const std::vector<ArtSlotInfo>& slots,
                           const std::vector<Presentation>& drafts,
                           const std::vector<Presentation>& heroPortraitDrafts,
                           const std::vector<bool>& dirty)> cb) {
        m_artSlotsSavedCb = std::move(cb);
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
    enum class Mode { Hero, Slot, Wallpaper, Art };

    bool isMultiTabMode() const {
        return m_mode == Mode::Wallpaper || m_mode == Mode::Art;
    }
    int multiTabCount() const;
    void loadSourceTexture();
    void enterAdjust();
    void endAdjustKeep();
    void activateFocused();
    void moveFocus(int dx, int dy);
    void setPortraitSlot(bool portrait);
    void setWallpaperSlot(int index);
    void cycleWallpaperSlot(int delta);
    void setArtSlot(int index);
    void cycleArtSlot(int delta);
    void markMultiDirty();
    void toggleFit();
    void resetActiveSlot();
    void saveAndClose();
    void cancelAndClose();
    bool isPortraitCanvas() const { return m_canvasH > m_canvasW + 0.5f; }
    nxui::Rect panelRect() const;
    nxui::Rect tabsRect(const nxui::Rect& panel) const;
    nxui::Rect contentRect(const nxui::Rect& panel) const;
    nxui::Rect previewFrame(const nxui::Rect& content) const;
    /// Crop window. previewFrame is the HOME face, so this is the full preview.
    nxui::Rect previewArtRect(const nxui::Rect& frame) const;
    nxui::Rect saveButtonRect(const nxui::Rect& content) const;
    nxui::Rect cancelButtonRect(const nxui::Rect& content) const;
    nxui::Rect focusRectFor(FocusItem item) const;
    nxui::Rect multiTabRect(const nxui::Rect& tabs, int index, bool topRail) const;
    void drawTab(nxui::Renderer& ren, const nxui::Rect& r, const std::string& label,
                 bool selected, bool focused, bool enabled = true) const;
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
    bool m_wallpaperPortrait = false;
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

    // Wallpaper multi-slot (Theme Shop Customize).
    std::array<WallpaperSlotInfo, kWallpaperSlotCount> m_wallpaperSlots{};
    std::array<Presentation, kWallpaperSlotCount> m_wallpaperDrafts{};
    std::array<bool, kWallpaperSlotCount> m_wallpaperDirty{};
    int m_wallpaperSlotIndex = 0;

    // Title/folder artwork multi-kind tabs.
    std::vector<ArtSlotInfo> m_artSlots;
    std::vector<Presentation> m_artDrafts;
    std::vector<Presentation> m_artHeroPortraitDrafts;
    std::vector<bool> m_artDirty;
    int m_artSlotIndex = 0;

    // Adjust-mode touch: one-finger drag pan, two-finger pinch zoom.
    bool m_touchPanActive = false;
    bool m_pinchActive = false;
    float m_touchLastX = 0.f;
    float m_touchLastY = 0.f;
    float m_pinchLastDist = 0.f;

    std::function<void()> m_closedCb;
    std::function<void(std::uint64_t, bool)> m_savedCb;
    std::function<void(const std::array<Presentation, kWallpaperSlotCount>&,
                       const std::array<bool, kWallpaperSlotCount>&)> m_wallpaperSlotsSavedCb;
    std::function<void(const std::vector<ArtSlotInfo>&,
                       const std::vector<Presentation>&,
                       const std::vector<Presentation>&,
                       const std::vector<bool>&)> m_artSlotsSavedCb;
};
