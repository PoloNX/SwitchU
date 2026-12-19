#include "ThemeCustomize.hpp"

#include "core/ChunkedIo.hpp"
#include "core/DebugLog.hpp"
#include "steamgriddb/ArtworkCache.hpp"

#include <nlohmann/json.hpp>
#include <nxui/third_party/stb/stb_image_write.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

namespace themeshop::customize {
namespace {

namespace fs = std::filesystem;

std::string metaPath() {
    return std::string(kRootDir) + "/wallpaper.json";
}

nlohmann::json readMeta() {
    ensureDirs();
    std::ifstream in(metaPath());
    if (!in)
        return nlohmann::json::object();
    try {
        nlohmann::json j;
        in >> j;
        return j.is_object() ? j : nlohmann::json::object();
    } catch (...) {
        return nlohmann::json::object();
    }
}

void writeMeta(const nlohmann::json& j) {
    ensureDirs();
    std::ofstream out(metaPath(), std::ios::binary | std::ios::trunc);
    if (!out)
        return;
    out << j.dump(2);
}

Presentation presentationFromJson(const nlohmann::json& node) {
    Presentation p;
    if (!node.is_object())
        return p;
    p.fill = node.value("fill", true);
    p.focusX = std::clamp(node.value("focusX", 0.5f), 0.f, 1.f);
    p.focusY = std::clamp(node.value("focusY", 0.5f), 0.f, 1.f);
    p.zoomFill = std::clamp(node.value("zoomFill", 1.f), 1.f, 2.5f);
    p.zoomFit = std::clamp(node.value("zoomFit", 1.f), 1.f, 2.5f);
    return p;
}

nlohmann::json presentationToJson(const Presentation& p) {
    return nlohmann::json{
        {"fill", p.fill},
        {"focusX", p.focusX},
        {"focusY", p.focusY},
        {"zoomFill", p.zoomFill},
        {"zoomFit", p.zoomFit},
    };
}

bool copyFile(const std::string& from, const std::string& to) {
    // libnx std::filesystem::copy_file often returns ENOSYS / EEXIST on SD.
    // Stream through a temp file with chunked IO (same pattern as SteamGridDB).
    std::error_code ec;
    fs::create_directories(fs::path(to).parent_path(), ec);
    std::ifstream in(from, std::ios::binary);
    if (!in) {
        DebugLog::log("[customize] copy open-src failed %s", from.c_str());
        return false;
    }
    const std::string tmp = to + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            DebugLog::log("[customize] copy open-dst failed %s", tmp.c_str());
            return false;
        }
        std::array<char, switchu::io::kChunkBytes> chunk{};
        while (in) {
            in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const auto n = in.gcount();
            if (n <= 0)
                break;
            if (!switchu::io::writeChunked(out, chunk.data(),
                                           static_cast<std::size_t>(n))) {
                DebugLog::log("[customize] copy write failed %s -> %s",
                              from.c_str(), tmp.c_str());
                return false;
            }
        }
        out.flush();
        if (!out) {
            DebugLog::log("[customize] copy flush failed %s", tmp.c_str());
            return false;
        }
    }
    fs::remove(to, ec);
    ec.clear();
    fs::rename(tmp, to, ec);
    if (ec) {
        // Some FS backends refuse rename-over; try a second remove + rename.
        fs::remove(to, ec);
        ec.clear();
        fs::rename(tmp, to, ec);
    }
    if (ec) {
        DebugLog::log("[customize] copy finalize failed %s -> %s (%s)",
                      from.c_str(), to.c_str(), ec.message().c_str());
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool writeBytes(const std::string& to, const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty())
        return false;
    std::error_code ec;
    fs::create_directories(fs::path(to).parent_path(), ec);
    const std::string tmp = to + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (!switchu::io::writeChunked(out, bytes.data(), bytes.size()))
            return false;
        out.flush();
        if (!out)
            return false;
    }
    fs::remove(to, ec);
    ec.clear();
    fs::rename(tmp, to, ec);
    if (ec) {
        fs::remove(to, ec);
        ec.clear();
        fs::rename(tmp, to, ec);
    }
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::string themeBgPath(const ThemePreset& theme, bool portrait) {
    const std::string& raw = portrait ? theme.background.imagePortraitPath
                                      : theme.background.imagePath;
    if (raw.empty())
        return {};
    if (raw.size() >= 5 && (raw.compare(0, 5, "sdmc:") == 0 || raw[0] == '/'))
        return raw;
    if (!theme.installPath.empty())
        return theme.installPath + "/" + raw;
    return raw;
}

ResolvedWallpaper fromCustom(WallpaperSlot slot) {
    ResolvedWallpaper out;
    if (!hasCustomImage(slot))
        return out;
    out.path = displayPath(slot);
    out.presentation = presentation(slot);
    out.fromCustom = true;
    return out;
}

} // namespace

