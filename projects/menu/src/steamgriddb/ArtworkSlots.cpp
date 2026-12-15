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

    // Shared faces: every wide size shares gridwide.img (crop keyed 2x1); every
    // tall size shares the 2x3 override, else poster.img (crop keyed 2x3).
    const auto info = family == ArtFamily::Wide
        ? SteamGridDbManager::slotInfo(titleId, kWideCropCols, kWideCropRows)
        : SteamGridDbManager::slotInfo(titleId, kTallCropCols, kTallCropRows);
    face.presentation = info.presentation;
    std::error_code ec;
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
        // 2:1 faces keep the legacy 460x215 decode (shared caches).
        face.width = 460;
        face.height = (cols == 2 && rows == 1) || (cols == 4 && rows == 2)
            ? 215
            : std::max(64, static_cast<int>(std::lround(460.0 * rows / cols)));
        if (face.path == SteamGridDbManager::heroPath(titleId)) {
            face.width = 640;
            face.height = (cols == 2 && rows == 1) || (cols == 4 && rows == 2)
                ? 360
                : std::max(64, static_cast<int>(std::lround(640.0 * rows / cols)));
        }
    } else {
        face.tall = true;
        if (!info.overridePath.empty()) {
            face.path = info.overridePath;
            face.complete = true;
        } else if (std::filesystem::is_regular_file(
                       SteamGridDbManager::posterPath(titleId), ec)) {
            face.path = SteamGridDbManager::posterPath(titleId);
            face.complete = true;
        }
        face.height = 600;
        face.width = std::max(64, static_cast<int>(std::lround(600.0 * cols / rows)));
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
