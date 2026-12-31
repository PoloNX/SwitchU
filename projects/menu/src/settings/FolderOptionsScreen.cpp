#include "FolderOptionsScreen.hpp"
#include "widgets/FolderPalette.hpp"
#include "widgets/FolderStyleDraw.hpp"
#include "core/FolderStore.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

std::string ellipsize(nxui::Font* font, std::string text, float maxWidth) {
    if (!font || font->measure(text).x <= maxWidth)
        return text;
    while (!text.empty()) {
        text.pop_back();
        if (font->measure(text + "...").x <= maxWidth)
            return text + "...";
    }
    return "...";
}

} // namespace

FolderOptionsScreen::FolderOptionsScreen()
    : TabbedOverlayScreen(ScreenMode::FolderOptions) {
    constexpr float width = 920.f;
    setRect({(1280.f - width) * 0.5f, 32.f, width, 656.f});
}

void FolderOptionsScreen::setRenderContext(nxui::GpuDevice* gpu, nxui::Renderer* renderer,
                                           nxui::ThreadPool* pool) {
    m_gpu = gpu;
    m_renderer = renderer;
    m_threadPool = pool;
}

void FolderOptionsScreen::setFolder(const FolderInfo& info) {
    m_folder = info;
    m_softwareSearch.clear();
    m_softwareIndex = 0;
    m_softwareScrollRow = 0;
    m_softwareFocus = SoftwareFocus::Grid;
    m_softwareHeaderIndex = 0;
    m_softwareMenu = SoftwareMenu::None;
    m_softwareMenuHover = 0;
    m_softwarePlayStatsComplete = false;
    m_folder.colorIndex = std::clamp(m_folder.colorIndex, 0,
                                    switchu::folders::kFolderColorMaxIndex);
    m_folder.gridColumns = switchu::folders::clampFolderGridColumns(m_folder.gridColumns);
    m_folder.gridRows = switchu::folders::clampFolderGridRows(m_folder.gridRows);
    m_folder.tileSizeIndex = std::clamp(m_folder.tileSizeIndex, 0,
                                        steamgriddb::slots::kGameTileSizeCount - 1);
    m_folder.styleIndex = switchu::folders::normalizeFolderStyle(m_folder.styleIndex);
    m_folder.defaultViewIndex = std::clamp(m_folder.defaultViewIndex, 0, 2);
    m_tabs.clear();
    m_cachedTabContentWidgets.clear();
    warmup();
}

void FolderOptionsScreen::refreshArtwork(const settings::artwork::State& art,
                                         int tileSizeIndex) {
    m_folder.art = art;
    m_folder.tileSizeIndex = std::clamp(tileSizeIndex, 0,
                                        steamgriddb::slots::kGameTileSizeCount - 1);
    if (!m_active && !m_animating)
        return;
    rebuildTabsPreservingFocus();
}

void FolderOptionsScreen::rebuildTabsPreservingFocus() {
    const int tab = m_tabIndex;
    const int content = m_contentIdx;
    const FocusArea area = m_focusArea;
    buildTabs();
    if (tab >= 0 && tab < (int)m_tabs.size())
        m_tabIndex = tab;
    ensureTabLoaded(m_tabIndex);
    rebuildContentItems();
    const int focusables = focusableCount();
    m_contentIdx = focusables > 0 ? std::clamp(content, 0, focusables - 1) : 0;
    m_focusArea = area;
}

