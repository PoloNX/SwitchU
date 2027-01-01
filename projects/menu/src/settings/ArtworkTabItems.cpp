#include "ArtworkTabItems.hpp"

#include <nxui/core/I18n.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace settings::artwork {
namespace {

using Item = TabbedOverlayScreen::SettingItem;
using steamgriddb::slots::ArtFamily;

constexpr std::uint32_t kIconImage = 0xE3F4;
constexpr std::uint32_t kIconEdit = 0xE3C9;
constexpr std::uint32_t kIconDelete = 0xE872;
constexpr float kThumbSize = 64.f;

void applyChips(Item& row, bool canEdit, bool canClear, bool showEditClear = true) {
    // Keep non-empty labels so focus/hit helpers treat chips as present; ActionRow
    // hides the text whenever an icon codepoint is set.
    row.primaryIconCp = kIconImage;
    row.buttonLabel = "Select";
    if (showEditClear) {
        // Always reserve Edit + Clear for a steady rhythm; dim when invalid.
        row.tertiaryIconCp = kIconEdit;
        row.tertiaryButtonLabel = "Edit";
        row.tertiaryEnabled = canEdit;
        row.secondaryIconCp = kIconDelete;
        row.secondaryButtonLabel = "Clear";
        row.secondaryEnabled = canClear;
    }
}

void bindTarget(Item& row, const ArtTarget& target, const Callbacks& callbacks) {
    row.type = TabbedOverlayScreen::ItemType::Action;
    row.showPreviewThumb = true;
    row.previewThumbSize = kThumbSize;
    row.compactRow = true;
    row.onChange = [select = callbacks.select, target](Item&) {
        if (select) select(target);
    };
    if (!row.tertiaryButtonLabel.empty())
        row.onTertiary = [adjust = callbacks.adjust, target](Item&) {
            if (adjust) adjust(target);
        };
    if (!row.secondaryButtonLabel.empty())
        row.onSecondary = [clear = callbacks.clear, target](Item&) {
            if (clear) clear(target);
        };
}

ArtTarget currentFaceTarget(int sizeIndex) {
    using namespace steamgriddb::slots;
    const TileSpan span = spanForSizeIndex(sizeIndex);
    switch (familyForSpan(span.cols, span.rows)) {
    case ArtFamily::Wide:
        return {ArtworkKind::GridWide, 0, 0};
    case ArtFamily::Tall:
        return {ArtworkKind::Poster, 2, 3}; // shared tall override key
    case ArtFamily::Square:
    default:
        return {ArtworkKind::GridSquare, 2, 2};
    }
}

} // namespace

ArtTarget adjustTargetForCurrent(int sizeIndex) {
    using namespace steamgriddb::slots;
    const TileSpan span = spanForSizeIndex(sizeIndex);
    switch (familyForSpan(span.cols, span.rows)) {
    case ArtFamily::Wide:
        // Crop frame = this wide span (4x1 / 3x2 / …), not always 2x1.
        return {ArtworkKind::GridWide, span.cols, span.rows};
    case ArtFamily::Tall:
        // Crop frame = this tall span (1x2 / 1x3 / 2x3).
        return {ArtworkKind::Poster, span.cols, span.rows};
    case ArtFamily::Square:
    default:
        return {ArtworkKind::GridSquare, span.cols, span.rows};
    }
}

