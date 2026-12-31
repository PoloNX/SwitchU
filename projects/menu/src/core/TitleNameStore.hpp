#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace switchu::names {

// Local HOME display-name overrides. Does not mutate installed NACP metadata.
// Empty override or a name equal to the catalog title restores the original.
class TitleNameStore final {
public:
    static constexpr const char* kPath = "sdmc:/config/SwitchU/title_names.json";
    static constexpr const char* kTempPath = "sdmc:/config/SwitchU/title_names.tmp";
    static constexpr const char* kBackupPath = "sdmc:/config/SwitchU/title_names.bak";

    bool load();
    bool save() const;

    const std::string* find(std::uint64_t titleId) const;
    std::string displayName(std::uint64_t titleId, const std::string& catalogTitle) const;

    // Returns true if the stored override changed.
    bool set(std::uint64_t titleId, const std::string& name, const std::string& catalogTitle);
    bool forget(std::uint64_t titleId);
    bool pruneMissing(const std::vector<std::uint64_t>& liveTitleIds);

private:
    std::unordered_map<std::uint64_t, std::string> m_names;
};

} // namespace switchu::names
