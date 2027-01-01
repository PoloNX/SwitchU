#include "SteamGridDbManager.hpp"

#include "ArtworkCache.hpp"
#include "ArtworkLocal.hpp"
#include "ArtworkSlots.hpp"
#include "core/ChunkedIo.hpp"
#include "core/DebugLog.hpp"
#include "core/ReturnSnapshot.hpp"
#include <mutex>
#include <unordered_map>
#include "themeshop/ThemeHttp.hpp"

#include <nxui/core/I18n.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <list>
#include <nlohmann/json.hpp>
#include <set>
#include <system_error>
#include <thread>
#include <unordered_set>

namespace {

constexpr const char* kApiBase = "https://www.steamgriddb.com/api/v2";
constexpr int kMatcherVersion = 4; // v4: short query tokens cover longer titles.

// metadata.json is parsed on every crop / presentation query, including
// decode workers. Keep the last parse in RAM and drop it on every writer.
std::mutex g_metadataCacheMutex;
std::unordered_map<std::uint64_t, nlohmann::json> g_metadataCache;
std::uint64_t g_metadataCacheGen = 0;

void invalidateMetadataCache(std::uint64_t titleId) {
    std::lock_guard<std::mutex> lock(g_metadataCacheMutex);
    if (titleId == 0)
        g_metadataCache.clear();
    else
        g_metadataCache.erase(titleId);
    ++g_metadataCacheGen;
}

struct ArtworkKindInfo {
    const char* endpoint = "/icons";
    const char* label = "Icon";
    const char* flag = "icon";
    const char* idKey = "selectedIconId";
    const char* indexKey = "selectedIconIndex";
    // Appended after nsfw/humor (and optional types=static).
    const char* querySuffix = "&mimes=image/png";
    bool useStaticTypes = false;
    bool requireLandscape = false;
    bool requirePortrait = false;
    bool prepareCache = false;
    int prepW = 0;
    int prepH = 0;
};

ArtworkKindInfo kindInfo(SteamGridDbManager::ArtworkKind kind) {
    using Kind = SteamGridDbManager::ArtworkKind;
    switch (kind) {
    case Kind::Hero:
        // Cap to ~1080p-class heroes (skip 3840x1240). UI cards use 640x360.
        return {"/heroes", "Hero", "hero", "selectedHeroId", "selectedHeroIndex",
                "&mimes=image/png,image/jpeg&dimensions=1920x620,1600x650",
                true, true, false, true, 640, 360};
    case Kind::Logo:
        // Logos have no SGDB dimension enum; PNG for alpha. UI uses 384x192.
        return {"/logos", "Logo", "logo", "selectedLogoId", "selectedLogoIndex",
                "&mimes=image/png", true, false, false, true, 384, 192};
    case Kind::Poster:
        // SteamGridDB "grids" — portrait covers only for SwitchU Poster tiles.
        // prepW/H are the IconStreamer fit box (see prepareFit), not letterboxed.
        // Drop 660x930; 600x900 / 342x482 cover the 320x480 fit target.
        return {"/grids", "Poster", "poster", "selectedPosterId", "selectedPosterIndex",
                "&mimes=image/png,image/jpeg&dimensions=600x900,342x482",
                true, false, true, true, 320, 490};
    case Kind::GridWide:
        // Landscape SGDB grids for wide HOME tiles (separate from Hero+Logo).
        return {"/grids", "Wide Poster", "gridWide", "selectedGridWideId",
                "selectedGridWideIndex",
                "&mimes=image/png,image/jpeg&dimensions=460x215,920x430",
                true, true, false, true, 460, 215};
    case Kind::GridSquare:
        // Square SGDB grids for 1x1 / 2x2 when Replacement icon is missing or weak.
        return {"/grids", "Square cover", "gridSquare", "selectedGridSquareId",
                "selectedGridSquareIndex",
                "&mimes=image/png,image/jpeg&dimensions=512x512,1024x1024",
                true, false, false, true, 512, 512};
    case Kind::Rail:
        // Side-rail faces browse the same square sources as a 1x1 icon, then
        // save into rail.img so HOME / folder art stays untouched.
        return {"/icons", "Side rail", "rail", "selectedRailId", "selectedRailIndex",
                "&mimes=image/png&dimensions=256,512,1024",
                false, false, false, false, 0, 0};
    case Kind::Icon:
    default:
        // Icons are PNG-only on SGDB. Grid icons draw at 160px; prefer 256/512,
        // keep 1024 so games without smaller uploads still appear (ranked down).
        return {"/icons", "Icon", "icon", "selectedIconId", "selectedIconIndex",
                "&mimes=image/png&dimensions=256,512,1024",
                false, false, false, false, 0, 0};
    }
}

std::string pathForKind(SteamGridDbManager::ArtworkKind kind, std::uint64_t titleId) {
    using Kind = SteamGridDbManager::ArtworkKind;
    switch (kind) {
    case Kind::Hero:       return SteamGridDbManager::heroPath(titleId);
    case Kind::Logo:       return SteamGridDbManager::logoPath(titleId);
    case Kind::Poster:     return SteamGridDbManager::posterPath(titleId);
    case Kind::GridWide:   return SteamGridDbManager::gridWidePath(titleId);
    case Kind::GridSquare: return SteamGridDbManager::gridSquarePath(titleId);
    case Kind::Rail:       return SteamGridDbManager::railPath(titleId);
    case Kind::Icon:
    default:               return SteamGridDbManager::iconPath(titleId);
    }
}

// Only TLS/certificate failures can come from a wrong console clock. Every
// transport error starts with "HTTPS failed", so matching that (or an empty
// message) used to blame the clock for timeouts and DNS failures too.
bool looksLikeHttpsClockFailure(const std::string& error) {
    std::string lower = error;
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower.find("ssl") != std::string::npos
        || lower.find("tls") != std::string::npos
        || lower.find("certificate") != std::string::npos
        || lower.find("cert verify") != std::string::npos;
}

// Wrong console clocks break TLS to SteamGridDB and used to surface as a blank
// picker error (empty curl what()). Point people at System clock sync.
std::string friendlySteamGridDbTransportError(const std::string& error) {
    if (!looksLikeHttpsClockFailure(error))
        return error.empty() ? "SteamGridDB search failed." : error;
    return nxui::I18n::instance().tr(
        "settings.steamgriddb.https_clock_hint",
        "HTTPS failed. If the console clock is wrong, fix it in Settings > System - "
        "try Synchronize Clock via Public Servers.");
}

std::string titleDirectory(std::uint64_t titleId) {
    char id[17]{};
    std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(titleId));
    return std::string(SteamGridDbManager::kCacheRoot) + "/" + id;
}

std::string percentEncode(const std::string& value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 2);
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

