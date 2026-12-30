#include "services/OpenPakStatus.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

using switchu::services::OpenPakFriendPlaying;
using switchu::services::OpenPakSnapshot;
using switchu::services::detectOpenPakInHostsDir;
using switchu::services::hostsContentHasOpenPakMarker;
using switchu::services::hostsFileHasOpenPakMarker;
using switchu::services::mergeOpenPakFriends;
using switchu::services::parseOpenPakStatusJson;
using switchu::services::parseOpenPakTitleIdHex;

int main() {
    // Hosts marker detection.
    assert(hostsContentHasOpenPakMarker(
        "# DNS MITM\n# >>> openpak >>>\n145.241.199.19 *.nintendo.net\n"));
    assert(hostsContentHasOpenPakMarker(
        "  # >>> openpak >>>  \r\n127.0.0.1 dauth-lp1.ndas.srv.nintendo.net\r\n"));
    assert(!hostsContentHasOpenPakMarker(
        "# 90DNS\n127.0.0.1 *.nintendo.net\n"));
    assert(!hostsContentHasOpenPakMarker(""));

    // Directory probe for emuMMC vs sysMMC.
    const fs::path tmpDir = fs::current_path() / "openpak_hosts_test_tmp";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    assert(!detectOpenPakInHostsDir(tmpDir.string(), true));
    assert(!detectOpenPakInHostsDir(tmpDir.string(), false));

    {
        std::ofstream f(tmpDir / "emummc.txt");
        f << "# >>> openpak >>>\n145.241.199.19 *.nintendo.net\n";
    }
    assert(detectOpenPakInHostsDir(tmpDir.string(), true));
    assert(!detectOpenPakInHostsDir(tmpDir.string(), false));

    {
        std::ofstream f(tmpDir / "default.txt");
        f << "# >>> openpak >>>\n145.241.199.19 *.nintendo.net\n";
    }
    assert(detectOpenPakInHostsDir(tmpDir.string(), false));
    assert(hostsFileHasOpenPakMarker((tmpDir / "default.txt").string()));
    fs::remove_all(tmpDir, ec);

    // Title ID hex parsing.
    std::uint64_t tid = 0;
    assert(parseOpenPakTitleIdHex("0100152000022000", tid));
    assert(tid == 0x0100152000022000ULL);
    assert(parseOpenPakTitleIdHex("01006A800016E000", tid));
    assert(tid == 0x01006A800016E000ULL);
    assert(!parseOpenPakTitleIdHex("0000000000000000", tid));
    assert(!parseOpenPakTitleIdHex("01001520", tid));
    assert(!parseOpenPakTitleIdHex("zzzzzzzzzzzzzzzz", tid));

    // Status JSON parsing: filters to switch namespace, sums/sorts cleanly, ignores invalid rows.
    const std::string sample = R"json({
        "players_online": 150,
        "networks": [
            {"namespace": "wiiu", "players": 21},
            {"namespace": "switch", "players": 129}
        ],
        "titles": [
            {"namespace": "wiiu", "players": 10, "title_id": "000500001010ec00"},
            {"namespace": "switch", "players": 5, "title_id": "0100152000022000"},
            {"namespace": "switch", "players": 9, "title_id": "01006a800016e000"},
            {"namespace": "switch", "players": 0, "title_id": "01007ef00011e000"},
            {"namespace": "switch", "players": 2, "title_id": "not-a-title-id"}
        ]
    })json";

    OpenPakSnapshot snap;
    assert(parseOpenPakStatusJson(sample, snap));
    assert(snap.valid);
    assert(snap.totalPlayers == 150);
    assert(snap.switchPlayers == 129);
    assert(snap.titlePlayers.size() == 2);
    assert(snap.titlePlayers.at(0x01006A800016E000ULL) == 9);
    assert(snap.titlePlayers.at(0x0100152000022000ULL) == 5);
    assert(snap.topSwitchTitles.size() == 2);
    assert(snap.topSwitchTitles[0].titleId == 0x01006A800016E000ULL);
    assert(snap.topSwitchTitles[0].players == 9);
    assert(snap.topSwitchTitles[1].titleId == 0x0100152000022000ULL);
    assert(snap.topSwitchTitles[1].players == 5);
    assert(!snap.topSwitchTitles[0].hasEvent);
    assert(snap.titleEvents.empty());

    // `/api/v1/switch/home` JSON parsing: omits `namespace` and `networks`,
    // carries `event` flags and `events[]` titles.
    const std::string homeSample = R"json({
        "players_online": 42,
        "events": [
            {"id": "mk8d-cup-1", "title_id": "0100152000022000", "title": "Weekend Cup"}
        ],
        "titles": [
            {"title_id": "0100152000022000", "players": 6, "supported": true, "event": true},
            {"title_id": "0100c2500fc20000", "players": 0, "supported": true, "event": true},
            {"title_id": "01006a800016e000", "players": 10, "supported": true}
        ]
    })json";

    OpenPakSnapshot homeSnap;
    assert(parseOpenPakStatusJson(homeSample, homeSnap));
    assert(homeSnap.valid);
    assert(homeSnap.switchPlayers == 42);
    assert(homeSnap.titlePlayers.size() == 2);
    assert(homeSnap.titleEvents.size() == 2);
    assert(homeSnap.titleEvents.at(0x0100152000022000ULL) == "Weekend Cup");
    assert(homeSnap.titleEvents.at(0x0100C2500FC20000ULL).empty());
    assert(homeSnap.topSwitchTitles.size() == 2);
    assert(homeSnap.topSwitchTitles[0].titleId == 0x01006A800016E000ULL);
    assert(!homeSnap.topSwitchTitles[0].hasEvent);
    assert(homeSnap.topSwitchTitles[1].titleId == 0x0100152000022000ULL);
    assert(homeSnap.topSwitchTitles[1].hasEvent);
    assert(homeSnap.topSwitchTitles[1].friends == 0);

    // Local friend presence merge: deduplicates by networkUserId, bumps players
    // for titles with 0 public players, and carries friend counts into topSwitchTitles.
    mergeOpenPakFriends(homeSnap, {
        {1001ULL, 0x0100152000022000ULL},
        {1001ULL, 0x0100152000022000ULL}, // duplicate user across profiles
        {1002ULL, 0x0100152000022000ULL},
        {1003ULL, 0x0100C2500FC20000ULL}, // 0 public players -> bumped to 1
        {1004ULL, 0ULL},                  // ignored invalid title
    });
    assert(homeSnap.titleFriends.at(0x0100152000022000ULL) == 2);
    assert(homeSnap.titlePlayers.at(0x0100152000022000ULL) == 6);
    assert(homeSnap.titleFriends.at(0x0100C2500FC20000ULL) == 1);
    assert(homeSnap.titlePlayers.at(0x0100C2500FC20000ULL) == 1);
    assert(homeSnap.topSwitchTitles.size() == 3);
    assert(homeSnap.topSwitchTitles[1].titleId == 0x0100152000022000ULL);
    assert(homeSnap.topSwitchTitles[1].friends == 2);
    assert(homeSnap.topSwitchTitles[2].titleId == 0x0100C2500FC20000ULL);
    assert(homeSnap.topSwitchTitles[2].friends == 1);
    assert(homeSnap.topSwitchTitles[2].hasEvent);

    // Malformed payloads fail cleanly without throwing.
    OpenPakSnapshot bad;
    assert(!parseOpenPakStatusJson("", bad));
    assert(!parseOpenPakStatusJson("{not json", bad));
    assert(!parseOpenPakStatusJson("[]", bad));
    assert(!bad.valid);

    return 0;
}
