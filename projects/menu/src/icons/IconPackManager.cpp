#include "IconPackManager.hpp"
#include "widgets/AdaptiveIconLoad.hpp"
#include "core/ReturnSnapshot.hpp"
#include <unordered_map>

#include <nxui/core/ImageDecode.hpp>
#include <nxui/third_party/stb/stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <nxui/third_party/stb/stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <system_error>
#include <vector>

namespace switchu::icons {
namespace {

namespace fs = std::filesystem;

bool pathExists(const std::string& path) {
    std::error_code ec;
    return fs::exists(path, ec);
}

std::string join(const std::string& base, const std::string& name) {
    if (base.empty())
        return name;
    if (base.back() == '/' || base.back() == '\\')
        return base + name;
    return base + "/" + name;
}

bool packLooksValid(const fs::path& dir) {
    // Theme-bundled and shop packs may be partial (e.g. iiSU ships only a few
    // sidebar glyphs and falls back to Default for the rest). Require any
    // known glyph — not album.png alone — so they still appear in Icons.
    return iconDirLooksUsable(dir.generic_string());
}

std::string stripThemeIdPrefix(std::string id) {
    const char* prefixes[] = { "package:", "builtin:", "user:" };
    for (const char* prefix : prefixes) {
        const std::size_t n = std::strlen(prefix);
        if (id.rfind(prefix, 0) == 0)
            return id.substr(n);
    }
    return id;
}

bool readThemeJson(const fs::path& themeDir, nlohmann::json& out) {
    const fs::path manifest = themeDir / "theme.json";
    std::error_code ec;
    if (!fs::is_regular_file(manifest, ec))
        return false;
    std::ifstream in(manifest, std::ios::binary);
    if (!in)
        return false;
    try {
        out = nlohmann::json::parse(in, nullptr, true, /*ignore_comments=*/true);
    } catch (...) {
        return false;
    }
    return out.is_object();
}

const nlohmann::json* themeIconsObject(const nlohmann::json& manifest) {
    if (!manifest.is_object())
        return nullptr;
    auto icons = manifest.find("icons");
    if (icons != manifest.end() && icons->is_object())
        return &(*icons);
    auto theme = manifest.find("theme");
    if (theme != manifest.end() && theme->is_object()) {
        auto themeIcons = theme->find("icons");
        if (themeIcons != theme->end() && themeIcons->is_object())
            return &(*themeIcons);
    }
    return nullptr;
}

// Reads theme.icons.basePath (or the legacy base_path / path aliases) from an
// already parsed theme.json.
std::string iconsBaseFromThemeJson(const nlohmann::json& manifest) {
    const nlohmann::json* icons = themeIconsObject(manifest);
    if (!icons)
        return {};
    for (const char* key : {"basePath", "base_path", "path"}) {
        auto it = icons->find(key);
        if (it != icons->end() && it->is_string()) {
            const std::string value = it->get<std::string>();
            if (!value.empty())
                return value;
        }
    }
    return {};
}

std::string iconsPackIdFromThemeJson(const nlohmann::json& manifest) {
    const nlohmann::json* icons = themeIconsObject(manifest);
    if (!icons)
        return {};
    for (const char* key : {"packId", "pack_id", "pack", "iconPack", "icon_pack"}) {
        auto it = icons->find(key);
        if (it != icons->end() && it->is_string()) {
            const std::string value = it->get<std::string>();
            if (!value.empty())
                return value;
        }
    }
    return {};
}

std::string readThemeJsonIconsBase(const fs::path& themeDir) {
    nlohmann::json manifest;
    if (!readThemeJson(themeDir, manifest))
        return {};
    return iconsBaseFromThemeJson(manifest);
}

std::string readJsonStringMember(const nlohmann::json& object, const char* key) {
    auto it = object.find(key);
    if (it != object.end() && it->is_string()) {
        const std::string value = it->get<std::string>();
        if (!value.empty())
            return value;
    }
    return {};
}

std::string readPackJsonName(const fs::path& packDir) {
    const fs::path manifest = packDir / "pack.json";
    std::error_code ec;
    if (!fs::is_regular_file(manifest, ec))
        return {};
    std::ifstream in(manifest, std::ios::binary);
    if (!in)
        return {};
    try {
        nlohmann::json root = nlohmann::json::parse(in, nullptr, true, true);
        if (!root.is_object())
            return {};
        return readJsonStringMember(root, "name");
    } catch (...) {
        return {};
    }
}

std::string resolvePackDisplayName(const std::string& packId, const fs::path& packDir) {
    const std::string fromPack = readPackJsonName(packDir);
    if (!fromPack.empty())
        return fromPack;

    nlohmann::json themeManifest;
    const fs::path themeRoots[] = { fs::path(kInstalledThemesDir), fs::path(kManualThemesDir) };
    for (const auto& root : themeRoots) {
        if (readThemeJson(root / packId, themeManifest)) {
            const std::string fromTheme = readJsonStringMember(themeManifest, "name");
            if (!fromTheme.empty())
                return fromTheme;
        }
    }

    return displayNameForPack(packId);
}

} // namespace

std::string iconsRoot(const std::string& assetsBase) {
    return join(assetsBase, "icons");
}

std::string packDirectory(const std::string& assetsBase, const std::string& packId) {
    const std::string id = packId.empty() ? kDefaultPackId : packId;
    return join(iconsRoot(assetsBase), id);
}

namespace {
std::string resolveGlyphPathUncached(const std::string& assetsBase,
                                     const std::string& packId,
                                     const std::string& fileName);
std::mutex g_glyphMemoMutex;
std::unordered_map<std::string, std::string> g_glyphMemo;
}

std::string resolveGlyphPath(const std::string& assetsBase,
                             const std::string& packId,
                             const std::string& fileName) {
    if (!switchu::return_snapshot::active())
        return resolveGlyphPathUncached(assetsBase, packId, fileName);
    const std::string key = assetsBase + "|" + packId + "|" + fileName;
    {
        std::lock_guard<std::mutex> lock(g_glyphMemoMutex);
        auto it = g_glyphMemo.find(key);
        if (it != g_glyphMemo.end())
            return it->second;
    }
    std::string path = resolveGlyphPathUncached(assetsBase, packId, fileName);
    std::lock_guard<std::mutex> lock(g_glyphMemoMutex);
    g_glyphMemo[key] = path;
    return path;
}

namespace {
bool glyphExists(const std::string& dir, const std::string& fileName) {
    const std::string path = join(dir, fileName);
    if (switchu::return_snapshot::active())
        return switchu::return_snapshot::fileStamp(path) != 0;
    return pathExists(path);
}

std::string resolveGlyphPathUncached(const std::string& assetsBase,
                                     const std::string& packId,
                                     const std::string& fileName) {
    const std::string dir = resolvePackIconsDirectory(assetsBase, packId);
    if (!dir.empty() && glyphExists(dir, fileName))
        return join(dir, fileName);
    if (packId != kDefaultPackId || isThemePackId(packId)) {
        const std::string fallbackDir = packDirectory(assetsBase, kDefaultPackId);
        if (glyphExists(fallbackDir, fileName))
            return join(fallbackDir, fileName);
    }
    const std::string root = iconsRoot(assetsBase);
    if (glyphExists(root, fileName))
        return join(root, fileName);
    return {};
}
} // namespace

std::string displayNameForPack(const std::string& packId) {
    if (packId.empty() || packId == kDefaultPackId)
        return "Default";
    if (packId == kAtmosPackId)
        return "Atmos";
    if (isThemePackId(packId)) {
        std::string name = themeFolderFromPackId(packId);
        if (!name.empty())
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        return name;
    }
    std::string name = packId;
    if (!name.empty())
        name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

std::vector<IconPackInfo> discoverPacks(const std::string& assetsBase) {
    std::vector<IconPackInfo> packs;
    const fs::path root = iconsRoot(assetsBase);
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return packs;

    auto addPack = [&](const std::string& id, const fs::path& dir) {
        if (!packLooksValid(dir))
            return;
        IconPackInfo info;
        info.id = id;
        info.name = resolvePackDisplayName(id, dir);
        if (id == kDefaultPackId)
            info.author = "Built-in";
        else if (id == kAtmosPackId)
            info.author = "bshurikan";
        else
            info.author = "Icon pack";
        nlohmann::json themeManifest;
        const fs::path themeRoots[] = { fs::path(kInstalledThemesDir), fs::path(kManualThemesDir) };
        for (const auto& themeRoot : themeRoots) {
            if (readThemeJson(themeRoot / id, themeManifest)) {
                const std::string author = readJsonStringMember(themeManifest, "author");
                if (!author.empty()) {
                    info.author = author;
                    break;
                }
            }
        }
        info.directory = dir.generic_string();
        info.isDefault = (id == kDefaultPackId);
        info.fromTheme = false;
        info.colourPack = probeIconLooksColour((dir / "album.png").generic_string());
        packs.push_back(std::move(info));
    };

    const fs::path defaultDir = root / kDefaultPackId;
    if (fs::is_directory(defaultDir, ec))
        addPack(kDefaultPackId, defaultDir);

    std::vector<fs::path> others;
    for (fs::directory_iterator it(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec))
            continue;
        const std::string id = it->path().filename().string();
        if (id == kDefaultPackId || id == "music")
            continue;
        others.push_back(it->path());
    }
    std::sort(others.begin(), others.end());
    for (const auto& dir : others)
        addPack(dir.filename().string(), dir);

    // Packs downloaded into the SD directory (always writable, even when the
    // built-ins were read from romfs).
    const std::string sdRoot = kInstalledPacksDir;
    if (sdRoot != root.generic_string() && fs::is_directory(sdRoot, ec)) {
        std::vector<fs::path> sdPacks;
        for (fs::directory_iterator it(sdRoot, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec))
                sdPacks.push_back(it->path());
        }
        std::sort(sdPacks.begin(), sdPacks.end());
        for (const auto& dir : sdPacks) {
            const std::string id = dir.filename().string();
            const bool known = std::any_of(packs.begin(), packs.end(),
                [&](const IconPackInfo& pack) { return pack.id == id; });
            if (known)
                continue;
            addPack(id, dir);
        }
    }

