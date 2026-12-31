#pragma once

#include "ArtworkTabItems.hpp"
#include "TabbedOverlayScreen.hpp"
#include <nxui/core/Texture.hpp>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace nxui {
class GpuDevice;
class Renderer;
class ThreadPool;
}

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
        int memberCount = 0;
        int capacity = 0;
        bool folderFull = false;
    };

    struct SoftwareEntry {
        std::uint64_t titleId = 0;
        std::string name;
        std::string publisher;
        bool gameCard = false;
        bool homebrew = false;
        bool member = false;
        bool publisherLoaded = false;
        bool lastPlayedLoaded = false;
        bool playtimeLoaded = false;
        std::uint64_t playtimeSeconds = 0;
        std::uint32_t lastPlayedMinutes = 0xFFFFFFFFu;
    };

    FolderOptionsScreen();

    void setFolder(const FolderInfo& info);
    void refreshArtwork(const settings::artwork::State& art, int tileSizeIndex);
    void setCoverTexture(nxui::Texture* cover) { m_folder.cover = cover; }
    void setRenderContext(nxui::GpuDevice* gpu, nxui::Renderer* renderer,
                          nxui::ThreadPool* pool);
    void setSoftwareCatalog(std::vector<SoftwareEntry> entries);
    void setSoftwareSortFilter(int sort, int filter, int origin);
    void setFolderName(std::string name) { m_folder.name = std::move(name); }
    bool isSoftwareTab() const { return usesCustomContentLayout(); }
    bool softwareSearchActive() const { return !m_softwareSearch.empty(); }
    enum class SoftwareMenu { None, Sort, Origin, Filter };
    bool softwareDropdownActive() const { return m_softwareMenu != SoftwareMenu::None; }
    void setSearchQuery(std::string query);
    void refreshSoftwareMembership(std::uint32_t folderId,
                                   int memberCount, int capacity, bool folderFull,
                                   const std::function<bool(std::uint64_t)>& isMember);
    void applySoftwarePlayStats(
        const std::function<void(SoftwareEntry&)>& fill);
    std::vector<SoftwareEntry>& softwareEntries() { return m_software; }
    void refreshSoftwareView() { rebuildSoftwareView(); }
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
    using SoftwareToggleCb = std::function<bool(std::uint64_t titleId, bool member)>;
    void onSoftwareToggle(SoftwareToggleCb cb) { m_softwareToggleCb = std::move(cb); }
    void onSoftwareSortChange(IntCb cb) { m_softwareSortCb = std::move(cb); }
    void onSoftwareFilterChange(IntCb cb) { m_softwareFilterCb = std::move(cb); }
    void onSoftwareOriginChange(IntCb cb) { m_softwareOriginCb = std::move(cb); }
    void onSoftwareNeedPlayStats(std::function<void(bool lastPlayed, bool playtime)> cb) {
        m_softwareNeedPlayStatsCb = std::move(cb);
    }
    void onSoftwareNeedPublisher(std::function<void(SoftwareEntry&)> cb) {
        m_softwareNeedPublisherCb = std::move(cb);
    }

