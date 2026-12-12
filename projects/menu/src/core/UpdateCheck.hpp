#pragma once

#include <string>

namespace switchu::menu {

struct SwitchUReleaseInfo {
    std::string version; // tag_name, e.g. "1.5.0" or "v1.5.0"
    std::string name;
    bool updateAvailable = false;
};

// Compare dotted versions (leading 'v' ignored). True when candidate > current.
bool isNewerSwitchUVersion(const std::string& candidate, const std::string& current);

// GET PoloNX/SwitchU releases/latest via Theme Shop HTTP. Throws on network/API errors.
// Does not download or install — Manager owns that.
SwitchUReleaseInfo checkLatestSwitchURelease();

} // namespace switchu::menu
