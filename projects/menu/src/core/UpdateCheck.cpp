#include "UpdateCheck.hpp"

#include "themeshop/ThemeHttp.hpp"

#include "core/DebugLog.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <vector>

#ifndef SWITCHU_VERSION
#define SWITCHU_VERSION "unknown"
#endif

namespace switchu::menu {
namespace {

constexpr const char* kLatestReleaseUrl =
    "https://api.github.com/repos/PoloNX/SwitchU/releases/latest";

std::string stripVersionPrefix(std::string version) {
    while (!version.empty()
           && (version.front() == 'v' || version.front() == 'V'
               || std::isspace(static_cast<unsigned char>(version.front())))) {
        version.erase(version.begin());
    }
    return version;
}

std::vector<int> versionParts(std::string version) {
    version = stripVersionPrefix(std::move(version));
    std::vector<int> parts;
    std::size_t offset = 0;
    while (offset < version.size()) {
        while (offset < version.size()
               && !std::isdigit(static_cast<unsigned char>(version[offset]))) {
            ++offset;
        }
        if (offset >= version.size())
            break;
        int value = 0;
        while (offset < version.size()
               && std::isdigit(static_cast<unsigned char>(version[offset]))) {
            value = std::min(1'000'000, value * 10 + (version[offset] - '0'));
            ++offset;
        }
        parts.push_back(value);
    }
    return parts;
}

} // namespace

bool isNewerSwitchUVersion(const std::string& candidate, const std::string& current) {
    auto a = versionParts(candidate);
    auto b = versionParts(current);
    const std::size_t count = std::max(a.size(), b.size());
    a.resize(count, 0);
    b.resize(count, 0);
    return std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end());
}

SwitchUReleaseInfo checkLatestSwitchURelease() {
    const std::string body = themeshop::http::getText(kLatestReleaseUrl, {
        "Accept: application/vnd.github+json",
        "User-Agent: SwitchU/" SWITCHU_VERSION,
    });
    const auto json = nlohmann::json::parse(body);
    if (!json.is_object() || json.value("draft", true) || json.value("prerelease", true))
        throw std::runtime_error("GitHub did not return a stable release");

    SwitchUReleaseInfo release;
    release.version = json.value("tag_name", "");
    release.name = json.value("name", release.version);
    if (release.version.empty())
        throw std::runtime_error("Latest GitHub release has no version tag");

    release.updateAvailable = isNewerSwitchUVersion(release.version, SWITCHU_VERSION);
    DebugLog::log("[update-check] current=%s latest=%s available=%d",
                  SWITCHU_VERSION, release.version.c_str(),
                  release.updateAvailable ? 1 : 0);
    return release;
}

} // namespace switchu::menu
