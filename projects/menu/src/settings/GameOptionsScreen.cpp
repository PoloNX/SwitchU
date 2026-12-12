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

void GameOptionsScreen::refreshArtworkPresence(bool hasHero, bool hasLogo, bool hasIcon,
                                               bool hasPoster, bool hasPosterWide,
                                               bool hasHeroPresentation,
                                               bool hasSquareCover) {
    m_game.hasHeroArt = hasHero;
    m_game.hasLogoArt = hasLogo;
    m_game.hasIconArt = hasIcon;
    m_game.hasPosterArt = hasPoster;
    m_game.hasPosterWideArt = hasPosterWide;
    m_game.hasHeroPresentation = hasHeroPresentation;
    m_game.hasSquareCoverArt = hasSquareCover;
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

    Tab data;
    data.name = i18n.tr("game.data_management", "Data Management");
    data.glyph = TabGlyph::Storage;

    if (m_game.canMove) {
        SettingItem move;
        move.label = i18n.tr("game.move_title", "Move software");
        move.buttonLabel = i18n.tr("button.move", "Move");
        move.description = i18n.tr("game.move_desc", "Move software grid position.");
        move.type = ItemType::Action;
        move.onChange = [this](SettingItem&) { if (m_moveCb) m_moveCb(); };
        data.items.push_back(std::move(move));
    }

    {
        SettingItem wrap;
        wrap.label = i18n.tr("themeshop.options.gift_wrap", "Gift wrap new installs");
        wrap.description = i18n.tr(
            "themeshop.options.gift_wrap_desc",
            "New software appears as a gift on HOME.");
        wrap.type = ItemType::Toggle;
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

    if (m_game.giftWrapNewInstalls && m_game.canRewrapTitle) {
        SettingItem rewrap;
        rewrap.label = i18n.tr("game.rewrap_gift", "Rewrap gift");
        rewrap.buttonLabel = i18n.tr("button.rewrap", "Rewrap");
        rewrap.description =
            i18n.tr("game.rewrap_gift_desc",
                    "Wrap this software as a gift on HOME again.")
            + "\n"
            + i18n.tr("game.rewrap_gift_shortcut",
                      "Shortcut: Hold Plus to rewrap.");
        rewrap.type = ItemType::Action;
        rewrap.indentLevel = 1;
        rewrap.onChange = [this](SettingItem&) {
            if (m_rewrapGiftCb)
                m_rewrapGiftCb();
        };
        data.items.push_back(std::move(rewrap));
    }

    if (m_game.suspended) {
        SettingItem close;
        close.label = i18n.tr("game.close_title", "Close software");
        close.buttonLabel = i18n.tr("button.close", "Close");
        close.description = i18n.tr("game.close_desc", "Close the running software. Unsaved progress may be lost.");
        close.type = ItemType::Action;
        close.onChange = [this](SettingItem&) { if (m_closeSoftwareCb) m_closeSoftwareCb(); };
        data.items.push_back(std::move(close));
    }

    if (!data.items.empty()) {
        SettingItem danger;
        danger.type = ItemType::Section;
        danger.label = i18n.tr("game.danger_zone", "Remove");
        data.items.push_back(std::move(danger));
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
    m_tabs.push_back(std::move(data));

    if (m_game.canResize) {
        Tab tile;
        tile.name = i18n.tr("game.tile_size", "Tile Size");
        tile.glyph = TabGlyph::TileSize;

        // ASCII "x" avoids mojibake if the source encoding is wrong.
        // 1x2 dropped — cell aspect (~1:2) can't match poster (2:3); use 2x3.
        // 3x2 dropped — SGDB "Poster wide" (460x215) crops badly in a 3x2 cell.
        // 4x2 kept — same 2:1 aspect as 2x1 (larger twin; Hero / Poster wide).
        struct TileChoice {
            const char* label;
            const char* descKey;
            const char* desc;
            int cols;
            int rows;
        };
        const TileChoice choices[] = {
            {"1x1", "game.tile_size_1x1_desc", "Square · icon or cover", 1, 1},
            {"2x1", "game.tile_size_2x1_desc", "Wide · Poster wide", 2, 1},
            {"4x2", "game.tile_size_4x2_desc", "Large wide · Poster wide", 4, 2},
            {"2x2", "game.tile_size_2x2_desc", "Large square · icon or cover", 2, 2},
            {"2x3", "game.tile_size_2x3_desc", "Tall · Poster", 2, 3},
        };
        const int selected = std::clamp(m_game.sizeIndex, 0, 4);
        for (int i = 0; i < 5; ++i) {
            SettingItem choice;
            choice.type = ItemType::Choice;
            choice.choiceGroup = "tile_size";
            choice.label = choices[i].label;
            choice.description = i18n.tr(choices[i].descKey, choices[i].desc);
            choice.intVal = i;
            choice.boolVal = (i == selected);
            choice.anim01 = choice.boolVal ? 1.f : 0.f;
            choice.previewSpanCols = choices[i].cols;
            choice.previewSpanRows = choices[i].rows;
            choice.previewGridCols = 4;
            choice.previewGridRows = 3;
            choice.onChange = [this](SettingItem& self) {
                m_game.sizeIndex = std::clamp(self.intVal, 0, 4);
                if (m_resizeCb) m_resizeCb(m_game.sizeIndex);
            };
            tile.items.push_back(std::move(choice));
        }
        m_tabs.push_back(std::move(tile));
    }

    Tab artwork;
    artwork.name = "SteamGridDB";
    artwork.glyph = TabGlyph::SteamGridDb;
    auto addArtworkActions = [this, &artwork, &i18n](const char* labelKey,
                                                     const char* label,
                                                     const char* descriptionKey,
                                                     const char* description,
                                                     ArtworkKind kind,
                                                     bool hasArt) {
        SettingItem row;
        row.label = i18n.tr(labelKey, label);
        row.buttonLabel = i18n.tr("button.select", "Select");
        if (hasArt) {
            row.secondaryButtonLabel = i18n.tr("button.clear_x", "×");
            row.onSecondary = [this, kind](SettingItem&) {
                if (m_clearArtworkCb) m_clearArtworkCb(kind);
            };
        }
        row.description = i18n.tr(descriptionKey, description);
        row.type = ItemType::Action;
        row.onChange = [this, kind](SettingItem&) {
            if (m_selectArtworkCb) m_selectArtworkCb(kind);
        };
        artwork.items.push_back(std::move(row));
    };
    addArtworkActions("game.steamgriddb.hero", "Hero",
                      "game.steamgriddb.hero_desc",
                      "Choose a hero image.",
                      ArtworkKind::Hero, m_game.hasHeroArt);
    {
        SettingItem customize;
        customize.type = ItemType::Action;
        customize.label = i18n.tr("game.steamgriddb.customize_hero", "Customize Hero");
        customize.buttonLabel = i18n.tr("button.open", "Open");
        if (m_game.hasHeroPresentation) {
            customize.secondaryButtonLabel = i18n.tr("button.clear_x", "×");
            customize.onSecondary = [this](SettingItem&) {
                if (m_clearHeroPresentationCb) m_clearHeroPresentationCb();
            };
        }
        customize.description = i18n.tr("game.steamgriddb.customize_hero_desc",
            "Crop and pan this title's hero.");
        customize.indentLevel = 1;
        customize.enabled = m_game.hasHeroArt;
        customize.onChange = [this](SettingItem&) {
            if (m_customizeHeroCb) m_customizeHeroCb();
        };
        artwork.items.push_back(std::move(customize));
    }
    addArtworkActions("game.steamgriddb.logo", "Logo",
                      "game.steamgriddb.logo_desc",
                      "Choose a logo.",
                      ArtworkKind::Logo, m_game.hasLogoArt);
    addArtworkActions("game.steamgriddb.poster", "Poster",
                      "game.steamgriddb.poster_desc",
                      "Tall art in single-row and 2x3.",
                      ArtworkKind::Poster, m_game.hasPosterArt);
    // Always list Poster wide so it can be set before/after resizing;
    // art still applies on 2x1 / 4x2 faces.
    addArtworkActions("game.steamgriddb.poster_wide", "Poster wide",
                      "game.steamgriddb.poster_wide_desc",
                      "Landscape grid art for 2x1 / 4x2 tiles.",
                      ArtworkKind::PosterWide, m_game.hasPosterWideArt);
    addArtworkActions("game.steamgriddb.icon", "Replacement icon",
                      "game.steamgriddb.icon_desc",
                      "Applies to 1x1 and 2x2.",
                      ArtworkKind::Icon, m_game.hasIconArt);
    addArtworkActions("game.steamgriddb.square_cover", "Square cover",
                      "game.steamgriddb.square_cover_desc",
                      "Applies to 1x1 and 2x2.",
                      ArtworkKind::SquareCover, m_game.hasSquareCoverArt);
    m_tabs.push_back(std::move(artwork));

    // Folders second-to-last (4/5 on HOME, 3/4 when Tile Size is hidden).
    {
        Tab foldersTab;
        foldersTab.name = i18n.tr("game.folders", "Folders");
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

        {
            SettingItem sec;
            sec.type = ItemType::Section;
            sec.label = i18n.tr("game.folders.home_section", "Home Screen");
            foldersTab.items.push_back(std::move(sec));
        }

        {
            const bool locked = m_game.onLandscapeHome && activeMemberships <= 1;
            SettingItem land;
            land.label = m_game.separatePortraitLayout
                ? i18n.tr("game.folders.landscape_home", "Landscape Home")
                : i18n.tr("game.folders.home", "Home Screen");
            land.description = locked
                ? requiredDesc
                : i18n.tr("game.folders.landscape_home_desc",
                          "Show this software on the landscape HOME screen.");
            land.type = ItemType::Toggle;
            land.boolVal = m_game.onLandscapeHome;
            land.anim01 = land.boolVal ? 1.f : 0.f;
            land.enabled = !locked;
            land.onChange = [this](SettingItem& self) {
                if (m_landscapeHomeCb)
                    m_landscapeHomeCb(self.boolVal);
            };
            foldersTab.items.push_back(std::move(land));
        }

        {
            SettingItem sep;
            sep.label = i18n.tr("settings.display.separate_portrait_layout",
                                "Separate Portrait Layout");
            sep.description = i18n.tr(
                "settings.display.separate_portrait_layout_desc",
                "Organize HOME tiles independently in portrait.");
            sep.type = ItemType::Toggle;
            sep.boolVal = m_game.separatePortraitLayout;
            sep.anim01 = sep.boolVal ? 1.f : 0.f;
            sep.onChange = [this](SettingItem& self) {
                if (m_separatePortraitLayoutCb)
                    m_separatePortraitLayoutCb(self.boolVal);
            };
            foldersTab.items.push_back(std::move(sep));
        }

        {
            const bool portVal = m_game.separatePortraitLayout
                ? m_game.onPortraitHome
                : m_game.onLandscapeHome;
            const bool locked = m_game.separatePortraitLayout
                && m_game.onPortraitHome && activeMemberships <= 1;
            SettingItem port;
            port.label = i18n.tr("game.folders.portrait_home", "Portrait Home");
            if (!m_game.separatePortraitLayout) {
                port.description = i18n.tr(
                    "game.folders.portrait_home_disabled_desc",
                    "Enable Separate Portrait Layout to customize portrait HOME.");
            } else if (locked) {
                port.description = requiredDesc;
            } else {
                port.description = i18n.tr(
                    "game.folders.portrait_home_desc",
                    "Show this software on the portrait HOME screen.");
            }
            port.type = ItemType::Toggle;
            port.indentLevel = 1;
            port.boolVal = portVal;
            port.anim01 = port.boolVal ? 1.f : 0.f;
            port.enabled = m_game.separatePortraitLayout && !locked;
            port.onChange = [this](SettingItem& self) {
                if (m_portraitHomeCb)
                    m_portraitHomeCb(self.boolVal);
            };
            foldersTab.items.push_back(std::move(port));
        }

        {
            SettingItem sec;
            sec.type = ItemType::Section;
            sec.label = i18n.tr("game.folders.list_section", "Folders");
            foldersTab.items.push_back(std::move(sec));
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
                sortRow.label = i18n.tr("game.folders.sort", "Sort folders");
                sortRow.description = i18n.tr(
                    "game.folders.sort_desc",
                    "Change how folders are ordered in this list.");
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

    // Information last — metadata after the everyday Data / Tile / SteamGridDB / Folders tabs.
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
