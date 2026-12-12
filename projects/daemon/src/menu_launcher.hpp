#pragma once
#include <switchu/smi_protocol.hpp>
#include <switchu/smi_helpers.hpp>
#include <switchu/file_log.hpp>
#include "ecs.hpp"
#include <switch.h>
#include <cstdio>
#include <cstring>

namespace switchu::daemon {

// On-demand libnx time session guard. Keeping timeInitialize() open permanently
// in qlaunch/daemon holds 5-6 glue/time IPC sessions for the lifetime of the OS,
// which can push heavily-loaded sysmodule setups (e.g. HATS) over HOS's global
// time session cap (0x64274 / LibnxError_InitFail_Time 0x4D59 in homebrew/games).
inline Mutex g_timeSessionMutex{};

struct ScopedTimeSession {
    Result rc = 0;
    bool active = false;

    ScopedTimeSession() {
        mutexLock(&g_timeSessionMutex);
        rc = timeInitialize();
        active = R_SUCCEEDED(rc);
    }
    ~ScopedTimeSession() {
        if (active)
            timeExit();
        mutexUnlock(&g_timeSessionMutex);
    }
    ScopedTimeSession(const ScopedTimeSession&) = delete;
    ScopedTimeSession& operator=(const ScopedTimeSession&) = delete;
};

} // namespace switchu::daemon

namespace switchu::daemon::menu_la {

static constexpr AppletId kMenuAppletId = AppletId_LibraryAppletPhotoViewer;
static constexpr bool kEnableExternalContentLaunch = true;
static AppletHolder g_holder = {};
static bool g_active = false;
static bool g_holderCreated = false;
static bool g_externalRegistered = false;
static bool g_commandEventInitialized = false;
static bool g_commandEventAvailable = false;
static LibAppletExitReason g_lastExitReason = LibAppletExitReason_Normal;
static uint64_t g_startedAtTick = 0;
static uint64_t g_lastRuntimeNs = 0;

inline bool hasHolder() {
    return g_holderCreated;
}

inline bool isActive() {
    return g_active && appletHolderActive(&g_holder);
}

inline Event* stateChangedEvent() {
    return g_holderCreated ? &g_holder.StateChangedEvent : nullptr;
}

inline Event* commandEvent() {
    if (!g_holderCreated)
        return nullptr;

    // libnx initializes PopInteractiveOutDataEvent lazily. Returning the field
    // directly before this accessor has run adds handle 0 to waitObjects(),
    // which produces KERNELRESULT(InvalidHandle) (0xE401) every loop tick.
    if (!g_commandEventInitialized) {
        g_commandEventInitialized = true;
        Event* event = nullptr;
        const Result rc = appletHolderGetPopInteractiveOutDataEvent(&g_holder, &event);
        g_commandEventAvailable = R_SUCCEEDED(rc) && event != nullptr;
        if (!g_commandEventAvailable)
            switchu::FileLog::log("[menu_la] command event unavailable rc=0x%X", rc);
    }
    return g_commandEventAvailable ? &g_holder.PopInteractiveOutDataEvent : nullptr;
}

inline Result create() {
    const uint64_t startedAt = armGetSystemTick();
    switchu::FileLog::log("[menu_la] create begin active=%d holderActive=%d",
                          g_active ? 1 : 0,
                          (g_active && appletHolderActive(&g_holder)) ? 1 : 0);
    Result rc = appletCreateLibraryApplet(&g_holder,
        kMenuAppletId, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[menu_la] CreateLibApplet id=0x%X FAIL: 0x%X",
                              (u32)kMenuAppletId, rc);
        return rc;
    }
    switchu::FileLog::log("[menu_la] create ok id=0x%X elapsed=%lums",
                          (u32)kMenuAppletId,
                          static_cast<unsigned long>(
                              armTicksToNs(armGetSystemTick() - startedAt) / 1'000'000ULL));
    g_holderCreated = true;
    return 0;
}

inline Result cleanupHolder() {
    if (g_holderCreated) {
        appletHolderClose(&g_holder);
        g_holder = {};
        g_holderCreated = false;
    }
    g_active = false;
    g_commandEventInitialized = false;
    g_commandEventAvailable = false;
    if (g_externalRegistered) {
        const Result rc = switchu::daemon::unregisterExternalContent(
            switchu::smi::kMenuTakeoverProgramId);
        if (R_FAILED(rc))
            return rc;
        g_externalRegistered = false;
    }
    return 0;
}