void FolderOptionsScreen::buildTabs() {
    auto& i18n = nxui::I18n::instance();
    m_tabs.clear();

    Tab management;
    management.name = i18n.tr("folder.management", "Management");
    management.glyph = TabGlyph::System;

    SettingItem open;
    open.label = i18n.tr("folder.open_title", "Open folder");
    open.buttonLabel = i18n.tr("button.open", "Open");
    open.type = ItemType::Action;
    open.onChange = [this](SettingItem&) { if (m_openCb) m_openCb(); };
    management.items.push_back(std::move(open));

    if (m_folder.sideRailPin) {
        SettingItem move;
        move.label = i18n.tr("siderail.to_grid", "Move to HOME grid");
        move.buttonLabel = i18n.tr("button.move", "Move");
        move.type = ItemType::Action;
        move.onChange = [this](SettingItem&) { if (m_moveCb) m_moveCb(); };
        management.items.push_back(std::move(move));
    }

    SettingItem rename;
    rename.label = i18n.tr("folder.rename_title", "Folder name");
    rename.buttonLabel = i18n.tr("button.rename", "Rename");
    rename.type = ItemType::Action;
    rename.onChange = [this](SettingItem&) { if (m_renameCb) m_renameCb(); };
    management.items.push_back(std::move(rename));

    SettingItem danger;
    danger.type = ItemType::Section;
    danger.label = i18n.tr("folder.danger_zone", "Remove");
    management.items.push_back(std::move(danger));

    SettingItem erase;
    erase.label = i18n.tr("folder.delete", "Delete folder");
    erase.buttonLabel = i18n.tr("button.delete", "Delete");
    erase.description = i18n.tr("folder.delete_desc", "Games inside will return to HOME.");
    erase.type = ItemType::Action;
    erase.destructive = true;
    erase.onChange = [this](SettingItem&) { if (m_deleteCb) m_deleteCb(); };
    management.items.push_back(std::move(erase));
    m_tabs.push_back(std::move(management));

    Tab appearance;
    appearance.name = i18n.tr("folder.appearance", "Appearance");
    appearance.glyph = TabGlyph::Themes;

    SettingItem defaultView;
    defaultView.label = i18n.tr("folder.default_view", "Default folder view");
    defaultView.description = i18n.tr(
        "folder.default_view_desc",
        "Layout used when any folder is opened.");
    defaultView.type = ItemType::Selector;
    defaultView.compactRow = true;
    defaultView.options = {
        i18n.tr("folder.default_view_auto", "Auto"),
        i18n.tr("folder.default_view_grid", "Grid"),
        i18n.tr("folder.default_view_line", "Single-row"),
    };
    defaultView.intVal = m_folder.defaultViewIndex;
    defaultView.onChange = [this](SettingItem& self) {
        m_folder.defaultViewIndex = std::clamp(self.intVal, 0, 2);
        if (m_defaultViewCb) m_defaultViewCb(m_folder.defaultViewIndex);
    };
    appearance.items.push_back(std::move(defaultView));

    auto sliderFromValue = [](int value, int minValue, int maxValue) {
        const int steps = std::max(1, maxValue - minValue);
        return static_cast<float>(value - minValue) / static_cast<float>(steps);
    };
    auto valueFromSlider = [](float floatVal, int minValue, int maxValue) {
        const int steps = std::max(1, maxValue - minValue);
        return std::clamp(
            minValue + static_cast<int>(std::round(
                std::clamp(floatVal, 0.f, 1.f) * static_cast<float>(steps))),
            minValue, maxValue);
    };
    auto applyGridLayout = [this]() {
        const int columns = switchu::folders::clampFolderGridColumns(m_folder.gridColumns);
        const int rows = switchu::folders::clampFolderGridRows(m_folder.gridRows);
        m_folder.gridColumns = columns;
        m_folder.gridRows = rows;
        if (!m_gridLayoutCb)
            return true;
        if (m_gridLayoutCb(columns, rows))
            return true;
        return false;
    };

    SettingItem columns;
    columns.label = i18n.tr("folder.columns", "Columns");
    columns.description = i18n.tr(
        "folder.grid_desc", "Grid size for this folder.");
    columns.type = ItemType::Slider;
    columns.compactRow = true;
    columns.sliderSteps = switchu::folders::kFolderGridColumnsMax
        - switchu::folders::kFolderGridColumnsMin;
    columns.floatVal = sliderFromValue(
        m_folder.gridColumns,
        switchu::folders::kFolderGridColumnsMin,
        switchu::folders::kFolderGridColumnsMax);
    columns.anim01 = columns.floatVal;
    columns.infoText = std::to_string(m_folder.gridColumns);
    columns.onChange = [this, applyGridLayout, sliderFromValue, valueFromSlider](
                           SettingItem& self) {
        const int previous = m_folder.gridColumns;
        m_folder.gridColumns = valueFromSlider(
            self.floatVal,
            switchu::folders::kFolderGridColumnsMin,
            switchu::folders::kFolderGridColumnsMax);
        self.floatVal = sliderFromValue(
            m_folder.gridColumns,
            switchu::folders::kFolderGridColumnsMin,
            switchu::folders::kFolderGridColumnsMax);
        self.anim01 = self.floatVal;
        self.infoText = std::to_string(m_folder.gridColumns);
        if (!applyGridLayout()) {
            m_folder.gridColumns = previous;
            rebuildTabsPreservingFocus();
        }
    };
    appearance.items.push_back(std::move(columns));

    SettingItem rows;
    rows.label = i18n.tr("folder.rows", "Rows");
    rows.type = ItemType::Slider;
    rows.compactRow = true;
    rows.sliderSteps = switchu::folders::kFolderGridRowsMax
        - switchu::folders::kFolderGridRowsMin;
    rows.floatVal = sliderFromValue(
        m_folder.gridRows,
        switchu::folders::kFolderGridRowsMin,
        switchu::folders::kFolderGridRowsMax);
    rows.anim01 = rows.floatVal;
    rows.infoText = std::to_string(m_folder.gridRows);
    rows.onChange = [this, applyGridLayout, sliderFromValue, valueFromSlider](
                        SettingItem& self) {
        const int previous = m_folder.gridRows;
        m_folder.gridRows = valueFromSlider(
            self.floatVal,
            switchu::folders::kFolderGridRowsMin,
            switchu::folders::kFolderGridRowsMax);
        self.floatVal = sliderFromValue(
            m_folder.gridRows,
            switchu::folders::kFolderGridRowsMin,
            switchu::folders::kFolderGridRowsMax);
        self.anim01 = self.floatVal;
        self.infoText = std::to_string(m_folder.gridRows);
        if (!applyGridLayout()) {
            m_folder.gridRows = previous;
            rebuildTabsPreservingFocus();
        }
    };
    appearance.items.push_back(std::move(rows));

    SettingItem style;
    style.label = i18n.tr("folder.style", "Folder style");
    style.description = i18n.tr(
        "folder.style_desc",
        "Change look and feel (of all folders)");
    style.type = ItemType::Selector;
    style.compactRow = true;
    style.options = {
        i18n.tr("folder.style_none", "None"),
        i18n.tr("folder.style_classic", "Classic"),
        i18n.tr("folder.style_simple", "Simple"),
        i18n.tr("folder.style_minimal", "Minimal"),
        i18n.tr("folder.style_ring", "Ring"),
        i18n.tr("folder.style_manila", "Manila"),
        i18n.tr("folder.style_label", "Label"),
        i18n.tr("folder.style_stack", "Stack"),
        i18n.tr("folder.style_spine", "Spine"),
    };
    style.intVal = switchu::folders::folderStyleToUiIndex(m_folder.styleIndex);
    style.cycleOnLeftRight = true;
    style.previewDropdownHover = true;
    auto applyStyleIndex = [this](SettingItem& self) {
        m_folder.styleIndex = switchu::folders::normalizeFolderStyle(
            switchu::folders::folderStyleFromUiIndex(self.intVal));
    };
    style.onPreview = [this, applyStyleIndex](SettingItem& self) {
        applyStyleIndex(self);
        if (m_stylePreviewCb) m_stylePreviewCb(m_folder.styleIndex);
        else if (m_styleCb) m_styleCb(m_folder.styleIndex);
    };
    style.onChange = [this, applyStyleIndex](SettingItem& self) {
        applyStyleIndex(self);
        if (m_styleCb) m_styleCb(m_folder.styleIndex);
    };
    appearance.items.push_back(std::move(style));

    SettingItem cover;
    cover.label = i18n.tr("folder.show_cover", "Show cover");
    cover.description = i18n.tr(
        "folder.show_cover_desc",
        "Show first apps icon on folders.");
    cover.type = ItemType::Toggle;
    cover.compactRow = true;
    cover.boolVal = m_folder.showCover;
    cover.anim01 = cover.boolVal ? 1.f : 0.f;
    cover.onChange = [this](SettingItem& self) {
        m_folder.showCover = self.boolVal;
        if (m_coverCb) m_coverCb(m_folder.showCover);
    };
    appearance.items.push_back(std::move(cover));

    SettingItem colorSection;
    colorSection.type = ItemType::Section;
    colorSection.label = i18n.tr("folder.color", "Folder color");
    appearance.items.push_back(std::move(colorSection));

    struct ColorChoice {
        const char* key;
        const char* fallback;
    };
    static constexpr ColorChoice kColors[] = {
        {"folder.color_blue", "Blue"},
        {"folder.color_green", "Green"},
        {"folder.color_yellow", "Yellow"},
        {"folder.color_orange", "Orange"},
        {"folder.color_red", "Red"},
        {"folder.color_pink", "Pink"},
        {"folder.color_purple", "Purple"},
        {"folder.color_gray", "Gray"},
        {"folder.color_teal", "Teal"},
        {"folder.color_brown", "Brown"},
    };
    const int selectedColor = std::clamp(m_folder.colorIndex, 0,
                                         switchu::folders::kFolderColorMaxIndex);
    appearance.items.back().label =
        i18n.tr("folder.color", "Folder color") + "  ·  "
        + i18n.tr(kColors[selectedColor].key, kColors[selectedColor].fallback);
    for (int i = 0; i < switchu::folders::kFolderColorCount; ++i) {
        SettingItem choice;
        choice.type = ItemType::Choice;
        choice.choiceGroup = "folder_color";
        choice.gridColumns = 5;
        choice.compactRow = true;
        choice.showPreviewColor = true;
        choice.previewColor = switchu::folders::colorForIndex(i);
        choice.label = i18n.tr(kColors[i].key, kColors[i].fallback);
        choice.intVal = i;
        choice.boolVal = (i == selectedColor);
        choice.anim01 = choice.boolVal ? 1.f : 0.f;
        choice.onChange = [this](SettingItem& self) {
            m_folder.colorIndex = std::clamp(
                self.intVal, 0, switchu::folders::kFolderColorMaxIndex);
            if (m_colorCb) m_colorCb(m_folder.colorIndex);
            if (m_tabIndex >= 0 && m_tabIndex < (int)m_tabs.size()) {
                auto& i18nNow = nxui::I18n::instance();
                for (auto& row : m_tabs[m_tabIndex].items) {
                    if (row.type == ItemType::Section
                        && row.label.find(i18nNow.tr("folder.color", "Folder color")) == 0) {
                        row.label = i18nNow.tr("folder.color", "Folder color") + "  ·  "
                            + self.label;
                        break;
                    }
                }
            }
        };
        appearance.items.push_back(std::move(choice));
    }
    m_tabs.push_back(std::move(appearance));

    Tab tile;
    tile.name = i18n.tr("folder.tile_size", "Tile Size");
    tile.glyph = TabGlyph::TileSize;
    settings::artwork::appendTileSizeItems(
        tile.items, m_folder.tileSizeIndex,
        [this](int index) {
            m_folder.tileSizeIndex = index;
            if (m_tileSizeCb) m_tileSizeCb(m_folder.tileSizeIndex);
            // Tile Size + Artwork share sizeIndex; HOME preview updates in the cb.
        },
        m_tileSizePreview,
        [this](bool enabled) {
            m_tileSizePreview = enabled;
            if (m_tileSizePreviewCb)
                m_tileSizePreviewCb(enabled);
            rebuildTabsPreservingFocus();
        },
        m_gridColumns, m_gridRows);
    m_tabs.push_back(std::move(tile));

    Tab artwork;
    artwork.name = i18n.tr("game.artwork_tab", "Artwork");
    artwork.glyph = TabGlyph::SteamGridDb;
    {
        // Invoke member callbacks at click time — setFolder/buildTabs often runs
        // before showFolderContextMenu rebinds the callbacks, and capturing them
        // by value left rows dead or wired to the previous folder (search leak).
        settings::artwork::State state = m_folder.art;
        state.currentSizeIndex = std::clamp(m_folder.tileSizeIndex, 0,
                                            steamgriddb::slots::kGameTileSizeCount - 1);
        if (!state.systemIconThumb && m_folder.cover)
            state.systemIconThumb = m_folder.cover;
        settings::artwork::Callbacks callbacks;
        callbacks.select = [this](const ArtTarget& target) {
            if (m_selectArtworkCb) m_selectArtworkCb(target);
        };
        callbacks.adjust = [this](const ArtTarget& target) {
            if (m_adjustArtworkCb) m_adjustArtworkCb(target);
        };
        callbacks.clear = [this](const ArtTarget& target) {
            if (m_clearArtworkCb) m_clearArtworkCb(target);
        };
        settings::artwork::appendArtworkItems(
            artwork.items, state, callbacks, /*iconOnly=*/false,
            /*railOnly=*/false, m_folder.sideRailPin);
    }

    SettingItem overrideHeroes;
    overrideHeroes.label = i18n.tr("folder.override_title_heroes", "Override Title Heroes");
    overrideHeroes.description = i18n.tr(
        "folder.override_title_heroes_desc",
        "Use folders hero for all folder items.");
    overrideHeroes.type = ItemType::Toggle;
    overrideHeroes.boolVal = m_folder.overrideTitleHeroes;
    overrideHeroes.anim01 = overrideHeroes.boolVal ? 1.f : 0.f;
    overrideHeroes.enabled = m_folder.art.hasHero;
    // Line the label up with the Hero row, which starts after its thumbnail.
    overrideHeroes.compactRow = true;
    overrideHeroes.showPreviewThumb = true;
    overrideHeroes.previewThumbSize = 64.f;
    overrideHeroes.onChange = [this](SettingItem& self) {
        m_folder.overrideTitleHeroes = self.boolVal;
        if (m_overrideTitleHeroesCb) m_overrideTitleHeroesCb(m_folder.overrideTitleHeroes);
    };
    // Keep Override Title Heroes directly under the Hero row.
    {
        const std::string heroLabel = i18n.tr("game.steamgriddb.hero", "Hero");
        auto it = std::find_if(artwork.items.begin(), artwork.items.end(),
                               [&heroLabel](const SettingItem& item) {
            return item.label == heroLabel;
        });
        if (it != artwork.items.end())
            ++it;
        artwork.items.insert(it, std::move(overrideHeroes));
    }
    m_tabs.push_back(std::move(artwork));

    Tab software;
    software.name = i18n.tr("folder.software", "Software");
    software.glyph = TabGlyph::Folders;
    m_tabs.push_back(std::move(software));

    // Management, Appearance, Tile Size, Artwork, Software → requested order.
    if (m_tabs.size() == 5) {
        Tab tile = std::move(m_tabs[2]);
        Tab art = std::move(m_tabs[3]);
        m_tabs[2] = std::move(art);
        m_tabs[3] = std::move(tile);
    }

    m_cachedTabContentWidgets.clear();
    m_cachedTabContentWidgets.resize(m_tabs.size());
    rebuildTabBar();
    rebuildContentItems();
}

