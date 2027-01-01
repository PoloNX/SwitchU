#include "GameOptionsScreen.hpp"
#include <nxui/core/I18n.hpp>
#include <nxui/core/Renderer.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace {
std::string ellipsize(nxui::Font* font, std::string text, float maxWidth, float scale) {
    if (!font || font->measure(text).x * scale <= maxWidth)
        return text;
    while (!text.empty()) {
        text.pop_back();
        if (font->measure(text + "...").x * scale <= maxWidth)
            return text + "...";
    }
    return "...";
}
}

GameOptionsScreen::GameOptionsScreen()
    : TabbedOverlayScreen(ScreenMode::GameOptions) {
    constexpr float width = 920.f;
    setRect({(1280.f - width) * 0.5f, 32.f, width, 656.f});
}

void GameOptionsScreen::setGame(const GameInfo& info) {
    m_game = info;
    m_tabs.clear();
    m_cachedTabContentWidgets.clear();
    warmup();
}

void GameOptionsScreen::refreshGiftWrapImage(nxui::Texture* thumb, bool hasCustom) {
    m_game.giftThumb = thumb;
    m_game.hasCustomGiftImage = hasCustom;
    if (!m_active && !m_animating)
        return;
    rebuildTabsPreservingFocus();
}

void GameOptionsScreen::refreshArtwork(const settings::artwork::State& art) {
    m_game.art = art;
    if (!m_active && !m_animating)
        return;
    rebuildTabsPreservingFocus();
}

void GameOptionsScreen::refreshFolderMembership(bool onLandscapeHome,
                                                bool onPortraitHome,
                                                bool separatePortraitLayout,
                                                std::vector<FolderEntry> folders) {
    m_game.onLandscapeHome = onLandscapeHome;
    m_game.onPortraitHome = onPortraitHome;
    m_game.separatePortraitLayout = separatePortraitLayout;
    m_game.folders = std::move(folders);
    if (!m_active && !m_animating)
        return;
    rebuildTabsPreservingFocus();
}