void appendArtworkItems(std::vector<Item>& items, const State& state,
                        const Callbacks& callbacks, bool iconOnly, bool railOnly,
                        bool includeRail) {
    auto& i18n = nxui::I18n::instance();
    using namespace steamgriddb::slots;

    auto appendRailRow = [&]() {
        Item rail;
        rail.label = i18n.tr("siderail.artwork", "Side rail");
        rail.description = state.hasRail || state.hasRailPresentation
            ? i18n.tr("siderail.artwork_custom_desc",
                      "Face shown on the side rail.")
            : i18n.tr("siderail.artwork_inherit_desc",
                      "Uses the 1x1 art until you set a rail face.");
        rail.previewThumb = state.railThumb
            ? state.railThumb
            : (state.squareThumb ? state.squareThumb : state.systemIconThumb);
        rail.extraHeight = 4.f;
        const bool canEdit = state.hasRail || state.hasGridSquare || state.hasIcon
            || state.hasRailPresentation;
        const bool canClear = state.hasRail || state.hasRailPresentation;
        applyChips(rail, canEdit, canClear);
        bindTarget(rail, {ArtworkKind::Rail, 0, 0}, callbacks);
        items.push_back(std::move(rail));
    };

    if (railOnly) {
        if (state.showEmptySlotArtToggle) {
            Item artToggle;
            artToggle.type = TabbedOverlayScreen::ItemType::Toggle;
            artToggle.recessedWell = true;
            artToggle.compactRow = true;
            artToggle.label = i18n.tr("game.cartridge_empty_art", "Art");
            artToggle.description = i18n.tr(
                "game.cartridge_empty_art_desc",
                "Default or custom empty-slot art.");
            artToggle.boolVal = state.emptySlotArt;
            artToggle.anim01 = artToggle.boolVal ? 1.f : 0.f;
            artToggle.onChange = [toggle = callbacks.emptySlotArt](Item& self) {
                if (toggle)
                    toggle(self.boolVal);
            };
            items.push_back(std::move(artToggle));
        }
        appendRailRow();
        return;
    }
    if (state.showEmptySlotArtToggle) {
        Item artToggle;
        artToggle.type = TabbedOverlayScreen::ItemType::Toggle;
        artToggle.recessedWell = true;
        artToggle.compactRow = true;
        artToggle.label = i18n.tr("game.cartridge_empty_art", "Art");
        artToggle.description = i18n.tr(
            "game.cartridge_empty_art_desc",
            "Default or custom empty-slot art.");
        artToggle.boolVal = state.emptySlotArt;
        artToggle.anim01 = artToggle.boolVal ? 1.f : 0.f;
        artToggle.onChange = [toggle = callbacks.emptySlotArt](Item& self) {
            if (toggle)
                toggle(self.boolVal);
        };
        items.push_back(std::move(artToggle));
    }
    if (includeRail)
        appendRailRow();

    const TileSpan current = spanForSizeIndex(state.currentSizeIndex);
    const ArtFamily family = familyForSpan(current.cols, current.rows);
    const bool hideCurrent = iconOnly || (current.cols == 1 && current.rows == 1);

    if (!hideCurrent) {
        Item row;
        const std::string sizeLabel = spanKey(current.cols, current.rows);
        {
            std::string t = i18n.tr("game.artwork.custom_size", "Custom {size}");
            const auto pos = t.find("{size}");
            row.label = (pos != std::string::npos)
                ? t.replace(pos, 6, sizeLabel)
                : ("Custom " + sizeLabel);
        }
        ArtTarget target = currentFaceTarget(state.currentSizeIndex);
        bool hasArt = false;
        bool canEdit = false;
        bool canClear = false;
        nxui::Texture* thumb = nullptr;

        if (family == ArtFamily::Wide) {
            row.description = state.hasCurrentSlotOverride
                || state.hasCurrentSlotPresentation
                ? i18n.tr("game.artwork.current_wide_custom_desc",
                          "Wide size override.")
                : i18n.tr("game.artwork.current_wide_desc",
                          "Inherits Wide Poster.");
            hasArt = state.hasCurrentSlotOverride || state.hasGridWide || state.hasHero;
            thumb = state.wideFaceThumb ? state.wideFaceThumb
                : (state.wideThumb ? state.wideThumb : state.heroThumb);
            canEdit = hasArt;
            // Clear only this size's override/crop. Wide Poster stays on its own row.
            canClear = state.hasCurrentSlotOverride || state.hasCurrentSlotPresentation;
            // Select saves this span only, so Poster / Wide parents stay independent.
            target = adjustTargetForCurrent(state.currentSizeIndex);
        } else if (family == ArtFamily::Tall) {
            row.description = state.hasCurrentSlotOverride
                || state.hasCurrentSlotPresentation
                ? i18n.tr("game.artwork.current_tall_custom_desc",
                          "Override for this tall size.")
                : i18n.tr("game.artwork.current_tall_desc",
                          "Inherits Poster until customized.");
            hasArt = state.hasCurrentSlotOverride || state.hasPoster
                || ((current.cols == 2 && current.rows == 3) && state.hasTallOverride);
            // tallOverrideThumb is the effective tall face (own art or poster+crop).
            thumb = state.tallOverrideThumb ? state.tallOverrideThumb
                                            : state.posterThumb;
            canEdit = hasArt;
            canClear = state.hasCurrentSlotPresentation || state.hasCurrentSlotOverride
                || ((current.cols == 2 && current.rows == 3) && state.hasTallOverride);
            target = adjustTargetForCurrent(state.currentSizeIndex);
        } else {
            row.description = state.hasSquare2x2
                ? i18n.tr("game.artwork.current_2x2_custom_desc",
                          "Override for 2x2 (lock screen stays 1x1).")
                : i18n.tr("game.artwork.current_2x2_desc",
                          "Inherits Icon until customized.");
            hasArt = state.hasSquare2x2 || state.hasGridSquare || state.hasIcon
                || state.systemIconThumb;
            thumb = state.square2x2Thumb ? state.square2x2Thumb
                : (state.squareThumb ? state.squareThumb : state.systemIconThumb);
            canEdit = state.hasSquare2x2 || state.hasGridSquare || state.hasIcon;
            // 2×2 only clears its own override/crop — Icon row owns 1×1 art.
            canClear = state.hasCurrentSlotOverride || state.hasCurrentSlotPresentation
                || state.hasSquare2x2;
            target = adjustTargetForCurrent(state.currentSizeIndex);
        }

        row.previewThumb = thumb;
        row.recessedWell = true;
        row.extraHeight = 4.f;
        // One-line subtitle + compact row height (wide tiles share short copy).
        row.compactRow = true;
        applyChips(row, canEdit, canClear);
        bindTarget(row, target, callbacks);
        // Edit crops in the live tile aspect (1x2, 4x1, …), not a shared proxy.
        {
            const ArtTarget adjust = adjustTargetForCurrent(state.currentSizeIndex);
            row.onTertiary = [adjustCb = callbacks.adjust, adjust](Item&) {
                if (adjustCb) adjustCb(adjust);
            };
            if (family != ArtFamily::Square) {
                row.onSecondary = [clearCb = callbacks.clear, adjust](Item&) {
                    if (clearCb) clearCb(adjust);
                };
            }
        }
        items.push_back(std::move(row));
    }

    {
        Item icon;
        icon.label = i18n.tr("game.artwork.icon", "Icon");
        icon.description = i18n.tr(
            "game.artwork.icon_desc",
            "1x1 tile and lock screen.");
        // Prefer custom square/icon; otherwise show the installed title icon.
        icon.previewThumb = state.squareThumb ? state.squareThumb : state.systemIconThumb;
        const bool hasCustom = (state.hasGridSquare || state.hasIcon)
            && !state.bundledDefaultIcon;
        icon.extraHeight = 4.f;
        applyChips(icon, hasCustom || state.hasGridSquare || state.hasIcon, hasCustom);
        if (iconOnly) {
            icon.description = i18n.tr(
                "siderail.system_icon_desc",
                "Glyph shown on the side rail.");
        }
        bindTarget(icon, {ArtworkKind::Icon, 0, 0}, callbacks);
        // Clear on {Icon,0,0} also drops gridsquare.img (see clearSteamGridDbArtwork).
        items.push_back(std::move(icon));
    }

    if (iconOnly)
        return;

    {
        Item poster;
        poster.label = i18n.tr("game.steamgriddb.poster", "Poster");
        poster.description = i18n.tr(
            "game.artwork.poster_row_desc",
            "Single-row view and tall-tile default.");
        poster.previewThumb = state.posterThumb;
        poster.extraHeight = 4.f;
        applyChips(poster, state.hasPoster,
                   state.hasPoster && !state.bundledDefaultPoster);
        bindTarget(poster, {ArtworkKind::Poster, 0, 0}, callbacks);
        items.push_back(std::move(poster));
    }

    {
        Item wide;
        wide.label = i18n.tr("game.steamgriddb.poster_wide", "Wide Poster");
        wide.description = i18n.tr(
            "game.artwork.wide_poster_row_desc",
            "Wide-tile default.");
        wide.previewThumb = state.wideThumb;
        wide.extraHeight = 4.f;
        applyChips(wide, state.hasGridWide,
                   state.hasGridWide && !state.bundledDefaultWide);
        bindTarget(wide, {ArtworkKind::GridWide, 0, 0}, callbacks);
        items.push_back(std::move(wide));
    }

    {
        Item hero;
        hero.label = i18n.tr("game.steamgriddb.hero", "Hero");
        hero.description = i18n.tr(
            "game.artwork.hero_desc",
            "HOME backdrop behind this title.");
        hero.previewThumb = state.heroThumb;
        hero.extraHeight = 4.f;
        applyChips(hero, state.hasHero,
                   state.hasHero && !state.bundledDefaultHero);
        bindTarget(hero, {ArtworkKind::Hero, 0, 0}, callbacks);
        items.push_back(std::move(hero));
    }

    {
        Item logo;
        logo.label = i18n.tr("game.steamgriddb.logo", "Logo");
        logo.description = i18n.tr(
            "game.artwork.logo_desc",
            "Logo overlaid on the hero.");
        logo.previewThumb = state.logoThumb;
        logo.extraHeight = 4.f;
        // Logos have no crop editor. Clear still has to work — the backend
        // already drops logo.img; the Artwork row used to hide that action.
        applyChips(logo, false, state.hasLogo);
        bindTarget(logo, {ArtworkKind::Logo, 0, 0}, callbacks);
        items.push_back(std::move(logo));
    }
}

