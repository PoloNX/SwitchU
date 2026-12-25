#pragma once
#include <switchu/smi_protocol.hpp>
#include <switchu/smi_helpers.hpp>
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace switchu::menu::smi_cmd {

static constexpr int kCommandResponseRetries = 400;

inline uint64_t nextRequestId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

static Result pushOutStorage(const void* data, size_t size) {
    AppletStorage stor{};
    Result rc = appletCreateStorage(&stor, static_cast<s64>(size));
    if (R_FAILED(rc)) return rc;

    rc = appletStorageWrite(&stor, 0, data, size);
    if (R_FAILED(rc)) { appletStorageClose(&stor); return rc; }

    rc = appletPushInteractiveOutData(&stor);
    appletStorageClose(&stor);
    return rc;
}

static Result popInStorage(void* out, size_t maxSize, size_t* outActual) {
    AppletStorage stor{};
    Result rc = appletPopInteractiveInData(&stor);
    if (R_FAILED(rc)) return rc;

    s64 sz = 0;
    appletStorageGetSize(&stor, &sz);
    size_t toRead = (size_t)sz < maxSize ? (size_t)sz : maxSize;
    rc = appletStorageRead(&stor, 0, out, toRead);
    appletStorageClose(&stor);
    if (outActual) *outActual = toRead;
    return rc;
}

inline Result sendSimple(smi::SystemMessage msg) {
    smi::CommandHeader hdr{smi::kCommandMagic, static_cast<uint32_t>(msg), nextRequestId()};
    return pushOutStorage(&hdr, sizeof(hdr));
}

inline Result launchApplication(uint64_t titleId, AccountUid uid) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::LaunchAppArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::LaunchAppArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic    = smi::kCommandMagic;
    hdr->message  = static_cast<uint32_t>(smi::SystemMessage::LaunchApplication);
    hdr->request_id = nextRequestId();
    args->title_id = titleId;
    std::memcpy(args->user_uid, &uid, sizeof(uid));

    return pushOutStorage(buf, sizeof(buf));
}

inline Result launchUserPage(AccountUid uid) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::UserArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::UserArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic    = smi::kCommandMagic;
    hdr->message  = static_cast<uint32_t>(smi::SystemMessage::LaunchUserPage);
    hdr->request_id = nextRequestId();
    std::memcpy(args->user_uid, &uid, sizeof(uid));

    return pushOutStorage(buf, sizeof(buf));
}

inline Result launchHomebrewFullRam(uint64_t donorTitleId, AccountUid uid = {}) {
    if (donorTitleId == 0)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::LaunchAppArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::LaunchAppArgs*>(buf + sizeof(smi::CommandHeader));
    hdr->magic      = smi::kCommandMagic;
    hdr->message    = static_cast<uint32_t>(smi::SystemMessage::LaunchHomebrewFullRam);
    hdr->request_id = nextRequestId();
    args->title_id = donorTitleId;
    std::memcpy(args->user_uid, &uid, sizeof(uid));
    return pushOutStorage(buf, sizeof(buf));
}

inline Result launchHomebrewNro(const char* path) {
    if (!path || !path[0])
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::LaunchHomebrewArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::LaunchHomebrewArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::LaunchHomebrewNro);
    hdr->request_id = nextRequestId();
    std::snprintf(args->path, sizeof(args->path), "%s", path);

    return pushOutStorage(buf, sizeof(buf));
}

static Result waitForCommandResponse(uint64_t requestId,
                                     int maxRetries = kCommandResponseRetries) {
    uint8_t response[smi::kStorageSize]{};
    size_t actual = 0;
    const int retries = maxRetries > 0 ? maxRetries : 1;
    for (int retry = 0; retry < retries; ++retry) {
        const Result rc = popInStorage(response, sizeof(response), &actual);
        if (R_SUCCEEDED(rc) && actual >= sizeof(smi::CommandHeader)) {
            smi::CommandHeader responseHeader{};
            std::memcpy(&responseHeader, response, sizeof(responseHeader));
            if (responseHeader.magic == smi::kCommandMagic &&
                responseHeader.request_id == requestId) {
                return static_cast<Result>(responseHeader.message);
            }
        }
        svcSleepThread(10'000'000ULL);
    }
    return MAKERESULT(Module_Libnx, 0xFF);
}

inline Result setManualDateTime(const smi::ManualDateTimeArgs& value) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::ManualDateTimeArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::ManualDateTimeArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::SetManualDateTime);
    const uint64_t requestId = nextRequestId();
    hdr->request_id = requestId;
    *args = value;

    Result rc = pushOutStorage(buf, sizeof(buf));
    if (R_FAILED(rc)) return rc;

    return waitForCommandResponse(requestId);
}

