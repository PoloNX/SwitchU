#pragma once

#include <cstdint>

// One persistent HOME tile for the physical game-card slot. Classic per-title
// cartridge tiles stay the default; this id is used only when the System
// toggle is on. Sits above folder/widget/system synthetic prefixes.
inline constexpr std::uint64_t kCartridgeSlotTitleId = 0xF400000000000001ULL;

inline constexpr bool isCartridgeSlotTitleId(std::uint64_t titleId) {
    return titleId == kCartridgeSlotTitleId;
}

// Folder/widget/system ids sit at 0xF1+. The cartridge slot is a catalog-like
// art owner even though its id is above that prefix.
inline constexpr bool isCatalogArtworkTitleId(std::uint64_t titleId) {
    return titleId != 0
        && (titleId < 0xF100000000000000ULL || isCartridgeSlotTitleId(titleId));
}