void appendTileSizeItems(std::vector<Item>& items, int selectedIndex,
                         std::function<void(int)> onSelect,
                         bool previewEnabled,
                         std::function<void(bool)> onPreviewChange,
                         int gridColumns, int gridRows) {
    auto& i18n = nxui::I18n::instance();
    using namespace steamgriddb::slots;
    const int selected = std::clamp(selectedIndex, 0, kGameTileSizeCount - 1);
    // Schematic page must fit every offered span (4-wide / 3-tall) and match
    // the live HOME grid so 3x2 / 4x2 are not drawn as if the page were 4x3.
    int previewGridCols = std::clamp(gridColumns, 1, 8);
    int previewGridRows = std::clamp(gridRows, 1, 8);
    for (const TileSpan& span : kGameTileSizes) {
        previewGridCols = std::max(previewGridCols, span.cols);
        previewGridRows = std::max(previewGridRows, span.rows);
    }
    previewGridCols = std::clamp(previewGridCols, 1, 8);
    previewGridRows = std::clamp(previewGridRows, 1, 8);

    if (onPreviewChange) {
        Item preview;
        preview.type = TabbedOverlayScreen::ItemType::Toggle;
        preview.recessedWell = true;
        preview.label = i18n.tr("game.tile_size.preview", "Preview");
        preview.description = i18n.tr(
            "game.tile_size.preview_desc",
            "Peek HOME while browsing sizes.");
        preview.boolVal = previewEnabled;
        preview.anim01 = preview.boolVal ? 1.f : 0.f;
        preview.onChange = [onPreviewChange](Item& self) {
            if (onPreviewChange)
                onPreviewChange(self.boolVal);
        };
        items.push_back(std::move(preview));
    }

    // Two columns like the Folders tab: landscape/square on the left,
    // portrait on the right — each column small → large by cell count.
    // Interleave so halfWidth pairs land side-by-side.
    static constexpr TileSpan kLandscape[] = {
        {1, 1}, {2, 1}, {3, 1}, {2, 2}, {4, 1}, {3, 2}, {4, 2},
    };
    static constexpr TileSpan kPortrait[] = {
        {1, 2}, {1, 3}, {2, 3},
    };
    constexpr int kLeftN = static_cast<int>(std::size(kLandscape));
    constexpr int kRightN = static_cast<int>(std::size(kPortrait));
    const int rows = std::max(kLeftN, kRightN);

    Item hint;
    hint.type = TabbedOverlayScreen::ItemType::Info;
    hint.label = i18n.tr(
        "game.tile_size.columns_hint",
        "Landscape left · Portrait right");
    items.push_back(std::move(hint));

    auto pushChoice = [&](TileSpan span) {
        const int index = sizeIndexForSpan(span.cols, span.rows);
        Item choice;
        choice.type = TabbedOverlayScreen::ItemType::Choice;
        choice.choiceGroup = "tile_size";
        choice.halfWidth = true;
        choice.compactRow = true;
        choice.label = spanKey(span.cols, span.rows);
        choice.intVal = index;
        choice.boolVal = (index == selected);
        choice.anim01 = choice.boolVal ? 1.f : 0.f;
        choice.previewSpanCols = span.cols;
        choice.previewSpanRows = span.rows;
        choice.previewGridCols = previewGridCols;
        choice.previewGridRows = previewGridRows;
        choice.peekBackground = previewEnabled;
        choice.peekRetainSiblings = previewEnabled;
        choice.onChange = [onSelect](Item& self) {
            if (onSelect) onSelect(self.intVal);
        };
        items.push_back(std::move(choice));
    };

    for (int r = 0; r < rows; ++r) {
        // Emit left then right so halfWidth pairing keeps landscape | portrait.
        // Extra landscape rows after portrait ends land as solo left cells.
        if (r < kLeftN)
            pushChoice(kLandscape[static_cast<std::size_t>(r)]);
        if (r < kRightN)
            pushChoice(kPortrait[static_cast<std::size_t>(r)]);
    }
}

} // namespace settings::artwork