void FolderOptionsScreen::drawOverlayHeader(nxui::Renderer& ren,
                                             const nxui::Rect& panel,
                                             float opacity) {
    if (!m_theme || !m_font || !m_smallFont)
        return;

    const nxui::Rect shell{panel.x + 30.f, panel.y + 24.f, 92.f, 92.f};
    switchu::folders::FolderStyleDrawArgs preview;
    preview.renderer = &ren;
    preview.bounds = shell;
    preview.radius = 18.f;
    preview.scale = 1.f;
    preview.opacity = opacity;
    preview.styleIndex = m_folder.styleIndex;
    preview.accent = switchu::folders::colorForIndex(m_folder.colorIndex);
    preview.themeMode = m_theme->mode;
    preview.drawName = false;
    preview.showCover = m_folder.showCover;
    preview.cover = (m_folder.cover && m_folder.cover->valid()) ? m_folder.cover : nullptr;
    preview.schematicPlaceholder = preview.cover == nullptr;
    switchu::folders::drawFolderStyle(preview);

    const float textX = shell.right() + 24.f;
    const float textW = std::max(0.f, panel.right() - 30.f - textX);
    ren.drawText(ellipsize(m_font, m_folder.name, textW),
                 {textX, panel.y + 38.f}, m_font,
                 m_theme->textPrimary.withAlpha(opacity), 1.f);
    const std::string count = std::to_string(m_folder.itemCount) + " " +
        nxui::I18n::instance().tr("folder.items", "items");
    ren.drawText(count, {textX, panel.y + 82.f}, m_smallFont,
                 m_theme->textSecondary.withAlpha(opacity), 0.82f);
}