std::string normalized(std::string value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char c : value) {
        if (std::isalnum(c))
            out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::set<std::string> titleTokens(const std::string& value) {
    std::set<std::string> tokens;
    std::string token;
    for (unsigned char c : value) {
        if (std::isalnum(c)) {
            token.push_back(static_cast<char>(std::tolower(c)));
        } else if (!token.empty()) {
            tokens.insert(std::move(token));
            token.clear();
        }
    }
    if (!token.empty()) tokens.insert(std::move(token));
    return tokens;
}

float titleSimilarity(const std::string& requested, const std::string& candidate) {
    const std::string a = normalized(requested);
    const std::string b = normalized(candidate);
    if (a.empty() || b.empty()) return 0.f;
    if (a == b) return 1.f;

    const auto aTokens = titleTokens(requested);
    const auto bTokens = titleTokens(candidate);
    if (aTokens.empty() || bTokens.empty()) return 0.f;

    int intersection = 0;
    for (const auto& token : aTokens)
        if (bTokens.count(token)) ++intersection;
    const int unionCount = static_cast<int>(aTokens.size() + bTokens.size()) - intersection;
    const int smallerCount = static_cast<int>(std::min(aTokens.size(), bTokens.size()));
    const float jaccard = unionCount > 0 ? static_cast<float>(intersection) / unionCount : 0.f;
    const float coverage = smallerCount > 0 ? static_cast<float>(intersection) / smallerCount : 0.f;

    // Query tokens fully covered by the candidate ("ocarina" → "Ocarina of Time").
    const bool queryCovered = !aTokens.empty()
        && intersection == static_cast<int>(aTokens.size());

    // Containment helps with edition/subtitle suffixes and short query prefixes.
    const std::size_t shorter = std::min(a.size(), b.size());
    const std::size_t longer = std::max(a.size(), b.size());
    const bool contained = a.find(b) != std::string::npos || b.find(a) != std::string::npos;
    const float containmentRatio = longer > 0 ? static_cast<float>(shorter) / longer : 0.f;
    float tokenScore = coverage * 0.65f + jaccard * 0.35f;
    if (queryCovered)
        tokenScore = std::max(tokenScore, 0.88f);
    return contained && containmentRatio >= 0.50f
        ? std::max(tokenScore, 0.84f)
        : tokenScore;
}

nlohmann::json apiData(const std::string& url, const std::list<std::string>& headers,
                       const themeshop::http::AbortCheck& shouldAbort = {}) {
    auto body = themeshop::http::getText(url, headers, shouldAbort);
    // Trim BOM / leading whitespace so we can tell empty vs junk.
    std::size_t start = 0;
    while (start < body.size()
           && (body[start] == '\0' || body[start] == ' ' || body[start] == '\t'
               || body[start] == '\r' || body[start] == '\n')) {
        ++start;
    }
    if (start > 0)
        body.erase(0, start);
    if (body.size() >= 3
        && static_cast<unsigned char>(body[0]) == 0xEF
        && static_cast<unsigned char>(body[1]) == 0xBB
        && static_cast<unsigned char>(body[2]) == 0xBF) {
        body.erase(0, 3);
    }
    if (body.empty()) {
        throw std::runtime_error(
            "SteamGridDB returned an empty response. Check internet connection "
            "and your API key in Settings.");
    }
    nlohmann::json json;
    try {
        json = nlohmann::json::parse(body);
    } catch (const nlohmann::json::parse_error& ex) {
        throw std::runtime_error(
            std::string("SteamGridDB response was not valid JSON (")
            + (ex.what() ? ex.what() : "parse error") + ")");
    }
    if (!json.value("success", false)) {
        std::string error = "SteamGridDB request failed";
        if (json.contains("errors") && json["errors"].is_array() && !json["errors"].empty())
            error = json["errors"].front().get<std::string>();
        throw std::runtime_error(error);
    }
    return json.value("data", nlohmann::json::array());
}

const nlohmann::json* chooseGame(const nlohmann::json& games, const std::string& title,
                                 float& outScore, std::string& outClosest,
                                 bool& outAmbiguous) {
    constexpr float kMinimumMatchScore = 0.78f;
    outScore = 0.f;
    outClosest.clear();
    outAmbiguous = false;
    if (!games.is_array() || games.empty()) return nullptr;
    const nlohmann::json* best = nullptr;
    float secondBestScore = 0.f;
    for (const auto& game : games) {
        if (!game.is_object() || !game.contains("id")) continue;
        float score = titleSimilarity(title, game.value("name", std::string()));
        if (game.value("verified", false) && score < 1.f)
            score = std::min(1.f, score + 0.02f);
        if (!best || score > outScore) {
            secondBestScore = outScore;
            best = &game;
            outScore = score;
            outClosest = game.value("name", std::string());
        } else if (score > secondBestScore) {
            secondBestScore = score;
        }
    }
    outAmbiguous = outScore < 0.999f && secondBestScore >= outScore - 0.04f;
    if (outAmbiguous) return nullptr;
    return outScore >= kMinimumMatchScore ? best : nullptr;
}

nlohmann::json readMetadata(std::uint64_t titleId);

bool cacheUsesCurrentMatcher(std::uint64_t titleId) {
    const nlohmann::json metadata = readMetadata(titleId);
    const bool manuallySelected = metadata.contains("selectedHeroId")
                               || metadata.contains("selectedLogoId");
    return manuallySelected
        || metadata.value("matcherVersion", 0) == kMatcherVersion;
}

void removeCachedArtwork(std::uint64_t titleId) {
    steamgriddb::artwork::dropPendingCompressedWrites(titleDirectory(titleId) + "/");
    std::error_code ec;
    const std::string hero = SteamGridDbManager::heroPath(titleId);
    const std::string logo = SteamGridDbManager::logoPath(titleId);
    const std::string gridWide = SteamGridDbManager::gridWidePath(titleId);
    std::filesystem::remove(hero, ec);
    ec.clear();
    std::filesystem::remove(logo, ec);
    ec.clear();
    std::filesystem::remove(gridWide, ec);
    ec.clear();
    std::filesystem::remove(hero + ".320x180.rgba-cache", ec);
    ec.clear();
    std::filesystem::remove(hero + ".320x180.bc7-cache", ec);
    ec.clear();
    std::filesystem::remove(hero + ".640x360.rgba-cache", ec);
    ec.clear();
    std::filesystem::remove(hero + ".640x360.bc7-cache", ec);
    ec.clear();
    std::filesystem::remove(hero + ".1280x720.rgba-cache", ec);
    ec.clear();
    std::filesystem::remove(hero + ".1280x720.bc7-cache", ec);
    ec.clear();
    std::filesystem::remove(logo + ".384x192.rgba-cache", ec);
    ec.clear();
    std::filesystem::remove(logo + ".384x192.bc7-cache", ec);
    ec.clear();
    std::filesystem::remove(logo + ".640x180.rgba-cache", ec); // legacy prep size
    ec.clear();
    std::filesystem::remove(gridWide + ".460x215.rgba-cache", ec);
    ec.clear();
    std::filesystem::remove(gridWide + ".460x215.bc7-cache", ec);
    ec.clear();
    std::filesystem::remove(titleDirectory(titleId) + "/metadata.json", ec);
    invalidateMetadataCache(titleId);
}

const nlohmann::json* chooseImage(const nlohmann::json& images, bool portrait) {
    if (!images.is_array()) return nullptr;
    const nlohmann::json* best = nullptr;
    long bestScore = -1000000;
    for (const auto& image : images) {
        if (!image.is_object() || !image.contains("url")) continue;
        std::string url = image.value("url", std::string());
        std::string lowerUrl = url;
        std::transform(lowerUrl.begin(), lowerUrl.end(), lowerUrl.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const std::size_t query = lowerUrl.find('?');
        if (query != std::string::npos) lowerUrl.resize(query);
        const bool supported = lowerUrl.ends_with(".png")
                            || lowerUrl.ends_with(".jpg")
                            || lowerUrl.ends_with(".jpeg");
        if (!supported) continue;
        const int w = image.value("width", 0);
        const int h = image.value("height", 0);
        const bool orientationOk = portrait ? (h > w) : (w >= h);
        const long score = image.value("score", 0L)
                         + image.value("upvotes", 0L)
                         - image.value("downvotes", 0L)
                         + (orientationOk ? 100000L : 0L);
        if (!best || score > bestScore) {
            best = &image;
            bestScore = score;
        }
    }
    return best;
}

std::vector<const nlohmann::json*> rankedImages(const nlohmann::json& images,
                                                bool requireLandscape,
                                                bool requirePortrait = false) {
    std::vector<const nlohmann::json*> ranked;
    if (!images.is_array()) return ranked;
    for (const auto& image : images) {
        if (!image.is_object() || !image.contains("url")) continue;
        std::string url = image.value("url", std::string());
        std::transform(url.begin(), url.end(), url.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const std::size_t query = url.find('?');
        if (query != std::string::npos) url.resize(query);
        if (!url.ends_with(".png") && !url.ends_with(".jpg") && !url.ends_with(".jpeg"))
            continue;
        const int w = image.value("width", 0);
        const int h = image.value("height", 0);
        if (requireLandscape && w < h)
            continue;
        if (requirePortrait && h <= w)
            continue;
        ranked.push_back(&image);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto* a, const auto* b) {
        const long scoreA = a->value("score", 0L) + a->value("upvotes", 0L)
                          - a->value("downvotes", 0L);
        const long scoreB = b->value("score", 0L) + b->value("upvotes", 0L)
                          - b->value("downvotes", 0L);
        return scoreA > scoreB;
    });
    return ranked;
}

nlohmann::json readMetadata(std::uint64_t titleId) {
    if (titleId == 0) return nlohmann::json::object();
    std::uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(g_metadataCacheMutex);
        const auto it = g_metadataCache.find(titleId);
        if (it != g_metadataCache.end())
            return it->second;
        gen = g_metadataCacheGen;
    }
    nlohmann::json metadata = nlohmann::json::object();
    const std::string metaPath = titleDirectory(titleId) + "/metadata.json";
    std::ifstream input;
    if (!switchu::return_snapshot::active() || switchu::return_snapshot::fileStamp(metaPath) != 0)
        input.open(metaPath);
    if (input.is_open()) {
        try {
            nlohmann::json parsed;
            input >> parsed;
            if (parsed.is_object())
                metadata = std::move(parsed);
        } catch (...) {
            metadata = nlohmann::json::object();
        }
    }
    std::lock_guard<std::mutex> lock(g_metadataCacheMutex);
    if (gen == g_metadataCacheGen)
        g_metadataCache[titleId] = metadata;
    return metadata;
}

void invalidatePosterPresence();

void writeMetadata(std::uint64_t titleId, const nlohmann::json& metadata) {
    if (titleId == 0) return;
    // hasArtwork() depends on metadata.json (matcher version / manual picks).
    invalidatePosterPresence();
    switchu::return_snapshot::invalidate(titleDirectory(titleId) + "/|rail");
    std::error_code ec;
    std::filesystem::create_directories(titleDirectory(titleId), ec);
    std::ofstream output(titleDirectory(titleId) + "/metadata.json", std::ios::trunc);
    if (output.is_open()) {
        output << metadata.dump(2);
        output.close();
    }
    switchu::return_snapshot::forgetDirs();
    // Drop the RAM copy after the file is on disk so a concurrent reader
    // cannot re-cache the previous parse between invalidate and write.
    invalidateMetadataCache(titleId);
}

// hasPoster() runs per title in layout-switch / tile-refresh loops; each call
// was an SD stat. Remember the answers for the life of the process and drop
// them whenever this manager adds or removes artwork (the menu is also
// re-launched on every HOME press, so external edits are picked up there).
// Covers the per-title icon / poster / wide / square checks (one bit each).
enum PresenceBit : std::uint8_t {
    kPresIcon = 1, kPresPoster = 2, kPresWide = 4, kPresSquare = 8,
    // Hero / logo files and the combined hasArtwork() verdict: showing the
    // focused title (every focus move inside a folder) used to spend 6+ SD
    // stats and a metadata.json parse on these.
    kPresHero = 16, kPresLogo = 32, kPresArtwork = 64,
};
struct PresenceBits { std::uint8_t known = 0; std::uint8_t value = 0; };
std::mutex g_posterPresenceMutex;
std::unordered_map<std::uint64_t, PresenceBits> g_posterPresence;
std::uint64_t g_posterPresenceGen = 0;

void invalidatePosterPresence() {
    switchu::return_snapshot::forgetDirs();
    {
        std::lock_guard<std::mutex> lock(g_posterPresenceMutex);
        g_posterPresence.clear();
        ++g_posterPresenceGen;
    }
    // Face resolution keys off the same SD files / metadata writes.
    steamgriddb::slots::invalidateSlotFaceCache();
}

template <typename Probe>
bool cachedPresence(std::uint64_t titleId, std::uint8_t bit, Probe probe) {
    if (titleId == 0) return false;
    std::uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(g_posterPresenceMutex);
        const auto it = g_posterPresence.find(titleId);
        if (it != g_posterPresence.end() && (it->second.known & bit))
            return (it->second.value & bit) != 0;
        gen = g_posterPresenceGen;
    }
    const bool present = probe(titleId);
    std::lock_guard<std::mutex> lock(g_posterPresenceMutex);
    // Don't cache an answer that raced with an add/remove.
    if (gen == g_posterPresenceGen) {
        auto& entry = g_posterPresence[titleId];
        entry.known |= bit;
        if (present) entry.value |= bit; else entry.value &= static_cast<std::uint8_t>(~bit);
    }
    return present;
}

template <typename PathFn>
bool cachedArtPresent(std::uint64_t titleId, std::uint8_t bit, PathFn pathFn) {
    return cachedPresence(titleId, bit, [&pathFn](std::uint64_t id) {
        const std::string path = pathFn(id);
        if (switchu::return_snapshot::active())
            return switchu::return_snapshot::fileStamp(path) != 0;
        std::error_code ec;
        return std::filesystem::is_regular_file(path, ec)
            && std::filesystem::file_size(path, ec) > 0;
    });
}

bool saveBytes(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty()) return false;
    steamgriddb::artwork::dropPendingCompressedWrites(path + ".");
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        if (!switchu::io::writeChunked(out, bytes.data(), bytes.size())) return false;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(tmp, path, ec);
    invalidatePosterPresence();
    return !ec;
}

bool fetchImage(const nlohmann::json& images, bool portrait,
                const std::string& path,
                const themeshop::http::ProgressCallback& onProgress = {},
                const themeshop::http::AbortCheck& shouldAbort = {}) {
    const auto* image = chooseImage(images, portrait);
    if (!image) return false;
    const std::string url = image->value("url", std::string());
    if (url.empty()) return false;
    return saveBytes(path, themeshop::http::getBytes(url, {}, onProgress, shouldAbort));
}

bool prepareArtwork(SteamGridDbManager::ArtworkKind kind, const std::string& path) {
    const auto info = kindInfo(kind);
    if (!info.prepareCache)
        return true;
    if (kind == SteamGridDbManager::ArtworkKind::Poster)
        return steamgriddb::artwork::prepareFit(path, info.prepW, info.prepH);
    return steamgriddb::artwork::prepare(path, info.prepW, info.prepH,
                                         kind == SteamGridDbManager::ArtworkKind::Hero
                                         || kind == SteamGridDbManager::ArtworkKind::GridWide
                                         || kind == SteamGridDbManager::ArtworkKind::GridSquare);
}