inline Result setPosixNetworkTime(uint64_t posixUtc, bool wait = false) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::PosixTimeArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::PosixTimeArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::SetPosixNetworkTime);
    const uint64_t requestId = nextRequestId();
    hdr->request_id = requestId;
    args->posix_utc = posixUtc;

    Result rc = pushOutStorage(buf, sizeof(buf));
    if (R_FAILED(rc)) return rc;
    if (!wait)
        return 0;

    // Short wait only — a 4s IPC stall freezes HOME. Daemon apply is fail-fast.
    return waitForCommandResponse(requestId, 15);
}

inline Result setInternetTimeSync(bool enabled) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::InternetTimeSyncArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::InternetTimeSyncArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::SetInternetTimeSync);
    const uint64_t requestId = nextRequestId();
    hdr->request_id = requestId;
    args->enabled = enabled ? 1 : 0;

    Result rc = pushOutStorage(buf, sizeof(buf));
    if (R_FAILED(rc)) return rc;

    return waitForCommandResponse(requestId);
}

// Fire-and-forget by default — slider holds must not stall on IPC wait.
inline Result setBrightness(float brightness, bool wait = false) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::BrightnessArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::BrightnessArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::SetBrightness);
    const uint64_t requestId = nextRequestId();
    hdr->request_id = requestId;
    args->brightness = brightness;

    Result rc = pushOutStorage(buf, sizeof(buf));
    if (R_FAILED(rc)) return rc;
    if (!wait)
        return 0;
    return waitForCommandResponse(requestId, 15);
}

// Start or stop the Bluetooth audio device search from the daemon.
inline Result setAudioDeviceDiscovery(bool start) {
    const uint64_t requestId = nextRequestId();
    const smi::CommandHeader hdr{
        smi::kCommandMagic,
        static_cast<uint32_t>(start ? smi::SystemMessage::StartAudioDiscovery
                                    : smi::SystemMessage::StopAudioDiscovery),
        requestId,
    };
    Result rc = pushOutStorage(&hdr, sizeof(hdr));
    if (R_FAILED(rc)) return rc;

    return waitForCommandResponse(requestId);
}

inline Result setLockScreen(bool enabled, int powerButtonAction = 0) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::LockScreenArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::LockScreenArgs*>(buf + sizeof(smi::CommandHeader));

    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::SetLockScreen);
    const uint64_t requestId = nextRequestId();
    hdr->request_id = requestId;
    args->enabled = enabled ? 1 : 0;
    args->power_button = static_cast<uint8_t>(std::clamp(powerButtonAction, 0, 2));

    Result rc = pushOutStorage(buf, sizeof(buf));
    if (R_FAILED(rc)) return rc;

    return waitForCommandResponse(requestId);
}

inline Result resumeApplication() {
    return sendSimple(smi::SystemMessage::ResumeApplication);
}

inline Result terminateApplication(bool fastClose = false) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::TerminateApplicationArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::TerminateApplicationArgs*>(
        buf + sizeof(smi::CommandHeader));
    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::TerminateApplication);
    hdr->request_id = nextRequestId();
    args->fast_close = fastClose ? 1 : 0;
    return pushOutStorage(buf, sizeof(buf));
}

inline Result parentalAuthenticate(smi::ParentalAuthMode mode,
                                   uint64_t titleId = 0,
                                   AccountUid uid = {}) {
    uint8_t buf[sizeof(smi::CommandHeader) + sizeof(smi::ParentalAuthArgs)]{};
    auto* hdr = reinterpret_cast<smi::CommandHeader*>(buf);
    auto* args = reinterpret_cast<smi::ParentalAuthArgs*>(buf + sizeof(smi::CommandHeader));
    hdr->magic = smi::kCommandMagic;
    hdr->message = static_cast<uint32_t>(smi::SystemMessage::ParentalAuthenticate);
    hdr->request_id = nextRequestId();
    args->mode = static_cast<uint8_t>(mode);
    args->title_id = titleId;
    std::memcpy(args->user_uid, &uid, sizeof(uid));
    return pushOutStorage(buf, sizeof(buf));
}

inline Result parentalDismissLock() {
    return sendSimple(smi::SystemMessage::ParentalDismissLock);
}

inline Result enterSleep()  { return sendSimple(smi::SystemMessage::EnterSleep); }
inline Result shutdown()    { return sendSimple(smi::SystemMessage::Shutdown); }
inline Result reboot()      { return sendSimple(smi::SystemMessage::Reboot); }
inline Result menuReady()      { return sendSimple(smi::SystemMessage::MenuReady); }
inline Result menuClosing()    { return sendSimple(smi::SystemMessage::MenuClosing); }

struct AppEntry {
    uint64_t titleId;
    uint32_t nameLen;
    uint32_t iconLen;
    uint32_t viewFlags = 0;
    bool startupUserKnown = false;
    uint8_t startupUserAccount = 1;
    uint8_t startupUserAccountOption = 0;
    std::string name;
    std::vector<uint8_t> icon;
};

struct AppCatalogReadStats {
    uint32_t bytes = 0;
    uint32_t count = 0;
    unsigned long readMs = 0;
    unsigned long parseMs = 0;
};

