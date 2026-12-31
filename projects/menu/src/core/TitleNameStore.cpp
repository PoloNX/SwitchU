#include "TitleNameStore.hpp"

#include "DebugLog.hpp"
#include <switchu/sd_commit.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <unordered_set>

namespace switchu::names {
namespace {

std::string titleIdString(std::uint64_t titleId) {
    std::ostringstream stream;
    stream << std::uppercase << std::hex << std::setw(16) << std::setfill('0')
           << titleId;
    return stream.str();
}

bool parseTitleId(const std::string& text, std::uint64_t& titleId) {
    try {
        std::size_t consumed = 0;
        titleId = std::stoull(text, &consumed, 16);
        return consumed == text.size() && titleId != 0;
    } catch (...) {
        return false;
    }
}

std::string trimmed(std::string name) {
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t'))
        name.erase(name.begin());
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
        name.pop_back();
    return name;
}

} // namespace

bool TitleNameStore::load() {
    m_names.clear();

    std::ifstream file(kPath);
    if (!file.is_open()) {
        DebugLog::log("[title-names] no store yet");
        return true;
    }

    nlohmann::json root;
    try {
        file >> root;
    } catch (const std::exception& error) {
        DebugLog::log("[title-names] parse failed: %s", error.what());
        return false;
    }

    const auto names = root.find("names");
    if (names == root.end() || !names->is_object())
        return true;

    for (auto it = names->begin(); it != names->end(); ++it) {
        std::uint64_t titleId = 0;
        if (!parseTitleId(it.key(), titleId) || !it.value().is_string())
            continue;
        const std::string name = trimmed(it.value().get<std::string>());
        if (!name.empty())
            m_names.emplace(titleId, name);
    }

    DebugLog::log("[title-names] loaded %zu", m_names.size());
    return true;
}

bool TitleNameStore::save() const {
    nlohmann::json names = nlohmann::json::object();
    for (const auto& [titleId, name] : m_names)
        names[titleIdString(titleId)] = name;

    nlohmann::json root;
    root["names"] = std::move(names);

    {
        std::error_code ec;
        std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
        std::ofstream out(kTempPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            DebugLog::log("[title-names] save open failed");
            return false;
        }
        out << root.dump(2);
        if (!out.good()) {
            DebugLog::log("[title-names] save write failed");
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::remove(kBackupPath, ec);
    ec.clear();
    if (std::filesystem::exists(kPath, ec)) {
        ec.clear();
        std::filesystem::rename(kPath, kBackupPath, ec);
    }
    ec.clear();
    std::filesystem::rename(kTempPath, kPath, ec);
    if (ec) {
        DebugLog::log("[title-names] save rename failed: %s", ec.message().c_str());
        return false;
    }
    switchu::commitSdCard("title_names.save");
    return true;
}

const std::string* TitleNameStore::find(std::uint64_t titleId) const {
    const auto it = m_names.find(titleId);
    return it == m_names.end() ? nullptr : &it->second;
}

std::string TitleNameStore::displayName(std::uint64_t titleId,
                                        const std::string& catalogTitle) const {
    if (const std::string* overrideName = find(titleId))
        return *overrideName;
    return catalogTitle;
}

bool TitleNameStore::set(std::uint64_t titleId, const std::string& name,
                         const std::string& catalogTitle) {
    if (titleId == 0)
        return false;
    const std::string next = trimmed(name);
    const auto it = m_names.find(titleId);
    if (next.empty() || next == catalogTitle) {
        if (it == m_names.end())
            return false;
        m_names.erase(it);
        return true;
    }
    if (it != m_names.end() && it->second == next)
        return false;
    m_names[titleId] = next;
    return true;
}

bool TitleNameStore::forget(std::uint64_t titleId) {
    return m_names.erase(titleId) > 0;
}

bool TitleNameStore::pruneMissing(const std::vector<std::uint64_t>& liveTitleIds) {
    std::unordered_set<std::uint64_t> live(liveTitleIds.begin(), liveTitleIds.end());
    bool changed = false;
    for (auto it = m_names.begin(); it != m_names.end();) {
        if (live.count(it->first) == 0) {
            it = m_names.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    return changed;
}

} // namespace switchu::names