void removePreparedArtwork(SteamGridDbManager::ArtworkKind kind, const std::string& path) {
    const auto info = kindInfo(kind);
    if (!info.prepareCache)
        return;
    if (kind == SteamGridDbManager::ArtworkKind::Poster) {
        steamgriddb::artwork::removeFit(path, info.prepW, info.prepH);
        // Legacy fixed-canvas cache from earlier poster prep.
        steamgriddb::artwork::remove(path, 600, 900);
        return;
    }
    steamgriddb::artwork::remove(path, info.prepW, info.prepH);
}

std::string slotOverrideFileName(int cols, int rows) {
    return "slot_" + steamgriddb::slots::spanKey(cols, rows) + ".img";
}

// Drop every *.rgba-cache sidecar of one source file (any size / focus / zoom).
int removeDecodeCachesForFile(std::uint64_t titleId, const std::string& fileName) {
    if (titleId == 0 || fileName.empty()) return 0;
    std::error_code ec;
    const std::string dir = titleDirectory(titleId);
    steamgriddb::artwork::dropPendingCompressedWrites(dir + "/" + fileName);
    if (!std::filesystem::exists(dir, ec)) return 0;
    int removed = 0;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc)) continue;
        const std::string name = it->path().filename().string();
        if (name.rfind(fileName, 0) != 0
            || (name.find(".rgba-cache") == std::string::npos
                && name.find(".bc7-cache") == std::string::npos))
            continue;
        if (std::filesystem::remove(it->path(), entryEc))
            ++removed;
    }
    return removed;
}

SteamGridDbManager::HeroPresentation presentationFromJson(const nlohmann::json& node) {
    SteamGridDbManager::HeroPresentation out;
    if (!node.is_object()) return out;
    const std::string fit = node.value("fit", std::string("fill"));
    out.fill = fit != "fit" && fit != "contain";
    out.focusX = std::clamp(node.value("focusX", 0.5f), 0.f, 1.f);
    out.focusY = std::clamp(node.value("focusY", 0.5f), 0.f, 1.f);
    out.zoomFill = std::clamp(node.value("zoomFill", 1.f), 1.f, 2.5f);
    out.zoomFit = std::clamp(node.value("zoomFit", 1.f), 1.f, 2.5f);
    return out;
}

nlohmann::json presentationToJson(const SteamGridDbManager::HeroPresentation& p) {
    nlohmann::json node;
    node["fit"] = p.fill ? "fill" : "fit";
    node["focusX"] = std::clamp(p.focusX, 0.f, 1.f);
    node["focusY"] = std::clamp(p.focusY, 0.f, 1.f);
    node["zoomFill"] = std::clamp(p.zoomFill, 1.f, 2.5f);
    node["zoomFit"] = std::clamp(p.zoomFit, 1.f, 2.5f);
    return node;
}

const nlohmann::json* findSlot(const nlohmann::json& metadata, int cols, int rows) {
    const auto rootIt = metadata.find("sizeSlots");
    if (rootIt == metadata.end() || !rootIt->is_object()) return nullptr;
    const auto slotIt = rootIt->find(steamgriddb::slots::spanKey(cols, rows));
    if (slotIt == rootIt->end() || !slotIt->is_object()) return nullptr;
    return &*slotIt;
}

void dropEmptySlot(nlohmann::json& metadata, int cols, int rows) {
    auto rootIt = metadata.find("sizeSlots");
    if (rootIt == metadata.end() || !rootIt->is_object()) return;
    const std::string key = steamgriddb::slots::spanKey(cols, rows);
    const auto slotIt = rootIt->find(key);
    if (slotIt != rootIt->end() && slotIt->is_object() && slotIt->empty())
        rootIt->erase(key);
    if (rootIt->empty())
        metadata.erase("sizeSlots");
}

// A new parent image invalidates the per-size crops saved against the old one.
void resetFamilyPresentations(nlohmann::json& metadata, steamgriddb::slots::ArtFamily family) {
    auto rootIt = metadata.find("sizeSlots");
    if (rootIt == metadata.end() || !rootIt->is_object()) return;
    if (family == steamgriddb::slots::ArtFamily::Tall) {
        // A shared tall override owns the crop; a new poster does not invalidate it.
        const auto* tall = findSlot(metadata, steamgriddb::slots::kTallCropCols,
                                    steamgriddb::slots::kTallCropRows);
        if (tall && !tall->value("override", std::string()).empty()) return;
    }
    for (auto slotIt = rootIt->begin(); slotIt != rootIt->end(); ++slotIt) {
        int cols = 0;
        int rows = 0;
        if (!steamgriddb::slots::parseSpanKey(slotIt.key(), cols, rows)
            || steamgriddb::slots::familyForSpan(cols, rows) != family
            || !slotIt->is_object())
            continue;
        slotIt->erase("presentation");
    }
    for (auto slotIt = rootIt->begin(); slotIt != rootIt->end();) {
        if (slotIt->is_object() && slotIt->empty())
            slotIt = rootIt->erase(slotIt);
        else
            ++slotIt;
    }
    if (rootIt->empty())
        metadata.erase("sizeSlots");
}

bool isFamilyParentKind(SteamGridDbManager::ArtworkKind kind,
                        steamgriddb::slots::ArtFamily& family) {
    using Kind = SteamGridDbManager::ArtworkKind;
    using steamgriddb::slots::ArtFamily;
    switch (kind) {
    case Kind::GridWide: family = ArtFamily::Wide; return true;
    case Kind::Poster: family = ArtFamily::Tall; return true;
    case Kind::GridSquare: family = ArtFamily::Square; return true;
    default: return false;
    }
}

/// Cheap existence check for the selected artwork kind. Network failures return
/// true so a flaky probe does not wipe the whole result list.
bool probeGameHasArtwork(const std::string& apiKey, long long gameId,
                         SteamGridDbManager::ArtworkKind kind) {
    if (apiKey.empty() || gameId <= 0 || kind == SteamGridDbManager::ArtworkKind::None)
        return false;
    const std::list<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };
    try {
        const auto info = kindInfo(kind);
        std::string url = std::string(kApiBase) + info.endpoint + "/game/"
                        + std::to_string(gameId) + "?nsfw=false&humor=false";
        if (info.useStaticTypes) url += "&types=static";
        url += info.querySuffix;
        const auto images = apiData(url, headers);
        const auto ranked = rankedImages(images, info.requireLandscape,
                                         info.requirePortrait);
        for (const auto* image : ranked) {
            if (image && !image->value("url", std::string()).empty())
                return true;
        }
        return false;
    } catch (...) {
        return true;
    }
}

} // namespace

void SteamGridDbManager::invalidateArtPresence() {
    invalidatePosterPresence();
}

SteamGridDbManager::~SteamGridDbManager() {
    cancelAndWait();
}

SteamGridDbManager::BrowseResult SteamGridDbManager::browse(
    const std::string& apiKey, std::uint64_t titleId, const std::string& title,
    const std::string& query, ArtworkKind kind) {
    BrowseResult result;
    result.titleId = titleId;
    result.title = title;
    result.query = query.empty() ? title : query;
    result.kind = kind;
    if (apiKey.empty() || titleId == 0 || result.query.empty() || kind == ArtworkKind::None) {
        result.error = "Invalid SteamGridDB search";
        return result;
    }

    const std::list<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };
    try {
        const auto games = apiData(std::string(kApiBase) + "/search/autocomplete/"
                                   + percentEncode(result.query), headers);
        if (!games.is_array() || games.empty())
            throw std::runtime_error("No SteamGridDB games for '" + result.query + "'");

        std::vector<GameMatch> ranked;
        ranked.reserve(games.size());
        for (const auto& game : games) {
            if (!game.is_object() || !game.contains("id")) continue;
            GameMatch match;
            match.id = game.at("id").get<long long>();
            match.name = game.value("name", std::string());
            match.score = titleSimilarity(result.query, match.name);
            if (game.value("verified", false) && match.score < 1.f)
                match.score = std::min(1.f, match.score + 0.02f);
            // Keep loose matches so short queries like "ocarina" still surface
            // "Ocarina of Time" for the user to pick.
            if (match.score >= 0.40f || ranked.size() < 8)
                ranked.push_back(std::move(match));
        }
        std::sort(ranked.begin(), ranked.end(),
                  [](const GameMatch& a, const GameMatch& b) { return a.score > b.score; });
        if (ranked.size() > 12)
            ranked.resize(12);
        // Drop trailing junk once we have at least one decent hit.
        while (ranked.size() > 1 && ranked.back().score < 0.40f)
            ranked.pop_back();
        if (ranked.empty())
            throw std::runtime_error("No sufficiently close game match for '" + result.query + "'");

        // Probe ranked games for the requested artwork kind so empty SteamGridDB
        // entries never reach the picker. Sequential — Theme HTTP is mutexed and
        // Switch curl + many std::async workers was returning empty bodies.
        {
            std::vector<GameMatch> withArt;
            withArt.reserve(ranked.size());
            for (const auto& match : ranked) {
                bool keep = true;
                try {
                    keep = probeGameHasArtwork(apiKey, match.id, kind);
                } catch (...) {
                    keep = true;
                }
                if (keep)
                    withArt.push_back(match);
            }
            ranked = std::move(withArt);
        }
        if (ranked.empty())
            throw std::runtime_error(
                "No games with " + std::string(kindInfo(kind).label) +
                " artwork for '" + result.query + "'");

        result.gameMatches = ranked;
        result.matchScore = ranked.front().score;

        // Only auto-open artwork when one game clearly wins. Otherwise the
        // picker shows the ranked game list so the user can drill down.
        const bool clearWinner = ranked.size() == 1
            || (ranked.front().score >= 0.92f
                && ranked.front().score >= ranked[1].score + 0.08f);
        if (!clearWinner) {
            result.success = true;
            result.error.clear();
            return result;
        }

        auto artwork = browseGame(apiKey, titleId, title, result.query, kind,
                                  ranked.front().id, ranked.front().name);
        // Keep the list available for B→games when search was ambiguous-but-clear.
        if (ranked.size() > 1)
            artwork.gameMatches = ranked;
        artwork.matchScore = ranked.front().score;
        return artwork;
    } catch (const std::exception& ex) {
        result.error = friendlySteamGridDbTransportError(ex.what() ? ex.what() : "");
        DebugLog::log("[steamgriddb] browse '%s' failed: %s",
                      result.query.c_str(), result.error.c_str());
    }
    return result;
}