    if (packs.empty() && pathExists(join(root.generic_string(), "album.png"))) {
        IconPackInfo info;
        info.id = kDefaultPackId;
        info.name = "Default";
        info.author = "Built-in";
        info.directory = root.generic_string();
        info.isDefault = true;
        info.colourPack = probeIconLooksColour(join(root.generic_string(), "album.png"));
        packs.push_back(std::move(info));
    }
    return packs;
}

std::mutex g_themePackDiscoverMutex;
std::optional<std::vector<IconPackInfo>> g_discoveredThemePacks;

std::vector<IconPackInfo> discoverThemePacksUncached() {
    std::vector<IconPackInfo> packs;
    std::error_code ec;

    // Shop (config) first so it wins on folder-name collision with manual drops.
    const char* roots[] = { kInstalledThemesDir, kManualThemesDir };
    std::vector<fs::path> themes;
    for (const char* root : roots) {
        ec.clear();
        if (!fs::is_directory(root, ec))
            continue;
        std::vector<fs::path> rootThemes;
        for (fs::directory_iterator it(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (it->is_directory(ec))
                rootThemes.push_back(it->path());
        }
        std::sort(rootThemes.begin(), rootThemes.end());
        themes.insert(themes.end(), rootThemes.begin(), rootThemes.end());
    }

    for (const auto& themeDir : themes) {
        const std::string folder = themeDir.filename().string();
        if (folder.empty() || folder == "." || folder == "..")
            continue;
        // Built-in Default themes are not icon packs from the InstalledPackages scan.
        if (folder == "Default Dark" || folder == "Default Light")
            continue;

        const std::string packId = makeThemePackId(folder);
        const bool already = std::any_of(packs.begin(), packs.end(),
            [&](const IconPackInfo& pack) { return pack.id == packId; });
        if (already)
            continue;

        std::string rel = readThemeJsonIconsBase(themeDir);
        if (rel.empty())
            rel = "assets/icons";

        const std::string iconsDir = join(themeDir.generic_string(), rel);
        if (!iconDirLooksUsable(iconsDir))
            continue;

        IconPackInfo info;
        info.id = packId;
        info.name = folder;
        // Prefer the manifest's display name / author when it declares them.
        nlohmann::json manifest;
        if (readThemeJson(themeDir, manifest)) {
            if (auto it = manifest.find("name"); it != manifest.end() && it->is_string()) {
                const std::string name = it->get<std::string>();
                if (!name.empty())
                    info.name = name;
            }
            if (auto it = manifest.find("author"); it != manifest.end() && it->is_string())
                info.author = it->get<std::string>();
        }
        if (info.author.empty())
            info.author = "Theme";
        info.directory = iconsDir;
        info.isDefault = false;
        info.fromTheme = true;
        const std::string probe = firstGlyphPathInDir(info.directory);
        info.colourPack = !probe.empty() && probeIconLooksColour(probe);
        packs.push_back(std::move(info));
    }
    return packs;
}

std::vector<IconPackInfo> discoverThemePacks() {
    std::lock_guard<std::mutex> lk(g_themePackDiscoverMutex);
    if (!g_discoveredThemePacks)
        g_discoveredThemePacks = discoverThemePacksUncached();
    return *g_discoveredThemePacks;
}

void invalidateThemePackDiscovery() {
    std::lock_guard<std::mutex> lk(g_themePackDiscoverMutex);
    g_discoveredThemePacks.reset();
}


namespace {
std::string resolvePackIconsDirectoryUncached(const std::string& assetsBase, const std::string& packId);
}

std::string resolvePackIconsDirectory(const std::string& assetsBase, const std::string& packId) {
    if (!switchu::return_snapshot::active())
        return resolvePackIconsDirectoryUncached(assetsBase, packId);
    const std::string key = "dir|" + assetsBase + "|" + packId;
    {
        std::lock_guard<std::mutex> lock(g_glyphMemoMutex);
        auto it = g_glyphMemo.find(key);
        if (it != g_glyphMemo.end())
            return it->second;
    }
    std::string dir = resolvePackIconsDirectoryUncached(assetsBase, packId);
    std::lock_guard<std::mutex> lock(g_glyphMemoMutex);
    g_glyphMemo[key] = dir;
    return dir;
}

namespace {
std::string resolvePackIconsDirectoryUncached(const std::string& assetsBase, const std::string& packId) {
    const std::string id = packId.empty() ? kDefaultPackId : packId;
    if (isThemePackId(id)) {
        const std::string folder = themeFolderFromPackId(id);
        if (folder.empty())
            return {};
        // Do not use std::filesystem operators on sdmc: roots — they can yield
        // paths that exist() rejects on Switch. String-join like the rest of SwitchU.
        // Prefer Theme Shop (config) over manual (/switch) when both exist.
        const char* roots[] = { kInstalledThemesDir, kManualThemesDir };
        for (const char* root : roots) {
            const std::string conventional = join(join(join(root, folder), "assets"), "icons");
            if (iconDirLooksUsable(conventional))
                return conventional;
        }
        for (const auto& pack : discoverThemePacks()) {
            if (pack.id == makeThemePackId(folder) || themeFolderFromPackId(pack.id) == folder)
                return pack.directory;
        }
        return {};
    }
    const std::string dir = packDirectory(assetsBase, id);
    if (pathExists(dir))
        return dir;
    // Downloaded packs live on the SD card even when the built-ins come from
    // romfs (homebrew build).
    const std::string sdDir = join(kInstalledPacksDir, id);
    return pathExists(sdDir) ? sdDir : std::string{};
}
} // namespace

std::string ensurePackPreview(const std::string& packDir, const std::string& packId) {
    if (packDir.empty())
        return {};

    std::error_code ec;

    std::string leaf = packId.empty() ? fs::path(packDir).filename().string() : packId;
    for (char& c : leaf) {
        if (c == ':' || c == '/' || c == '\\' || c == ' ')
            c = '_';
    }
    if (leaf.empty())
        leaf = "pack";

    const fs::path cachePath = fs::path("sdmc:/config/SwitchU/icon_pack_previews") / (leaf + "-mosaic.png");
    // The mosaic is derived from the pack's glyphs, so rebake when any of them
    // is newer than the cache (theme updates, hand-edited SD packs).
    auto cacheIsStale = [&](const fs::path& glyphDir) {
        std::error_code timeEc;
        const auto cachedTime = fs::last_write_time(cachePath, timeEc);
        if (timeEc)
            return true;
        const auto dirTime = fs::last_write_time(glyphDir, timeEc);
        if (!timeEc && dirTime > cachedTime)
            return true;
        for (const char* fileName : kPackGlyphFiles) {
            const auto glyphTime = fs::last_write_time(glyphDir / fileName, timeEc);
            if (!timeEc && glyphTime > cachedTime)
                return true;
        }
        return false;
    };
    if (fs::is_regular_file(cachePath, ec) && !cacheIsStale(packDir))
        return cachePath.generic_string();

    // Bake from live glyphs onto a transparent plate so Installed Icons /
    // tint HSL always match what the sidebar shows (not a stale authored
    // preview.png that may have an opaque plate).
    constexpr int kCols = 3;
    constexpr int kRows = 2;
    constexpr int kCell = 128;
    constexpr int kOutW = kCols * kCell;
    constexpr int kOutH = kRows * kCell;
    constexpr int kPad = 14;

    std::vector<std::uint8_t> canvas(static_cast<size_t>(kOutW * kOutH * 4), 0);

    const std::string sdDefaultAbs = "sdmc:/switch/SwitchU/icons/default";
    std::string sdSiblingDefault;
    {
        fs::path p(packDir);
        if (p.has_parent_path()) {
            const fs::path sibling = p.parent_path() / kDefaultPackId;
            if (fs::is_directory(sibling, ec))
                sdSiblingDefault = sibling.generic_string();
        }
    }

    auto pickGlyph = [&](const char* fileName) -> std::string {
        const fs::path local = fs::path(packDir) / fileName;
        if (fs::is_regular_file(local, ec))
            return local.generic_string();
        for (const std::string& base : { sdSiblingDefault, sdDefaultAbs }) {
            if (base.empty()) continue;
            const fs::path cand = fs::path(base) / fileName;
            if (fs::is_regular_file(cand, ec))
                return cand.generic_string();
        }
        return {};
    };

    std::vector<std::string> glyphPaths;
    for (int i = 0; i < kPackGlyphCount; ++i) {
        std::string p = pickGlyph(kPackGlyphFiles[i]);
        if (!p.empty())
            glyphPaths.push_back(std::move(p));
    }

    int placed = 0;
    for (const std::string& glyphPath : glyphPaths) {
        const int col = placed % kCols;
        const int row = placed / kCols;
        if (row >= kRows)
            break;

        int gw = 0, gh = 0;
        std::uint8_t* pixels = nxui::image::decodeFile(glyphPath.c_str(), kCell, gw, gh);
        if (!pixels || gw <= 0 || gh <= 0) {
            if (pixels) std::free(pixels);
            continue;
        }

        const int cellX = col * kCell;
        const int cellY = row * kCell;
        const int inner = kCell - kPad * 2;
        const float scale = std::min(static_cast<float>(inner) / static_cast<float>(gw),
                                     static_cast<float>(inner) / static_cast<float>(gh));
        const int dw = std::max(1, static_cast<int>(gw * scale + 0.5f));
        const int dh = std::max(1, static_cast<int>(gh * scale + 0.5f));
        const int dx0 = cellX + (kCell - dw) / 2;
        const int dy0 = cellY + (kCell - dh) / 2;

        for (int dy = 0; dy < dh; ++dy) {
            const int sy = std::min(gh - 1, static_cast<int>((dy + 0.5f) * gh / dh));
            for (int dx = 0; dx < dw; ++dx) {
                const int sx = std::min(gw - 1, static_cast<int>((dx + 0.5f) * gw / dw));
                const std::uint8_t* src = pixels + (sy * gw + sx) * 4;
                const float a = src[3] / 255.f;
                if (a <= 0.001f)
                    continue;
                const int x = dx0 + dx;
                const int y = dy0 + dy;
                if (x < 0 || y < 0 || x >= kOutW || y >= kOutH)
                    continue;
                std::uint8_t* dst = canvas.data() + (y * kOutW + x) * 4;
                const float dstA = dst[3] / 255.f;
                const float outA = a + dstA * (1.f - a);
                if (outA <= 0.001f)
                    continue;
                dst[0] = static_cast<std::uint8_t>((src[0] * a + dst[0] * dstA * (1.f - a)) / outA + 0.5f);
                dst[1] = static_cast<std::uint8_t>((src[1] * a + dst[1] * dstA * (1.f - a)) / outA + 0.5f);
                dst[2] = static_cast<std::uint8_t>((src[2] * a + dst[2] * dstA * (1.f - a)) / outA + 0.5f);
                dst[3] = static_cast<std::uint8_t>(outA * 255.f + 0.5f);
            }
        }
        std::free(pixels);
        ++placed;
    }

    if (placed > 0) {
        fs::create_directories(cachePath.parent_path(), ec);
        if (stbi_write_png(cachePath.string().c_str(), kOutW, kOutH, 4, canvas.data(), kOutW * 4) != 0)
            return cachePath.generic_string();
    }

    // Bake failed — last resort is an authored catalog preview.
    const fs::path authored = fs::path(packDir) / "preview.png";
    if (fs::is_regular_file(authored, ec))
        return authored.generic_string();
    return {};
}

bool isThemePackId(const std::string& packId) {
    return packId.rfind(kThemePackPrefix, 0) == 0
        && packId.size() > kThemePackPrefixLen;
}

std::string makeThemePackId(const std::string& themeFolderOrPresetId) {
    if (themeFolderOrPresetId.empty())
        return {};
    if (isThemePackId(themeFolderOrPresetId))
        return makeThemePackId(themeFolderFromPackId(themeFolderOrPresetId));
    return std::string(kThemePackPrefix) + stripThemeIdPrefix(themeFolderOrPresetId);
}

std::string themeFolderFromPackId(const std::string& packId) {
    if (!isThemePackId(packId))
        return {};
    return stripThemeIdPrefix(packId.substr(kThemePackPrefixLen));
}

bool iconDirLooksUsable(const std::string& dir) {
    if (dir.empty())
        return false;
    const fs::path root(dir);
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return false;
    for (int i = 0; i < kPackGlyphCount; ++i) {
        if (fs::is_regular_file(root / kPackGlyphFiles[i], ec))
            return true;
    }
    if (fs::is_regular_file(root / kChangeViewFile, ec))
        return true;
    if (fs::is_regular_file(root / "gamecard.png", ec))
        return true;
    return false;
}

std::string firstGlyphPathInDir(const std::string& dir) {
    if (dir.empty())
        return {};
    const fs::path root(dir);
    std::error_code ec;
    for (int i = 0; i < kPackGlyphCount; ++i) {
        const fs::path p = root / kPackGlyphFiles[i];
        if (fs::is_regular_file(p, ec))
            return p.generic_string();
    }
    for (const char* extra : { kChangeViewFile, "gamecard.png" }) {
        const fs::path p = root / extra;
        if (fs::is_regular_file(p, ec))
            return p.generic_string();
    }
    return {};
}

} // namespace switchu::icons
