#include "SideRail.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace switchu::siderail {
namespace {

std::string toLower(std::string s) {
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

const char* systemIdKey(SystemId id) {
    switch (id) {
        case SystemId::Album:       return "album";
        case SystemId::MiiEditor:   return "mii";
        case SystemId::Controllers: return "controllers";
        case SystemId::Sleep:       return "sleep";
        case SystemId::ThemeShop:   return "themes";
        case SystemId::Settings:    return "settings";
        case SystemId::Count:       break;
    }
    return "album";
}

const char* systemLabelKey(SystemId id) {
    switch (id) {
        case SystemId::Album:       return "sidebar.album";
        case SystemId::MiiEditor:   return "sidebar.mii_editor";
        case SystemId::Controllers: return "sidebar.controllers";
        case SystemId::Sleep:       return "sidebar.sleep";
        case SystemId::ThemeShop:   return "sidebar.theme_shop";
        case SystemId::Settings:    return "sidebar.settings";
        case SystemId::Count:       break;
    }
    return "sidebar.album";
}

const char* systemLabelFallback(SystemId id) {
    switch (id) {
        case SystemId::Album:       return "Album";
        case SystemId::MiiEditor:   return "Mii Editor";
        case SystemId::Controllers: return "Controllers";
        case SystemId::Sleep:       return "Sleep";
        case SystemId::ThemeShop:   return "Theme Shop";
        case SystemId::Settings:    return "Settings";
        case SystemId::Count:       break;
    }
    return "Album";
}

const char* systemGlyphFile(SystemId id) {
    switch (id) {
        case SystemId::Album:       return "album.png";
        case SystemId::MiiEditor:   return "mii_editor.png";
        case SystemId::Controllers: return "controller.png";
        case SystemId::Sleep:       return "power.png";
        case SystemId::ThemeShop:   return "themes.png";
        case SystemId::Settings:    return "settings.png";
        case SystemId::Count:       break;
    }
    return "album.png";
}

SystemId systemIdFromKey(const std::string& key) {
    const std::string k = toLower(key);
    if (k == "album") return SystemId::Album;
    if (k == "mii" || k == "mii_editor" || k == "miieditor") return SystemId::MiiEditor;
    if (k == "controllers" || k == "controller") return SystemId::Controllers;
    if (k == "sleep" || k == "power") return SystemId::Sleep;
    if (k == "themes" || k == "theme_shop" || k == "themeshop" || k == "miiverse")
        return SystemId::ThemeShop;
    if (k == "settings") return SystemId::Settings;
    return SystemId::Count;
}

std::string slotToToken(const Slot& slot) {
    if (slot.kind == SlotKind::Empty)
        return "0";
    if (slot.kind == SlotKind::System)
        return systemIdKey(slot.systemId);
    if (slot.kind == SlotKind::Title && slot.titleId != 0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%016llX",
                      static_cast<unsigned long long>(slot.titleId));
        return buf;
    }
    return "0";
}

Slot slotFromToken(const std::string& token) {
    if (token.empty() || token == "0" || token == "null")
        return Slot::makeEmpty();
    const SystemId sys = systemIdFromKey(token);
    if (sys != SystemId::Count)
        return Slot::makeSystem(sys);
    try {
        const auto tid = static_cast<std::uint64_t>(std::stoull(token, nullptr, 16));
        if (tid != 0 && !isSystemTitleId(tid))
            return Slot::makeTitle(tid);
    } catch (...) {
    }
    return Slot::makeEmpty();
}

bool holdsTitle(const State& state, std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    for (const Side* side : {&state.left, &state.right}) {
        for (const Slot& slot : *side) {
            if (slot.isTitle() && slot.titleId == titleId)
                return true;
        }
    }
    return false;
}

bool clearTitle(State& state, std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    bool changed = false;
    for (Side* side : {&state.left, &state.right}) {
        for (Slot& slot : *side) {
            if (slot.isTitle() && slot.titleId == titleId) {
                slot = Slot::makeEmpty();
                changed = true;
            }
        }
    }
    if (state.titlePackTint.erase(titleId) > 0)
        changed = true;
    return changed;
}

bool titlePackTintEnabled(const State& state, std::uint64_t titleId) {
    return titleId != 0 && state.titlePackTint.count(titleId) > 0;
}

bool titlePackTintEffective(const State& state, std::uint64_t titleId) {
    return state.usePackTint && titlePackTintEnabled(state, titleId);
}

void setTitlePackTint(State& state, std::uint64_t titleId, bool enabled) {
    if (titleId == 0)
        return;
    if (enabled)
        state.titlePackTint.insert(titleId);
    else
        state.titlePackTint.erase(titleId);
}

bool holdsSystem(const State& state, SystemId id) {
    if (id >= SystemId::Count)
        return false;
    for (const Side* side : {&state.left, &state.right}) {
        for (const Slot& slot : *side) {
            if (slot.isSystem() && slot.systemId == id)
                return true;
        }
    }
    return false;
}

bool findSystem(const State& state, SystemId id, int& side, int& slot) {
    side = -1;
    slot = -1;
    if (id >= SystemId::Count)
        return false;
    for (int s = 0; s < 2; ++s) {
        const Side& rail = s == 0 ? state.left : state.right;
        for (int i = 0; i < kSlotsPerSide; ++i) {
            const Slot& cand = rail[static_cast<std::size_t>(i)];
            if (cand.isSystem() && cand.systemId == id) {
                side = s;
                slot = i;
                return true;
            }
        }
    }
    return false;
}

bool clearSystem(State& state, SystemId id) {
    if (id >= SystemId::Count)
        return false;
    bool changed = false;
    for (Side* side : {&state.left, &state.right}) {
        for (Slot& slot : *side) {
            if (slot.isSystem() && slot.systemId == id) {
                slot = Slot::makeEmpty();
                changed = true;
            }
        }
    }
    return changed;
}

bool restoreSystem(State& state, SystemId id) {
    if (id >= SystemId::Count)
        return false;
    if (holdsSystem(state, id))
        return true;

    // Prefer fresh-install seats (not last-moved / last-hidden).
    const SystemHome home = stockSystemHome(id);
    if (home.valid()) {
        Side& preferred = home.side == 0 ? state.left : state.right;
        Slot& seat = preferred[static_cast<std::size_t>(home.slot)];
        if (seat.empty()) {
            seat = Slot::makeSystem(id);
            return true;
        }
        // Stock seat taken — stay on the native side if possible.
        const int same = firstEmptyIndex(preferred);
        if (same >= 0) {
            preferred[static_cast<std::size_t>(same)] = Slot::makeSystem(id);
            return true;
        }
    }

    int destSide = 0;
    int dest = firstEmptyIndex(state.left);
    if (dest < 0) {
        destSide = 1;
        dest = firstEmptyIndex(state.right);
    }
    if (dest < 0)
        return false;
    Side& side = destSide == 0 ? state.left : state.right;
    side[static_cast<std::size_t>(dest)] = Slot::makeSystem(id);
    return true;
}

int occupiedCount(const Side& side) {
    int n = 0;
    for (const Slot& slot : side) {
        if (!slot.empty())
            ++n;
    }
    return n;
}

int firstEmptyIndex(const Side& side) {
    for (int i = 0; i < kSlotsPerSide; ++i) {
        if (side[static_cast<std::size_t>(i)].empty())
            return i;
    }
    return -1;
}

bool compactSide(Side& side) {
    Side packed{};
    int n = 0;
    bool changed = false;
    for (int i = 0; i < kSlotsPerSide; ++i) {
        if (side[static_cast<std::size_t>(i)].empty())
            continue;
        if (n != i)
            changed = true;
        packed[static_cast<std::size_t>(n++)] = side[static_cast<std::size_t>(i)];
    }
    if (changed || n < kSlotsPerSide)
        side = packed;
    return changed;
}

bool compactState(State& state) {
    const bool left = compactSide(state.left);
    const bool right = compactSide(state.right);
    return left || right;
}

} // namespace switchu::siderail