SteamGridDbManager::BrowseResult SteamGridDbManager::browseGame(
    const std::string& apiKey, std::uint64_t titleId, const std::string& title,
    const std::string& query, ArtworkKind kind, long long gameId,
    const std::string& gameName) {
    BrowseResult result;
    result.titleId = titleId;
    result.title = title;
    result.query = query.empty() ? title : query;
    result.kind = kind;
    result.gameId = gameId;
    result.gameName = gameName.empty() ? result.query : gameName;
    if (apiKey.empty() || titleId == 0 || gameId <= 0 || kind == ArtworkKind::None) {
        result.error = "Invalid SteamGridDB game";
        return result;
    }

    const std::list<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };
    try {
        const auto info = kindInfo(kind);
        std::string url = std::string(kApiBase) + info.endpoint + "/game/"
                        + std::to_string(gameId) + "?nsfw=false&humor=false";
        if (info.useStaticTypes) url += "&types=static";
        url += info.querySuffix;
        const auto images = apiData(url, headers);
        const auto ranked = rankedImages(images, info.requireLandscape,
                                         info.requirePortrait);
        constexpr std::size_t kMaxCandidates = 18;
        for (std::size_t i = 0; i < ranked.size() && i < kMaxCandidates; ++i) {
            Candidate candidate;
            candidate.id = ranked[i]->value("id", 0LL);
            candidate.url = ranked[i]->value("url", std::string());
            candidate.thumbnailUrl = ranked[i]->value("thumb", candidate.url);
            candidate.width = ranked[i]->value("width", 0);
            candidate.height = ranked[i]->value("height", 0);
            if (!candidate.url.empty()) result.candidates.push_back(std::move(candidate));
        }
        if (result.candidates.empty()) throw std::runtime_error("No artwork available");
        result.success = true;
    } catch (const std::exception& ex) {
        result.error = friendlySteamGridDbTransportError(ex.what() ? ex.what() : "");
        DebugLog::log("[steamgriddb] browseGame id=%lld failed: %s",
                      static_cast<long long>(gameId), result.error.c_str());
    }
    return result;
}

SteamGridDbManager::ApplyResult SteamGridDbManager::applyCandidate(
    const BrowseResult& browseResult, const Candidate& candidate,
    const ProgressCallback& onProgress,
    const AbortCheck& shouldAbort, int slotCols, int slotRows) {
    ApplyResult result;
    result.titleId = browseResult.titleId;
    result.kind = browseResult.kind;
    auto aborted = [&]() {
        return shouldAbort && shouldAbort();
    };
    try {
        if (aborted()) {
            result.cancelled = true;
            result.message = "Cancelled";
            return result;
        }
        const auto info = kindInfo(result.kind);
        const bool slot = slotCols > 0 && slotRows > 0;
        const std::string slotFile = slot ? slotOverrideFileName(slotCols, slotRows)
                                          : std::string();
        const std::string destination = slot
            ? titleDirectory(result.titleId) + "/" + slotFile
            : pathForKind(result.kind, result.titleId);
        const bool prepareParent = info.prepareCache && !slot;
        std::error_code ec;
        std::filesystem::create_directories(titleDirectory(result.titleId), ec);
        removeDecodeCachesForFile(result.titleId,
                                  std::filesystem::path(destination).filename().string());
        if (prepareParent)
            removePreparedArtwork(result.kind, destination);
        if (onProgress) onProgress("Downloading artwork...", 0.02f);
        DebugLog::log("[steamgriddb] apply start title=%016llX kind=%d url=%s %dx%d",
                      static_cast<unsigned long long>(result.titleId),
                      static_cast<int>(result.kind),
                      candidate.url.c_str(),
                      candidate.width,
                      candidate.height);
        auto downloadProgress = [&](std::uint64_t downloaded, std::uint64_t total) {
            if (!onProgress) return;
            const float networkProgress = total > 0
                ? std::clamp(static_cast<float>(downloaded) / static_cast<float>(total), 0.f, 1.f)
                : 0.f;
            onProgress("Downloading artwork...", 0.02f + networkProgress * 0.68f);
        };
        if (candidate.url.empty())
            throw std::runtime_error("Artwork download failed");
        auto bytes = themeshop::http::getBytes(candidate.url, {}, downloadProgress, shouldAbort);
        if (aborted()) {
            result.cancelled = true;
            result.message = "Cancelled";
            DebugLog::log("[steamgriddb] apply cancelled during download title=%016llX",
                          static_cast<unsigned long long>(result.titleId));
            return result;
        }
        if (bytes.empty() || !saveBytes(destination, bytes))
            throw std::runtime_error("Artwork download failed");
        DebugLog::log("[steamgriddb] apply downloaded title=%016llX bytes=%zu",
                      static_cast<unsigned long long>(result.titleId),
                      bytes.size());

        if (prepareParent) {
            if (aborted()) {
                result.cancelled = true;
                result.message = "Cancelled";
                return result;
            }
            if (onProgress) onProgress("Preparing artwork cache...", 0.74f);
            if (!prepareArtwork(result.kind, destination))
                throw std::runtime_error("Artwork decode failed");
        }
        if (aborted()) {
            result.cancelled = true;
            result.message = "Cancelled";
            return result;
        }
        if (onProgress) onProgress("Saving artwork...", 0.96f);

        nlohmann::json metadata = readMetadata(result.titleId);
        metadata["titleId"] = result.titleId;
        metadata["title"] = browseResult.title;
        metadata["steamGridDbGameId"] = browseResult.gameId;
        metadata["steamGridDbName"] = browseResult.gameName;
        metadata["matcherVersion"] = kMatcherVersion;
        metadata["matchScore"] = browseResult.matchScore;
        if (!browseResult.query.empty())
            metadata["searchQuery"] = browseResult.query;
        if (slot) {
            nlohmann::json& root = metadata["sizeSlots"];
            if (!root.is_object())
                root = nlohmann::json::object();
            nlohmann::json& entry = root[steamgriddb::slots::spanKey(slotCols, slotRows)];
            if (!entry.is_object())
                entry = nlohmann::json::object();
            entry["override"] = slotFile;
            entry.erase("presentation");
        } else {
            metadata[info.flag] = true;
            metadata[info.idKey] = candidate.id;
            steamgriddb::slots::ArtFamily family{};
            if (isFamilyParentKind(result.kind, family))
                resetFamilyPresentations(metadata, family);
            if (result.kind == ArtworkKind::Poster)
                metadata.erase("posterPresentation");
            if (result.kind == ArtworkKind::Hero)
                metadata.erase("heroPresentation");
            if (result.kind == ArtworkKind::Rail)
                metadata.erase("railPresentation");
        }
        writeMetadata(result.titleId, metadata);
        // gridsquare.img outranks icon.img on load; a fresh Icon must be visible.
        if (!slot && result.kind == ArtworkKind::Icon && hasGridSquare(result.titleId))
            clearArtwork(result.titleId, ArtworkKind::GridSquare);
        result.success = true;
        result.message = std::string(info.label) + " applied";
        if (onProgress) onProgress(result.message, 1.f);
        DebugLog::log("[steamgriddb] apply done title=%016llX kind=%d",
                      static_cast<unsigned long long>(result.titleId),
                      static_cast<int>(result.kind));
    } catch (const std::exception& ex) {
        if (aborted()) {
            result.cancelled = true;
            result.message = "Cancelled";
            DebugLog::log("[steamgriddb] apply cancelled title=%016llX",
                          static_cast<unsigned long long>(result.titleId));
        } else {
            result.message = ex.what();
            DebugLog::log("[steamgriddb] apply candidate failed: %s", ex.what());
        }
    }
    return result;
}

void SteamGridDbManager::wait() {
    if (m_task.valid()) m_task.wait();
}

void SteamGridDbManager::cancelAndWait() {
    m_cancelRequested.store(true);
    wait();
}

void SteamGridDbManager::requestCancel() {
    m_cancelRequested.store(true);
    updateStatus([](Status& status) {
        status.message = "Cancelling...";
        ++status.revision;
    });
}

std::string SteamGridDbManager::heroPath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/hero.img";
}

std::string SteamGridDbManager::logoPath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/logo.img";
}

std::string SteamGridDbManager::iconPath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/icon.img";
}

std::string SteamGridDbManager::posterPath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/poster.img";
}

std::string SteamGridDbManager::gridWidePath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/gridwide.img";
}

std::string SteamGridDbManager::gridSquarePath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/gridsquare.img";
}

std::string SteamGridDbManager::railPath(std::uint64_t titleId) {
    return titleDirectory(titleId) + "/rail.img";
}

bool SteamGridDbManager::hasHeroFile(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresHero, &SteamGridDbManager::heroPath);
}

bool SteamGridDbManager::hasLogoFile(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresLogo, &SteamGridDbManager::logoPath);
}

bool SteamGridDbManager::hasArtwork(std::uint64_t titleId) {
    return cachedPresence(titleId, kPresArtwork, [](std::uint64_t id) {
        return cacheUsesCurrentMatcher(id)
            && (SteamGridDbManager::hasHeroFile(id) || SteamGridDbManager::hasLogoFile(id));
    });
}

bool SteamGridDbManager::hasIcon(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresIcon, &SteamGridDbManager::iconPath);
}

bool SteamGridDbManager::hasPoster(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresPoster, &SteamGridDbManager::posterPath);
}

void SteamGridDbManager::warmPosterPresence(const std::vector<std::uint64_t>& titleIds) {
    DebugLog::log("[steamgriddb] presence warm start titles=%zu", titleIds.size());
    std::size_t n = 0;
    for (const std::uint64_t id : titleIds) {
        (void)hasPoster(id);
        (void)hasIcon(id);
        (void)hasGridWide(id);
        (void)hasGridSquare(id);
        (void)hasHeroFile(id);
        (void)hasLogoFile(id);
        (void)hasArtwork(id);
        // Yield so a focus-move SD stat is not stuck behind the whole library.
        if ((++n & 15u) == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    DebugLog::log("[steamgriddb] presence warm done titles=%zu", titleIds.size());
}

bool SteamGridDbManager::hasGridWide(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresWide, &SteamGridDbManager::gridWidePath);
}

bool SteamGridDbManager::hasGridSquare(std::uint64_t titleId) {
    return cachedArtPresent(titleId, kPresSquare, &SteamGridDbManager::gridSquarePath);
}

bool SteamGridDbManager::hasRail(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(railPath(titleId), ec);
}

std::string SteamGridDbManager::railFacePath(std::uint64_t titleId) {
    if (hasRail(titleId))
        return railPath(titleId);
    if (hasGridSquare(titleId))
        return gridSquarePath(titleId);
    if (hasIcon(titleId))
        return iconPath(titleId);
    return {};
}

SteamGridDbManager::HeroPresentation SteamGridDbManager::railPresentation(
    std::uint64_t titleId) {
    HeroPresentation out;
    if (titleId == 0)
        return out;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto it = metadata.find("railPresentation");
    if (it == metadata.end() || !it->is_object())
        return out;
    return presentationFromJson(*it);
}

bool SteamGridDbManager::hasRailPresentation(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto it = metadata.find("railPresentation");
    return it != metadata.end() && it->is_object() && !it->empty();
}

void SteamGridDbManager::saveRailPresentation(
    std::uint64_t titleId, const HeroPresentation& presentation) {
    if (titleId == 0)
        return;
    nlohmann::json metadata = readMetadata(titleId);
    metadata["titleId"] = titleId;
    metadata["railPresentation"] = presentationToJson(presentation);
    writeMetadata(titleId, metadata);
}

void SteamGridDbManager::clearRailPresentation(std::uint64_t titleId) {
    if (titleId == 0)
        return;
    nlohmann::json metadata = readMetadata(titleId);
    if (!metadata.contains("railPresentation"))
        return;
    metadata.erase("railPresentation");
    writeMetadata(titleId, metadata);
}
std::string SteamGridDbManager::savedSearchQuery(std::uint64_t titleId) {
    if (titleId == 0) return {};
    return readMetadata(titleId).value("searchQuery", std::string());
}

void SteamGridDbManager::saveSearchQuery(std::uint64_t titleId, const std::string& query) {
    if (titleId == 0) return;
    std::string trimmed = query;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front())))
        trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
        trimmed.pop_back();
    if (trimmed.empty()) return;
    nlohmann::json metadata = readMetadata(titleId);
    metadata["titleId"] = titleId;
    metadata["searchQuery"] = trimmed;
    writeMetadata(titleId, metadata);
}