inline unsigned long catalogElapsedMs(uint64_t startTick) {
    return static_cast<unsigned long>(
        armTicksToNs(armGetSystemTick() - startTick) / 1'000'000ULL);
}

inline Result getAppList(std::vector<AppEntry>& outList, bool waitForDaemon = true,
                         AppCatalogReadStats* stats = nullptr) {
    constexpr uint32_t kMaxCatalogEntries = 2048;
    constexpr uint32_t kMaxTitleNameBytes = 0x200;
    constexpr uint32_t kMaxIconBytes = 0x40000;
    constexpr Result kMalformedCatalog = MAKERESULT(Module_Libnx, 0xFD);

    outList.clear();
    if (stats)
        *stats = {};

    std::ifstream file;
    // The daemon swaps the catalog in by rename. If we land inside that window
    // the previous copy is still on disk under .bak, so check it before
    // sleeping — sleeping is only for the case where the daemon hasn't
    // published a catalog yet at all.
    const int retries = waitForDaemon ? 10 : 1;
    for (int retry = 0; retry < retries && !file.is_open(); ++retry) {
        file.open(smi::kAppCatalogPath, std::ios::binary);
        if (!file.is_open())
            file.open(smi::kAppCatalogBakPath, std::ios::binary);
        if (!file.is_open() && waitForDaemon) svcSleepThread(20'000'000ULL);
    }
    if (!file.is_open()) return MAKERESULT(Module_Libnx, 0xFE);

    const uint64_t readStart = armGetSystemTick();
    file.seekg(0, std::ios::end);
    const std::streamoff fileSizeOff = file.tellg();
    if (fileSizeOff < static_cast<std::streamoff>(sizeof(uint32_t)))
        return kMalformedCatalog;

    const size_t fileSize = static_cast<size_t>(fileSizeOff);
    std::vector<char> bytes(fileSize);
    file.seekg(0, std::ios::beg);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(fileSize))
        || file.gcount() != static_cast<std::streamsize>(fileSize))
        return kMalformedCatalog;
    const unsigned long readMs = catalogElapsedMs(readStart);

    const uint64_t parseStart = armGetSystemTick();
    uint32_t count = 0;
    std::memcpy(&count, bytes.data(), sizeof(count));
    if (count > kMaxCatalogEntries)
        return kMalformedCatalog;

    outList.reserve(count);
    size_t offset = sizeof(count);

    for (uint32_t i = 0; i < count; ++i) {
        if (offset + sizeof(smi::AppEntryHeader) > fileSize) {
            outList.clear();
            return kMalformedCatalog;
        }

        smi::AppEntryHeader eh{};
        std::memcpy(&eh, bytes.data() + offset, sizeof(eh));
        offset += sizeof(eh);

        const std::uint64_t payloadSize =
            static_cast<std::uint64_t>(eh.name_len) + eh.icon_data_len;
        if (eh.name_len > kMaxTitleNameBytes ||
            eh.icon_data_len > kMaxIconBytes ||
            offset + payloadSize > fileSize) {
            outList.clear();
            return kMalformedCatalog;
        }

        AppEntry ent{};
        ent.titleId = eh.title_id;
        ent.nameLen = eh.name_len;
        ent.iconLen = eh.icon_data_len;
        ent.viewFlags = eh.view_flags;
        ent.startupUserKnown = eh.startup_user_known != 0;
        ent.startupUserAccount = eh.startup_user_account;
        ent.startupUserAccountOption = eh.startup_user_account_option;

        if (eh.name_len > 0) {
            ent.name.assign(bytes.data() + offset, eh.name_len);
            offset += eh.name_len;
        }

        if (eh.icon_data_len > 0) {
            ent.icon.resize(eh.icon_data_len);
            std::memcpy(ent.icon.data(), bytes.data() + offset, eh.icon_data_len);
            offset += eh.icon_data_len;
        }

        outList.push_back(std::move(ent));
    }

    if (stats) {
        stats->bytes = static_cast<uint32_t>(fileSize);
        stats->count = count;
        stats->readMs = readMs;
        stats->parseMs = catalogElapsedMs(parseStart);
    }

    return 0;
}


inline Result getSystemStatus(smi::SystemStatus& out) {
    Result rc = sendSimple(smi::SystemMessage::GetSystemStatus);
    if (R_FAILED(rc)) return rc;

    uint8_t buf[smi::kStorageSize]{};
    size_t actual = 0;
    for (int retry = 0; retry < 200; retry++) {
        rc = popInStorage(buf, sizeof(buf), &actual);
        if (R_SUCCEEDED(rc)) break;
        svcSleepThread(10'000'000ULL);
    }
    if (R_FAILED(rc)) return rc;

    if (actual >= sizeof(smi::CommandHeader) + sizeof(smi::SystemStatus)) {
        std::memcpy(&out, buf + sizeof(smi::CommandHeader), sizeof(smi::SystemStatus));
    }
    return 0;
}

}
