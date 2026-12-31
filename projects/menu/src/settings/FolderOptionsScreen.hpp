#pragma once

#include "ArtworkTabItems.hpp"
#include "TabbedOverlayScreen.hpp"
#include <nxui/core/Texture.hpp>
#include <algorithm>
#include <cstdint>
#include <string>

class FolderOptionsScreen final : public TabbedOverlayScreen {
public:
    struct FolderInfo {
        std::uint32_t id = 0;
        std::string name;
        int itemCount = 0;
        int colorIndex = 0;
        // Landscape folder grid. Portrait is derived from these.
        int gridColumns = 5;
        int gridRows = 3;
        // HOME grid span: canonical index into kGameTileSizes.
        int tileSizeIndex = 0;
        int styleIndex = 0;
        // 0 = Auto, 1 = Grid, 2 = Single-row. Global for all folders.
        int defaultViewIndex = 0;
        bool showCover = false;
        settings::artwork::State art;
        bool overrideTitleHeroes = false;
        nxui::Texture* cover = nullptr;
        bool sideRailPin = false;
    };

    FolderOptionsScreen();

    void setFolder(const FolderInfo& info);
    void refreshArtwork(const settings::artwork::State& art, int tileSizeIndex);
    void setCoverTexture(nxui::Texture* cover) { m_folder.cover = cover; }
    void setFolderName(std::string name) { m_folder.name = std::move(name); }
    void onOpen(VoidCb cb) { m_openCb = std::move(cb); }
    void onMove(VoidCb cb) { m_moveCb = std::move(cb); }
    void onRename(VoidCb cb) { m_renameCb = std::move(cb); }
    void onDelete(VoidCb cb) { m_deleteCb = std::move(cb); }
    void onColorChange(IntCb cb) { m_colorCb = std::move(cb); }
    using GridLayoutCb = std::function<bool(int columns, int rows)>;
    void onGridLayoutChange(GridLayoutCb cb) { m_gridLayoutCb = std::move(cb); }
    void onTileSizeChange(IntCb cb) { m_tileSizeCb = std::move(cb); }
    void setTileSizePreviewState(bool enabled) { m_tileSizePreview = enabled; }
    void setGridLayoutState(int columns, int rows) {
        m_gridColumns = std::max(1, columns);
        m_gridRows = std::max(1, rows);
    }
    void onTileSizePreviewChange(BoolCb cb) {
        m_tileSizePreviewCb = std::move(cb);
    }
    void onStyleChange(IntCb cb) { m_styleCb = std::move(cb); }
    void onStylePreview(IntCb cb) { m_stylePreviewCb = std::move(cb); }
    void onDefaultViewChange(IntCb cb) { m_defaultViewCb = std::move(cb); }
    void onCoverChange(BoolCb cb) { m_coverCb = std::move(cb); }
    using ArtTarget = settings::artwork::ArtTarget;
    void onSelectArtwork(std::function<void(const ArtTarget&)> cb) {
        m_selectArtworkCb = std::move(cb);
    }
    void onAdjustArtwork(std::function<void(const ArtTarget&)> cb) {
        m_adjustArtworkCb = std::move(cb);
    }
    void onClearArtwork(std::function<void(const ArtTarget&)> cb) {
        m_clearArtworkCb = std::move(cb);
    }
    void onOverrideTitleHeroesChange(BoolCb cb) { m_overrideTitleHeroesCb = std::move(cb); }

protected:
    void buildTabs() override;
    // Matches top/bottom panel padding (~24–30): preview sits at y+24 (92 tall),
    // content starts at kInnerPad + headerH. 110 leaves ~24px under the preview.
    float overlayHeaderHeight() const override { return 110.f; }
    float overlayTabWidth() const override { return 250.f; }
    void drawOverlayHeader(nxui::Renderer& ren, const nxui::Rect& panel,
                           float opacity) override;

private:
    void rebuildTabsPreservingFocus();

    FolderInfo m_folder;
    bool m_tileSizePreview = false;
    int m_gridColumns = 5;
    int m_gridRows = 3;
    BoolCb m_tileSizePreviewCb;
    VoidCb m_openCb;
    VoidCb m_moveCb;
    VoidCb m_renameCb;
    VoidCb m_deleteCb;
    IntCb m_colorCb;
    GridLayoutCb m_gridLayoutCb;
    IntCb m_tileSizeCb;
    IntCb m_styleCb;
    IntCb m_stylePreviewCb;
    IntCb m_defaultViewCb;
    BoolCb m_coverCb;
    std::function<void(const ArtTarget&)> m_selectArtworkCb;
    std::function<void(const ArtTarget&)> m_adjustArtworkCb;
    std::function<void(const ArtTarget&)> m_clearArtworkCb;
    BoolCb m_overrideTitleHeroesCb;
};