SteamGridDbManager::HeroPresentation SteamGridDbManager::heroPresentation(
    std::uint64_t titleId, bool portrait) {
    HeroPresentation out;
    if (titleId == 0) return out;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto rootIt = metadata.find("heroPresentation");
    if (rootIt == metadata.end() || !rootIt->is_object())
        return out;
    const char* key = portrait ? "portrait" : "landscape";
    const auto slotIt = rootIt->find(key);
    if (slotIt == rootIt->end() || !slotIt->is_object())
        return out;
    const std::string fit = slotIt->value("fit", std::string("fill"));
    out.fill = fit != "fit" && fit != "contain";
    out.focusX = std::clamp(slotIt->value("focusX", 0.5f), 0.f, 1.f);
    out.focusY = std::clamp(slotIt->value("focusY", 0.5f), 0.f, 1.f);
    // Prefer per-mode zooms; fall back to legacy single "zoom" for fill.
    const float legacyZoom = std::clamp(slotIt->value("zoom", 1.f), 1.f, 2.5f);
    out.zoomFill = std::clamp(slotIt->value("zoomFill", legacyZoom), 1.f, 2.5f);
    out.zoomFit = std::clamp(slotIt->value("zoomFit", 1.f), 1.f, 2.5f);
    return out;
}

void SteamGridDbManager::saveHeroPresentation(std::uint64_t titleId, bool portrait,
                                              const HeroPresentation& presentation) {
    if (titleId == 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    metadata["titleId"] = titleId;
    nlohmann::json& root = metadata["heroPresentation"];
    if (!root.is_object())
        root = nlohmann::json::object();
    nlohmann::json slot;
    slot["fit"] = presentation.fill ? "fill" : "fit";
    slot["focusX"] = std::clamp(presentation.focusX, 0.f, 1.f);
    slot["focusY"] = std::clamp(presentation.focusY, 0.f, 1.f);
    slot["zoomFill"] = std::clamp(presentation.zoomFill, 1.f, 2.5f);
    slot["zoomFit"] = std::clamp(presentation.zoomFit, 1.f, 2.5f);
    root[portrait ? "portrait" : "landscape"] = std::move(slot);
    writeMetadata(titleId, metadata);
}

bool SteamGridDbManager::hasHeroPresentation(std::uint64_t titleId) {
    if (titleId == 0) return false;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto rootIt = metadata.find("heroPresentation");
    return rootIt != metadata.end() && rootIt->is_object() && !rootIt->empty();
}

void SteamGridDbManager::clearHeroPresentation(std::uint64_t titleId) {
    if (titleId == 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    if (!metadata.contains("heroPresentation"))
        return;
    metadata.erase("heroPresentation");
    writeMetadata(titleId, metadata);
}

SteamGridDbManager::HeroPresentation SteamGridDbManager::posterPresentation(
    std::uint64_t titleId) {
    HeroPresentation out;
    if (titleId == 0) return out;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto it = metadata.find("posterPresentation");
    if (it == metadata.end() || !it->is_object())
        return out;
    return presentationFromJson(*it);
}

void SteamGridDbManager::savePosterPresentation(std::uint64_t titleId,
                                                const HeroPresentation& presentation) {
    if (titleId == 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    metadata["titleId"] = titleId;
    metadata["posterPresentation"] = presentationToJson(presentation);
    writeMetadata(titleId, metadata);
}

bool SteamGridDbManager::hasPosterPresentation(std::uint64_t titleId) {
    if (titleId == 0) return false;
    const nlohmann::json metadata = readMetadata(titleId);
    const auto it = metadata.find("posterPresentation");
    return it != metadata.end() && it->is_object() && !it->empty();
}

void SteamGridDbManager::clearPosterPresentation(std::uint64_t titleId) {
    if (titleId == 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    if (!metadata.contains("posterPresentation"))
        return;
    metadata.erase("posterPresentation");
    writeMetadata(titleId, metadata);
}

int SteamGridDbManager::clearFileDecodeCaches(std::uint64_t titleId, const char* fileName) {
    if (!fileName || !*fileName) return 0;
    return removeDecodeCachesForFile(titleId, fileName);
}

int SteamGridDbManager::clearHeroDecodeCaches(std::uint64_t titleId) {
    if (titleId == 0) return 0;
    steamgriddb::artwork::dropPendingCompressedWrites(heroPath(titleId) + ".");
    std::error_code ec;
    const std::string dir = titleDirectory(titleId);
    if (!std::filesystem::exists(dir, ec))
        return 0;
    const std::string hero = heroPath(titleId);
    const std::string heroName = std::filesystem::path(hero).filename().string();
    int removed = 0;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) {
            ec.clear();
            continue;
        }
        const std::string name = it->path().filename().string();
        if (name.find(".rgba-cache") == std::string::npos
            && name.find(".bc7-cache") == std::string::npos) {
            ec.clear();
            continue;
        }
        // hero.img.…rgba-cache / .bc7-cache (any size / focus / contain variant)
        if (name.rfind(heroName, 0) != 0) {
            ec.clear();
            continue;
        }
        if (std::filesystem::remove(it->path(), ec))
            ++removed;
        ec.clear();
    }
    return removed;
}

std::string SteamGridDbManager::lastArtSource(std::uint64_t titleId) {
    if (titleId == 0) return "sgdb";
    const std::string value = readMetadata(titleId).value("lastArtSource", std::string("sgdb"));
    return value == "local" ? "local" : "sgdb";
}

void SteamGridDbManager::saveLastArtSource(std::uint64_t titleId, const std::string& source) {
    if (titleId == 0) return;
    const std::string value = source == "local" ? "local" : "sgdb";
    nlohmann::json metadata = readMetadata(titleId);
    if (metadata.value("lastArtSource", std::string("sgdb")) == value && metadata.contains("lastArtSource"))
        return;
    metadata["titleId"] = titleId;
    metadata["lastArtSource"] = value;
    writeMetadata(titleId, metadata);
}

SteamGridDbManager::HeroPresentation SteamGridDbManager::slotPresentation(
    std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return {};
    const nlohmann::json metadata = readMetadata(titleId);
    const nlohmann::json* slot = findSlot(metadata, cols, rows);
    if (!slot) return {};
    const auto it = slot->find("presentation");
    return it == slot->end() ? HeroPresentation{} : presentationFromJson(*it);
}

bool SteamGridDbManager::hasSlotPresentation(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return false;
    const nlohmann::json metadata = readMetadata(titleId);
    const nlohmann::json* slot = findSlot(metadata, cols, rows);
    return slot && slot->contains("presentation");
}

void SteamGridDbManager::saveSlotPresentation(std::uint64_t titleId, int cols, int rows,
                                              const HeroPresentation& presentation) {
    if (titleId == 0 || cols <= 0 || rows <= 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    metadata["titleId"] = titleId;
    nlohmann::json& root = metadata["sizeSlots"];
    if (!root.is_object())
        root = nlohmann::json::object();
    nlohmann::json& slot = root[steamgriddb::slots::spanKey(cols, rows)];
    if (!slot.is_object())
        slot = nlohmann::json::object();
    slot["presentation"] = presentationToJson(presentation);
    writeMetadata(titleId, metadata);
    // Face cache stores the crop. Decode sidecars are keyed by focus/zoom/fit.
    invalidatePosterPresence();
}

void SteamGridDbManager::clearSlotPresentation(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return;
    nlohmann::json metadata = readMetadata(titleId);
    const auto rootIt = metadata.find("sizeSlots");
    if (rootIt == metadata.end() || !rootIt->is_object()) return;
    const auto slotIt = rootIt->find(steamgriddb::slots::spanKey(cols, rows));
    if (slotIt == rootIt->end() || !slotIt->is_object() || !slotIt->contains("presentation"))
        return;
    slotIt->erase("presentation");
    dropEmptySlot(metadata, cols, rows);
    writeMetadata(titleId, metadata);
    invalidatePosterPresence();
}

SteamGridDbManager::SlotInfo SteamGridDbManager::slotInfo(std::uint64_t titleId, int cols, int rows) {
    SlotInfo info;
    if (titleId == 0) return info;
    const nlohmann::json metadata = readMetadata(titleId);
    const nlohmann::json* slot = findSlot(metadata, cols, rows);
    if (!slot) return info;
    const auto presIt = slot->find("presentation");
    if (presIt != slot->end()) {
        info.hasPresentation = true;
        info.presentation = presentationFromJson(*presIt);
    }
    const std::string name = std::filesystem::path(slot->value("override", std::string()))
                                 .filename().string();
    if (!name.empty()) {
        const std::string path = titleDirectory(titleId) + "/" + name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec))
            info.overridePath = path;
    }
    return info;
}

std::string SteamGridDbManager::slotOverrideFilePath(std::uint64_t titleId, int cols, int rows) {
    return titleDirectory(titleId) + "/" + slotOverrideFileName(cols, rows);
}

std::string SteamGridDbManager::slotOverridePath(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return {};
    const nlohmann::json metadata = readMetadata(titleId);
    const nlohmann::json* slot = findSlot(metadata, cols, rows);
    if (!slot) return {};
    const std::string name = std::filesystem::path(slot->value("override", std::string()))
                                 .filename().string();
    if (name.empty()) return {};
    const std::string path = titleDirectory(titleId) + "/" + name;
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) ? path : std::string();
}

bool SteamGridDbManager::hasSlotOverride(std::uint64_t titleId, int cols, int rows) {
    return !slotOverridePath(titleId, cols, rows).empty();
}

bool SteamGridDbManager::clearSlotOverride(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return false;
    nlohmann::json metadata = readMetadata(titleId);
    const nlohmann::json* found = findSlot(metadata, cols, rows);
    if (!found) return false;
    const std::string name = std::filesystem::path(found->value("override", std::string()))
                                 .filename().string();
    bool removed = false;
    std::error_code ec;
    if (!name.empty()) {
        removed = std::filesystem::remove(titleDirectory(titleId) + "/" + name, ec);
        ec.clear();
        removeDecodeCachesForFile(titleId, name);
    }
    auto rootIt = metadata.find("sizeSlots");
    rootIt->erase(steamgriddb::slots::spanKey(cols, rows));
    if (rootIt->empty())
        metadata.erase("sizeSlots");
    writeMetadata(titleId, metadata);
    invalidatePosterPresence();
    return removed;
}