inline Result terminate(uint64_t timeoutNs = 15'000'000'000ULL);

// Ask the menu library applet to exit without joining. Main loop picks up
// holder finished via checkFinished() — used to drop the menu before Close
// Software (RequestExit under a live menu freezes AM for forwarders + retail).
inline Result requestExit() {
    if (!g_holderCreated || !g_active || !appletHolderActive(&g_holder))
        return 0;
    switchu::FileLog::logCommit("[menu_la] requestExit (no join)");
    return appletHolderRequestExit(&g_holder);
}

inline Result prepare() {
    const uint64_t startedAt = armGetSystemTick();
    if (g_holderCreated) {
        switchu::FileLog::log("[menu_la] prepare requested while holder exists; terminating first");
        const Result terminateRc = terminate();
        if (R_FAILED(terminateRc))
            return terminateRc;
    } else if (g_externalRegistered) {
        const Result unregisterRc = switchu::daemon::unregisterExternalContent(
            switchu::smi::kMenuTakeoverProgramId);
        if (R_FAILED(unregisterRc))
            return unregisterRc;
        g_externalRegistered = false;
    }
    if (kEnableExternalContentLaunch) {
        const uint64_t registerStartedAt = armGetSystemTick();
        Result ecsRc = switchu::daemon::registerExternalContent(
            switchu::smi::kMenuTakeoverProgramId, "/switch/SwitchU/bin/menu");
        if (R_FAILED(ecsRc)) {
            switchu::FileLog::log("[menu_la] external content registration failed rc=0x%X", ecsRc);
            return ecsRc;
        }
        g_externalRegistered = true;
        switchu::FileLog::log("[menu_la] external content ready elapsed=%lums",
                              static_cast<unsigned long>(
                                  armTicksToNs(armGetSystemTick() - registerStartedAt)
                                  / 1'000'000ULL));
    }
    const Result rc = create();
    switchu::FileLog::log("[menu_la] prepare done rc=0x%X elapsed=%lums",
                          rc,
                          static_cast<unsigned long>(
                              armTicksToNs(armGetSystemTick() - startedAt) / 1'000'000ULL));
    return rc;
}

inline Result startPrepared(smi::MenuStartMode mode, const smi::SystemStatus& status) {
    if (!g_holderCreated) {
        Result rc = prepare();
        if (R_FAILED(rc))
            return rc;
    }

    g_lastExitReason = LibAppletExitReason_Normal;
    switchu::FileLog::log("[menu_la] start begin mode=%u status.running=%d status.suspended=0x%016lX",
                          static_cast<u32>(mode),
                          status.app_running ? 1 : 0,
                          status.suspended_app_id);
    LibAppletArgs la_args;
    libappletArgsCreate(&la_args, static_cast<u32>(mode));
    libappletArgsSetPlayStartupSound(&la_args, false);
    Result rc = libappletArgsPush(&la_args, &g_holder);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[menu_la] ArgsPush FAIL: 0x%X", rc);
        cleanupHolder();
        return rc;
    }

    rc = libappletPushInData(&g_holder, &status, sizeof(status));
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[menu_la] PushStatus FAIL: 0x%X", rc);
    } else {
        switchu::FileLog::log("[menu_la] PushStatus ok size=%zu", sizeof(status));
    }

    // Menu time:s is often dead on wake→Lock (0x64274 / clocks=0x1159). Pass
    // the daemon's working POSIX + TZ offset so the menu can seed a local clock,
    // then immediately release the time session so games/homebrew have full
    // headroom under HOS's glue/time session cap. If time:s is temporarily out
    // of sessions while an app is suspended, advance the last good seed by
    // monotonic uptime so the HUD clock still stays accurate.
    {
        static u64 g_cachedSeedPosix = 0;
        static u64 g_cachedSeedTick  = 0;
        static s32 g_cachedSeedTz    = 0;

        daemon::ScopedTimeSession timeGuard;
        smi::MenuTimeSeed seed{};
        Result timeRc = timeGuard.active
            ? timeGetCurrentTime(TimeType_UserSystemClock, &seed.posix_utc)
            : timeGuard.rc;
        if (timeGuard.active && R_FAILED(timeRc))
            timeRc = timeGetCurrentTime(TimeType_NetworkSystemClock, &seed.posix_utc);
        if (timeGuard.active && R_FAILED(timeRc))
            timeRc = timeGetCurrentTime(TimeType_LocalSystemClock, &seed.posix_utc);
        if (timeGuard.active && R_SUCCEEDED(timeRc) && seed.posix_utc != 0) {
            TimeCalendarTime cal{};
            TimeCalendarAdditionalInfo info{};
            if (R_SUCCEEDED(timeToCalendarTimeWithMyRule(seed.posix_utc, &cal, &info)))
                seed.tz_offset_sec = info.offset;
            g_cachedSeedPosix = seed.posix_utc;
            g_cachedSeedTick  = armGetSystemTick();
            g_cachedSeedTz    = seed.tz_offset_sec;
            const Result pushRc = libappletPushInData(&g_holder, &seed, sizeof(seed));
            switchu::FileLog::log(
                "[menu_la] PushTimeSeed rc=0x%X posix=%llu tz=%d",
                pushRc, static_cast<unsigned long long>(seed.posix_utc),
                static_cast<int>(seed.tz_offset_sec));
        } else if (g_cachedSeedPosix != 0) {
            const u64 nowTick = armGetSystemTick();
            const u64 elapsedSec = (nowTick >= g_cachedSeedTick)
                ? (armTicksToNs(nowTick - g_cachedSeedTick) / 1'000'000'000ULL)
                : 0ULL;
            seed.posix_utc = g_cachedSeedPosix + elapsedSec;
            seed.tz_offset_sec = g_cachedSeedTz;
            const Result pushRc = libappletPushInData(&g_holder, &seed, sizeof(seed));
            switchu::FileLog::log(
                "[menu_la] PushTimeSeed cached rc=0x%X posix=%llu tz=%d (timeRc=0x%X)",
                pushRc, static_cast<unsigned long long>(seed.posix_utc),
                static_cast<int>(seed.tz_offset_sec), timeRc);
        } else {
            switchu::FileLog::log("[menu_la] PushTimeSeed skipped timeRc=0x%X", timeRc);
        }
    }

    switchu::FileLog::log("[menu_la] holder start call");
    rc = appletHolderStart(&g_holder);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[menu_la] Start FAIL: 0x%X", rc);
        cleanupHolder();
        return rc;
    }

    g_active = true;
    g_startedAtTick = armGetSystemTick();
    switchu::FileLog::log("[menu_la] started (mode=%u holderActive=%d)",
                          static_cast<u32>(mode),
                          appletHolderActive(&g_holder) ? 1 : 0);
    return 0;
}

