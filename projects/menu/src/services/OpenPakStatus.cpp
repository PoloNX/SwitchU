#include "OpenPakStatus.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#ifdef __SWITCH__
#include "core/DebugLog.hpp"
#include "themeshop/ThemeHttp.hpp"
#include <switch.h>
#endif

#ifndef SWITCHU_VERSION
#define SWITCHU_VERSION "unknown"
#endif

namespace switchu::services {
namespace {

constexpr std::size_t kMaxHostsFileBytes = 256u * 1024u;
constexpr std::size_t kMaxStatusJsonBytes = 512u * 1024u;

std::string trimAscii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])))
        --end;
    return std::string(sv.substr(start, end - start));
}

std::string joinPath(const std::string& dir, const char* file) {
    if (dir.empty())
        return file;
    if (dir.back() == '/')
        return dir + file;
    return dir + "/" + file;
}

#ifdef __SWITCH__
// Atmosphere Exosphere SPL config item 65007: 0 = sysMMC, non-zero = emuMMC.
constexpr SplConfigItem kExosphereEmummcType = static_cast<SplConfigItem>(65007);

bool queryIsEmuMmc(bool& outIsEmuMmc) {
    if (R_FAILED(splInitialize()))
        return false;
    u64 emuType = 0;
    const Result rc = splGetConfig(kExosphereEmummcType, &emuType);
    splExit();
    if (R_FAILED(rc))
        return false;
    outIsEmuMmc = (emuType != 0);
    return true;
}
#endif

} // namespace

bool hostsContentHasOpenPakMarker(const std::string& content) {
    std::size_t pos = 0;
    while (pos < content.size()) {
        std::size_t eol = content.find('\n', pos);
        if (eol == std::string::npos)
            eol = content.size();
        const std::string line = trimAscii(
            std::string_view(content.data() + pos, eol - pos));
        if (line == kOpenPakHostsMarker)
            return true;
        pos = eol + 1;
    }
    return false;
}

bool hostsFileHasOpenPakMarker(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
        return false;
    std::string content;
    content.reserve(4096);
    char buffer[4096];
    while (file && content.size() < kMaxHostsFileBytes) {
        const std::size_t want = std::min(sizeof(buffer), kMaxHostsFileBytes - content.size());
        file.read(buffer, static_cast<std::streamsize>(want));
        const std::streamsize got = file.gcount();
        if (got <= 0)
            break;
        content.append(buffer, static_cast<std::size_t>(got));
    }
    return hostsContentHasOpenPakMarker(content);
}

bool detectOpenPakInHostsDir(const std::string& hostsDir, bool isEmuMmc) {
    if (isEmuMmc) {
        if (hostsFileHasOpenPakMarker(joinPath(hostsDir, "emummc.txt")))
            return true;
        return hostsFileHasOpenPakMarker(joinPath(hostsDir, "default.txt"));
    }
    if (hostsFileHasOpenPakMarker(joinPath(hostsDir, "default.txt")))
        return true;
    return hostsFileHasOpenPakMarker(joinPath(hostsDir, "sysmmc.txt"));
}

bool parseOpenPakTitleIdHex(const std::string& hex, std::uint64_t& out) {
    if (hex.size() != 16)
        return false;
    std::uint64_t value = 0;
    for (char ch : hex) {
        value <<= 4;
        if (ch >= '0' && ch <= '9') {
            value |= static_cast<std::uint64_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            value |= static_cast<std::uint64_t>(10 + (ch - 'a'));
        } else if (ch >= 'A' && ch <= 'F') {
            value |= static_cast<std::uint64_t>(10 + (ch - 'A'));
        } else {
            return false;
        }
    }
    if (value == 0)
        return false;
    out = value;
    return true;
}