std::string SteamGridDbManager::slotSourcePath(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return {};
    // A span keeps its own override when customized; otherwise it inherits the
    // family parent (wide → gridwide/hero, tall → poster, 2x2 → 1x1 art).
    namespace slots = steamgriddb::slots;
    switch (slots::familyForSpan(cols, rows)) {
    case slots::ArtFamily::Wide: {
        const std::string own = slotOverridePath(titleId, cols, rows);
        if (!own.empty()) return own;
        if (hasGridWide(titleId)) return gridWidePath(titleId);
        if (hasHeroFile(titleId)) return heroPath(titleId);
        return {};
    }
    case slots::ArtFamily::Tall: {
        const std::string own = slotOverridePath(titleId, cols, rows);
        if (!own.empty()) return own;
        return hasPoster(titleId) ? posterPath(titleId) : std::string();
    }
    case steamgriddb::slots::ArtFamily::Square:
        if (cols == slots::kSquareLargeCols && rows == slots::kSquareLargeRows) {
            const std::string large = slotOverridePath(titleId, cols, rows);
            if (!large.empty()) return large;
        }
        if (hasGridSquare(titleId)) return gridSquarePath(titleId);
        if (hasIcon(titleId)) return iconPath(titleId);
        return {};
    case steamgriddb::slots::ArtFamily::Backdrop:
    default:
        return hasHeroFile(titleId) ? heroPath(titleId) : std::string();
    }
}

bool SteamGridDbManager::clearParentArtwork(std::uint64_t titleId, ArtworkKind kind) {
    return clearArtwork(titleId, kind);
}

SteamGridDbManager::ApplyResult SteamGridDbManager::applyLocalFile(
    std::uint64_t titleId, const std::string& localPath, ArtworkKind destKind,
    int cols, int rows, const ProgressCallback& onProgress,
    const AbortCheck& shouldAbort) {
    ApplyResult result;
    result.titleId = titleId;
    result.kind = destKind;
    auto aborted = [&]() { return shouldAbort && shouldAbort(); };
    auto cancel = [&]() {
        result.cancelled = true;
        result.message = "Cancelled";
        return result;
    };
    try {
        if (titleId == 0 || destKind == ArtworkKind::None)
            throw std::runtime_error("No artwork destination");
        const bool slot = cols > 0 && rows > 0;
        if (aborted()) return cancel();
        if (onProgress) onProgress("Checking image...", 0.05f);
        std::vector<std::uint8_t> bytes;
        std::string error;
        if (!steamgriddb::local::readLocalArtworkForStorage(localPath, bytes, error))
            throw std::runtime_error(error.empty() ? "Image could not be read" : error);
        if (aborted()) return cancel();

        const auto info = kindInfo(destKind);
        const std::string fileName = slot ? slotOverrideFileName(cols, rows)
                                          : std::filesystem::path(pathForKind(destKind, titleId))
                                                .filename().string();
        const std::string destination = titleDirectory(titleId) + "/" + fileName;
        std::error_code ec;
        std::filesystem::create_directories(titleDirectory(titleId), ec);
        removeDecodeCachesForFile(titleId, fileName);
        if (!slot && info.prepareCache)
            removePreparedArtwork(destKind, destination);
        if (onProgress) onProgress("Saving artwork...", 0.4f);
        if (!saveBytes(destination, bytes))
            throw std::runtime_error("Artwork could not be saved");
        if (!slot && info.prepareCache) {
            if (aborted()) return cancel();
            if (onProgress) onProgress("Preparing artwork cache...", 0.74f);
            if (!prepareArtwork(destKind, destination)) {
                std::filesystem::remove(destination, ec);
                invalidatePosterPresence();
                throw std::runtime_error("Artwork decode failed");
            }
        }
        if (onProgress) onProgress("Saving artwork...", 0.96f);

        nlohmann::json metadata = readMetadata(titleId);
        metadata["titleId"] = titleId;
        metadata["matcherVersion"] = kMatcherVersion;
        if (slot) {
            nlohmann::json& root = metadata["sizeSlots"];
            if (!root.is_object())
                root = nlohmann::json::object();
            nlohmann::json& entry = root[steamgriddb::slots::spanKey(cols, rows)];
            if (!entry.is_object())
                entry = nlohmann::json::object();
            entry["override"] = fileName;
            entry.erase("presentation");
        } else {
            metadata[info.flag] = true;
            metadata.erase(info.idKey);
            metadata.erase(info.indexKey);
            steamgriddb::slots::ArtFamily family{};
            if (isFamilyParentKind(destKind, family))
                resetFamilyPresentations(metadata, family);
            if (destKind == ArtworkKind::Hero)
                metadata.erase("heroPresentation");
            if (destKind == ArtworkKind::Poster)
                metadata.erase("posterPresentation");
            if (destKind == ArtworkKind::Rail)
                metadata.erase("railPresentation");
        }
        writeMetadata(titleId, metadata);
        if (!slot && destKind == ArtworkKind::Icon && hasGridSquare(titleId))
            clearArtwork(titleId, ArtworkKind::GridSquare);
        result.success = true;
        result.message = std::string(info.label) + " applied";
        if (onProgress) onProgress(result.message, 1.f);
    } catch (const std::exception& ex) {
        result.message = ex.what();
        DebugLog::log("[steamgriddb] apply local failed: %s", ex.what());
    }
    return result;
}

bool SteamGridDbManager::clearArtwork(std::uint64_t titleId, ArtworkKind kind) {
    if (titleId == 0)
        return false;

    std::error_code ec;
    bool removed = false;
    auto removeFile = [&](const std::string& path) {
        steamgriddb::artwork::dropPendingCompressedWrites(path);
        if (std::filesystem::remove(path, ec))
            removed = true;
        ec.clear();
    };

    const bool clearHero = kind == ArtworkKind::None || kind == ArtworkKind::Hero;
    const bool clearLogo = kind == ArtworkKind::None || kind == ArtworkKind::Logo;
    const bool clearIcon = kind == ArtworkKind::None || kind == ArtworkKind::Icon;
    const bool clearPoster = kind == ArtworkKind::None || kind == ArtworkKind::Poster;
    const bool clearGridWide = kind == ArtworkKind::None || kind == ArtworkKind::GridWide;
    const bool clearGridSquare = kind == ArtworkKind::None || kind == ArtworkKind::GridSquare;
    const bool clearRail = kind == ArtworkKind::None || kind == ArtworkKind::Rail;

    if (clearHero) {
        removeFile(heroPath(titleId));
        clearHeroDecodeCaches(titleId);
    }
    if (clearLogo) {
        removeFile(logoPath(titleId));
        removeFile(logoPath(titleId) + ".384x192.rgba-cache");
        removeFile(logoPath(titleId) + ".384x192.bc7-cache");
        removeFile(logoPath(titleId) + ".640x180.rgba-cache"); // legacy
    }
    if (clearIcon)
        removeFile(iconPath(titleId));
    if (clearPoster) {
        removeFile(posterPath(titleId));
        removeFile(posterPath(titleId) + ".fit320x480.rgba-cache");
        removeFile(posterPath(titleId) + ".fit320x480.bc7-cache");
        removeFile(posterPath(titleId) + ".fit320x490.rgba-cache");
        removeFile(posterPath(titleId) + ".fit320x490.bc7-cache");
        removeFile(posterPath(titleId) + ".600x900.rgba-cache");
        removeFile(posterPath(titleId) + ".600x900.bc7-cache");
        removeDecodeCachesForFile(titleId, "poster.img");
    }
    if (clearGridWide) {
        removeFile(gridWidePath(titleId));
        removeFile(gridWidePath(titleId) + ".460x215.rgba-cache");
        removeFile(gridWidePath(titleId) + ".460x215.bc7-cache");
        removeDecodeCachesForFile(titleId, "gridwide.img");
    }
    if (clearGridSquare) {
        removeFile(gridSquarePath(titleId));
        removeFile(gridSquarePath(titleId) + ".512x512.rgba-cache");
        removeFile(gridSquarePath(titleId) + ".512x512.bc7-cache");
        removeDecodeCachesForFile(titleId, "gridsquare.img");
    }
    if (clearRail) {
        removeFile(railPath(titleId));
        removeDecodeCachesForFile(titleId, "rail.img");
    }

    nlohmann::json metadata = readMetadata(titleId);
    // Clearing a parent also clears its per-size overrides and crops, except
    // when a size still has its own art (those children stay independent).
    auto clearFamilySlots = [&](steamgriddb::slots::ArtFamily family) {
        auto rootIt = metadata.find("sizeSlots");
        if (rootIt == metadata.end() || !rootIt->is_object()) return;
        for (auto slotIt = rootIt->begin(); slotIt != rootIt->end();) {
            int cols = 0;
            int rows = 0;
            if (!steamgriddb::slots::parseSpanKey(slotIt.key(), cols, rows)
                || steamgriddb::slots::familyForSpan(cols, rows) != family) {
                ++slotIt;
                continue;
            }
            const std::string name = slotIt->is_object()
                ? std::filesystem::path(slotIt->value("override", std::string()))
                      .filename().string()
                : std::string();
            if (!name.empty()) {
                removeFile(titleDirectory(titleId) + "/" + name);
                removeDecodeCachesForFile(titleId, name);
            }
            slotIt = rootIt->erase(slotIt);
        }
        if (rootIt->empty())
            metadata.erase("sizeSlots");
    };
    // The 2x2 override is independent of the 1x1 face (only a full wipe drops it);
    // the shared tall override survives a poster-only clear.
    if (kind == ArtworkKind::None) clearFamilySlots(steamgriddb::slots::ArtFamily::Square);
    if (clearGridWide) {
        using namespace steamgriddb::slots;
        if (kind == ArtworkKind::None) {
            clearFamilySlots(ArtFamily::Wide);
        } else {
            bool wideOverride = false;
            auto rootIt = metadata.find("sizeSlots");
            if (rootIt != metadata.end() && rootIt->is_object()) {
                for (auto slotIt = rootIt->begin(); slotIt != rootIt->end(); ++slotIt) {
                    int cols = 0;
                    int rows = 0;
                    if (!parseSpanKey(slotIt.key(), cols, rows)
                        || familyForSpan(cols, rows) != ArtFamily::Wide
                        || !slotIt->is_object())
                        continue;
                    if (!slotIt->value("override", std::string()).empty()) {
                        wideOverride = true;
                        break;
                    }
                }
            }
            if (!wideOverride) clearFamilySlots(ArtFamily::Wide);
        }
    }
    if (clearPoster) {
        using namespace steamgriddb::slots;
        if (kind == ArtworkKind::None) {
            clearFamilySlots(ArtFamily::Tall);
        } else {
            const auto* tall = findSlot(metadata, kTallCropCols, kTallCropRows);
            const bool tallOverride = tall && !tall->value("override", std::string()).empty();
            if (!tallOverride) clearFamilySlots(ArtFamily::Tall);
        }
    }
    if (clearHero) {
        metadata["hero"] = false;
        metadata.erase("selectedHeroId");
        metadata.erase("selectedHeroIndex");
        metadata.erase("heroPresentation");
    }
    if (clearLogo) {
        metadata["logo"] = false;
        metadata.erase("selectedLogoId");
        metadata.erase("selectedLogoIndex");
    }
    if (clearIcon) {
        metadata["icon"] = false;
        metadata.erase("selectedIconId");
        metadata.erase("selectedIconIndex");
    }
    if (clearPoster) {
        metadata["poster"] = false;
        metadata.erase("selectedPosterId");
        metadata.erase("selectedPosterIndex");
        metadata.erase("posterPresentation");
    }
    if (clearGridWide) {
        metadata["gridWide"] = false;
        metadata.erase("selectedGridWideId");
        metadata.erase("selectedGridWideIndex");
    }
    if (clearGridSquare) {
        metadata["gridSquare"] = false;
        metadata.erase("selectedGridSquareId");
        metadata.erase("selectedGridSquareIndex");
    }
    if (clearRail) {
        metadata["rail"] = false;
        metadata.erase("selectedRailId");
        metadata.erase("selectedRailIndex");
        metadata.erase("railPresentation");
    }

    const bool anyLeft = metadata.value("hero", false)
                      || metadata.value("logo", false)
                      || metadata.value("icon", false)
                      || metadata.value("poster", false)
                      || metadata.value("gridWide", false)
                      || metadata.value("gridSquare", false)
                      || metadata.value("rail", false)
                      || metadata.contains("sizeSlots")
                      || metadata.contains("railPresentation")
                      || std::filesystem::exists(heroPath(titleId), ec)
                      || std::filesystem::exists(logoPath(titleId), ec)
                      || std::filesystem::exists(iconPath(titleId), ec)
                      || std::filesystem::exists(posterPath(titleId), ec)
                      || std::filesystem::exists(gridWidePath(titleId), ec)
                      || std::filesystem::exists(gridSquarePath(titleId), ec)
                      || std::filesystem::exists(railPath(titleId), ec);
    ec.clear();
    invalidatePosterPresence();
    if (!anyLeft) {
        removeFile(titleDirectory(titleId) + "/metadata.json");
        invalidateMetadataCache(titleId);
        std::filesystem::remove(titleDirectory(titleId), ec);
    } else {
        writeMetadata(titleId, metadata);
    }
    return removed;
}