void GameOptionsScreen::rebuildTabsPreservingFocus() {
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

void GameOptionsScreen::buildTabs() {
    auto& i18n = nxui::I18n::instance();
    // buildTabs() is also called when translations are refreshed. Rebuild
    // from a clean snapshot instead of appending to the previous language's
    // tabs, otherwise every language change duplicates the rail.
    m_tabs.clear();

    if (m_game.systemChrome) {
        Tab artwork;
        artwork.name = i18n.tr("game.artwork_tab", "Artwork");
        artwork.glyph = TabGlyph::SteamGridDb;
        {
            settings::artwork::State state = m_game.art;
            state.currentSizeIndex = 0;
            if (!state.systemIconThumb && m_game.icon)
                state.systemIconThumb = m_game.icon;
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
                artwork.items, state, callbacks, /*iconOnly=*/true);
        }
        m_tabs.push_back(std::move(artwork));

        Tab rail;
        rail.name = i18n.tr("siderail.tab", "Siderail");
        rail.glyph = TabGlyph::Interface;
        if (m_game.canMove) {
            SettingItem move;
            move.label = i18n.tr("game.move", "Move");
            move.buttonLabel = i18n.tr("button.move", "Move");
            move.description = i18n.tr(
                "siderail.move_desc", "Reorder this button on the side rails.");
            move.type = ItemType::Action;
            move.onChange = [this](SettingItem&) { if (m_moveCb) m_moveCb(); };
            rail.items.push_back(std::move(move));
        }
        {
            SettingItem tint;
            tint.label = i18n.tr("clock.rail_pack_tint", "Side rail pack tint");
            tint.description = i18n.tr(
                "siderail.pack_tint_desc",
                "Apply the active icon pack tint to side rail glyphs.");
            tint.type = ItemType::Toggle;
            tint.boolVal = m_game.railPackTint;
            tint.anim01 = tint.boolVal ? 1.f : 0.f;
            tint.onChange = [this](SettingItem& self) {
                m_game.railPackTint = self.boolVal;
                if (m_railPackTintCb) m_railPackTintCb(self.boolVal);
            };
            rail.items.push_back(std::move(tint));
        }
        {
            SettingItem jump;
            jump.label = i18n.tr("siderail.adjust_pack_tint", "Adjust icon pack tint");
            jump.buttonLabel = i18n.tr("button.open", "Open");
            jump.description = i18n.tr(
                "siderail.adjust_pack_tint_desc",
                "Opens Theme Shop on the applied icon pack.");
            jump.type = ItemType::Action;
            jump.indentLevel = 1;
            jump.onChange = [this](SettingItem&) {
                if (m_openPackTintCb) m_openPackTintCb();
            };
            rail.items.push_back(std::move(jump));
        }
        for (const auto& entry : m_game.systemVisibility) {
            SettingItem row;
            row.label = entry.label;
            row.description = entry.visible
                ? i18n.tr("siderail.shown_desc", "Shown on the side rails.")
                : i18n.tr("siderail.hidden_desc",
                          "Hidden — turn on to restore to a free rail slot.");
            row.type = ItemType::Toggle;
            row.boolVal = entry.visible;
            row.anim01 = row.boolVal ? 1.f : 0.f;
            row.halfWidth = true;
            row.compactRow = true;
            const int sysIndex = entry.systemIndex;
            row.onChange = [this, sysIndex](SettingItem& self) {
                if (m_systemVisibilityCb)
                    m_systemVisibilityCb(sysIndex, self.boolVal);
                for (auto& e : m_game.systemVisibility) {
                    if (e.systemIndex == sysIndex) {
                        e.visible = self.boolVal;
                        break;
                    }
                }
                rebuildTabsPreservingFocus();
            };
            rail.items.push_back(std::move(row));
        }
        m_tabs.push_back(std::move(rail));

        if (m_game.showAlbumSettings) {
            Tab album;
            album.name = i18n.tr("album.settings.tab", "Album Settings");
            album.glyph = TabGlyph::Storage;
            {
                SettingItem hint;
                hint.type = ItemType::Info;
                hint.wrapLabel = true;
                hint.wrapDescription = true;
                hint.label = i18n.tr("album.settings.choose",
                                     "Choose default Album action.");
                hint.description = i18n.tr(
                    "album.settings.notes",
                    "Hold R + Album opens Nintendo Album from any default.\n"
                    "Hold touch on Album at any time for the quick menu.");
                album.items.push_back(std::move(hint));
            }
            const int cur = std::clamp(m_game.albumAction, 0, 3);
            auto pushChoice = [&](int mode, const char* key, const char* fallback) {
                SettingItem choice;
                choice.type = ItemType::Choice;
                choice.choiceGroup = "album_action";
                choice.compactRow = true;
                choice.label = i18n.tr(key, fallback);
                choice.intVal = mode;
                choice.boolVal = (mode == cur);
                choice.anim01 = choice.boolVal ? 1.f : 0.f;
                choice.onChange = [this, mode](SettingItem&) {
                    m_game.albumAction = mode;
                    if (m_albumActionCb) m_albumActionCb(mode);
                };
                album.items.push_back(std::move(choice));
            };
            pushChoice(3, "album.settings.native",
                       "Open Nintendo Album");
            pushChoice(0, "album.settings.applet",
                       "Launch hbmenu in Applet Mode");
            pushChoice(1, "album.settings.fullram",
                       "Launch hbmenu with Full RAM");
            pushChoice(2, "album.settings.menu",
                       "Show menu with options");
            m_tabs.push_back(std::move(album));
        }

        m_cachedTabContentWidgets.clear();
        m_cachedTabContentWidgets.resize(m_tabs.size());
        rebuildTabBar();
        rebuildContentItems();
        return;
    }

    Tab data;
    data.name = i18n.tr("game.data_management", "Data");
    data.glyph = TabGlyph::Storage;

    {
        SettingItem rename;
        rename.label = i18n.tr("game.rename", "Rename");
        rename.buttonLabel = i18n.tr("button.rename", "Rename");
        rename.description = i18n.tr(
            "game.rename_desc", "Change the name shown on HOME.");
        rename.type = ItemType::Action;
        rename.onChange = [this](SettingItem&) { if (m_renameCb) m_renameCb(); };
        data.items.push_back(std::move(rename));
    }

    if (m_game.canMove) {
        SettingItem move;
        move.label = i18n.tr("game.move_title", "Move software");
        move.buttonLabel = i18n.tr("button.move", "Move");
        move.description = i18n.tr("game.move_desc", "Move software grid position.");
        move.type = ItemType::Action;
        move.onChange = [this](SettingItem&) { if (m_moveCb) m_moveCb(); };
        data.items.push_back(std::move(move));
    }

    SettingItem erase;
    erase.label = i18n.tr("game.delete_software", "Delete Software");
    erase.buttonLabel = i18n.tr("button.uninstall", "Uninstall");
    erase.description = m_game.gameCard
        ? i18n.tr("game.delete_gamecard_unavailable", "Game card software cannot be deleted from the console.")
        : i18n.tr("game.delete_software_desc", "Delete software from the console.");
    erase.type = m_game.gameCard ? ItemType::Info : ItemType::Action;
    erase.destructive = !m_game.gameCard;
    erase.onChange = [this](SettingItem&) { if (m_deleteSoftwareCb) m_deleteSoftwareCb(); };
    data.items.push_back(std::move(erase));

    if (m_game.suspended) {
        SettingItem close;
        close.label = i18n.tr("game.close_title", "Close software");
        close.buttonLabel = i18n.tr("button.close", "Close");
        close.description = i18n.tr("game.close_desc", "Close the running software. Unsaved progress may be lost.");
        close.type = ItemType::Action;
        close.onChange = [this](SettingItem&) { if (m_closeSoftwareCb) m_closeSoftwareCb(); };
        data.items.push_back(std::move(close));
    }

    {
        SettingItem wrap;
        wrap.label = i18n.tr("themeshop.options.gift_wrap", "Gift wrap new installs");
        wrap.description = i18n.tr(
            "themeshop.options.gift_wrap_desc",
            "New software shows as a gift.");
        wrap.type = ItemType::Toggle;
        wrap.wellGroup = 1;
        wrap.compactRow = true;
        wrap.boolVal = m_game.giftWrapNewInstalls;
        wrap.anim01 = wrap.boolVal ? 1.f : 0.f;
        wrap.onChange = [this](SettingItem& self) {
            m_game.giftWrapNewInstalls = self.boolVal;
            if (m_giftWrapNewInstallsCb)
                m_giftWrapNewInstallsCb(self.boolVal);
            // Nest / un-nest Rewrap under this master toggle.
            rebuildTabsPreservingFocus();
        };
        data.items.push_back(std::move(wrap));
    }

    if (m_game.giftWrapNewInstalls) {
        SettingItem gift;
        gift.label = i18n.tr("game.gift_wrap_image", "Gift wrap image");
        gift.description = m_game.hasCustomGiftImage
            ? i18n.tr("game.gift_wrap_image_custom_desc",
                      "Custom wrapping.")
            : i18n.tr("game.gift_wrap_image_desc",
                      "Image shown on wrapped titles.");
        gift.type = ItemType::Action;
        gift.wellGroup = 1;
        gift.compactRow = true;
        gift.showPreviewThumb = true;
        gift.previewThumb = m_game.giftThumb;
        gift.previewThumbSize = 52.f;
        gift.extraHeight = 6.f;
        gift.primaryIconCp = 0xE3F4;
        gift.buttonLabel = "Select";
        gift.tertiaryIconCp = 0xE3C9;
        gift.tertiaryButtonLabel = "Edit";
        gift.tertiaryEnabled = m_game.giftThumb && m_game.giftThumb->valid();
        gift.secondaryIconCp = 0xE872;
        gift.secondaryButtonLabel = "Clear";
        gift.secondaryEnabled = m_game.hasCustomGiftImage;
        gift.onChange = [this](SettingItem&) {
            if (m_selectGiftWrapCb) m_selectGiftWrapCb();
        };
        gift.onTertiary = [this](SettingItem&) {
            if (m_adjustGiftWrapCb) m_adjustGiftWrapCb();
        };
        gift.onSecondary = [this](SettingItem&) {
            if (m_clearGiftWrapCb) m_clearGiftWrapCb();
        };
        data.items.push_back(std::move(gift));
    }

    if (m_game.giftWrapNewInstalls && m_game.canRewrapTitle) {
        SettingItem rewrap;
        rewrap.label = i18n.tr("game.rewrap_gift", "Rewrap gift");
        rewrap.buttonLabel = i18n.tr("button.rewrap", "Rewrap");
        // One short line — a newline + shortcut used to ellipsize oddly under indent.
        rewrap.description = i18n.tr(
            "game.rewrap_gift_desc",
            "Wrap on HOME. Hold Minus to rewrap.");
        rewrap.type = ItemType::Action;
        rewrap.wellGroup = 1;
        rewrap.compactRow = true;
        rewrap.onChange = [this](SettingItem&) {
            if (m_rewrapGiftCb)
                m_rewrapGiftCb();
        };
        data.items.push_back(std::move(rewrap));
    }
    m_tabs.push_back(std::move(data));

    Tab artwork;
    artwork.name = i18n.tr("game.artwork_tab", "Artwork");
    artwork.glyph = TabGlyph::SteamGridDb;
    {
        settings::artwork::State state = m_game.art;
        state.currentSizeIndex = std::clamp(m_game.sizeIndex, 0,
                                            steamgriddb::slots::kGameTileSizeCount - 1);
        if (!state.systemIconThumb && m_game.icon)
            state.systemIconThumb = m_game.icon;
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
            artwork.items, state, callbacks, /*iconOnly=*/false, m_game.railArtwork);
    }
    m_tabs.push_back(std::move(artwork));

    if (m_game.canResize) {
        Tab tile;
        tile.name = i18n.tr("game.tile_size", "Tile Size");
        tile.glyph = TabGlyph::TileSize;
        settings::artwork::appendTileSizeItems(
            tile.items, m_game.sizeIndex,
            [this](int index) {
                m_game.sizeIndex = index;
                if (m_resizeCb) m_resizeCb(m_game.sizeIndex);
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
    }

    if (m_game.sideRailChrome) {
        Tab rail;
        rail.name = i18n.tr("siderail.tab", "Siderail");
        rail.glyph = TabGlyph::Interface;
        if (m_game.canMove) {
            SettingItem move;
            move.label = i18n.tr("game.move", "Move");
            move.buttonLabel = i18n.tr("button.move", "Move");
            move.description = i18n.tr(
                "siderail.move_desc", "Reorder this button on the side rails.");
            move.type = ItemType::Action;
            move.onChange = [this](SettingItem&) { if (m_moveCb) m_moveCb(); };
            rail.items.push_back(std::move(move));
        }
        {
            SettingItem tint;
            tint.label = i18n.tr("siderail.follow_pack_tint",
                                 "Follow Side rail pack tint");
            tint.description = i18n.tr(
                "siderail.follow_pack_tint_desc",
                "Tint this title when Side rail pack tint is on in the clock menu.");
            tint.type = ItemType::Toggle;
            tint.boolVal = m_game.railPackTint;
            tint.anim01 = tint.boolVal ? 1.f : 0.f;
            tint.onChange = [this](SettingItem& self) {
                m_game.railPackTint = self.boolVal;
                if (m_railPackTintCb) m_railPackTintCb(self.boolVal);
            };
            rail.items.push_back(std::move(tint));
        }
        {
            SettingItem jump;
            jump.label = i18n.tr("siderail.adjust_pack_tint", "Adjust icon pack tint");
            jump.buttonLabel = i18n.tr("button.open", "Open");
            jump.description = i18n.tr(
                "siderail.adjust_pack_tint_desc",
                "Opens Theme Shop on the applied icon pack.");
            jump.type = ItemType::Action;
            jump.indentLevel = 1;
            jump.onChange = [this](SettingItem&) {
                if (m_openPackTintCb) m_openPackTintCb();
            };
            rail.items.push_back(std::move(jump));
        }
        for (const auto& entry : m_game.systemVisibility) {
            SettingItem row;
            row.label = entry.label;
            row.description = entry.visible
                ? i18n.tr("siderail.shown_desc", "Shown on the side rails.")
                : i18n.tr("siderail.hidden_desc",
                          "Hidden — turn on to restore to a free rail slot.");
            row.type = ItemType::Toggle;
            row.boolVal = entry.visible;
            row.anim01 = row.boolVal ? 1.f : 0.f;
            row.halfWidth = true;
            row.compactRow = true;
            const int sysIndex = entry.systemIndex;
            row.onChange = [this, sysIndex](SettingItem& self) {
                if (m_systemVisibilityCb)
                    m_systemVisibilityCb(sysIndex, self.boolVal);
                for (auto& e : m_game.systemVisibility) {
                    if (e.systemIndex == sysIndex) {
                        e.visible = self.boolVal;
                        break;
                    }
                }
                rebuildTabsPreservingFocus();
            };
            rail.items.push_back(std::move(row));
        }
        m_tabs.push_back(std::move(rail));
    }

    // Folders second-to-last (4/5 on HOME, 3/4 when Tile Size is hidden).
    {
        Tab foldersTab;
        foldersTab.name = i18n.tr("game.folders.title", "Folders");
        foldersTab.glyph = TabGlyph::Folders;

        int activeMemberships = 0;
        if (m_game.onLandscapeHome)
            ++activeMemberships;
        if (m_game.separatePortraitLayout && m_game.onPortraitHome)
            ++activeMemberships;
        for (const auto& entry : m_game.folders) {
            if (entry.member)
                ++activeMemberships;
        }
        const std::string requiredDesc = i18n.tr(
            "game.folders.min_one_desc",
            "Required: software must stay in at least one location.");

        // Membership only — Separate Portrait Layout lives in Settings → Display.
        // Default: one HOME row. With separate layout on: Landscape | Portrait pair.
        {
            const bool separate = m_game.separatePortraitLayout;
            const bool landLocked = m_game.onLandscapeHome && activeMemberships <= 1;
            SettingItem land;
            land.type = ItemType::Toggle;
            land.compactRow = true;
            land.halfWidth = separate;
            land.label = separate
                ? i18n.tr("game.folders.landscape_home", "Landscape HOME")
                : i18n.tr("game.folders.home", "HOME");
            land.description = landLocked
                ? requiredDesc
                : (separate
                       ? std::string{}
                       : i18n.tr("game.folders.home_desc",
                                 "Show this software on HOME."));
            land.boolVal = m_game.onLandscapeHome;
            land.anim01 = land.boolVal ? 1.f : 0.f;
            land.enabled = !landLocked;
            land.onChange = [this](SettingItem& self) {
                if (m_landscapeHomeCb)
                    m_landscapeHomeCb(self.boolVal);
            };
            foldersTab.items.push_back(std::move(land));

            if (separate) {
                const bool portLocked =
                    m_game.onPortraitHome && activeMemberships <= 1;
                SettingItem port;
                port.type = ItemType::Toggle;
                port.compactRow = true;
                port.halfWidth = true;
                port.label = i18n.tr("game.folders.portrait_home", "Portrait HOME");
                port.description = portLocked ? requiredDesc : std::string{};
                port.boolVal = m_game.onPortraitHome;
                port.anim01 = port.boolVal ? 1.f : 0.f;
                port.enabled = !portLocked;
                port.onChange = [this](SettingItem& self) {
                    if (m_portraitHomeCb)
                        m_portraitHomeCb(self.boolVal);
                };
                foldersTab.items.push_back(std::move(port));
            }
        }

        if (m_game.folders.empty()) {
            SettingItem empty;
            empty.type = ItemType::Info;
            empty.label = i18n.tr("game.folders.none", "No folders yet");
            empty.description = i18n.tr(
                "game.folders.none_desc",
                "Create a folder from HOME to add this software to collections.");
            foldersTab.items.push_back(std::move(empty));
        } else {
            if (m_game.folders.size() > 1) {
                SettingItem sortRow;
                sortRow.type = ItemType::Selector;
                sortRow.recessedWell = true;
                sortRow.label = i18n.tr("game.folders.sort", "Sort folders");
                // One short line — two-line fit overflowed the well.
                sortRow.description = i18n.tr(
                    "game.folders.sort_desc",
                    "Order of the list below.");
                sortRow.options = {
                    i18n.tr("game.folders.sort_az", "A - Z"),
                    i18n.tr("game.folders.sort_za", "Z - A"),
                    i18n.tr("game.folders.sort_selected", "Selected first"),
                    i18n.tr("game.folders.sort_most", "Most titles"),
                    i18n.tr("game.folders.sort_fewest", "Fewest titles"),
                    i18n.tr("game.folders.sort_created", "Created"),
                };
                sortRow.intVal = std::clamp(m_game.folderSort, 0,
                                            static_cast<int>(sortRow.options.size()) - 1);
                sortRow.onChange = [this](SettingItem& self) {
                    m_game.folderSort = std::clamp(self.intVal, 0, 5);
                    if (m_folderSortCb)
                        m_folderSortCb(m_game.folderSort);
                    rebuildTabsPreservingFocus();
                };
                foldersTab.items.push_back(std::move(sortRow));
            }

            std::vector<FolderEntry> sorted = m_game.folders;
            auto cmpNameAsc = [](const FolderEntry& a, const FolderEntry& b) {
                const std::size_t len = std::min(a.name.size(), b.name.size());
                for (std::size_t i = 0; i < len; ++i) {
                    const unsigned char ca = static_cast<unsigned char>(
                        std::tolower(static_cast<unsigned char>(a.name[i])));
                    const unsigned char cb = static_cast<unsigned char>(
                        std::tolower(static_cast<unsigned char>(b.name[i])));
                    if (ca != cb) return ca < cb;
                }
                if (a.name.size() != b.name.size())
                    return a.name.size() < b.name.size();
                return a.id < b.id;
            };
            const int sortMode = std::clamp(m_game.folderSort, 0, 5);
            std::sort(sorted.begin(), sorted.end(), [&](const FolderEntry& a, const FolderEntry& b) {
                switch (sortMode) {
                    case 1: // Z - A
                        return cmpNameAsc(b, a);
                    case 2: // Selected first
                        if (a.member != b.member) return a.member > b.member;
                        return cmpNameAsc(a, b);
                    case 3: // Most titles
                        if (a.titleCount != b.titleCount) return a.titleCount > b.titleCount;
                        return cmpNameAsc(a, b);
                    case 4: // Fewest titles
                        if (a.titleCount != b.titleCount) return a.titleCount < b.titleCount;
                        return cmpNameAsc(a, b);
                    case 5: // Created (folder ID)
                        return a.id < b.id;
                    default: // A - Z
                        return cmpNameAsc(a, b);
                }
            });

            for (const auto& entry : sorted) {
                const bool locked = entry.member && activeMemberships <= 1;
                const bool fullBlocked = !entry.member && entry.full;
                SettingItem item;
                item.label = entry.name;
                item.type = ItemType::Toggle;
                item.halfWidth = true;
                item.boolVal = entry.member;
                item.anim01 = item.boolVal ? 1.f : 0.f;
                item.enabled = !locked && !fullBlocked;
                if (fullBlocked) {
                    item.description = i18n.tr("game.folders.full_desc", "Folder is full.");
                } else if (locked) {
                    item.description = requiredDesc;
                } else if (entry.titleCount == 0) {
                    item.description = i18n.tr("game.folders.empty_desc", "Empty folder");
                } else {
                    char buf[64]{};
                    std::snprintf(buf, sizeof(buf),
                                  entry.titleCount == 1 ? "%zu title" : "%zu titles",
                                  entry.titleCount);
                    item.description = buf;
                }
                const std::uint32_t folderId = entry.id;
                item.onChange = [this, folderId](SettingItem& self) {
                    if (m_folderMembershipCb)
                        m_folderMembershipCb(folderId, self.boolVal);
                };
                foldersTab.items.push_back(std::move(item));
            }
        }
        m_tabs.push_back(std::move(foldersTab));
    }

    // Information last — metadata after Data / Artwork / Tile Size / Folders.
    Tab info;
    info.name = i18n.tr("game.information", "Information");
    info.glyph = TabGlyph::About;
    SettingItem version;
    version.label = i18n.tr("game.version", "Version");
    version.type = ItemType::Info;
    version.infoText = m_game.version;
    info.items.push_back(std::move(version));

    char id[17]{};
    std::snprintf(id, sizeof(id), "%016lX", static_cast<unsigned long>(m_game.titleId));
    SettingItem titleId;
    titleId.label = i18n.tr("game.title_id", "Title ID");
    titleId.type = ItemType::Info;
    titleId.infoText = id;
    info.items.push_back(std::move(titleId));

    const int openPakPlayers = std::max(m_game.openPakPlayers, m_game.openPakFriends);
    if (m_game.openPakActive && openPakPlayers > 0) {
        SettingItem openPak;
        openPak.label = i18n.tr("game.openpak_online", "OpenPak Online");
        openPak.type = ItemType::Info;
        openPak.infoText = std::to_string(openPakPlayers) + " "
            + i18n.tr("widget.openpak_online_count", "online");
        if (m_game.openPakFriends > 0) {
            const std::string friendWord = m_game.openPakFriends == 1
                ? i18n.tr("game.openpak_friend_one", "friend")
                : i18n.tr("game.openpak_friend_many", "friends");
            openPak.infoText += " - " + std::to_string(m_game.openPakFriends) + " " + friendWord;
        }
        info.items.push_back(std::move(openPak));
    }
    if (m_game.openPakActive && m_game.openPakEvent) {
        SettingItem openPakEvent;
        openPakEvent.label = i18n.tr("game.openpak_event", "OpenPak Event");
        openPakEvent.type = ItemType::Info;
        openPakEvent.infoText = m_game.openPakEventTitle.empty()
            ? i18n.tr("game.openpak_event_live", "Live")
            : m_game.openPakEventTitle;
        info.items.push_back(std::move(openPakEvent));
    }
    m_tabs.push_back(std::move(info));

    m_cachedTabContentWidgets.clear();
    m_cachedTabContentWidgets.resize(m_tabs.size());
    rebuildTabBar();
    rebuildContentItems();
}

void GameOptionsScreen::drawOverlayHeader(nxui::Renderer& ren, const nxui::Rect& panel, float opacity) {
    if (!m_theme || !m_font || !m_smallFont)
        return;

    const float pad = 30.f;
    const float iconSize = 92.f;
    nxui::Rect iconRect{panel.x + pad, panel.y + pad, iconSize, iconSize};
    if (m_game.icon && m_game.icon->valid()) {
        ren.drawTextureRounded(m_game.icon, iconRect, 18.f, nxui::Color::white().withAlpha(opacity));
    } else {
        ren.drawRoundedRect(iconRect, m_theme->panelBorder.withAlpha(0.38f * opacity), 18.f);
    }

    float textX = iconRect.right() + 24.f;
    float textW = std::max(0.f, panel.right() - pad - textX);
    ren.drawText(ellipsize(m_font, m_game.name, textW, 1.f),
                 {textX, panel.y + 34.f}, m_font, m_theme->textPrimary.withAlpha(opacity), 1.f);

    std::string version = nxui::I18n::instance().tr("game.version", "Version") + " " + m_game.version;
    ren.drawText(ellipsize(m_smallFont, version, textW, 0.78f),
                 {textX, panel.y + 78.f}, m_smallFont, m_theme->textSecondary.withAlpha(opacity), 0.78f);
    ren.drawText(ellipsize(m_smallFont, m_game.publisher, textW, 0.78f),
                 {textX, panel.y + 103.f}, m_smallFont, m_theme->textSecondary.withAlpha(0.92f * opacity), 0.78f);

    float dividerY = panel.y + pad + overlayHeaderHeight() - 14.f;
    ren.drawRoundedRect({panel.x + pad, dividerY, panel.width - pad * 2.f, 1.5f},
                        m_theme->panelBorder.withAlpha(0.25f * opacity), 0.75f);
}