bool parseOpenPakStatusJson(const std::string& body, OpenPakSnapshot& out) {
    if (body.empty() || body.size() > kMaxStatusJsonBytes)
        return false;

    const auto root = nlohmann::json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object())
        return false;

    OpenPakSnapshot parsed;
    parsed.valid = true;
    if (const auto it = root.find("players_online");
        it != root.end() && it->is_number_integer()) {
        parsed.totalPlayers = std::max(0, it->get<int>());
    }

    bool hasNetworksSwitchCount = false;
    if (const auto networks = root.find("networks");
        networks != root.end() && networks->is_array()) {
        for (const auto& net : *networks) {
            if (!net.is_object())
                continue;
            const auto nsIt = net.find("namespace");
            const auto countIt = net.find("players");
            if (nsIt == net.end() || !nsIt->is_string() ||
                countIt == net.end() || !countIt->is_number_integer())
                continue;
            if (nsIt->get<std::string>() == "switch") {
                parsed.switchPlayers = std::max(0, countIt->get<int>());
                hasNetworksSwitchCount = true;
                break;
            }
        }
    }
    if (!hasNetworksSwitchCount)
        parsed.switchPlayers = parsed.totalPlayers;

    if (const auto events = root.find("events");
        events != root.end() && events->is_array()) {
        for (const auto& ev : *events) {
            if (!ev.is_object())
                continue;
            const auto idIt = ev.find("title_id");
            if (idIt == ev.end() || !idIt->is_string())
                continue;
            std::uint64_t titleId = 0;
            if (!parseOpenPakTitleIdHex(idIt->get<std::string>(), titleId))
                continue;
            std::string eventTitle;
            if (const auto titleIt = ev.find("title");
                titleIt != ev.end() && titleIt->is_string()) {
                eventTitle = trimAscii(titleIt->get<std::string>());
            }
            auto& slot = parsed.titleEvents[titleId];
            if (slot.empty() && !eventTitle.empty())
                slot = std::move(eventTitle);
        }
    }

    if (const auto titles = root.find("titles");
        titles != root.end() && titles->is_array()) {
        for (const auto& item : *titles) {
            if (!item.is_object())
                continue;
            // `/api/v1/switch/home` is Switch-only and omits `namespace`;
            // `/api/v1/status` includes `namespace` across consoles.
            if (const auto nsIt = item.find("namespace"); nsIt != item.end()) {
                if (!nsIt->is_string() || nsIt->get<std::string>() != "switch")
                    continue;
            }
            const auto idIt = item.find("title_id");
            if (idIt == item.end() || !idIt->is_string())
                continue;
            std::uint64_t titleId = 0;
            if (!parseOpenPakTitleIdHex(idIt->get<std::string>(), titleId))
                continue;
            if (const auto countIt = item.find("players");
                countIt != item.end() && countIt->is_number_integer()) {
                const int players = countIt->get<int>();
                if (players > 0)
                    parsed.titlePlayers[titleId] += players;
            }
            if (const auto eventIt = item.find("event");
                eventIt != item.end() && eventIt->is_boolean() && eventIt->get<bool>()) {
                parsed.titleEvents.try_emplace(titleId, std::string{});
            }
        }
    }

    parsed.topSwitchTitles.reserve(parsed.titlePlayers.size());
    for (const auto& [titleId, players] : parsed.titlePlayers) {
        const bool hasEvent = parsed.titleEvents.find(titleId) != parsed.titleEvents.end();
        parsed.topSwitchTitles.push_back({titleId, players, hasEvent});
    }
    std::sort(parsed.topSwitchTitles.begin(), parsed.topSwitchTitles.end(),
              [](const OpenPakTitleCount& a, const OpenPakTitleCount& b) {
                  if (a.players != b.players)
                      return a.players > b.players;
                  return a.titleId < b.titleId;
              });

    out = std::move(parsed);
    return true;
}

OpenPakStatus::~OpenPakStatus() {
    shutdown();
}

bool OpenPakStatus::detect() {
#ifdef __SWITCH__
    bool isEmuMmc = false;
    if (queryIsEmuMmc(isEmuMmc)) {
        m_detected = detectOpenPakInHostsDir("sdmc:/atmosphere/hosts", isEmuMmc);
    } else {
        m_detected = detectOpenPakInHostsDir("sdmc:/atmosphere/hosts", true) ||
                     detectOpenPakInHostsDir("sdmc:/atmosphere/hosts", false);
    }
    DebugLog::log("[openpak] detected=%d", m_detected ? 1 : 0);
#else
    m_detected = false;
#endif
    return m_detected;
}

void OpenPakStatus::tick(float dt, bool allowFetch) {
    if (!m_detected || m_cancelled.load(std::memory_order_relaxed))
        return;
    if (dt > 0.0f)
        m_elapsedSeconds += dt;
    if (!allowFetch || m_fetching.load(std::memory_order_relaxed))
        return;

    const float threshold = m_initialFetchStarted
        ? kRefreshIntervalSeconds
        : kInitialFetchDelaySeconds;
    if (m_elapsedSeconds < threshold)
        return;

    m_initialFetchStarted = true;
    m_elapsedSeconds = 0.0f;

    std::lock_guard<std::mutex> lock(m_workerMutex);
    startWorkerLocked();
}