int SteamGridDbManager::clearDecodeCaches() {
    steamgriddb::artwork::dropPendingCompressedWrites("");
    std::error_code ec;
    if (!std::filesystem::exists(kCacheRoot, ec))
        return 0;
    int removed = 0;
    for (std::filesystem::recursive_directory_iterator it(kCacheRoot, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec)) {
            ec.clear();
            continue;
        }
        const std::string name = it->path().filename().string();
        if (name.find(".rgba-cache") == std::string::npos
            && name.find(".bc7-cache") == std::string::npos)
            continue;
        if (std::filesystem::remove(it->path(), ec))
            ++removed;
        ec.clear();
    }
    const std::string iconBc7 = "sdmc:/config/SwitchU/icon_bc7";
    if (std::filesystem::exists(iconBc7, ec)) {
        for (std::filesystem::directory_iterator it(iconBc7, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) {
                ec.clear();
                continue;
            }
            if (it->path().filename().string().find(".bc7-cache") == std::string::npos)
                continue;
            if (std::filesystem::remove(it->path(), ec))
                ++removed;
            ec.clear();
        }
    }
    return removed;
}

int SteamGridDbManager::clearUnusedArtwork(
    const std::vector<std::uint64_t>& keepTitleIds) {
    std::error_code ec;
    if (!std::filesystem::exists(kCacheRoot, ec))
        return 0;
    std::unordered_set<std::string> keep;
    keep.reserve(keepTitleIds.size());
    for (std::uint64_t id : keepTitleIds) {
        if (id == 0) continue;
        char buf[17];
        std::snprintf(buf, sizeof(buf), "%016llX",
                      static_cast<unsigned long long>(id));
        keep.emplace(buf);
    }
    int removed = 0;
    for (std::filesystem::directory_iterator it(kCacheRoot, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_directory(ec)) {
            ec.clear();
            continue;
        }
        const std::string name = it->path().filename().string();
        if (keep.count(name))
            continue;
        const auto n = std::filesystem::remove_all(it->path(), ec);
        if (!ec && n > 0)
            ++removed;
        ec.clear();
    }
    invalidatePosterPresence();
    return removed;
}

int SteamGridDbManager::clearAllArtwork() {
    std::error_code ec;
    if (!std::filesystem::exists(kCacheRoot, ec))
        return 0;
    int removed = 0;
    for (std::filesystem::directory_iterator it(kCacheRoot, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (ec) break;
        if (!it->is_directory(ec)) {
            ec.clear();
            continue;
        }
        const auto n = std::filesystem::remove_all(it->path(), ec);
        if (!ec && n > 0)
            ++removed;
        ec.clear();
    }
    invalidatePosterPresence();
    return removed;
}

bool SteamGridDbManager::start(const std::string& apiKey,
                               const std::vector<AppEntry>& apps,
                               ScrapeKinds kinds) {
    if (apiKey.empty() || apps.empty()) return false;
    if (!(kinds.heroes || kinds.logos || kinds.posters || kinds.gridWide))
        return false;
    if (m_running.exchange(true)) return false;
    if (m_task.valid()) m_task.get();
    m_cancelRequested.store(false);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::uint64_t nextRevision = m_status.revision + 1;
        m_status = {};
        m_status.running = true;
        m_status.total = static_cast<int>(apps.size());
        m_status.message = "Starting SteamGridDB scan...";
        m_status.progress01 = 0.f;
        m_status.revision = nextRevision;
    }
    m_task = std::async(std::launch::async,
                        [this, apiKey, apps, kinds]() mutable {
                            scrape(std::move(apiKey), std::move(apps), kinds);
                        });
    return true;
}

bool SteamGridDbManager::startSelectNext(const std::string& apiKey,
                                         std::uint64_t titleId,
                                         const std::string& title,
                                         ArtworkKind kind, int direction) {
    if (apiKey.empty() || titleId == 0 || title.empty() || kind == ArtworkKind::None
        || m_running.exchange(true))
        return false;
    if (m_task.valid()) m_task.get();
    m_cancelRequested.store(false);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::uint64_t nextRevision = m_status.revision + 1;
        m_status = {};
        m_status.running = true;
        m_status.total = 1;
        m_status.currentTitle = title;
        m_status.message = "Loading SteamGridDB choices...";
        m_status.progress01 = 0.f;
        m_status.selectedKind = kind;
        m_status.revision = nextRevision;
    }
    m_task = std::async(std::launch::async,
                        [this, apiKey, titleId, title, kind, direction]() mutable {
                            selectNext(std::move(apiKey), titleId, std::move(title), kind,
                                       direction < 0 ? -1 : 1);
                        });
    return true;
}

void SteamGridDbManager::selectNext(std::string apiKey, std::uint64_t titleId,
                                    std::string title, ArtworkKind kind, int direction) {
    const std::list<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };
    bool saved = false;
    int selectedIndex = -1;
    int selectionCount = 0;
    std::string message;
    try {
        nlohmann::json metadata = readMetadata(titleId);
        long long gameId = metadata.value("steamGridDbGameId", 0LL);
        std::string matchedName = metadata.value("steamGridDbName", std::string());
        float matchScore = metadata.value("matchScore", 0.f);
        if (gameId <= 0 || metadata.value("matcherVersion", 0) != kMatcherVersion) {
            const auto games = apiData(std::string(kApiBase) + "/search/autocomplete/"
                                       + percentEncode(title), headers);
            std::string closest;
            bool ambiguous = false;
            const auto* game = chooseGame(games, title, matchScore, closest, ambiguous);
            if (!game) throw std::runtime_error("No sufficiently close game match");
            gameId = game->at("id").get<long long>();
            matchedName = game->value("name", title);
        }

        const auto info = kindInfo(kind);
        const std::string destination = pathForKind(kind, titleId);
        std::string url = std::string(kApiBase) + info.endpoint + "/game/"
                        + std::to_string(gameId) + "?nsfw=false&humor=false";
        if (info.useStaticTypes)
            url += "&types=static";
        url += info.querySuffix;
        const auto images = apiData(url, headers);
        const auto ranked = rankedImages(images, info.requireLandscape,
                                         info.requirePortrait);
        selectionCount = static_cast<int>(ranked.size());
        if (ranked.empty()) throw std::runtime_error("No artwork available");
        std::error_code existingEc;
        const bool hasCurrent = metadata.value(info.flag, false)
            && std::filesystem::exists(destination, existingEc);
        const int currentIndex = hasCurrent ? metadata.value(info.indexKey, 0)
                                           : (direction > 0 ? -1 : 0);
        selectedIndex = (currentIndex + direction + selectionCount) % selectionCount;
        const std::string imageUrl = ranked[(size_t)selectedIndex]->value("url", std::string());
        std::error_code ec;
        std::filesystem::create_directories(titleDirectory(titleId), ec);
        if (info.prepareCache)
            removePreparedArtwork(kind, destination);
        saved = !imageUrl.empty() && saveBytes(destination, themeshop::http::getBytes(imageUrl));
        if (!saved) throw std::runtime_error("Artwork download failed");
        if (!prepareArtwork(kind, destination))
            throw std::runtime_error("Artwork decode failed");

        metadata["titleId"] = titleId;
        metadata["title"] = title;
        metadata["steamGridDbGameId"] = gameId;
        metadata["steamGridDbName"] = matchedName;
        metadata["matcherVersion"] = kMatcherVersion;
        metadata["matchScore"] = matchScore;
        metadata[info.indexKey] = selectedIndex;
        metadata[info.flag] = true;
        writeMetadata(titleId, metadata);
        message = std::string(info.label) + " " + std::to_string(selectedIndex + 1) + "/"
                + std::to_string(selectionCount) + " applied";
    } catch (const std::exception& ex) {
        message = ex.what();
        DebugLog::log("[steamgriddb] manual selection '%s' failed: %s",
                      title.c_str(), ex.what());
    }

    updateStatus([&](Status& status) {
        status.running = false;
        status.finished = true;
        status.completed = 1;
        status.matched = saved ? 1 : 0;
        status.failed = saved ? 0 : 1;
        status.currentTitle.clear();
        status.message = message;
        status.lastCompletedTitleId = titleId;
        status.selectedKind = kind;
        status.selectedIndex = selectedIndex;
        status.selectionCount = selectionCount;
        status.progress01 = 1.f;
    });
    m_running.store(false);
}

SteamGridDbManager::Status SteamGridDbManager::status() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_status;
}

void SteamGridDbManager::updateStatus(const std::function<void(Status&)>& change) {
    std::lock_guard<std::mutex> lock(m_mutex);
    change(m_status);
    ++m_status.revision;
}

