#include "ArtworkSlots.hpp"

#include "ArtworkCache.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>

namespace steamgriddb::slots {

SlotFace resolveSlotFace(std::uint64_t titleId, int cols, int rows) {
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
    std::error_code ec;
    const float aspect = gameTileAspect(cols, rows);
    if (family == ArtFamily::Wide) {
        face.tall = false;
        if (std::filesystem::is_regular_file(
                       SteamGridDbManager::gridWidePath(titleId), ec)) {
            face.path = SteamGridDbManager::gridWidePath(titleId);
            face.complete = true;
        } else if (std::filesystem::is_regular_file(
                       SteamGridDbManager::heroPath(titleId), ec)) {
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
        if (!sharedInfo.overridePath.empty()) {
            face.path = sharedInfo.overridePath;
            face.complete = true;
        } else if (std::filesystem::is_regular_file(
                       SteamGridDbManager::posterPath(titleId), ec)) {
            face.path = SteamGridDbManager::posterPath(titleId);
            face.complete = true;
        }
        face.height = 600;
        face.width = std::max(64, static_cast<int>(std::lround(
            600.0 * static_cast<double>(aspect))));
    }
    return face;
}

steamgriddb::artwork::DecodedImage decodeSlotFace(const SlotFace& face) {
    if (face.path.empty()) return {};
    const auto& p = face.presentation;
    return steamgriddb::artwork::decode(face.path, face.width, face.height, p.fill,
                                        p.focusX, p.focusY, p.activeZoom());
}

} // namespace steamgriddb::slots