inline Result launch(smi::MenuStartMode mode, const smi::SystemStatus& status) {
    Result rc = prepare();
    if (R_FAILED(rc)) return rc;
    return startPrepared(mode, status);
}

inline Result terminate(uint64_t timeoutNs) {
    if (!g_holderCreated)
        return cleanupHolder();
    switchu::FileLog::log("[menu_la] terminate begin holderActive=%d timeout_ms=%lu",
                          (g_active && appletHolderActive(&g_holder)) ? 1 : 0,
                          static_cast<unsigned long>(timeoutNs / 1'000'000ULL));
    if (g_active) {
        Result rc = appletHolderRequestExitOrTerminate(&g_holder, timeoutNs);
        switchu::FileLog::log("[menu_la] terminate request rc=0x%X", rc);
        g_lastExitReason = R_SUCCEEDED(rc) ? appletHolderGetExitReason(&g_holder)
                                           : LibAppletExitReason_Unexpected;
        if (g_startedAtTick != 0)
            g_lastRuntimeNs = armTicksToNs(armGetSystemTick() - g_startedAtTick);
    }
    const Result cleanupRc = cleanupHolder();
    switchu::FileLog::log("[menu_la] terminate done reason=%d", (int)g_lastExitReason);
    return cleanupRc;
}

inline bool checkFinished() {
    if (!g_active) return false;
    if (appletHolderCheckFinished(&g_holder)) {
        if (g_startedAtTick != 0)
            g_lastRuntimeNs = armTicksToNs(armGetSystemTick() - g_startedAtTick);
        g_lastExitReason = appletHolderGetExitReason(&g_holder);
        switchu::FileLog::log("[menu_la] holder finished reason=%d",
                              (int)g_lastExitReason);
        appletHolderJoin(&g_holder);
        const Result cleanupRc = cleanupHolder();
        if (R_FAILED(cleanupRc))
            switchu::FileLog::log("[menu_la] finished cleanup FAIL: 0x%X", cleanupRc);
        return true;
    }
    return false;
}

inline LibAppletExitReason exitReason() {
    if (g_active)
        return appletHolderGetExitReason(&g_holder);
    return g_lastExitReason;
}

inline uint64_t lastRuntimeNs() {
    return g_lastRuntimeNs;
}

inline Result pushStorage(AppletStorage* st) {
    Result rc = appletHolderPushInteractiveInData(&g_holder, st);
    if (R_FAILED(rc))
        switchu::FileLog::log("[menu_la] PushInteractiveInData FAIL: 0x%X", rc);
    appletStorageClose(st);
    return rc;
}

inline Result popStorage(AppletStorage* st) {
    return appletHolderPopInteractiveOutData(&g_holder, st);
}

}