void SteamGridDbManager::scrape(std::string apiKey, std::vector<AppEntry> apps,
                                ScrapeKinds kinds) {
    const std::list<std::string> headers = {
        "Authorization: Bearer " + apiKey,
        "Accept: application/json",
    };
    const themeshop::http::AbortCheck shouldAbort = [this]() {
        return m_cancelRequested.load();
    };

    std::error_code ec;
    std::filesystem::create_directories(kCacheRoot, ec);
    std::string fatalError;

    for (const auto& app : apps) {
        if (m_cancelRequested.load()) break;
        if (!app.isApplication() || app.titleId == 0) {
            updateStatus([](Status& s) {
                ++s.completed;
                s.progress01 = s.total > 0
                    ? static_cast<float>(s.completed) / static_cast<float>(s.total) : 1.f;
            });
            continue;
        }

        updateStatus([&](Status& s) {
            s.currentTitle = app.title;
            s.message = "Searching " + app.title;
            s.progress01 = s.total > 0
                ? static_cast<float>(s.completed) / static_cast<float>(s.total) : 0.f;
        });

        bool matched = false;
        // Incremental: keep trusted matches, fill missing checked kinds from
        // the cached SteamGridDB game id.
        if (hasArtwork(app.titleId)) {
            bool heroFilled = std::filesystem::exists(heroPath(app.titleId), ec);
            ec.clear();
            bool logoFilled = std::filesystem::exists(logoPath(app.titleId), ec);
            ec.clear();
            bool posterFilled = hasPoster(app.titleId);
            bool gridWideFilled = hasGridWide(app.titleId);
            bool wrote = false;
            try {
                nlohmann::json metadata = readMetadata(app.titleId);
                const long long gameId = metadata.value("steamGridDbGameId", 0LL);
                if (gameId > 0 && cacheUsesCurrentMatcher(app.titleId)) {
                    auto fillKind = [&](ArtworkKind kind, bool portrait,
                                        const std::string& destination,
                                        const char* metaKey) -> bool {
                        const auto info = kindInfo(kind);
                        const std::string url = std::string(kApiBase) + info.endpoint
                            + "/game/" + std::to_string(gameId)
                            + "?nsfw=false&humor=false"
                            + (info.useStaticTypes ? "&types=static" : "")
                            + info.querySuffix;
                        const auto images = apiData(url, headers, shouldAbort);
                        const bool ok = fetchImage(images, portrait, destination,
                                                   {}, shouldAbort);
                        if (ok) {
                            prepareArtwork(kind, destination);
                            metadata[metaKey] = true;
                        }
                        return ok;
                    };
                    if (kinds.heroes && !heroFilled)
                        heroFilled = fillKind(ArtworkKind::Hero, false,
                                              heroPath(app.titleId), "hero");
                    if (kinds.logos && !logoFilled)
                        logoFilled = fillKind(ArtworkKind::Logo, false,
                                              logoPath(app.titleId), "logo");
                    if (kinds.posters && !posterFilled)
                        posterFilled = fillKind(ArtworkKind::Poster, true,
                                                posterPath(app.titleId), "poster");
                    if (kinds.gridWide && !gridWideFilled)
                        gridWideFilled = fillKind(ArtworkKind::GridWide, false,
                                                  gridWidePath(app.titleId), "gridWide");
                    wrote = (kinds.heroes && heroFilled)
                         || (kinds.logos && logoFilled)
                         || (kinds.posters && posterFilled)
                         || (kinds.gridWide && gridWideFilled);
                    if (wrote)
                        writeMetadata(app.titleId, metadata);
                }
            } catch (const std::exception& ex) {
                if (std::string(ex.what()) == "Cancelled" || m_cancelRequested.load())
                    break;
                DebugLog::log("[steamgriddb] '%s' incremental fill-in failed: %s",
                              app.title.c_str(), ex.what());
            }
            updateStatus([&](Status& s) {
                ++s.completed;
                ++s.matched;
                if (wrote)
                    s.lastCompletedTitleId = app.titleId;
                s.progress01 = s.total > 0
                    ? static_cast<float>(s.completed) / static_cast<float>(s.total) : 1.f;
            });
            continue;
        }

        // Version 1 accepted the first autocomplete result as a fallback. Its
        // cached files cannot be trusted (for example Nintendo Labo -> Land).
        removeCachedArtwork(app.titleId);

        try {
            if (m_cancelRequested.load()) break;
            const std::string& searchTitle = app.steamGridDbTitle();
            const auto games = apiData(std::string(kApiBase) + "/search/autocomplete/"
                                       + percentEncode(searchTitle), headers, shouldAbort);
            if (m_cancelRequested.load()) break;
            float matchScore = 0.f;
            std::string closest;
            bool ambiguous = false;
            const auto* game = chooseGame(games, searchTitle, matchScore, closest, ambiguous);
            if (!game) {
                DebugLog::log("[steamgriddb] display='%s' search='%s' rejected candidates=%d closest='%s' score=%.2f ambiguous=%d",
                              app.title.c_str(), searchTitle.c_str(),
                              games.is_array() ? static_cast<int>(games.size()) : 0,
                              closest.empty() ? "none" : closest.c_str(), matchScore,
                              ambiguous ? 1 : 0);
                throw std::runtime_error("No sufficiently close game match");
            }
            DebugLog::log("[steamgriddb] display='%s' search='%s' matched '%s' score=%.2f id=%lld",
                          app.title.c_str(), searchTitle.c_str(),
                          game->value("name", std::string()).c_str(),
                          matchScore, game->at("id").get<long long>());
            const long long gameId = game->at("id").get<long long>();

            const std::string dir = titleDirectory(app.titleId);
            std::filesystem::create_directories(dir, ec);
            const std::string gamePath = "/game/" + std::to_string(gameId);
            auto fetchArtwork = [&](ArtworkKind kind,
                                    bool portrait,
                                    const std::string& destination,
                                    float phaseStart, float phaseSpan) {
                if (m_cancelRequested.load())
                    throw std::runtime_error("Cancelled");
                const auto info = kindInfo(kind);
                try {
                    const std::string url = std::string(kApiBase) + info.endpoint + gamePath
                                          + "?nsfw=false&humor=false"
                                          + (info.useStaticTypes ? "&types=static" : "")
                                          + info.querySuffix;
                    const auto images = apiData(url, headers, shouldAbort);
                    if (m_cancelRequested.load())
                        throw std::runtime_error("Cancelled");
                    auto networkProgress = [&](std::uint64_t downloaded, std::uint64_t total) {
                        const float fraction = total > 0
                            ? std::clamp(static_cast<float>(downloaded)
                                         / static_cast<float>(total), 0.f, 1.f)
                            : 0.f;
                        updateStatus([&](Status& s) {
                            s.message = "Downloading artwork for " + app.title;
                            s.progress01 = s.total > 0
                                ? (static_cast<float>(s.completed)
                                   + phaseStart + phaseSpan * fraction)
                                    / static_cast<float>(s.total)
                                : 0.f;
                        });
                    };
                    const bool saved = fetchImage(images, portrait, destination,
                                                  networkProgress, shouldAbort);
                    if (m_cancelRequested.load())
                        throw std::runtime_error("Cancelled");
                    if (saved && info.prepareCache) {
                        updateStatus([&](Status& s) {
                            s.message = "Preparing artwork for " + app.title;
                            s.progress01 = s.total > 0
                                ? (static_cast<float>(s.completed) + phaseStart + phaseSpan)
                                    / static_cast<float>(s.total)
                                : 0.f;
                        });
                        if (!prepareArtwork(kind, destination))
                            throw std::runtime_error("Artwork decode failed");
                    }
                    DebugLog::log("[steamgriddb] '%s' %s candidates=%d saved=%d",
                                  app.title.c_str(), info.endpoint,
                                  images.is_array() ? static_cast<int>(images.size()) : 0,
                                  saved ? 1 : 0);
                    return saved;
                } catch (const std::exception& ex) {
                    if (std::string(ex.what()) == "Cancelled" || m_cancelRequested.load())
                        throw;
                    // A missing or unsupported asset must not discard others.
                    DebugLog::log("[steamgriddb] '%s' %s failed: %s",
                                  app.title.c_str(), info.endpoint, ex.what());
                    return false;
                }
            };

            const bool heroOk = kinds.heroes
                && fetchArtwork(ArtworkKind::Hero, false,
                                heroPath(app.titleId), 0.08f, 0.20f);
            if (m_cancelRequested.load()) break;
            const bool logoOk = kinds.logos
                && fetchArtwork(ArtworkKind::Logo, false,
                                logoPath(app.titleId), 0.30f, 0.20f);
            if (m_cancelRequested.load()) break;
            const bool posterOk = kinds.posters
                && fetchArtwork(ArtworkKind::Poster, true,
                                posterPath(app.titleId), 0.52f, 0.20f);
            if (m_cancelRequested.load()) break;
            bool gridWideOk = false;
            if (kinds.gridWide) {
                gridWideOk = fetchArtwork(ArtworkKind::GridWide, false,
                                          gridWidePath(app.titleId), 0.74f, 0.20f);
                if (m_cancelRequested.load()) break;
            }
            matched = heroOk || logoOk || posterOk || gridWideOk;

            nlohmann::json metadata;
            metadata["titleId"] = app.titleId;
            metadata["title"] = app.title;
            metadata["searchTitle"] = searchTitle;
            metadata["steamGridDbGameId"] = gameId;
            metadata["steamGridDbName"] = game->value("name", app.title);
            metadata["matcherVersion"] = kMatcherVersion;
            metadata["matchScore"] = matchScore;
            metadata["hero"] = heroOk;
            metadata["logo"] = logoOk;
            metadata["poster"] = posterOk;
            metadata["gridWide"] = gridWideOk;
            writeMetadata(app.titleId, metadata);
        } catch (const std::exception& ex) {
            if (std::string(ex.what()) == "Cancelled" || m_cancelRequested.load())
                break;
            DebugLog::log("[steamgriddb] '%s' failed: %s", app.title.c_str(), ex.what());
            const std::string error = ex.what();
            if (error.find("HTTP error 401") != std::string::npos
                || error.find("HTTP error 403") != std::string::npos) {
                fatalError = "The SteamGridDB API key was rejected";
            } else if (error.find("HTTP error 429") != std::string::npos) {
                fatalError = "SteamGridDB rate limit reached; try again later";
            }
        }

        if (m_cancelRequested.load())
            break;

        updateStatus([&](Status& s) {
            ++s.completed;
            if (matched) ++s.matched;
            else ++s.failed;
            s.lastCompletedTitleId = app.titleId;
            s.progress01 = s.total > 0
                ? static_cast<float>(s.completed) / static_cast<float>(s.total) : 1.f;
        });
        if (!fatalError.empty()) {
            updateStatus([&](Status& s) {
                s.failed += std::max(0, s.total - s.completed);
                s.completed = s.total;
                s.message = fatalError;
            });
            break;
        }
    }

    updateStatus([&](Status& s) {
        s.running = false;
        s.finished = true;
        s.currentTitle.clear();
        if (m_cancelRequested.load())
            s.message = "SteamGridDB scan cancelled";
        else if (!fatalError.empty())
            s.message = fatalError;
        else
            s.message = "SteamGridDB scan complete";
        s.progress01 = 1.f;
    });
    m_running.store(false);
}
