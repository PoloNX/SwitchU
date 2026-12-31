#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace switchu::gifts {

// Persists which title IDs HOME has already seen, and which are still wrapped.
// First catalog seed grandfathers the current library (seen, not gifted) so
// enabling "Gift wrap new installs" only wraps titles that appear afterward.
// Uninstall forgets the ID, so a later reinstall wraps again.
class GiftWrapStore final {
public:
    static constexpr const char* kPath = "sdmc:/config/SwitchU/gifts.json";
    static constexpr const char* kTempPath = "sdmc:/config/SwitchU/gifts.tmp";
    static constexpr const char* kBackupPath = "sdmc:/config/SwitchU/gifts.bak";

    bool load();
    bool save() const;

    bool isGifted(std::uint64_t titleId) const;
    std::size_t giftedCount() const { return m_gifted.size(); }
    const std::unordered_set<std::uint64_t>& gifted() const { return m_gifted; }

    // Diff catalog against seen. First call seeds all as seen (no gifts).
    // Later: IDs not in seen become gifted when wrapNew is true; always marked seen.
    // IDs that left the catalog are forgotten so a reinstall wraps again.
    // Returns true if the store changed.
    bool noteCatalogTitles(const std::vector<std::uint64_t>& titleIds, bool wrapNew);

    bool unwrap(std::uint64_t titleId);
    bool unwrapAll();
    // Manual re-wrap for an already-seen title (Data Management / hold Minus).
    bool wrap(std::uint64_t titleId);
    // Drop wrap state without forgetting seen (feature toggled off).
    bool clearGifts();
    // Uninstall / catalog leave: drop seen and gifted so the next install wraps.
    bool forget(std::uint64_t titleId);

private:
    std::unordered_set<std::uint64_t> m_seen;
    std::unordered_set<std::uint64_t> m_gifted;
    bool m_seeded = false;
};

} // namespace switchu::gifts
