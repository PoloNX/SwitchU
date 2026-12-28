#include "GiftWrapStore.hpp"

#include "DebugLog.hpp"
#include <switchu/sd_commit.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

namespace switchu::gifts {
namespace {

std::string titleIdString(std::uint64_t titleId) {
    std::ostringstream stream;
    stream << std::uppercase << std::hex << std::setw(16) << std::setfill('0')
           << titleId;
    return stream.str();
}

bool parseTitleId(const nlohmann::json& value, std::uint64_t& titleId) {
    try {
        if (value.is_string()) {
            const std::string text = value.get<std::string>();
            std::size_t consumed = 0;
            titleId = std::stoull(text, &consumed, 16);
            return consumed == text.size() && titleId != 0;
        }
        if (value.is_number_unsigned()) {
            titleId = value.get<std::uint64_t>();
            return titleId != 0;
        }
    } catch (...) {
    }
    return false;
}

void readIdSet(const nlohmann::json& root, const char* key,
               std::unordered_set<std::uint64_t>& out) {
    const auto it = root.find(key);
    if (it == root.end() || !it->is_array())
        return;
    for (const auto& item : *it) {
        std::uint64_t titleId = 0;
        if (parseTitleId(item, titleId))
            out.insert(titleId);
    }
}

nlohmann::json writeIdSet(const std::unordered_set<std::uint64_t>& ids) {
    nlohmann::json arr = nlohmann::json::array();
    for (const std::uint64_t id : ids)
        arr.push_back(titleIdString(id));
    return arr;
}

} // namespace

bool GiftWrapStore::load() {
    m_seen.clear();
    m_gifted.clear();
    m_seeded = false;

    std::ifstream file(kPath);
    if (!file.is_open()) {
        DebugLog::log("[gifts] no store yet");
        return true;
    }

    nlohmann::json root;
    try {
        file >> root;
    } catch (const std::exception& error) {
        DebugLog::log("[gifts] parse failed: %s", error.what());
        return false;
    }

    m_seeded = root.value("seeded", false);
    readIdSet(root, "seen", m_seen);
    readIdSet(root, "gifted", m_gifted);
    // Gifted must also count as seen.
    for (const std::uint64_t id : m_gifted)
        m_seen.insert(id);

    DebugLog::log("[gifts] loaded seen=%zu gifted=%zu seeded=%d",
                  m_seen.size(), m_gifted.size(), m_seeded ? 1 : 0);
    return true;
}

bool GiftWrapStore::save() const {
    nlohmann::json root;
    root["seeded"] = m_seeded;
    root["seen"] = writeIdSet(m_seen);
    root["gifted"] = writeIdSet(m_gifted);

    {
        std::ofstream out(kTempPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            DebugLog::log("[gifts] save open failed");
            return false;
        }
        out << root.dump(2);
        if (!out.good()) {
            DebugLog::log("[gifts] save write failed");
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
        DebugLog::log("[gifts] save rename failed: %s", ec.message().c_str());
        return false;
    }
    switchu::commitSdCard("gifts.save");
    return true;
}

bool GiftWrapStore::isGifted(std::uint64_t titleId) const {
    return titleId != 0 && m_gifted.find(titleId) != m_gifted.end();
}

bool GiftWrapStore::noteCatalogTitles(const std::vector<std::uint64_t>& titleIds,
                                      bool wrapNew) {
    bool changed = false;

    if (!m_seeded) {
        for (const std::uint64_t id : titleIds) {
            if (id == 0)
                continue;
            m_seen.insert(id);
        }
        m_gifted.clear();
        m_seeded = true;
        changed = true;
        DebugLog::log("[gifts] seeded library seen=%zu (no wrap)", m_seen.size());
        if (changed)
            save();
        return changed;
    }

    std::unordered_set<std::uint64_t> live;
    live.reserve(titleIds.size());
    for (const std::uint64_t id : titleIds) {
        if (id == 0)
            continue;
        live.insert(id);
        if (m_seen.insert(id).second) {
            if (wrapNew) {
                m_gifted.insert(id);
                DebugLog::log("[gifts] wrap new install %016lX",
                              static_cast<unsigned long>(id));
            }
            changed = true;
        }
    }

    // Titles that left the catalog are uninstalled or an ejected game card.
    // Forget seen as well as gifted so the next install wraps again.
    for (auto it = m_seen.begin(); it != m_seen.end();) {
        if (live.find(*it) == live.end()) {
            m_gifted.erase(*it);
            it = m_seen.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    if (changed)
        save();
    return changed;
}

bool GiftWrapStore::unwrap(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    const bool erased = m_gifted.erase(titleId) > 0;
    if (erased) {
        m_seen.insert(titleId);
        save();
        DebugLog::log("[gifts] unwrap %016lX", static_cast<unsigned long>(titleId));
    }
    return erased;
}

bool GiftWrapStore::unwrapAll() {
    if (m_gifted.empty())
        return false;
    const std::size_t n = m_gifted.size();
    for (const std::uint64_t id : m_gifted)
        m_seen.insert(id);
    m_gifted.clear();
    save();
    DebugLog::log("[gifts] unwrap all count=%zu", n);
    return true;
}

bool GiftWrapStore::wrap(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    m_seen.insert(titleId);
    const bool inserted = m_gifted.insert(titleId).second;
    if (inserted) {
        save();
        DebugLog::log("[gifts] wrap %016lX", static_cast<unsigned long>(titleId));
    }
    return inserted;
}

bool GiftWrapStore::clearGifts() {
    if (m_gifted.empty())
        return false;
    m_gifted.clear();
    save();
    DebugLog::log("[gifts] cleared wraps (feature off)");
    return true;
}

bool GiftWrapStore::forget(std::uint64_t titleId) {
    if (titleId == 0)
        return false;
    const bool forgotSeen = m_seen.erase(titleId) > 0;
    const bool forgotGift = m_gifted.erase(titleId) > 0;
    if (!forgotSeen && !forgotGift)
        return false;
    save();
    DebugLog::log("[gifts] forget %016lX", static_cast<unsigned long>(titleId));
    return true;
}

} // namespace switchu::gifts