void ensureDirs() {
    std::error_code ec;
    fs::create_directories(kRootDir, ec);
}

std::string slotKey(WallpaperSlot slot) {
    switch (slot) {
    case WallpaperSlot::HomeLandscape: return "home_land";
    case WallpaperSlot::HomePortrait: return "home_port";
    case WallpaperSlot::LockLandscape: return "lock_land";
    case WallpaperSlot::LockPortrait: return "lock_port";
    default: return "home_land";
    }
}

std::string originalPath(WallpaperSlot slot) {
    return std::string(kRootDir) + "/" + slotKey(slot) + ".orig.png";
}

std::string displayPath(WallpaperSlot slot) {
    return std::string(kRootDir) + "/" + slotKey(slot) + ".png";
}

bool hasCustomImage(WallpaperSlot slot) {
    std::error_code ec;
    return fs::exists(displayPath(slot), ec) || fs::exists(originalPath(slot), ec);
}

bool importImage(WallpaperSlot slot, const std::string& sourcePath) {
    if (sourcePath.empty())
        return false;
    std::error_code ec;
    if (!fs::exists(sourcePath, ec))
        return false;
    ensureDirs();
    const std::string orig = originalPath(slot);
    const std::string disp = displayPath(slot);
    if (!copyFile(sourcePath, orig))
        return false;
    if (!copyFile(sourcePath, disp))
        return false;
    // Reset crop for a fresh import.
    savePresentation(slot, Presentation{});
    DebugLog::log("[customize] imported wallpaper slot=%s", slotKey(slot).c_str());
    return true;
}

bool importImageBytes(WallpaperSlot slot, const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty())
        return false;
    ensureDirs();
    const std::string orig = originalPath(slot);
    const std::string disp = displayPath(slot);
    if (!writeBytes(orig, bytes))
        return false;
    if (!writeBytes(disp, bytes))
        return false;
    savePresentation(slot, Presentation{});
    DebugLog::log("[customize] imported wallpaper bytes slot=%s size=%zu",
                  slotKey(slot).c_str(), bytes.size());
    return true;
}

void clearImage(WallpaperSlot slot) {
    std::error_code ec;
    fs::remove(originalPath(slot), ec);
    fs::remove(displayPath(slot), ec);
    auto meta = readMeta();
    if (auto it = meta.find("slots"); it != meta.end() && it->is_object())
        it->erase(slotKey(slot));
    writeMeta(meta);
}

Presentation presentation(WallpaperSlot slot) {
    const auto meta = readMeta();
    const auto slots = meta.find("slots");
    if (slots == meta.end() || !slots->is_object())
        return {};
    const auto it = slots->find(slotKey(slot));
    if (it == slots->end() || !it->is_object())
        return {};
    return presentationFromJson(*it);
}

void savePresentation(WallpaperSlot slot, const Presentation& presentation) {
    auto meta = readMeta();
    if (!meta.contains("slots") || !meta["slots"].is_object())
        meta["slots"] = nlohmann::json::object();
    meta["slots"][slotKey(slot)] = presentationToJson(presentation);
    writeMeta(meta);
}

bool bakeDisplay(WallpaperSlot slot) {
    const std::string src = [&]() {
        std::error_code ec;
        if (fs::exists(originalPath(slot), ec))
            return originalPath(slot);
        return displayPath(slot);
    }();
    std::error_code ec;
    if (!fs::exists(src, ec))
        return false;

    const bool portrait = slot == WallpaperSlot::HomePortrait
        || slot == WallpaperSlot::LockPortrait;
    const int outW = portrait ? 720 : 1280;
    const int outH = portrait ? 1280 : 720;
    const auto p = presentation(slot);
    auto decoded = steamgriddb::artwork::decode(
        src, outW, outH, p.fill, p.focusX, p.focusY, p.activeZoom(),
        /*writeCache=*/false);
    if (decoded.rgba.empty() || decoded.width <= 0 || decoded.height <= 0)
        return false;

    const std::string dest = displayPath(slot);
    ensureDirs();
    if (stbi_write_png(dest.c_str(), decoded.width, decoded.height, 4,
                       decoded.rgba.data(), decoded.width * 4) == 0) {
        DebugLog::log("[customize] bake PNG failed slot=%s", slotKey(slot).c_str());
        return false;
    }
    return true;
}

