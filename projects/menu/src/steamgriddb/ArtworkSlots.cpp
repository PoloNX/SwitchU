#include "ArtworkSlots.hpp"

#include "ArtworkCache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace steamgriddb::slots {
namespace {

// resolveSlotFace used to open metadata.json + stat grid/hero/poster on every
// folder-cover probe. Cache the answer for the process lifetime (same policy as
// hasPoster): HOME relaunches pick up external SD edits; writes go through
// invalidatePosterPresence → invalidateSlotFaceCache.
struct FaceKey {
    std::uint64_t titleId = 0;
    int cols = 0;
    int rows = 0;
    bool operator==(const FaceKey& o) const {
        return titleId == o.titleId && cols == o.cols && rows == o.rows;
    }
};
struct FaceKeyHash {
    std::size_t operator()(const FaceKey& k) const noexcept {
        std::size_t h = static_cast<std::size_t>(k.titleId);
        h ^= static_cast<std::size_t>(k.cols) * 0x9e3779b97f4a7c15ULL
            + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.rows) * 0x9e3779b97f4a7c15ULL
            + (h << 6) + (h >> 2);
        return h;
    }
};

std::mutex g_faceMutex;
std::unordered_map<FaceKey, SlotFace, FaceKeyHash> g_faceCache;
std::uint64_t g_faceGen = 0;

SlotFace resolveSlotFaceUncached(std::uint64_t titleId, int cols, int rows) {
    SlotFace face;
    if (titleId == 0) return face;
    const ArtFamily family = familyForSpan(cols, rows);
    if (family != ArtFamily::Wide && family != ArtFamily::Tall) return face;

    // Source files stay family-shared (gridwide / tall override / poster). Crop
    // prefers this span's presentation, then the family key (2x1 / 2x3).
    const TileSpan shared = familyCropSpan(family);
    const auto exact = SteamGridDbManager::slotInfo(titleId, cols, rows);
    const auto sharedInfo =
        SteamGridDbManager::slotInfo(titleId, shared.cols, shared.rows);
    face.presentation = exact.hasPresentation ? exact.presentation
                                              : sharedInfo.presentation;
    const float aspect = gameTileAspect(cols, rows);
    if (family == ArtFamily::Wide) {
        face.tall = false;
        // This span's own art wins. Otherwise inherit the shared wide parent.
        if (!exact.overridePath.empty()) {
            face.path = exact.overridePath;
            face.complete = true;
        } else if (SteamGridDbManager::hasGridWide(titleId)) {
            face.path = SteamGridDbManager::gridWidePath(titleId);
            face.complete = true;
        } else if (SteamGridDbManager::hasHeroFile(titleId)) {
            face.path = SteamGridDbManager::heroPath(titleId);
            face.complete = false;
        }
        // Match HOME span aspect (incl. pad). Legacy 2x1 / 4x2 keep 460x215.
        if ((cols == 2 && rows == 1) || (cols == 4 && rows == 2)) {
            face.width = 460;
            face.height = 215;
        } else {
            face.width = 460;
            face.height = std::max(64, static_cast<int>(std::lround(
                460.0 / static_cast<double>(aspect))));
        }
        if (face.path == SteamGridDbManager::heroPath(titleId)) {
            if ((cols == 2 && rows == 1) || (cols == 4 && rows == 2)) {
                face.width = 640;
                face.height = 360;
            } else {
                face.width = 640;
                face.height = std::max(64, static_cast<int>(std::lround(
                    640.0 / static_cast<double>(aspect))));
            }
        }
    } else {
        face.tall = true;
        // Own span art only. Poster stays independent; children inherit it
        // when this size has no override of its own. Legacy 2x3 art still
        // lives in the 2x3 slot, so a 2x3 tile keeps showing it.
        if (!exact.overridePath.empty()) {
            face.path = exact.overridePath;
            face.complete = true;
        } else if (cols == kTallCropCols && rows == kTallCropRows
                   && !sharedInfo.overridePath.empty()) {
            face.path = sharedInfo.overridePath;
            face.complete = true;
        } else if (SteamGridDbManager::hasPoster(titleId)) {
            face.path = SteamGridDbManager::posterPath(titleId);
            face.complete = true;
        }
        face.height = 600;
        face.width = std::max(64, static_cast<int>(std::lround(
            600.0 * static_cast<double>(aspect))));
    }
    return face;
}

} // namespace

void invalidateSlotFaceCache() {
    std::lock_guard<std::mutex> lock(g_faceMutex);
    g_faceCache.clear();
    ++g_faceGen;
}

SlotFace resolveSlotFace(std::uint64_t titleId, int cols, int rows) {
    if (titleId == 0) return {};
    const FaceKey key{titleId, cols, rows};
    std::uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(g_faceMutex);
        const auto it = g_faceCache.find(key);
        if (it != g_faceCache.end())
            return it->second;
        gen = g_faceGen;
    }
    SlotFace face = resolveSlotFaceUncached(titleId, cols, rows);
    std::lock_guard<std::mutex> lock(g_faceMutex);
    if (gen == g_faceGen)
        g_faceCache.emplace(key, face);
    return face;
}

steamgriddb::artwork::DecodedImage decodeSlotFace(const SlotFace& face) {
    if (face.path.empty()) return {};
    const auto& p = face.presentation;
    return steamgriddb::artwork::decode(face.path, face.width, face.height, p.fill,
                                        p.focusX, p.focusY, p.activeZoom());
}

} // namespace steamgriddb::slots
