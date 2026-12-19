#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

/// HOME left/right side rails: up to 5 ordered slots per side.
/// Slots hold system chrome buttons and/or title/forwarder pins.
namespace switchu::siderail {

inline constexpr int kSlotsPerSide = 5;

enum class SystemId : std::uint8_t {
    Album = 0,
    MiiEditor,
    Controllers,
    Sleep,
    ThemeShop,
    Settings,
    Count
};

inline constexpr std::uint64_t kSystemTitleIdPrefix = 0xF300000000000000ULL;

inline constexpr std::uint64_t systemTitleId(SystemId id) {
    return kSystemTitleIdPrefix
        | (static_cast<std::uint64_t>(id) + 1ULL);
}

inline constexpr bool isSystemTitleId(std::uint64_t titleId) {
    return (titleId & 0xFFFFFFFF00000000ULL) == kSystemTitleIdPrefix
        && (titleId & 0xFFFFFFFFULL) >= 1
        && (titleId & 0xFFFFFFFFULL) <= static_cast<std::uint64_t>(SystemId::Count);
}

inline constexpr SystemId systemIdFromTitleId(std::uint64_t titleId) {
    if (!isSystemTitleId(titleId))
        return SystemId::Count;
    return static_cast<SystemId>((titleId & 0xFFFFFFFFULL) - 1ULL);
}

enum class SlotKind : std::uint8_t {
    Empty = 0,
    System,
    Title,
};

struct Slot {
    SlotKind kind = SlotKind::Empty;
    SystemId systemId = SystemId::Album;
    std::uint64_t titleId = 0;

    bool empty() const { return kind == SlotKind::Empty; }
    bool isSystem() const { return kind == SlotKind::System; }
    bool isTitle() const { return kind == SlotKind::Title && titleId != 0; }

    static Slot makeEmpty() { return {}; }
    static Slot makeSystem(SystemId id) {
        Slot s;
        s.kind = SlotKind::System;
        s.systemId = id;
        return s;
    }
    static Slot makeTitle(std::uint64_t tid) {
        Slot s;
        s.kind = SlotKind::Title;
        s.titleId = tid;
        return s;
    }
};

using Side = std::array<Slot, kSlotsPerSide>;

struct SystemHome {
    std::int8_t side = -1; // 0 left, 1 right
    std::int8_t slot = -1;
    bool valid() const {
        return side >= 0 && side <= 1 && slot >= 0 && slot < kSlotsPerSide;
    }
};

struct State {
    Side left{};
    Side right{};
    /// When true, system pack glyphs follow icon-pack HSL tint.
    /// Title pins that Follow also tint only while this is on.
    bool usePackTint = true;
    /// Title pins that Follow Side rail pack tint (absent = off).
    std::unordered_set<std::uint64_t> titlePackTint;
};

/// Fresh-install seat: L0 Album, L1 Mii, L2 Settings / R0 Controllers, R1 Theme Shop, R2 Sleep.
inline SystemHome stockSystemHome(SystemId id) {
    switch (id) {
        case SystemId::Album:       return {0, 0};
        case SystemId::MiiEditor:   return {0, 1};
        case SystemId::Settings:    return {0, 2};
        case SystemId::Controllers: return {1, 0};
        case SystemId::ThemeShop:   return {1, 1};
        case SystemId::Sleep:       return {1, 2};
        case SystemId::Count:       break;
    }
    return {};
}

/// Siderail toggle grid: stock left column then right, interleaved for halfWidth pairs.
/// Album | Controllers, Mii Editor | Theme Shop, Settings | Power.
inline constexpr SystemId kStockToggleOrder[] = {
    SystemId::Album,
    SystemId::Controllers,
    SystemId::MiiEditor,
    SystemId::ThemeShop,
    SystemId::Settings,
    SystemId::Sleep,
};

/// Default: classic 3+3 chrome, two free slots per side.
inline State makeDefaultState() {
    State s;
    s.left[0] = Slot::makeSystem(SystemId::Album);
    s.left[1] = Slot::makeSystem(SystemId::MiiEditor);
    s.left[2] = Slot::makeSystem(SystemId::Settings);
    s.right[0] = Slot::makeSystem(SystemId::Controllers);
    s.right[1] = Slot::makeSystem(SystemId::ThemeShop);
    s.right[2] = Slot::makeSystem(SystemId::Sleep);
    return s;
}

const char* systemIdKey(SystemId id);
const char* systemLabelKey(SystemId id);
const char* systemLabelFallback(SystemId id);
const char* systemGlyphFile(SystemId id);
SystemId systemIdFromKey(const std::string& key);

std::string slotToToken(const Slot& slot);
Slot slotFromToken(const std::string& token);

/// True if this title is pinned on either rail.
bool holdsTitle(const State& state, std::uint64_t titleId);
/// Remove every rail pin of this title (exclusive placement).
/// Also clears per-title pack-tint opt-in.
bool clearTitle(State& state, std::uint64_t titleId);
/// Per-title Follow flag (default off for existing pins).
bool titlePackTintEnabled(const State& state, std::uint64_t titleId);
/// True when this title should actually bake pack HSL (Follow + master on).
bool titlePackTintEffective(const State& state, std::uint64_t titleId);
void setTitlePackTint(State& state, std::uint64_t titleId, bool enabled);
/// True if the system button appears on a rail.
bool holdsSystem(const State& state, SystemId id);
/// Locate a system on the rails (side 0/1 + slot). False if hidden.
bool findSystem(const State& state, SystemId id, int& side, int& slot);
/// Remove system from rails (hides it; frees a slot).
bool clearSystem(State& state, SystemId id);
/// Show a hidden system at its stock seat if free, else first empty on that
/// side, else first empty anywhere. Returns false if both rails are full.
bool restoreSystem(State& state, SystemId id);
/// Count non-empty slots on one side.
int occupiedCount(const Side& side);
/// First empty index, or -1.
int firstEmptyIndex(const Side& side);
/// Pack occupied slots toward index 0 so empty holes sit at the bottom.
bool compactSide(Side& side);
bool compactState(State& state);

} // namespace switchu::siderail