void OpenPakStatus::refreshNow() {
    if (!m_detected || m_cancelled.load(std::memory_order_relaxed))
        return;
    if (m_fetching.load(std::memory_order_relaxed))
        return;
    m_initialFetchStarted = true;
    m_elapsedSeconds = 0.0f;

    std::lock_guard<std::mutex> lock(m_workerMutex);
    startWorkerLocked();
}

void OpenPakStatus::scheduleSoon(float delaySeconds) {
    if (!m_detected || m_cancelled.load(std::memory_order_relaxed))
        return;
    const float clamped = std::max(0.5f, delaySeconds);
    const float target = m_initialFetchStarted
        ? std::max(0.0f, kRefreshIntervalSeconds - clamped)
        : std::max(0.0f, kInitialFetchDelaySeconds - clamped);
    if (m_elapsedSeconds < target)
        m_elapsedSeconds = target;
}

bool OpenPakStatus::consumeUpdated() {
    return m_dirty.exchange(false, std::memory_order_acq_rel);
}

void OpenPakStatus::shutdown() {
    m_cancelled.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_workerMutex);
    if (m_worker.joinable())
        m_worker.join();
    m_fetching.store(false, std::memory_order_relaxed);
}

void OpenPakStatus::joinFinishedWorkerLocked() {
    if (m_worker.joinable() && !m_fetching.load(std::memory_order_acquire))
        m_worker.join();
}

void OpenPakStatus::startWorkerLocked() {
    joinFinishedWorkerLocked();
    if (m_worker.joinable())
        return;

#ifdef __SWITCH__
    m_fetching.store(true, std::memory_order_release);
    m_worker = std::thread([this]() {
        try {
            if (!m_cancelled.load(std::memory_order_acquire) &&
                themeshop::http::isInternetReadyForHttp()) {
                const std::string body = themeshop::http::getText(
                    kOpenPakStatusUrl,
                    {
                        "Accept: application/json",
                        "User-Agent: SwitchU/" SWITCHU_VERSION,
                    },
                    [this]() {
                        return m_cancelled.load(std::memory_order_relaxed);
                    });

                OpenPakSnapshot next;
                if (!m_cancelled.load(std::memory_order_acquire) &&
                    parseOpenPakStatusJson(body, next)) {
                    {
                        std::lock_guard<std::mutex> dataLock(m_mutex);
                        m_snapshot = std::move(next);
                    }
                    m_dirty.store(true, std::memory_order_release);
                    DebugLog::log("[openpak] status updated switchPlayers=%d titles=%d",
                                  switchPlayersOnline(),
                                  static_cast<int>(snapshot().topSwitchTitles.size()));
                }
            }
        } catch (const std::exception& ex) {
            DebugLog::log("[openpak] fetch skipped/failed: %s", ex.what());
        } catch (...) {
            DebugLog::log("[openpak] fetch skipped/failed: unknown error");
        }
        m_fetching.store(false, std::memory_order_release);
    });
#endif
}

OpenPakSnapshot OpenPakStatus::snapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_snapshot;
}

int OpenPakStatus::playersForTitle(std::uint64_t titleId) const {
    if (!m_detected || titleId == 0)
        return 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_snapshot.valid)
        return 0;
    const auto it = m_snapshot.titlePlayers.find(titleId);
    return it == m_snapshot.titlePlayers.end() ? 0 : it->second;
}

bool OpenPakStatus::hasEventForTitle(std::uint64_t titleId) const {
    if (!m_detected || titleId == 0)
        return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_snapshot.valid)
        return false;
    return m_snapshot.titleEvents.find(titleId) != m_snapshot.titleEvents.end();
}

std::string OpenPakStatus::eventTitleForTitle(std::uint64_t titleId) const {
    if (!m_detected || titleId == 0)
        return {};
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_snapshot.valid)
        return {};
    const auto it = m_snapshot.titleEvents.find(titleId);
    return it == m_snapshot.titleEvents.end() ? std::string{} : it->second;
}

int OpenPakStatus::switchPlayersOnline() const {
    if (!m_detected)
        return 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_snapshot.valid ? m_snapshot.switchPlayers : 0;
}

bool OpenPakStatus::hasData() const {
    if (!m_detected)
        return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_snapshot.valid;
}

} // namespace switchu::services