ResolvedWallpaper resolveHome(bool portrait, const ThemePreset& theme) {
    if (portrait) {
        if (auto custom = fromCustom(WallpaperSlot::HomePortrait); custom.fromCustom)
            return custom;
        if (auto custom = fromCustom(WallpaperSlot::HomeLandscape); custom.fromCustom)
            return custom;
    } else {
        if (auto custom = fromCustom(WallpaperSlot::HomeLandscape); custom.fromCustom)
            return custom;
    }
    ResolvedWallpaper out;
    out.path = themeBgPath(theme, portrait);
    if (out.path.empty() && portrait)
        out.path = themeBgPath(theme, false);
    out.presentation.fill = theme.background.imageCover;
    out.presentation.focusX = theme.background.imageFocusX;
    out.presentation.focusY = theme.background.imageFocusY;
    return out;
}

ResolvedWallpaper resolveLock(bool portrait, const ThemePreset& theme) {
    if (portrait) {
        if (auto custom = fromCustom(WallpaperSlot::LockPortrait); custom.fromCustom)
            return custom;
        if (auto custom = fromCustom(WallpaperSlot::LockLandscape); custom.fromCustom)
            return custom;
        if (auto custom = fromCustom(WallpaperSlot::HomePortrait); custom.fromCustom)
            return custom;
        if (auto custom = fromCustom(WallpaperSlot::HomeLandscape); custom.fromCustom)
            return custom;
    } else {
        if (auto custom = fromCustom(WallpaperSlot::LockLandscape); custom.fromCustom)
            return custom;
        if (auto custom = fromCustom(WallpaperSlot::HomeLandscape); custom.fromCustom)
            return custom;
    }
    return resolveHome(portrait, theme);
}

ThemeColorSet loadPalette() {
    const auto meta = readMeta();
    ThemeColorSet c;
    const auto it = meta.find("palette");
    if (it == meta.end() || !it->is_object())
        return c;
    auto read3 = [&](const char* key, float& h, float& s, float& l) {
        const auto n = it->find(key);
        if (n == it->end() || !n->is_array() || n->size() < 3)
            return;
        h = (*n)[0].get<float>();
        s = (*n)[1].get<float>();
        l = (*n)[2].get<float>();
    };
    read3("cursor", c.cursorH, c.cursorS, c.cursorL);
    read3("accent", c.accentH, c.accentS, c.accentL);
    read3("background", c.bgH, c.bgS, c.bgL);
    read3("backgroundAccent", c.bgAccH, c.bgAccS, c.bgAccL);
    read3("shapes", c.shapeH, c.shapeS, c.shapeL);
    return c;
}

void savePalette(const ThemeColorSet& colors) {
    auto meta = readMeta();
    meta["palette"] = {
        {"cursor", {colors.cursorH, colors.cursorS, colors.cursorL}},
        {"accent", {colors.accentH, colors.accentS, colors.accentL}},
        {"background", {colors.bgH, colors.bgS, colors.bgL}},
        {"backgroundAccent", {colors.bgAccH, colors.bgAccS, colors.bgAccL}},
        {"shapes", {colors.shapeH, colors.shapeS, colors.shapeL}},
    };
    writeMeta(meta);
}

bool hasSavedPalette() {
    const auto meta = readMeta();
    const auto it = meta.find("palette");
    return it != meta.end() && it->is_object() && !it->empty();
}

void clearPalette() {
    auto meta = readMeta();
    meta.erase("palette");
    writeMeta(meta);
}

nxui::ThemeMode loadMode(nxui::ThemeMode fallback) {
    const auto meta = readMeta();
    const auto it = meta.find("mode");
    if (it == meta.end() || !it->is_string())
        return fallback;
    const std::string v = it->get<std::string>();
    if (v == "light" || v == "Light")
        return nxui::ThemeMode::Light;
    if (v == "dark" || v == "Dark")
        return nxui::ThemeMode::Dark;
    return fallback;
}

void saveMode(nxui::ThemeMode mode) {
    auto meta = readMeta();
    meta["mode"] = (mode == nxui::ThemeMode::Light) ? "light" : "dark";
    writeMeta(meta);
}

bool hasSavedMode() {
    const auto meta = readMeta();
    const auto it = meta.find("mode");
    return it != meta.end() && it->is_string() && !it->get<std::string>().empty();
}

void clearMode() {
    auto meta = readMeta();
    meta.erase("mode");
    writeMeta(meta);
}

std::string loadUiFontId() {
    return readMeta().value("uiFontId", "");
}

std::string loadUiFontSmallId() {
    return readMeta().value("uiFontSmallId", "");
}

void saveUiFontIds(const std::string& regularId, const std::string& smallId) {
    auto meta = readMeta();
    meta["uiFontId"] = regularId;
    meta["uiFontSmallId"] = smallId;
    writeMeta(meta);
}

} // namespace themeshop::customize
