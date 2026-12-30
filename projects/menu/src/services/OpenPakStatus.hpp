#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace switchu::services {

struct OpenPakTitleCount {
    std::uint64_t titleId = 0;
    int players = 0;
    int friends = 0;
    bool hasEvent = false;
};

struct OpenPakFriendPlaying {
    std::uint64_t networkUserId = 0;
    std::uint64_t titleId = 0;
};

struct OpenPakSnapshot {
    bool valid = false;
    int totalPlayers = 0;
    int switchPlayers = 0;
    std::unordered_map<std::uint64_t, int> titlePlayers;
    std::unordered_map<std::uint64_t, int> titleFriends;
    std::unordered_map<std::uint64_t, std::string> titleEvents;
    std::vector<OpenPakTitleCount> topSwitchTitles;
};

inline constexpr const char* kOpenPakHostsMarker = "# >>> openpak >>>";
inline constexpr const char* kOpenPakStatusUrl = "https://openpak.org/api/v1/switch/home";

/// True when a hosts file body contains OpenPak's `# >>> openpak >>>` marker line.
bool hostsContentHasOpenPakMarker(const std::string& content);

/// Read a single hosts file (bounded read) and test for the OpenPak marker.
bool hostsFileHasOpenPakMarker(const std::string& path);

/// Check an Atmosphère hosts directory for OpenPak configuration.
/// When `isEmuMmc` is true, checks `emummc.txt` first then `default.txt`.
/// When `isEmuMmc` is false, checks `default.txt` first then `sysmmc.txt`.
bool detectOpenPakInHostsDir(const std::string& hostsDir, bool isEmuMmc);

/// Parse a 16-hex-character Switch Title ID (case-insensitive) into uint64_t.
bool parseOpenPakTitleIdHex(const std::string& hex, std::uint64_t& out);

/// Parse `GET https://openpak.org/api/v1/switch/home` (or `/api/v1/status`)
/// JSON into an OpenPakSnapshot.
/// Returns false without throwing on malformed input or non-object payloads.
bool parseOpenPakStatusJson(const std::string& body, OpenPakSnapshot& out);

/// Merge locally-queried friends currently playing Switch titles into a snapshot
/// (deduplicating by non-zero networkUserId and ensuring players >= friends).
void mergeOpenPakFriends(OpenPakSnapshot& snapshot,
                         const std::vector<OpenPakFriendPlaying>& playing);

/// Lightweight background service for OpenPak online player counts.
/// Stays completely dormant (no sockets, no threads, no HTTP calls) when
/// OpenPak is not detected in Atmosphère's active hosts file.
class OpenPakStatus final {
public:
    OpenPakStatus() = default;
    ~OpenPakStatus();

    OpenPakStatus(const OpenPakStatus&) = delete;
    OpenPakStatus& operator=(const OpenPakStatus&) = delete;

    /// Probe Atmosphère hosts files once. Call during app initialization.
    bool detect();

    bool isDetected() const { return m_detected; }
    bool isFetching() const { return m_fetching.load(std::memory_order_relaxed); }

    /// Advance refresh timer from the main loop. Only starts a background fetch
    /// when OpenPak is detected, `allowFetch` is true, and the refresh interval
    /// (initial delay 3s, steady cadence 180s) has elapsed.
    void tick(float dt, bool allowFetch);

    /// Trigger an immediate background refresh (no-op if not detected or busy).
    void refreshNow();

    /// Schedule a background refresh after a short soft-landing delay (e.g. on
    /// HOME return so we don't contend with title teardown or icon preload).
    void scheduleSoon(float delaySeconds = 4.5f);

    /// Returns true once whenever a fresh snapshot has landed from the worker.
    bool consumeUpdated();

    /// Cancel any in-flight request and join the worker thread cleanly.
    void shutdown();

    OpenPakSnapshot snapshot() const;
    int playersForTitle(std::uint64_t titleId) const;
    int friendsForTitle(std::uint64_t titleId) const;
    bool hasEventForTitle(std::uint64_t titleId) const;
    std::string eventTitleForTitle(std::uint64_t titleId) const;
    int switchPlayersOnline() const;
    bool hasData() const;

private:
    void startWorkerLocked();
    void joinFinishedWorkerLocked();

    static constexpr float kInitialFetchDelaySeconds = 3.0f;
    static constexpr float kRefreshIntervalSeconds = 180.0f;

    bool m_detected = false;
    bool m_initialFetchStarted = false;
    float m_elapsedSeconds = 0.0f;

    std::atomic<bool> m_cancelled{false};
    std::atomic<bool> m_fetching{false};
    std::atomic<bool> m_dirty{false};

    mutable std::mutex m_mutex;
    OpenPakSnapshot m_snapshot;

    std::mutex m_workerMutex;
    std::thread m_worker;
};

} // namespace switchu::services