protected:
    void buildTabs() override;
    // Matches top/bottom panel padding (~24–30): preview sits at y+24 (92 tall),
    // content starts at kInnerPad + headerH. 110 leaves ~24px under the preview.
    float overlayHeaderHeight() const override { return 110.f; }
    float overlayTabWidth() const override { return 250.f; }
    void drawOverlayHeader(nxui::Renderer& ren, const nxui::Rect& panel,
                           float opacity) override;
    bool usesCustomContentLayout() const override {
        return !m_tabs.empty() && m_tabIndex == static_cast<int>(m_tabs.size()) - 1;
    }
    void drawCustomContent(nxui::Renderer& ren, const nxui::Rect& panel,
                           const nxui::Rect& content, float opacity) override;
    void updateCustomContent(float dt) override;
    bool handleCustomPressA() override;
    bool handleCustomPressB() override;
    bool handleCustomPressX() override;
    bool handleCustomPressY() override;
    bool handleCustomPressPlus() override;
    bool handleCustomPressZL() override;
    bool handleCustomPressZR() override;
    bool modalActive() const override { return softwareDropdownActive(); }
    void handleModalButton(nxui::Button button) override;
    void handleModalDirection(nxui::FocusDirection direction) override;
    bool handleModalTouch(nxui::Input& input) override;
    nxui::Rect focusCursorClipRect(const nxui::Rect& panel) const override;
    bool handleCustomNavUp() override;
    bool handleCustomNavDown() override;
    bool handleCustomNavLeft() override;
    bool handleCustomNavRight() override;
    bool handleCustomTouch(nxui::Input& input, const nxui::Rect& panel,
                           const nxui::Rect& tabs, const nxui::Rect& content) override;
    std::string currentAccessibilitySummary() const override;

private:
    void rebuildTabsPreservingFocus();
    void rebuildSoftwareView();
    void ensureSoftwareMeta();
    void pumpSoftwarePlayStats();
    void pumpSoftwareThumbs();
    void evictSoftwareThumbs();
    int softwareCols() const;
    int softwareVisibleRows() const;
    nxui::Rect softwareHeaderRect(const nxui::Rect& content) const;
    nxui::Rect softwareGridRect(const nxui::Rect& content) const;
    float softwareCellSize(const nxui::Rect& content) const;
    nxui::Rect softwareCellRect(const nxui::Rect& content, int visibleIndex) const;
    nxui::Rect softwareHeaderButtonRect(const nxui::Rect& content, int button) const;
    int softwareHeaderButtonCount() const;
    nxui::Rect softwareMenuRect(const nxui::Rect& content) const;
    nxui::Rect softwareMenuOptionRect(const nxui::Rect& content, int option) const;
    int softwareMenuOptionCount() const;
    void enterSoftwareContent();
    void setSoftwareSort(int sort);
    void setSoftwareFilter(int filter);
    void setSoftwareOrigin(int origin);
    void openSoftwareMenu(SoftwareMenu menu);
    void closeSoftwareMenu();
    void applySoftwareMenu();
    void requestSoftwareSearch();
    void clearSoftwareSearch();
    bool softwarePlayStatsPending() const;
    bool toggleFocusedSoftware();

    enum class SoftwareFocus { Header, Grid };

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

    nxui::GpuDevice* m_gpu = nullptr;
    nxui::Renderer* m_renderer = nullptr;
    nxui::ThreadPool* m_threadPool = nullptr;
    std::vector<SoftwareEntry> m_software;
    std::vector<int> m_softwareView;
    int m_softwareSort = 0;
    int m_softwareFilter = 0;
    int m_softwareOrigin = 0;
    std::string m_softwareSearch;
    SoftwareFocus m_softwareFocus = SoftwareFocus::Grid;
    int m_softwareHeaderIndex = 0;
    int m_softwareIndex = 0;
    int m_softwareScrollRow = 0;
    SoftwareMenu m_softwareMenu = SoftwareMenu::None;
    int m_softwareMenuHover = 0;
    SoftwareToggleCb m_softwareToggleCb;
    IntCb m_softwareSortCb;
    IntCb m_softwareFilterCb;
    IntCb m_softwareOriginCb;
    std::function<void(bool, bool)> m_softwareNeedPlayStatsCb;
    std::function<void(SoftwareEntry&)> m_softwareNeedPublisherCb;
    struct SoftwareThumbLoad {
        std::shared_ptr<std::vector<std::uint8_t>> bytes;
        std::future<void> done;
    };
    std::unordered_map<std::uint64_t, std::unique_ptr<nxui::Texture>> m_softwareThumbs;
    std::unordered_map<std::uint64_t, SoftwareThumbLoad> m_softwareThumbLoads;
    bool m_softwarePlayStatsComplete = false;
};
