
#include <switch.h>
#include <switch/services/hiddbg.h>
#include <switch/applets/friends_la.h>
#include <cstdlib>
#include <switchu/smi_protocol.hpp>
#include <switchu/smi_helpers.hpp>
#include <switchu/control_cache.hpp>
#include <switchu/ns_ext.hpp>
#include <switchu/file_log.hpp>
#include <switchu/sd_commit.hpp>
#include <switchu/pctl_honor.hpp>
#include <switch/applets/pctlauth.h>
#include "app_manager.hpp"
#include "ecs.hpp"
#include "library_applet_runner.hpp"
#include "menu_launcher.hpp"
#include "system_action_queue.hpp"
#include <cstdio>
#include <cstring>
#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#include <cctype>
#include <utility>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <unordered_map>

using namespace switchu;

static bool g_timeReady = false;
static bool g_setsysReady = false;
static bool g_setReady = false;
static bool g_nsReady = false;
static bool g_ldrShellReady = false;
static bool g_accountReady = false;
static bool g_nssuReady = false;
static bool g_avmReady = false;
static bool g_psmReady = false;
static bool g_lblReady = false;
static bool g_hidReady = false;

extern "C" {
    u32 __nx_applet_type = AppletType_SystemApplet;
    u32 __nx_fs_num_sessions = 3;

    size_t __nx_heap_size = 0x800000;
    TimeServiceType __nx_time_service_type = TimeServiceType_System;
}

// Controller applet inherits the caller's npad config. Without publishing a
// style set + Horizontal hold, Change Grip/Order cannot register a lone Joy-Con
// the way qlaunch does (issue #218).
static void setupNpad() {
    static const HidNpadIdType npadIds[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
        HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6,
        HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld,
    };
    hidInitializeNpad();
    hidSetSupportedNpadIdType(npadIds, sizeof(npadIds) / sizeof(npadIds[0]));
    hidSetSupportedNpadStyleSet(HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
}

extern "C" void __appInit(void) {
    Result rc;

    svcOutputDebugString("[SwitchU-daemon] __appInit start", 34);
    daemon::initializeExternalContentAllocator();

    rc = smInitialize();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] smInitialize FAIL", 35);
        diagAbortWithResult(MAKERESULT(Module_Libnx, 500));
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] fsInitialize FAIL", 35);
        diagAbortWithResult(MAKERESULT(Module_Libnx, 501));
    }

    rc = appletInitialize();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] appletInitialize FAIL", 39);
        diagAbortWithResult(MAKERESULT(Module_Libnx, 502));
    }
    svcOutputDebugString("[SwitchU-daemon] appletInitialize OK", 37);

    // Do not hold timeInitialize() open permanently — libnx opens 5-6 glue/time
    // IPC sessions that stay pinned across games/homebrew and can exhaust HOS's
    // global time session cap (0x4D59 / 0x64274) on sysmodule-heavy setups.
    // All daemon time calls use daemon::ScopedTimeSession on demand.
    g_timeReady = true;

    rc = setsysInitialize();
    g_setsysReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] setsysInitialize FAIL", 39);

    rc = setInitialize();
    g_setReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] setInitialize FAIL", 36);

    if (g_setsysReady) {
        SetSysFirmwareVersion fw = {};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro) | BIT(31));
    }

    rc = nsInitialize();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] nsInitialize FAIL", 35);
        diagAbortWithResult(rc);
    }
    g_nsReady = true;

    rc = ldrShellInitialize();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] ldrShellInitialize FAIL", 41);
        diagAbortWithResult(rc);
    }
    g_ldrShellReady = true;

    rc = accountInitialize(AccountServiceType_System);
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] accountInitialize FAIL", 40);
        diagAbortWithResult(rc);
    }
    g_accountReady = true;

    rc = nssuInitialize();
    g_nssuReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] nssuInitialize FAIL", 37);

    rc = avmInitialize();
    g_avmReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] avmInitialize FAIL", 36);

    rc = psmInitialize();
    g_psmReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] psmInitialize FAIL", 36);

    rc = lblInitialize();
    g_lblReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] lblInitialize FAIL", 36);

    rc = hidInitialize();
    g_hidReady = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        svcOutputDebugString("[SwitchU-daemon] hidInitialize FAIL", 36);
    else
        setupNpad();

    rc = fsdevMountSdmc();
    if (R_FAILED(rc)) {
        svcOutputDebugString("[SwitchU-daemon] fsdevMountSdmc FAIL", 37);
        svcSleepThread(100'000'000ULL);
        rc = fsdevMountSdmc();
    }

    // Shareable: keep daemon.log readable over FTP while the daemon runs.
    switchu::FileLog::open("daemon", /*shareable=*/true);
    switchu::FileLog::log("[daemon] __appInit complete (sd mount: 0x%X)", rc);

    // Manager cannot overwrite its own running NRO during an in-app update.
    // Promote the staged binary now that nothing holds the file lock. (When
    // SwitchU is disabled the Manager NRO itself promotes on next launch.)
    {
        // Keep promote logic inlined for the daemon binary (manager sources are
        // not linked here). Mirror projects/manager/src/ManagerNroPromote.cpp.
        namespace fs = std::filesystem;
        const fs::path live =
            "sdmc:/switch/SwitchU-Manager/SwitchU-Manager.nro";
        const fs::path pending =
            "sdmc:/switch/SwitchU-Manager/SwitchU-Manager.nro.new";
        std::error_code promoteEc;
        if (fs::is_regular_file(pending, promoteEc)) {
            const fs::path backup = live.string() + ".old";
            fs::remove(backup, promoteEc);
            promoteEc.clear();
            fs::rename(live, backup, promoteEc);
            promoteEc.clear();
            fs::rename(pending, live, promoteEc);
            if (promoteEc) {
                switchu::FileLog::log(
                    "[daemon] Manager NRO promote rename FAIL ec=%d — trying copy",
                    promoteEc.value());
                promoteEc.clear();
                fs::copy_file(pending, live,
                              fs::copy_options::overwrite_existing, promoteEc);
                if (!promoteEc)
                    fs::remove(pending, promoteEc);
            } else {
                fs::remove(backup, promoteEc);
            }
            // Ask Manager to tell the user to relaunch once so its version
            // string matches the promoted binary (running image is still old
            // until the next hbmenu open).
            promoteEc.clear();
            fs::create_directories("sdmc:/config/SwitchU", promoteEc);
            {
                std::ofstream flag("sdmc:/config/SwitchU/manager-relaunch-needed",
                                   std::ios::trunc);
                if (flag)
                    flag << "1\n";
            }
            fsdevCommitDevice("sdmc");
            switchu::FileLog::log("[daemon] Manager NRO promote done live=%s",
                                  live.string().c_str());
        }
    }
    switchu::FileLog::log("[daemon] services time=%d setsys=%d set=%d ns=%d ldr=%d account=%d nssu=%d avm=%d psm=%d lbl=%d hid=%d",
                          g_timeReady ? 1 : 0,
                          g_setsysReady ? 1 : 0,
                          g_setReady ? 1 : 0,
                          g_nsReady ? 1 : 0,
                          g_ldrShellReady ? 1 : 0,
                          g_accountReady ? 1 : 0,
                          g_nssuReady ? 1 : 0,
                          g_avmReady ? 1 : 0,
                          g_psmReady ? 1 : 0,
                          g_lblReady ? 1 : 0,
                          g_hidReady ? 1 : 0);

    svcOutputDebugString("[SwitchU-daemon] __appInit done", 31);
}

extern "C" void __appExit(void) {
    switchu::FileLog::log("[daemon] __appExit");
    switchu::FileLog::close();

    if (g_hidReady) hidExit();
    if (g_lblReady) lblExit();
    if (g_psmReady) psmExit();
    if (g_avmReady) avmExit();
    if (g_nssuReady) nssuExit();
    if (g_accountReady) accountExit();
    if (g_ldrShellReady) ldrShellExit();
    if (g_nsReady) nsExit();
    if (g_setReady) setExit();
    if (g_setsysReady) setsysExit();
    // time sessions are opened on-demand via daemon::ScopedTimeSession.

    appletExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}

static std::atomic<bool> g_running{true};
static std::atomic<bool> g_powerSequenceStarted{false};
static UEvent g_mainWakeEvent{};
static UEvent g_controlCacheWakeEvent{};

// Defined with the other workers further below.
static Result startTerminateWorker(uint64_t titleId);
static bool finishTerminateWorker();
static bool pushNotification(smi::MenuMessage msg,
                             uint64_t app_id = 0,
                             uint32_t payload = 0);
static std::atomic<bool> g_terminateWorkerBusy{false};
static std::atomic<bool> g_terminateWorkerDone{false};
// Close Software while the menu library applet is still live freezes AM on
// RequestExit — confirmed for homebrew forwarders (#161) and retail titles.
// Exit the menu first, terminate once the holder is gone, then AppletReturn
// (same order as replace-before-launch).
static bool g_pendingTerminateAfterMenuExit = false;
static uint64_t g_pendingTerminateAfterMenuExitTitle = 0;
// Active donor title ID overridden with nx-hbloader for Full-RAM hbmenu.
static uint64_t g_fullRamHomebrewDonorId = 0;

static void clearFullRamHomebrewEcs(const char* reason) {
    if (g_fullRamHomebrewDonorId == 0)
        return;
    const uint64_t donor = g_fullRamHomebrewDonorId;
    g_fullRamHomebrewDonorId = 0;
    const Result rc = daemon::unregisterExternalContent(donor);
    switchu::FileLog::log("[homebrew-fullram] clear ECS donor=0x%016lX reason=%s rc=0x%X",
                          donor, reason ? reason : "-", rc);
}
static Event g_generalChannelEvent{};
static bool g_generalChannelEventReady = false;
static std::atomic<bool> g_eventRefreshPending{false};
static std::atomic<bool> g_eventGcMountFailure{false};
static std::atomic<bool> g_batteryRefreshPending{true};
// Extra forced pushes after MenuReady so a notify that races the menu's first
// AppletStorage drain still lands (undock/redock was the only recovery before).
static int g_batteryReadyPushesLeft = 0;
// PSM events fire on plug/unplug, not every 1% drain. A slow heartbeat while
// HOME is up keeps the pill in sync without a per-frame query.
static uint64_t g_lastBatteryPollTick = 0;
static constexpr uint64_t kBatteryHeartbeatNs = 30ULL * 1'000'000'000ULL;
static std::atomic<Result> g_eventGcMountRc{0};
// Main-thread only: set on a GameCardMountFailure event, cleared once a forced
// catalog re-check has been queued (or after kGcMountRetryGiveUpNs).
static uint64_t g_gcMountRetryStartTick = 0;
static constexpr uint64_t kGcMountRetryDelayNs = 3'000'000'000ULL;
static constexpr uint64_t kGcMountRetryGiveUpNs = 20'000'000'000ULL;
static bool g_initialEventSkipped = false;
static int  g_eventPollCountdown  = 0;
static int  g_eventPollsRemaining = 0;
// Polling application views touches enough NS state to stutter the menu. Keep
// the settling window, but spread a small number of probes over twelve seconds
// instead of hammering it fifty times in ten seconds.
static constexpr int kViewPollIntervalTicks = 200;
static constexpr int kViewPollAttempts = 6;
static int  g_menuRelaunchCooldown = 0;
static int  g_menuFastExitCount = 0;
// MenuReady for the current Album holder session. Used to detect BadGfxInit /
// early aborts that exit before the menu can talk to the daemon.
static bool g_menuReadyThisSession = false;
static bool g_webClockSyncedThisBoot = false;
static int  g_menuGfxRelaunchTries = 0;
static int  g_menuGfxRelaunchDelay = 0;
static bool g_menuGfxRelaunchPending = false;
// After a gfx relaunch, Album can stay "active" without MenuReady (black zombie).
// Watchdog tears it down so we do not forward HOME forever into a dead holder.
static bool g_menuGfxAwaitingReady = false;
static int  g_menuGfxReadyWatchdog = 0;
// Soft auto-retry is only for early exits WITHOUT a sticky gfx_fail marker.
// A probe fail (viInitialize 0xF601) means vi is already wounded - auto-relaunch
// was seen to hang then cascade into vi/omm. Hung MenuReady watchdog also never
// schedules another open.
static constexpr int kMenuGfxRelaunchMaxTries = 1;
static constexpr int kMenuGfxRelaunchDelayTicksTry1 = 300; // ~3000ms before sole retry
static constexpr int kMenuGfxReadyWatchdogTicks = 350; // ~3.5s awaiting MenuReady
static constexpr uint64_t kMenuGfxWatchdogTerminateNs = 2'000'000'000ULL;
// Early-exit window for soft retry when last_gfx_fail.txt is missing.
static constexpr uint64_t kMenuEarlyExitNs = 10'000'000'000ULL;
// Happy-path settle before Album launch. Idle stays snappy; suspended titles
// get a short vi/layer quiet window. Longer settle is only on soft retry.
static constexpr uint64_t kHomeMenuSettleNsIdle = 80'000'000ULL;        // ~80ms
// Was a fixed 300ms: with ChangeIntoForeground already in hand it is pure
// latency on every HOME press. 100ms default; sdmc:/config/SwitchU/home_settle_ms
// (plain integer, 0-1000) overrides it so the value can be A/B tested on device
// without a rebuild. A bad value only costs the existing gfx-fail relaunch path.
static constexpr uint64_t kHomeMenuSettleNsSuspendedDefault = 100'000'000ULL;
static constexpr const char* kHomeSettleOverridePath = "sdmc:/config/SwitchU/home_settle_ms";
static uint64_t g_homeMenuSettleNsSuspended = kHomeMenuSettleNsSuspendedDefault;
static constexpr uint64_t kHomeMenuGfxFailSettleNs = 2'500'000'000ULL; // 2.5s before sole relaunch
// HOME asked for the foreground but AE never sent ChangeIntoForeground (it
// already arrived just before the request, e.g. right at an app launch). Past
// this, launch the menu anyway instead of ignoring every later HOME.
static constexpr uint64_t kHomeForegroundHandoffDeadlineNs = 2'000'000'000ULL; // 2s
static constexpr const char* kLastGfxFailPath = "sdmc:/config/SwitchU/last_gfx_fail.txt";
static uint64_t g_lastMenuLaunchTick = 0;
static uint64_t g_lastMenuLaunchSuspended = 0;
static const char* g_lastMenuLaunchSource = "unknown";
static s32      g_lastRecordCount = 0;
static uint64_t g_lastRecordTids[1024] = {};
static uint32_t g_lastViewFlags[1024]  = {};
static uint64_t g_lastRecordUpdated[1024] = {};
static uint16_t g_lastRecordMeta[1024] = {};
static bool     g_lastRecordSnapshotValid = false;
static bool     g_viewsFlagChangedSinceCatalog = false;

static inline uint16_t packRecordMeta(const switchu::ns::ExtApplicationRecord& r) {
    return static_cast<uint16_t>((static_cast<uint16_t>(r.last_event) << 8) | r.attributes);
}

static constexpr s32 kMaxTrackedApplicationRecords = 1024;
static constexpr s32 kApplicationRecordChunkCount = 30;

struct DaemonAppCatalogEntry {
    uint64_t titleId = 0;
    uint32_t viewFlags = 0;
    bool startupUserKnown = false;
    uint8_t startupUserAccount = 1;
    uint8_t startupUserAccountOption = 0;
    std::string name;
};

static std::vector<DaemonAppCatalogEntry> g_appCatalog;
static std::atomic<bool> g_appCatalogRefreshPending{false};
// Boot: when applist.bin from the previous session is on the SD card the menu
// can launch immediately from it, and the (multi-second on a cold boot)
// rebuild runs after MenuReady instead of in front of the menu launch. The
// deferred rebuild pushes AppRecordsChanged only if the bytes actually differ
// from the file the menu already loaded.
static bool g_bootCatalogRebuildPending = false;
// The menu's boot-time SetLockScreen push blocks until the daemon answers. A
// rebuild that starts right at MenuReady held that answer for ~4s and kept the
// first frame grey, so wait for it (or a 15s safety timeout) before rebuilding.
static bool g_bootLockScreenSeen = false;
// Same stall on every HOME return: a record-event rebuild that starts right at
// MenuReady (~200ms hold) was holding the menu's SetLockScreen answer for
// ~650ms (logged push=673ms, first frame 2.0s vs 1.3s). Keep rebuilds off
// until the menu has had its SetLockScreen answered, capped at 3s.
static uint64_t g_menuReadyTick = 0;
static uint64_t g_menuLockScreenTick = 0;
static constexpr uint64_t kMenuInitSettleMaxNs = 3'000'000'000ULL;
static uint64_t g_bootCatalogScheduledTick = 0;
static constexpr uint64_t kBootRebuildMaxWaitNs = 15'000'000'000ULL;
// A catalogue rebuild can complete while a full-application homebrew owns the
// foreground and the menu process is absent. Preserve that edge so the freshly
// relaunched menu receives one coalesced refresh instead of keeping a stale
// catalogue until the daemon is restarted.
static std::atomic<bool> g_catalogChangedWhileMenuAway{false};
static uint64_t g_catalogHoldStartTick = 0;
static uint64_t g_catalogHoldNs = 0;
static constexpr uint64_t kCatalogHoldAfterHomeNs = 2'000'000'000ULL;
static constexpr uint64_t kCatalogHoldAfterMenuLaunchNs = 800'000'000ULL;
static constexpr uint64_t kCatalogHoldAfterMenuReadyNs = 200'000'000ULL;
// Close Software / homebrew Exit: menu soft-lands while ns/SD catalog work
// would otherwise hitch navigation. Hold longer than HOME (game still resident
// there; here the title just died and FS is often busiest).
static constexpr uint64_t kCatalogHoldAfterAppExitNs = 5'000'000'000ULL;
static constexpr const char* kAppCatalogPath = "sdmc:/config/SwitchU/applist.bin";
static constexpr const char* kAppCatalogTmpPath = "sdmc:/config/SwitchU/applist.tmp";
static constexpr const char* kAppCatalogBackupPath = "sdmc:/config/SwitchU/applist.bak";
static std::mutex g_controlCacheQueueMutex;
static std::vector<uint64_t> g_controlCacheQueue;
static std::atomic<bool> g_controlCacheRefreshPending{false};
static std::atomic<uint64_t> g_controlCacheHoldStartTick{0};
static constexpr uint64_t kControlCacheCoalesceNs = 600'000'000ULL;

static daemon::SystemActionQueue g_actionQueue;
static smi::OperationOutcome g_lastOperationFailure{};
static bool g_foregroundAppletActive = false;
static bool g_pendingForegroundAppletHome = false;
static bool g_pendingHomeMenuLaunch = false;
static const char* g_pendingHomeMenuSource = nullptr;
static uint64_t g_pendingHomeMenuStartedAt = 0;
// MainMenu for HOME; LockScreen when waking with Lock enabled + suspended game.
static smi::MenuStartMode g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
// Non-zero when mode is LockScreen (menu startLocked belt).
static uint8_t g_pendingHomeMenuLockWake = 0;
static uint8_t g_lastBatteryPercent = 0xFF;
static PsmChargerType g_lastChargerType = (PsmChargerType)0xFF;

static bool shouldDeferViewPolling() {
    // Hold off views/catalog while a HOME handoff is in flight — once the game
    // yields FG, shouldDefer would otherwise go false and a ~1.6s rebuild can
    // starve ChangeIntoForeground (AUDIT-SWITCHU-PERF #1).
    if (g_pendingHomeMenuLaunch)
        return true;
    // Never stall the daemon main thread while SwitchU menu is still booting
    // (delays MenuReady and stretches return/leave-splash on large libraries).
    if (daemon::menu_la::isActive() && !g_menuReadyThisSession)
        return true;
    return daemon::app::isRunning() &&
           daemon::app::hasForeground() &&
           !daemon::menu_la::isActive() &&
           !g_foregroundAppletActive;
}

// Catalog rebuild is ~1–2s of SD meta reads. Never overlap it with menu init:
// the 2s post-launch hold expires before MenuReady, which was starving first
// frame after #1 deferred the rebuild into the HOME return path.
static bool shouldDeferCatalogRebuild() {
    if (shouldDeferViewPolling())
        return true;
    // Close Software / HOME soft-land: never overlap a catalog rebuild with an
    // active TerminateApplication worker.
    if (g_terminateWorkerBusy.load(std::memory_order_acquire))
        return true;
    if (daemon::menu_la::isActive() && !g_menuReadyThisSession)
        return true;
    if (daemon::menu_la::isActive() && g_menuReadyThisSession &&
        g_menuLockScreenTick < g_menuReadyTick &&
        armTicksToNs(armGetSystemTick() - g_menuReadyTick) < kMenuInitSettleMaxNs)
        return true;
    return false;
}

static uint64_t elapsedNsSince(uint64_t startTick) {
    return armTicksToNs(armGetSystemTick() - startTick);
}

static unsigned long tickMsNow() {
    return static_cast<unsigned long>(armTicksToNs(armGetSystemTick()) / 1'000'000ULL);
}

static unsigned long elapsedMsSince(uint64_t startTick) {
    return static_cast<unsigned long>(elapsedNsSince(startTick) / 1'000'000ULL);
}

static uint64_t catalogHoldRemainingNs() {
    if (g_catalogHoldStartTick == 0)
        return 0;
    const uint64_t elapsed = elapsedNsSince(g_catalogHoldStartTick);
    return elapsed >= g_catalogHoldNs ? 0 : g_catalogHoldNs - elapsed;
}

static void armCatalogHold(uint64_t holdNs) {
    g_catalogHoldStartTick = armGetSystemTick();
    g_catalogHoldNs = holdNs;
}

static void shortenCatalogHold(uint64_t holdNs) {
    if (catalogHoldRemainingNs() > holdNs)
        armCatalogHold(holdNs);
}

static void clearCatalogHold() {
    g_catalogHoldStartTick = 0;
    g_catalogHoldNs = 0;
}

static bool controlCacheHoldActive() {
    const uint64_t startTick = g_controlCacheHoldStartTick.load();
    return startTick != 0 && elapsedNsSince(startTick) < kControlCacheCoalesceNs;
}

static bool listApplicationRecords(std::vector<switchu::ns::ExtApplicationRecord>& records,
                                   const char* tag) {
    records.clear();

    switchu::ns::ExtApplicationRecord chunk[kApplicationRecordChunkCount] = {};
    s32 offset = 0;
    while (offset < kMaxTrackedApplicationRecords) {
        s32 readCount = 0;
        Result rc = nsListApplicationRecord(
            reinterpret_cast<NsApplicationRecord*>(chunk),
            kApplicationRecordChunkCount,
            offset,
            &readCount);
        if (R_FAILED(rc)) {
            switchu::FileLog::log("[%s] nsListApplicationRecord FAIL: 0x%X offset=%d",
                                  tag, rc, offset);
            records.clear();
            return false;
        }
        if (readCount <= 0)
            break;

        const s32 remaining = kMaxTrackedApplicationRecords - offset;
        const s32 appendCount = readCount > remaining ? remaining : readCount;
        records.insert(records.end(), chunk, chunk + appendCount);
        offset += readCount;

        if (readCount < kApplicationRecordChunkCount)
            break;
    }

    std::sort(records.begin(), records.end(),
              [](const switchu::ns::ExtApplicationRecord& a,
                 const switchu::ns::ExtApplicationRecord& b) {
                  return a.id < b.id;
              });
    return true;
}

static bool queryApplicationViews(const std::vector<switchu::ns::ExtApplicationRecord>& records,
                                  std::vector<switchu::ns::ExtApplicationView>& views,
                                  const char* tag) {
    views.clear();
    if (records.empty())
        return true;

    std::vector<uint64_t> tids(records.size());
    for (size_t i = 0; i < records.size(); ++i)
        tids[i] = records[i].id;

    views.resize(records.size());
    Result rc = switchu::ns::queryApplicationViews(
        tids.data(),
        static_cast<int>(tids.size()),
        views.data());
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[%s] queryApplicationViews FAIL: 0x%X", tag, rc);
        std::fill(views.begin(), views.end(), switchu::ns::ExtApplicationView{});
        return false;
    }

    return true;
}

// In-RAM copy of the on-disk control-cache .meta files that the catalog needs
// (display name + startup-user policy). A rebuild used to open one .meta file
// per installed title (plus a second open for the hasMeta() check) on the
// daemon's single main thread: ~1.6-2 s for ~175 titles, long enough to starve
// the HOME handshake and to fight the menu for the SD card. Only successful
// reads are cached; the control-cache worker only writes a title's .meta when
// none exists, so a positive entry never goes stale except on uninstall (see
// invalidateControlMeta in purgeRemovedControlCache).
struct CachedControlMeta {
    bool present = false;
    uint8_t startupUserAccount = 1;
    uint8_t startupUserAccountOption = 0;
    std::string name;
};
static std::mutex g_controlMetaCacheMutex;
static std::unordered_map<uint64_t, CachedControlMeta> g_controlMetaCache;

static CachedControlMeta lookupControlMeta(uint64_t titleId) {
    {
        std::lock_guard<std::mutex> lock(g_controlMetaCacheMutex);
        const auto it = g_controlMetaCache.find(titleId);
        if (it != g_controlMetaCache.end())
            return it->second;
    }

    CachedControlMeta out;
    switchu::control_cache::Meta meta{};
    if (!switchu::control_cache::readMeta(titleId, meta))
        return out;

    out.present = true;
    out.startupUserAccount = meta.startup_user_account;
    out.startupUserAccountOption = meta.startup_user_account_option;
    const std::size_t nameLength = strnlen(meta.name, sizeof(meta.name));
    if (nameLength > 0 &&
        switchu::control_cache::isValidUtf8(meta.name, nameLength + 1)) {
        out.name.assign(meta.name, nameLength);
    }

    std::lock_guard<std::mutex> lock(g_controlMetaCacheMutex);
    g_controlMetaCache[titleId] = out;
    return out;
}

static void invalidateControlMeta(uint64_t titleId) {
    std::lock_guard<std::mutex> lock(g_controlMetaCacheMutex);
    g_controlMetaCache.erase(titleId);
}

static void enqueueControlCacheRecords(const std::vector<switchu::ns::ExtApplicationRecord>& records) {
    bool queued = false;
    std::lock_guard<std::mutex> lock(g_controlCacheQueueMutex);
    for (const auto& record : records) {
        if (record.id == 0 || lookupControlMeta(record.id).present)
            continue;
        if (std::find(g_controlCacheQueue.begin(), g_controlCacheQueue.end(), record.id) ==
            g_controlCacheQueue.end()) {
            g_controlCacheQueue.push_back(record.id);
            queued = true;
        }
    }
    if (queued)
        ueventSignal(&g_controlCacheWakeEvent);
}

static bool popControlCacheTitle(uint64_t& outTitleId) {
    std::lock_guard<std::mutex> lock(g_controlCacheQueueMutex);
    if (g_controlCacheQueue.empty())
        return false;

    outTitleId = g_controlCacheQueue.front();
    g_controlCacheQueue.erase(g_controlCacheQueue.begin());
    return true;
}

// Last catalog bytes successfully published to kAppCatalogPath. Record-update
// events fire on every game launch/close (play-time bookkeeping) without any
// title or name changing, so most rebuilds produce byte-identical output.
static std::string g_lastCatalogBytes;
static bool g_lastCatalogBytesValid = false;

static std::string serializeAppCatalog() {
    std::string out;
    out.reserve(sizeof(uint32_t) + g_appCatalog.size() * (sizeof(smi::AppEntryHeader) + 48));
    const uint32_t count = static_cast<uint32_t>(g_appCatalog.size());
    out.append(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const auto& ent : g_appCatalog) {
        smi::AppEntryHeader eh{};
        eh.title_id = ent.titleId;
        eh.name_len = static_cast<uint32_t>(ent.name.size());
        eh.icon_data_len = 0;
        eh.view_flags = ent.viewFlags;
        eh.startup_user_account = ent.startupUserAccount;
        eh.startup_user_account_option = ent.startupUserAccountOption;
        eh.startup_user_known = ent.startupUserKnown ? 1 : 0;
        out.append(reinterpret_cast<const char*>(&eh), sizeof(eh));
        if (eh.name_len > 0)
            out.append(ent.name.data(), eh.name_len);
    }
    return out;
}

static bool writeAppCatalogFile(bool* outSkipped = nullptr) {
    if (outSkipped)
        *outSkipped = false;

    std::error_code fsEc;
    const std::string bytes = serializeAppCatalog();
    if (g_lastCatalogBytesValid && bytes == g_lastCatalogBytes &&
        std::filesystem::exists(kAppCatalogPath, fsEc)) {
        if (outSkipped)
            *outSkipped = true;
        return true;
    }
    fsEc.clear();

    std::filesystem::create_directory("sdmc:/config", fsEc);
    fsEc.clear();
    std::filesystem::create_directory("sdmc:/config/SwitchU", fsEc);

    std::ofstream f(kAppCatalogTmpPath, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        switchu::FileLog::log("[catalog] fopen tmp FAIL");
        return false;
    }

    bool ok = static_cast<bool>(f.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));

    f.close();
    ok = ok && static_cast<bool>(f);
    if (!ok) {
        fsEc.clear();
        std::filesystem::remove(kAppCatalogTmpPath, fsEc);
        switchu::FileLog::log("[catalog] write FAIL");
        return false;
    }

    // FAT does not guarantee replace-existing rename semantics. Keep the last
    // complete catalog until the new file is in place so a power loss never
    // leaves the menu with only a truncated/absent catalog.
    fsEc.clear();
    std::filesystem::remove(kAppCatalogBackupPath, fsEc);
    fsEc.clear();
    if (std::filesystem::exists(kAppCatalogPath, fsEc)) {
        fsEc.clear();
        std::filesystem::rename(kAppCatalogPath, kAppCatalogBackupPath, fsEc);
        if (fsEc) {
            std::filesystem::remove(kAppCatalogTmpPath, fsEc);
            switchu::FileLog::log("[catalog] backup rename FAIL");
            return false;
        }
    }

    fsEc.clear();
    std::filesystem::rename(kAppCatalogTmpPath, kAppCatalogPath, fsEc);
    if (fsEc) {
        std::error_code restoreEc;
        if (std::filesystem::exists(kAppCatalogBackupPath, restoreEc)) {
            restoreEc.clear();
            std::filesystem::rename(kAppCatalogBackupPath, kAppCatalogPath, restoreEc);
        }
        fsEc.clear();
        std::filesystem::remove(kAppCatalogTmpPath, fsEc);
        switchu::FileLog::log("[catalog] commit rename FAIL restore=%d",
                              restoreEc ? 0 : 1);
        return false;
    }

    fsEc.clear();
    std::filesystem::remove(kAppCatalogBackupPath, fsEc);
    g_lastCatalogBytes = bytes;
    g_lastCatalogBytesValid = true;
    return true;
}

// Boot fast path: treat the applist.bin left by the previous session as the
// catalog the menu is about to read, and remember its bytes so the deferred
// rebuild can tell whether anything really changed.
// Seeded view_flags from applist.bin on warm boot so boot-deferred catalog
// rebuilds can reuse cached flags for unchanged titles instead of stalling for
// minutes running queryApplicationViews on 500+ titles.
static std::mutex g_seededViewFlagsMutex;
static std::unordered_map<uint64_t, uint32_t> g_seededViewFlags;

static bool seedCatalogFromDisk() {
    std::ifstream f(kAppCatalogPath, std::ios::binary | std::ios::ate);
    if (!f.is_open())
        return false;
    const std::streamoff size = f.tellg();
    // Header is a u32 count; entries are >= sizeof(AppEntryHeader) each.
    if (size < static_cast<std::streamoff>(sizeof(uint32_t)) ||
        size > 8 * 1024 * 1024)
        return false;
    f.seekg(0, std::ios::beg);
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!f.read(bytes.data(), size))
        return false;
    uint32_t count = 0;
    std::memcpy(&count, bytes.data(), sizeof(count));
    if (count == 0 ||
        bytes.size() < sizeof(count) + static_cast<size_t>(count) * sizeof(smi::AppEntryHeader))
        return false;
    // Also seed the in-RAM meta cache from the same file so the deferred
    // rebuild does not reopen ~170 .meta files on a cold SD. applist.bin was
    // itself built from those .meta files (name + startup-user policy). Spot
    // check that the control cache still exists first, otherwise (cache wiped
    // by hand) fall back to the normal path that regenerates it.
    struct SeedEntry { uint64_t tid; CachedControlMeta meta; };
    std::vector<SeedEntry> seeds;
    seeds.reserve(count);
    std::unordered_map<uint64_t, uint32_t> seededViews;
    seededViews.reserve(static_cast<size_t>(count) * 2 + 1);
    size_t pos = sizeof(count);
    for (uint32_t i = 0; i < count; ++i) {
        smi::AppEntryHeader eh{};
        if (pos + sizeof(eh) > bytes.size())
            break;
        std::memcpy(&eh, bytes.data() + pos, sizeof(eh));
        pos += sizeof(eh);
        const size_t payload = static_cast<size_t>(eh.name_len) + eh.icon_data_len;
        if (pos + payload > bytes.size())
            break;
        if (eh.title_id != 0)
            seededViews[eh.title_id] = eh.view_flags;
        if (eh.title_id != 0 && eh.startup_user_known != 0) {
            SeedEntry s;
            s.tid = eh.title_id;
            s.meta.present = true;
            s.meta.startupUserAccount = eh.startup_user_account;
            s.meta.startupUserAccountOption = eh.startup_user_account_option;
            char fallbackName[17] = {};
            std::snprintf(fallbackName, sizeof(fallbackName), "%016lX",
                          static_cast<unsigned long>(eh.title_id));
            std::string name(bytes.data() + pos, eh.name_len);
            if (name != fallbackName)
                s.meta.name = std::move(name);
            seeds.push_back(std::move(s));
        }
        pos += payload;
    }
    if (!seeds.empty() && switchu::control_cache::hasMeta(seeds.front().tid) &&
        switchu::control_cache::hasMeta(seeds.back().tid)) {
        std::lock_guard<std::mutex> lock(g_controlMetaCacheMutex);
        for (auto& s : seeds)
            g_controlMetaCache[s.tid] = std::move(s.meta);
        switchu::FileLog::log("[catalog] seeded %u meta entries from applist.bin",
                              static_cast<unsigned>(seeds.size()));
    }

    {
        std::lock_guard<std::mutex> lock(g_seededViewFlagsMutex);
        g_seededViewFlags = std::move(seededViews);
    }

    g_lastCatalogBytes = std::move(bytes);
    g_lastCatalogBytesValid = true;
    return true;
}

static void queryApplicationViewsBootSeeded(
    const std::vector<switchu::ns::ExtApplicationRecord>& records,
    std::vector<switchu::ns::ExtApplicationView>& outViews) {
    std::unordered_map<uint64_t, uint32_t> seeded;
    {
        std::lock_guard<std::mutex> lock(g_seededViewFlagsMutex);
        seeded.swap(g_seededViewFlags);
    }
    if (seeded.empty()) {
        queryApplicationViews(records, outViews, "catalog");
        return;
    }

    outViews.assign(records.size(), switchu::ns::ExtApplicationView{});
    std::vector<switchu::ns::ExtApplicationRecord> deltaRecords;
    std::vector<size_t> deltaIndices;
    size_t reused = 0;

    for (size_t i = 0; i < records.size(); ++i) {
        const auto it = seeded.find(records[i].id);
        if (it != seeded.end()) {
            const uint32_t flags = it->second;
            const bool isDownloading =
                switchu::ns::viewHasFlag(flags, switchu::ns::AppViewFlag_IsDownloading);
            const bool isGameCard =
                switchu::ns::viewHasFlag(flags, switchu::ns::AppViewFlag_IsGameCard);
            if (!isDownloading && !isGameCard) {
                outViews[i].flags = flags;
                ++reused;
                continue;
            }
        }
        deltaRecords.push_back(records[i]);
        deltaIndices.push_back(i);
    }

    if (!deltaRecords.empty()) {
        std::vector<switchu::ns::ExtApplicationView> deltaViews;
        if (queryApplicationViews(deltaRecords, deltaViews, "catalog-boot-delta")) {
            for (size_t k = 0; k < deltaRecords.size() && k < deltaViews.size(); ++k)
                outViews[deltaIndices[k]] = deltaViews[k];
        }
    }

    switchu::FileLog::log(
        "[catalog] boot-deferred reused %zu cached view(s), queried %zu delta",
        reused, deltaRecords.size());
}

// Last-known per-title state from the previous published catalog. Lets a
// record-event rebuild reuse NS view flags for titles whose record stamp and
// flags are unchanged, instead of re-querying all ~170 titles (6s cold).
struct KnownViewState {
    uint32_t flags = 0;
    uint64_t updated = 0;
    uint16_t meta = 0;
};

// Record-event rebuilds: reuse last-known flags for titles whose record stamp
// (last_updated / packed meta) is unchanged and which are neither gamecard nor
// downloading. Only new/changed/gamecard/downloading titles hit ns.
static void queryApplicationViewsDelta(
    const std::vector<switchu::ns::ExtApplicationRecord>& records,
    std::vector<switchu::ns::ExtApplicationView>& outViews,
    const std::unordered_map<uint64_t, KnownViewState>& known) {
    if (known.empty()) {
        queryApplicationViews(records, outViews, "catalog");
        return;
    }

    outViews.assign(records.size(), switchu::ns::ExtApplicationView{});
    std::vector<switchu::ns::ExtApplicationRecord> deltaRecords;
    std::vector<size_t> deltaIndices;
    size_t reused = 0;

    for (size_t i = 0; i < records.size(); ++i) {
        const auto it = known.find(records[i].id);
        if (it != known.end()) {
            const KnownViewState& k = it->second;
            const bool changed = records[i].last_updated != k.updated ||
                                 packRecordMeta(records[i]) != k.meta;
            const bool isDownloading =
                switchu::ns::viewHasFlag(k.flags, switchu::ns::AppViewFlag_IsDownloading);
            const bool isGameCard =
                switchu::ns::viewHasFlag(k.flags, switchu::ns::AppViewFlag_IsGameCard);
            if (!changed && !isDownloading && !isGameCard) {
                outViews[i].flags = k.flags;
                ++reused;
                continue;
            }
        }
        deltaRecords.push_back(records[i]);
        deltaIndices.push_back(i);
    }

    if (!deltaRecords.empty()) {
        std::vector<switchu::ns::ExtApplicationView> deltaViews;
        const bool ok = queryApplicationViews(deltaRecords, deltaViews, "catalog-delta");
        for (size_t k = 0; k < deltaRecords.size(); ++k) {
            const size_t idx = deltaIndices[k];
            if (ok && k < deltaViews.size()) {
                outViews[idx] = deltaViews[k];
            } else {
                // Query failed: keep last-known flags rather than publishing 0.
                const auto it = known.find(deltaRecords[k].id);
                if (it != known.end())
                    outViews[idx].flags = it->second.flags;
            }
        }
    }

    switchu::FileLog::log(
        "[catalog] delta reused %zu cached view(s), queried %zu delta",
        reused, deltaRecords.size());
}

static void loadHomeSettleOverride() {
    std::ifstream f(kHomeSettleOverridePath);
    if (!f.is_open())
        return;
    long ms = -1;
    f >> ms;
    if (ms < 0 || ms > 1000) {
        switchu::FileLog::log("[settle] ignoring invalid %s", kHomeSettleOverridePath);
        return;
    }
    g_homeMenuSettleNsSuspended = static_cast<uint64_t>(ms) * 1'000'000ULL;
    switchu::FileLog::log("[settle] suspended-title HOME settle override=%ldms", ms);
}

static void purgeRemovedControlCache(
    const std::vector<switchu::ns::ExtApplicationRecord>& records) {
    if (g_lastRecordCount <= 0)
        return;

    int purged = 0;
    for (s32 i = 0; i < g_lastRecordCount && i < kMaxTrackedApplicationRecords; ++i) {
        const uint64_t tid = g_lastRecordTids[i];
        if (tid == 0)
            continue;

        bool stillInstalled = false;
        for (const auto& record : records) {
            if (record.id == tid) {
                stillInstalled = true;
                break;
            }
        }
        if (stillInstalled)
            continue;

        invalidateControlMeta(tid);
        if (switchu::control_cache::remove(tid))
            ++purged;
    }

    if (purged > 0)
        switchu::FileLog::log("[control-cache] purged %d stale title(s) after uninstall",
                              purged);
}

// A rebuild is: list records + cache bookkeeping (fast), query the per-title
// application views through ns (1.4s warm, 7.5s on a cold boot for ~170
// titles), then resolve names/flags and publish applist.bin. All ns work used
// to run on the daemon main thread (and later only views moved off); listing
// records can also stall and freeze SMI / Close Software, so the async path
// keeps both list + views on the worker (see startAsyncCatalogRebuild).
struct CatalogRebuildCtx {
    const char* reason = "?";
    uint64_t startedAt = 0;
    unsigned long recordsDoneMs = 0;
    unsigned long metaLoadDoneMs = 0;
    unsigned long viewsDoneMs = 0;
    std::vector<switchu::ns::ExtApplicationRecord> records;
    std::vector<switchu::ns::ExtApplicationView> views;
    std::unordered_map<uint64_t, KnownViewState> knownViews;
};

// Shared catalog bookkeeping that must stay on the main thread (touches
// g_lastRecordTids / control-cache invalidation used by finishCatalogRebuild).
static void applyCatalogRebuildBookkeeping(CatalogRebuildCtx& ctx) {
    purgeRemovedControlCache(ctx.records);
    enqueueControlCacheRecords(ctx.records);
    ctx.metaLoadDoneMs = elapsedMsSince(ctx.startedAt);
}

static bool beginCatalogRebuild(const char* reason, CatalogRebuildCtx& ctx) {
    ctx.reason = reason ? reason : "?";
    ctx.startedAt = armGetSystemTick();
    switchu::FileLog::log("[catalog] rebuild start reason=%s tick_ms=%lu",
                          ctx.reason, tickMsNow());
    if (!listApplicationRecords(ctx.records, "catalog")) {
        switchu::FileLog::log("[catalog] rebuild abort reason=%s list_failed duration_ms=%lu",
                              ctx.reason, elapsedMsSince(ctx.startedAt));
        return false;
    }
    ctx.recordsDoneMs = elapsedMsSince(ctx.startedAt);
    applyCatalogRebuildBookkeeping(ctx);
    return true;
}

static bool finishCatalogRebuild(CatalogRebuildCtx& ctx, bool* outChanged) {
    const char* reason = ctx.reason;
    const uint64_t rebuildStartedAt = ctx.startedAt;
    const unsigned long recordsDoneMs = ctx.recordsDoneMs;
    const unsigned long metaLoadDoneMs = ctx.metaLoadDoneMs;
    const unsigned long listViewsDoneMs = ctx.viewsDoneMs;
    const auto& records = ctx.records;
    const auto& views = ctx.views;
    const s32 count = static_cast<s32>(records.size());
    g_appCatalog.clear();
    g_appCatalog.reserve(count);

    // Resolve display name and startup-user policy here, on the daemon, so the
    // menu can build its grid straight from applist.bin. Otherwise every menu
    // cold start reopens one .meta file per installed title.
    for (s32 i = 0; i < count; ++i) {
        const uint64_t tid = records[i].id;
        DaemonAppCatalogEntry ent;
        ent.titleId = tid;
        ent.viewFlags = views[i].flags;
        char fallbackName[17] = {};
        std::snprintf(fallbackName, sizeof(fallbackName), "%016lX",
                      static_cast<unsigned long>(tid));
        ent.name = fallbackName;

        const CachedControlMeta meta = lookupControlMeta(tid);
        if (meta.present) {
            if (!meta.name.empty())
                ent.name = meta.name;
            ent.startupUserAccount = meta.startupUserAccount;
            ent.startupUserAccountOption = meta.startupUserAccountOption;
            ent.startupUserKnown = true;
        }
        g_appCatalog.push_back(std::move(ent));
    }
    const unsigned long metaDoneMs = elapsedMsSince(rebuildStartedAt);

    const s32 prevCount = g_lastRecordCount;
    bool changed = prevCount != count;
    if (!changed) {
        for (s32 i = 0; i < count; ++i) {
            if (g_lastRecordTids[i] != records[i].id) {
                changed = true;
                break;
            }
        }
    }
    // Build previous flags lookup so view-flag transitions (e.g. gamecard
    // insert/eject) are pushed to the active menu instead of silently
    // overwritten before sendViewFlagsUpdates() can diff them (#252).
    std::unordered_map<uint64_t, uint32_t> prevFlagsMap;
    if (g_lastRecordSnapshotValid && prevCount > 0) {
        prevFlagsMap.reserve(static_cast<std::size_t>(prevCount) * 2 + 1);
        for (s32 j = 0; j < prevCount; ++j)
            prevFlagsMap[g_lastRecordTids[j]] = g_lastViewFlags[j];
    }

    g_lastRecordCount = count;
    int pushedFlags = 0;
    for (s32 i = 0; i < count; ++i) {
        g_lastRecordTids[i] = records[i].id;
        g_lastViewFlags[i] = views[i].flags;
        g_lastRecordUpdated[i] = records[i].last_updated;
        g_lastRecordMeta[i] = packRecordMeta(records[i]);
        if (!changed && !prevFlagsMap.empty()) {
            const auto it = prevFlagsMap.find(records[i].id);
            if (it != prevFlagsMap.end() && it->second != views[i].flags) {
                if (daemon::menu_la::isActive()) {
                    pushNotification(smi::MenuMessage::AppViewFlagsUpdate,
                                     records[i].id, views[i].flags);
                    ++pushedFlags;
                }
            }
        }
    }
    if (pushedFlags > 0) {
        switchu::FileLog::log("[catalog] pushed %d view-flag update(s) during rebuild",
                              pushedFlags);
    }
    for (s32 i = count; i < prevCount && i < kMaxTrackedApplicationRecords; ++i) {
        g_lastRecordTids[i] = 0;
        g_lastViewFlags[i] = 0;
        g_lastRecordUpdated[i] = 0;
        g_lastRecordMeta[i] = 0;
    }
    g_lastRecordSnapshotValid = (count > 0);
    g_viewsFlagChangedSinceCatalog = false;

    bool writeSkipped = false;
    const bool ok = writeAppCatalogFile(&writeSkipped);
    // Deferred boot rebuild: there is no previous in-RAM record list to diff
    // against, so "changed" means "applist.bin differs from what the menu read".
    if (reason && std::strcmp(reason, "boot-deferred") == 0)
        changed = ok && !writeSkipped;
    switchu::FileLog::log(
        "[catalog] rebuilt %d/%d apps reason=%s write=%d skipped=%d changed=%d "
        "duration_ms=%lu records_ms=%lu meta_load_ms=%lu list_views_ms=%lu "
        "meta_done_ms=%lu tick_ms=%lu",
        (int)g_appCatalog.size(), (int)count, reason ? reason : "?", ok ? 1 : 0,
        writeSkipped ? 1 : 0, changed ? 1 : 0, elapsedMsSince(rebuildStartedAt),
        recordsDoneMs, metaLoadDoneMs, listViewsDoneMs, metaDoneMs, tickMsNow());
    g_appCatalog.clear();
    g_appCatalog.shrink_to_fit();
    if (outChanged)
        *outChanged = changed;
    return ok;
}

// Synchronous rebuild (first-install boot, or when the worker is unavailable).
static bool rebuildAppCatalog(const char* reason, bool* outChanged = nullptr) {
    CatalogRebuildCtx ctx;
    if (!beginCatalogRebuild(reason, ctx))
        return false;
    if (reason && std::strcmp(reason, "boot-deferred") == 0)
        queryApplicationViewsBootSeeded(ctx.records, ctx.views);
    else
        queryApplicationViews(ctx.records, ctx.views, "catalog");
    ctx.viewsDoneMs = elapsedMsSince(ctx.startedAt);
    return finishCatalogRebuild(ctx, outChanged);
}

static CatalogRebuildCtx g_asyncCatalog;
static std::atomic<bool> g_asyncCatalogInFlight{false}; // posted .. finished
static std::atomic<bool> g_asyncCatalogDone{false};     // worker -> main handoff
static std::atomic<bool> g_asyncCatalogFailed{false};   // worker list/views failed
static std::atomic<bool> g_catalogViewsRunning{false};
static bool g_catalogViewsStarted = false;
static UEvent g_catalogViewsWakeEvent{};

// Main thread: queue only — ns list + views run on the catalog worker so a
// stall cannot block SMI (Close Software / power / HOME).
static bool startAsyncCatalogRebuild(const char* reason) {
    if (g_asyncCatalogInFlight.load())
        return false;
    g_asyncCatalog = CatalogRebuildCtx{};
    g_asyncCatalog.reason = reason ? reason : "?";
    g_asyncCatalog.startedAt = armGetSystemTick();
    // Snapshot last-published per-title state on the main thread; the worker
    // only reads this copy (boot-deferred uses its own seeded map instead).
    if (g_lastRecordSnapshotValid && g_lastRecordCount > 0 &&
        std::strcmp(g_asyncCatalog.reason, "boot-deferred") != 0) {
        const s32 n = std::min<s32>(g_lastRecordCount, kMaxTrackedApplicationRecords);
        g_asyncCatalog.knownViews.reserve(static_cast<size_t>(n));
        for (s32 i = 0; i < n; ++i) {
            KnownViewState st;
            st.flags = g_lastViewFlags[i];
            st.updated = g_lastRecordUpdated[i];
            st.meta = g_lastRecordMeta[i];
            g_asyncCatalog.knownViews[g_lastRecordTids[i]] = st;
        }
    }
    switchu::FileLog::log("[catalog] rebuild queued reason=%s tick_ms=%lu",
                          g_asyncCatalog.reason, tickMsNow());
    g_asyncCatalogFailed.store(false);
    g_asyncCatalogDone.store(false);
    g_asyncCatalogInFlight.store(true);
    ueventSignal(&g_catalogViewsWakeEvent);
    return true;
}

static void cancelViewPolling(const char* reason) {
    const bool hadPendingEvent = g_eventRefreshPending.exchange(false);
    if (hadPendingEvent || g_eventPollsRemaining > 0) {
        switchu::FileLog::log("[views] cancelling background poll (%s) pending=%d remaining=%d",
                              reason,
                              hadPendingEvent ? 1 : 0,
                              g_eventPollsRemaining);
    }
    g_eventPollCountdown = 0;
    g_eventPollsRemaining = 0;
}

static std::atomic<uint8_t> g_nextStatusLockWake{0};
static std::atomic<bool> g_parentalLockActive{false};
static uint64_t g_lastParentalPollTick = 0;
static constexpr uint64_t kParentalPollNs = 2'000'000'000ULL;

static void requestParentalLock(const char* source);

static smi::SystemStatus buildSystemStatus() {
    smi::SystemStatus st{};
    st.suspended_app_id = daemon::app::suspendedTitleId();
    st.app_running = daemon::app::isRunning();
    st.web_clock_synced = g_webClockSyncedThisBoot ? 1 : 0;
    st.lock_wake = g_nextStatusLockWake.exchange(0);
    st.parental_lock = g_parentalLockActive.load() ? 1 : 0;
    st.last_failure = g_lastOperationFailure;
    return st;
}

static void recordOperationResult(uint64_t requestId,
                                  smi::SystemMessage command,
                                  Result result,
                                  uint64_t titleId = 0) {
    if (R_SUCCEEDED(result)) {
        g_lastOperationFailure = {};
        return;
    }

    g_lastOperationFailure = {
        .request_id = requestId,
        .title_id = titleId,
        .command = static_cast<uint32_t>(command),
        .result = static_cast<uint32_t>(result),
    };
    switchu::FileLog::log(
        "[operation] request=%lu command=%u title=0x%016lX FAIL=0x%X",
        static_cast<unsigned long>(requestId),
        static_cast<unsigned>(command), titleId, result);
}

struct ScopedService {
    Service value{};

    ScopedService() = default;
    ScopedService(const ScopedService&) = delete;
    ScopedService& operator=(const ScopedService&) = delete;

    ~ScopedService() {
        serviceClose(&value);
    }
};

// CPU FastLoad boost can outlive the title that requested it (menu then draws
// at a crawl with GPU throttled). Clear boost when apps exit / menu is ready.
//
// Separately: with no resident title Horizon falls back to handheld default
// 0x00020003 (GPU 307 MHz). SwitchU's themed HOME is GPU-bound there (~33 ms
// frames) while HOME-with-suspended stays ~16 ms. When the menu is alone,
// bump to a stock higher-GPU profile — but NEVER on the same tick as menu
// launch / MenuReady→SetLockScreen (that caused ~600ms black / SMI stalls).
static bool isBoostPerformanceConfiguration(u32 config) {
    return config >= 0x92220009u && config <= 0x9222000Cu;
}

static constexpr u32 kMenuAloneHandheldPerfConfig = 0x92220008u; // Gpu460.8
static constexpr u32 kMenuAloneDockedPerfConfig   = 0x00010001u; // Gpu768
static constexpr uint64_t kMenuAlonePerfBumpDelayNs = 2'000'000'000ULL;
static std::atomic<bool> g_pendingMenuAlonePerfBump{false};
static uint64_t g_menuAlonePerfBumpNotBefore = 0;

static Result readPerformanceConfiguration(Service& apmSys, u32& out) {
    return serviceDispatchOut(&apmSys, 7, out);
}

// APM PerformanceMode 0/1 tracks docked state (sys-clk reads this via
// apm GetPerformanceMode). Handheld + dock power → "Official charger".
static u32 performanceModeForOperationMode() {
    return (appletGetOperationMode() == AppletOperationMode_Console) ? 1u : 0u;
}

static Result setApmPerformanceConfigurations(u32 handheld, u32 docked) {
    Service apm{};
    Result rc = smGetService(&apm, "apm");
    if (R_FAILED(rc))
        return rc;

    Service session{};
    rc = serviceDispatch(&apm, 0,
                         .out_num_objects = 1,
                         .out_objects = &session);
    if (R_FAILED(rc)) {
        serviceClose(&apm);
        return rc;
    }

    struct {
        u32 mode;
        u32 conf;
    } in{};
    in.mode = static_cast<u32>(ApmPerformanceMode_Normal);
    in.conf = handheld;
    const Result rcH = serviceDispatchIn(&session, 0, in);
    in.mode = static_cast<u32>(ApmPerformanceMode_Boost);
    in.conf = docked;
    const Result rcD = serviceDispatchIn(&session, 0, in);

    serviceClose(&session);
    serviceClose(&apm);
    return R_FAILED(rcH) ? rcH : rcD;
}

/// Re-assert Handheld(0) / Docked(1) from OperationMode without clearing CPU
/// boost (safe while a title is running across dock/undock).
static void syncPerformanceModeFromOperation(const char* source) {
    if (hosversionBefore(7, 0, 0))
        return;

    ScopedService apmSys;
    const Result openRc = smGetService(&apmSys.value, "apm:sys");
    if (R_FAILED(openRc)) {
        switchu::FileLog::log("[perf-config] %s open apm:sys FAIL: 0x%X", source, openRc);
        return;
    }

    const u32 perfMode = performanceModeForOperationMode();
    const Result reqRc = serviceDispatchIn(&apmSys.value, 0, perfMode);
    const Result loadRc = serviceDispatch(&apmSys.value, 5);
    switchu::FileLog::log(
        "[perf-config] %s sync reqMode=%u req=0x%X load=0x%X",
        source, perfMode, reqRc, loadRc);
}

static void restoreNormalPerformance(const char* source) {
    if (hosversionBefore(7, 0, 0))
        return;

    ScopedService apmSys;
    const Result openRc = smGetService(&apmSys.value, "apm:sys");
    if (R_FAILED(openRc)) {
        switchu::FileLog::log("[perf-config] %s open apm:sys FAIL: 0x%X", source, openRc);
        return;
    }

    u32 before = 0;
    const Result beforeRc = readPerformanceConfiguration(apmSys.value, before);
    // Clear FastLoad / Type2 CPU boost only (apm:sys SetCpuBoostMode).
    const u32 boost = static_cast<u32>(ApmCpuBoostMode_Normal);
    const Result setRc = serviceDispatchIn(&apmSys.value, 6, boost);
    // Re-assert Handheld(0) / Docked(1) from OperationMode. Never force mode 0:
    // RequestPerformanceMode(0) while physically docked leaves APM in handheld
    // mode; sys-clk then picks "Official charger" instead of Docked (#222).
    const u32 perfMode = performanceModeForOperationMode();
    const Result reqRc = serviceDispatchIn(&apmSys.value, 0, perfMode);
    const Result loadRc = serviceDispatch(&apmSys.value, 5);

    const bool menuAlone = !daemon::app::isRunning();
    if (menuAlone) {
        g_pendingMenuAlonePerfBump.store(true, std::memory_order_release);
        g_menuAlonePerfBumpNotBefore =
            armGetSystemTick() + armNsToTicks(kMenuAlonePerfBumpDelayNs);
    } else {
        g_pendingMenuAlonePerfBump.store(false, std::memory_order_release);
        g_menuAlonePerfBumpNotBefore = 0;
    }

    u32 after = 0;
    const Result afterRc = readPerformanceConfiguration(apmSys.value, after);

    switchu::FileLog::log(
        "[perf-config] %s boost reset before=0x%08X(boost=%d rc=0x%X) set=0x%X "
        "reqMode=%u req=0x%X load=0x%X alone=%d bumpQueued=%d "
        "after=0x%08X(boost=%d rc=0x%X)",
        source, before, isBoostPerformanceConfiguration(before) ? 1 : 0, beforeRc,
        setRc, perfMode, reqRc, loadRc, menuAlone ? 1 : 0, menuAlone ? 1 : 0, after,
        isBoostPerformanceConfiguration(after) ? 1 : 0, afterRc);
}

static void applyPendingMenuAlonePerformanceBump() {
    if (!g_pendingMenuAlonePerfBump.load(std::memory_order_acquire))
        return;
    if (g_menuAlonePerfBumpNotBefore != 0
        && armGetSystemTick() < g_menuAlonePerfBumpNotBefore)
        return;
    if (!g_pendingMenuAlonePerfBump.exchange(false, std::memory_order_acq_rel))
        return;
    if (daemon::app::isRunning() || hosversionBefore(7, 0, 0))
        return;

    const Result bumpRc = setApmPerformanceConfigurations(
        kMenuAloneHandheldPerfConfig, kMenuAloneDockedPerfConfig);

    ScopedService apmSys;
    u32 after = 0;
    Result afterRc = 0xFFFFFFFF;
    Result reqRc = 0xFFFFFFFF;
    if (R_SUCCEEDED(smGetService(&apmSys.value, "apm:sys"))) {
        const u32 perfMode = performanceModeForOperationMode();
        if (R_SUCCEEDED(bumpRc))
            reqRc = serviceDispatchIn(&apmSys.value, 0, perfMode);
        afterRc = readPerformanceConfiguration(apmSys.value, after);
    }

    switchu::FileLog::log(
        "[perf-config] menu-alone bump=0x%X req=0x%X after=0x%08X(rc=0x%X)",
        bumpRc, reqRc, after, afterRc);
}

static Result openTimeAdminService(ScopedService& out) {
    const Result rc = smGetService(&out.value, "time:a");
    switchu::FileLog::log(
        "[settings-time] daemon open time:a rc=0x%X", rc);
    return rc;
}

static Result setLiveAutomaticCorrection(bool enabled) {
    ScopedService admin;
    Result rc = openTimeAdminService(admin);
    if (R_SUCCEEDED(rc)) {
        const u8 flag = enabled ? 1 : 0;
        rc = serviceDispatchIn(&admin.value, 101, flag);
    }

    switchu::FileLog::log(
        "[settings-time] daemon live automaticCorrection enabled=%d rc=0x%X",
        enabled ? 1 : 0, rc);
    return rc;
}

// btm:sys accepts the audio device search from the system applet (stock HOME
// runs System Settings in qlaunch); the menu's library applet gets 0x4028F.
// The session stays open for the daemon's lifetime once a search was asked.
static Result setAudioDeviceDiscovery(bool start) {
    static bool btmsysOpen = false;
    if (!btmsysOpen) {
        const Result rc = btmsysInitialize();
        if (R_FAILED(rc))
            return rc;
        btmsysOpen = true;
    }
    return start ? btmsysStartAudioDeviceDiscovery() : btmsysStopAudioDeviceDiscovery();
}

static Result setInternetTimeSync(bool enabled) {
    // setsys only — do not open time:a. That admin session is single-client and
    // Discord Activity / similar sysmodules can hold it for the whole boot.
    const Result setsysRc =
        setsysSetUserSystemClockAutomaticCorrectionEnabled(enabled);
    bool confirmed = !enabled;
    const Result confirmRc =
        setsysIsUserSystemClockAutomaticCorrectionEnabled(&confirmed);
    Result result = 0;
    if (R_FAILED(setsysRc)) {
        result = setsysRc;
    } else if (R_FAILED(confirmRc)) {
        result = confirmRc;
    } else if (confirmed != enabled) {
        result = MAKERESULT(Module_Libnx, 908);
    }

    switchu::FileLog::log(
        "[settings-time] daemon internetTimeSync enabled=%d setsys=0x%X confirm=0x%X state=%d result=0x%X",
        enabled ? 1 : 0, setsysRc, confirmRc,
        confirmed ? 1 : 0, result);
    return result;
}

static Result setClockFromPosix(u64 targetTimestamp) {
    // Open an on-demand time:s session for the write and release it immediately.
    // Never open time:a — that is the exclusive seat Discord can occupy.
    daemon::ScopedTimeSession timeGuard;
    if (!timeGuard.active) {
        switchu::FileLog::log(
            "[settings-time] daemon timeInitialize FAIL rc=0x%X posix=%llu",
            timeGuard.rc, (unsigned long long)targetTimestamp);
        return timeGuard.rc;
    }
    const Result userRc = timeSetCurrentTime(TimeType_UserSystemClock, targetTimestamp);
    const Result localRc = timeSetCurrentTime(TimeType_LocalSystemClock, targetTimestamp);
    switchu::FileLog::log(
        "[settings-time] daemon posix user=0x%X local=0x%X posix=%llu",
        userRc, localRc, (unsigned long long)targetTimestamp);
    if (R_SUCCEEDED(userRc) || R_SUCCEEDED(localRc))
        return 0;
    return R_FAILED(userRc) ? userRc : localRc;
}

static bool clockMatchesPosix(u64 targetTimestamp) {
    daemon::ScopedTimeSession timeGuard;
    if (!timeGuard.active)
        return false;
    u64 now = 0;
    Result rc = timeGetCurrentTime(TimeType_UserSystemClock, &now);
    if (R_FAILED(rc))
        rc = timeGetCurrentTime(TimeType_LocalSystemClock, &now);
    if (R_FAILED(rc))
        return false;
    const u64 delta = now > targetTimestamp ? now - targetTimestamp
                                            : targetTimestamp - now;
    return delta <= 15;
}

static std::atomic<u64> g_clockApplyPosix{0};
static std::atomic<bool> g_clockWorkerRunning{false};
static Thread g_clockThread{};
static bool g_clockWorkerStarted = false;

static void requestClockApply(u64 posixUtc) {
    if (posixUtc == 0)
        return;
    g_clockApplyPosix.store(posixUtc, std::memory_order_relaxed);
    if (!g_clockWorkerStarted)
        setClockFromPosix(posixUtc);
}

static void clockWorkerThreadFunc(void* arg) {
    (void)arg;
    switchu::FileLog::log("[settings-time] clock worker alive");
    int backoffMs = 50;
    while (g_clockWorkerRunning.load(std::memory_order_relaxed)) {
        const u64 target = g_clockApplyPosix.load(std::memory_order_relaxed);
        if (target == 0) {
            svcSleepThread(50'000'000ULL);
            backoffMs = 50;
            continue;
        }

        const Result rc = setClockFromPosix(target);
        if (R_SUCCEEDED(rc) || clockMatchesPosix(target)) {
            u64 expected = target;
            g_clockApplyPosix.compare_exchange_strong(
                expected, 0, std::memory_order_relaxed);
            g_webClockSyncedThisBoot = true;
            if (g_setsysReady)
                setsysSetUserSystemClockAutomaticCorrectionEnabled(false);
            switchu::FileLog::log(
                "[settings-time] public clock applied posix=%llu rc=0x%X",
                (unsigned long long)target, rc);
            backoffMs = 50;
            continue;
        }

        switchu::FileLog::log(
            "[settings-time] clock apply retry posix=%llu rc=0x%X backoff=%dms",
            (unsigned long long)target, rc, backoffMs);
        svcSleepThread(static_cast<u64>(backoffMs) * 1'000'000ULL);
        if (backoffMs < 2000)
            backoffMs *= 2;
    }
    switchu::FileLog::log("[settings-time] clock worker exiting");
}

static Result startClockWorker() {
    g_clockWorkerRunning.store(true);
    Result rc = threadCreate(&g_clockThread, clockWorkerThreadFunc, nullptr,
                             nullptr, 0x4000, 0x2C, -2);
    if (R_FAILED(rc)) {
        g_clockWorkerRunning.store(false);
        switchu::FileLog::log("[settings-time] clock threadCreate FAIL: 0x%X", rc);
        return rc;
    }
    rc = threadStart(&g_clockThread);
    if (R_FAILED(rc)) {
        g_clockWorkerRunning.store(false);
        threadClose(&g_clockThread);
        switchu::FileLog::log("[settings-time] clock threadStart FAIL: 0x%X", rc);
        return rc;
    }
    g_clockWorkerStarted = true;
    switchu::FileLog::log("[settings-time] clock worker started");
    return 0;
}

static void stopClockWorker() {
    if (!g_clockWorkerStarted)
        return;
    g_clockWorkerRunning.store(false);
    threadWaitForExit(&g_clockThread);
    threadClose(&g_clockThread);
    g_clockWorkerStarted = false;
    switchu::FileLog::log("[settings-time] clock worker stopped");
}

static Result setManualDateTime(const smi::ManualDateTimeArgs& args) {
    TimeCalendarTime calendar{};
    calendar.year = static_cast<u16>(args.year);
    calendar.month = static_cast<u8>(args.month);
    calendar.day = static_cast<u8>(args.day);
    calendar.hour = static_cast<u8>(args.hour);
    calendar.minute = static_cast<u8>(args.minute);
    calendar.second = 0;

    u64 timestamps[2]{};
    s32 timestampCount = 0;
    Result rc = 0;
    {
        daemon::ScopedTimeSession timeGuard;
        rc = timeGuard.active
            ? timeToPosixTimeWithMyRule(&calendar, timestamps, 2, &timestampCount)
            : timeGuard.rc;
    }
    switchu::FileLog::log(
        "[settings-time] daemon convert %04u-%02u-%02u %02u:%02u rc=0x%X count=%d posix=%llu",
        args.year, args.month, args.day, args.hour, args.minute,
        rc, timestampCount,
        (unsigned long long)(timestampCount > 0 ? timestamps[0] : 0));
    if (R_SUCCEEDED(rc) && timestampCount <= 0)
        rc = MAKERESULT(Module_Libnx, 902);
    if (R_FAILED(rc))
        return rc;
    requestClockApply(timestamps[0]);
    return 0;
}

static bool pushNotification(smi::MenuMessage msg,
                             uint64_t app_id,
                             uint32_t payload) {
    if (!daemon::menu_la::isActive())
        return false;
    smi::DaemonNotification notif{};
    notif.magic   = smi::kNotifyMagic;
    notif.msg     = msg;
    notif.app_id  = app_id;
    notif.payload = payload;
    AppletStorage st;
    if (R_SUCCEEDED(appletCreateStorage(&st, sizeof(notif)))) {
        Result rc = appletStorageWrite(&st, 0, &notif, sizeof(notif));
        if (R_SUCCEEDED(rc)) {
            switchu::FileLog::log("[notify] push msg=%u", (unsigned)msg);
            return R_SUCCEEDED(daemon::menu_la::pushStorage(&st));
        }
        appletStorageClose(&st);
        switchu::FileLog::log("[notify] write FAIL: 0x%X msg=%u", rc, (unsigned)msg);
        return false;
    }
    switchu::FileLog::log("[notify] push FAIL (alloc) msg=%u", (unsigned)msg);
    return false;
}

static bool queryBatteryStatus(uint8_t& percent, PsmChargerType& chargerType) {
    if (!g_psmReady)
        return false;

    u32 charge = 100;
    Result chargeRc = psmGetBatteryChargePercentage(&charge);
    if (R_FAILED(chargeRc)) {
        switchu::FileLog::log("[battery] psmGetBatteryChargePercentage FAIL: 0x%X", chargeRc);
        return false;
    }

    PsmChargerType ct = PsmChargerType_Unconnected;
    Result chargerRc = psmGetChargerType(&ct);
    if (R_FAILED(chargerRc)) {
        switchu::FileLog::log("[battery] psmGetChargerType FAIL: 0x%X", chargerRc);
        ct = PsmChargerType_Unconnected;
    }

    if (charge > 100)
        charge = 100;
    percent = static_cast<uint8_t>(charge);
    chargerType = ct;
    return true;
}

static bool pushBatteryStatusNotification(bool force) {
    if (!daemon::menu_la::isActive())
        return false;

    uint8_t percent = 0;
    PsmChargerType chargerType = PsmChargerType_Unconnected;
    if (!queryBatteryStatus(percent, chargerType))
        return false;

    if (!force && percent == g_lastBatteryPercent && chargerType == g_lastChargerType) {
        g_lastBatteryPollTick = armGetSystemTick();
        return true;
    }

    const uint32_t payload = smi::makeBatteryPayload(percent, static_cast<uint32_t>(chargerType));
    switchu::FileLog::log("[battery] notify percent=%u charger=%u force=%d",
                          (unsigned)percent,
                          (unsigned)chargerType,
                          force ? 1 : 0);
    // Only advance last-sent after InteractiveInData succeeds. Updating first
    // left HOME stuck when a push failed: later heartbeats saw "unchanged" and
    // skipped until the next percent tick (QS still looked fine — it polls PSM).
    if (!pushNotification(smi::MenuMessage::BatteryStatusChanged, 0, payload))
        return false;

    g_lastBatteryPercent = percent;
    g_lastChargerType = chargerType;
    g_lastBatteryPollTick = armGetSystemTick();
    return true;
}

static void logHomeState(const char* source, const char* stage) {
    switchu::FileLog::log("[%s] HOME %s: appRunning=%d appFg=%d suspended=0x%016lX menuHolder=%d menuActive=%d fgApplet=%d",
                          source, stage,
                          daemon::app::isRunning() ? 1 : 0,
                          daemon::app::hasForeground() ? 1 : 0,
                          daemon::app::suspendedTitleId(),
                          daemon::menu_la::hasHolder() ? 1 : 0,
                          daemon::menu_la::isActive() ? 1 : 0,
                          g_foregroundAppletActive ? 1 : 0);
}

static void noteMenuLaunch(const char* source) {
    g_lastMenuLaunchTick = armGetSystemTick();
    g_lastMenuLaunchSuspended = daemon::app::suspendedTitleId();
    g_lastMenuLaunchSource = source ? source : "unknown";
}

static void clearLastGfxFailMarker() {
    std::error_code ec;
    std::filesystem::remove(kLastGfxFailPath, ec);
}

static bool readLastGfxFailMarker(char* stepOut, size_t stepCap, Result* rcOut) {
    if (!stepOut || stepCap == 0 || !rcOut)
        return false;
    stepOut[0] = '\0';
    *rcOut = 0;
    FILE* f = std::fopen(kLastGfxFailPath, "r");
    if (!f)
        return false;
    char line[128] = {};
    const bool ok = std::fgets(line, sizeof(line), f) != nullptr;
    std::fclose(f);
    if (!ok)
        return false;
    unsigned rc = 0;
    char step[64] = {};
    if (std::sscanf(line, "step=%63s rc=0x%X", step, &rc) != 2)
        return false;
    std::snprintf(stepOut, stepCap, "%s", step);
    *rcOut = static_cast<Result>(rc);
    return true;
}

static bool takeForegroundFromRunningApp(const char* source) {
    if (!daemon::app::isRunning() || !daemon::app::hasForeground())
        return true;

    const uint64_t startedAt = armGetSystemTick();
    Result fgRc = appletRequestToGetForeground();
    switchu::FileLog::log("[%s] RequestToGetForeground rc=0x%X elapsed=%lums",
                          source, fgRc,
                          static_cast<unsigned long>(
                              armTicksToNs(armGetSystemTick() - startedAt) / 1'000'000ULL));
    if (R_FAILED(fgRc))
        return false;

    daemon::app::onHomeSuspend();
    const Result stopRc = switchu::pctl_honor::stopPlayTimer();
    if (R_FAILED(stopRc))
        switchu::FileLog::log("[%s] pctl StopPlayTimer rc=0x%X (non-fatal)", source, stopRc);
    return true;
}

// PlayGuard / stock pctl: interrupt a foreground game when the play timer blocks.
// Do NOT re-show Lock every poll while the user is already on HOME — launch/resume
// gating handles that. Spamming ParentalLock every 2s made Lock fire on its own.
static void requestParentalLock(const char* source) {
    const bool gameHasFg = daemon::app::isRunning() && daemon::app::hasForeground();
    if (!gameHasFg) {
        g_parentalLockActive.store(true);
        return;
    }

    const bool already = g_parentalLockActive.exchange(true);
    switchu::FileLog::log("[pctl] parental lock from %s (already=%d game_fg=1)",
                          source ? source : "?", already ? 1 : 0);

    if (!takeForegroundFromRunningApp(source ? source : "pctl"))
        appletRequestToGetForeground();
    g_pendingHomeMenuLaunch = true;
    g_pendingHomeMenuSource = source ? source : "pctl";
    g_pendingHomeMenuStartedAt = armGetSystemTick();
    g_pendingHomeMenuMode = smi::MenuStartMode::LockScreen;
    g_pendingHomeMenuLockWake = 1;
    armCatalogHold(kCatalogHoldAfterHomeNs);
}

static void honorPlayTimerTick() {
    if (g_powerSequenceStarted.load())
        return;

    const uint64_t now = armGetSystemTick();
    if (g_lastParentalPollTick != 0
        && armTicksToNs(now - g_lastParentalPollTick) < kParentalPollNs)
        return;
    g_lastParentalPollTick = now;

    bool temporary = false;
    const Result tempRc = switchu::pctl_honor::isTemporaryUnlocked(&temporary);
    if (R_SUCCEEDED(tempRc) && temporary) {
        if (g_parentalLockActive.exchange(false))
            switchu::FileLog::log("[pctl] temporary unlock cleared parental lock");
        return;
    }

    if (!switchu::pctl_honor::playCurrentlyBlocked())
        return;

    // Only yank FG from a playing title. Idle HOME must stay quiet.
    if (!(daemon::app::isRunning() && daemon::app::hasForeground()))
        return;

    requestParentalLock("play-timer");
}

static Result startControlCacheWorker();
static void stopControlCacheWorker();
static Result startEventManager();
static void stopEventManager();
static void handleGeneralChannel();

static Result launchPendingHomeMenu() {
    if (!g_pendingHomeMenuLaunch)
        return 0;

    const char* source = g_pendingHomeMenuSource ? g_pendingHomeMenuSource : "home";
    const uint64_t startedAt = g_pendingHomeMenuStartedAt;
    const smi::MenuStartMode mode = g_pendingHomeMenuMode;
    const uint8_t lockWakeKind = g_pendingHomeMenuLockWake;
    g_pendingHomeMenuLaunch = false;
    g_pendingHomeMenuSource = nullptr;
    g_pendingHomeMenuStartedAt = 0;
    g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
    g_pendingHomeMenuLockWake = 0;

    // Restore pre-#161 HOME behaviour: suspended homebrew/forwarders stay
    // suspended and can be resumed instead of being force-closed on HOME.
    if (mode == smi::MenuStartMode::LockScreen)
        g_nextStatusLockWake.store(lockWakeKind != 0 ? lockWakeKind : 1);
    const auto status = buildSystemStatus();
    switchu::FileLog::log(
        "[%s] HOME foreground acquired; launching mode=%u lock_wake=%u status.running=%d suspended=0x%016lX",
        source, static_cast<unsigned>(mode), static_cast<unsigned>(status.lock_wake),
        status.app_running ? 1 : 0, status.suspended_app_id);
    // Give VI a beat after the app loses foreground before Album creates a layer.
    // Keep the happy path snappy; gfx-fail recovery uses a longer settle instead.
    // LockScreen: short settle so the game layer is gone before first cover paint.
    const uint64_t settleNs = (mode == smi::MenuStartMode::LockScreen)
        ? 80'000'000ULL
        : ((status.suspended_app_id != 0)
               ? g_homeMenuSettleNsSuspended
               : kHomeMenuSettleNsIdle);
    switchu::FileLog::log("[%s] HOME settle_ms=%lu mode=%u", source,
                          static_cast<unsigned long>(settleNs / 1'000'000ULL),
                          static_cast<unsigned>(mode));
    svcSleepThread(settleNs);
    g_menuReadyThisSession = false;
    g_menuGfxRelaunchTries = 0;
    g_menuGfxRelaunchPending = false;
    g_menuRelaunchCooldown = 0;
    noteMenuLaunch(source);
    const uint64_t launchStartedAt = armGetSystemTick();
    const Result rc = daemon::menu_la::launch(mode, status);
    const uint64_t launchDoneAt = armGetSystemTick();
    switchu::FileLog::log(
        "[%s] HOME menu launch mode=%u rc=0x%X foreground_wait=%lums launch=%lums total=%lums",
        source, static_cast<unsigned>(mode), rc,
        static_cast<unsigned long>(armTicksToNs(launchStartedAt - startedAt) / 1'000'000ULL),
        static_cast<unsigned long>(armTicksToNs(launchDoneAt - launchStartedAt) / 1'000'000ULL),
        static_cast<unsigned long>(armTicksToNs(launchDoneAt - startedAt) / 1'000'000ULL));
    if (R_SUCCEEDED(rc))
        armCatalogHold(kCatalogHoldAfterHomeNs);
    logHomeState(source, "after");
    return rc;
}

// The foreground handoff waited past kHomeForegroundHandoffDeadlineNs with no
// ChangeIntoForeground: open the menu now (or drop the request if one is up).
static void expirePendingHomeHandoff(const char* source) {
    if (!g_pendingHomeMenuLaunch)
        return;
    const uint64_t waitedMs =
        armTicksToNs(armGetSystemTick() - g_pendingHomeMenuStartedAt) / 1'000'000ULL;
    if (daemon::menu_la::isActive()) {
        switchu::FileLog::log("[%s] HOME handoff expired after %lums; menu already active",
                              source, static_cast<unsigned long>(waitedMs));
        g_pendingHomeMenuLaunch = false;
        g_pendingHomeMenuSource = nullptr;
        g_pendingHomeMenuStartedAt = 0;
        g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
        g_pendingHomeMenuLockWake = 0;
        return;
    }
    switchu::FileLog::log("[%s] HOME: no ChangeIntoForeground after %lums; launching mode=%u",
                          source, static_cast<unsigned long>(waitedMs),
                          static_cast<unsigned>(g_pendingHomeMenuMode));
    launchPendingHomeMenu();
}

static void requestPowerStateChange(const char* source, bool reboot) {
    Result rc = spsmInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = spsmShutdown(reboot);
        spsmExit();
        if (R_SUCCEEDED(rc))
            return;
    }

    char message[128]{};
    std::snprintf(message, sizeof(message),
                  "[power] %s spsm failed rc=0x%X; using applet fallback",
                  source, rc);
    svcOutputDebugString(message, std::strlen(message));
    if (reboot)
        appletStartRebootSequence();
    else
        appletStartShutdownSequence();
}

// Sleep is not a power-down: the process keeps running, the card stays mounted
// and the daemon has to be alive on the other side to handle the wake. The menu
// does need a handoff before the console stops responding. Left on its own it
// keeps submitting frames, playing music and running its per-frame work for the
// whole sleep, which is what flattened the battery in sleep mode.
static std::atomic<bool> g_lockScreenEnabled{false};
// 0=Sleep, 1=Lock only, 2=Lock then Sleep (when Lock Screen is enabled)
static std::atomic<uint8_t> g_powerButtonAction{0};

static void startSleepSequence(const char* source) {
    switchu::FileLog::logCommit(
        "[power] sleep requested source=%s menuActive=%d pending=%d mode=%u",
        source, daemon::menu_la::isActive() ? 1 : 0,
        g_pendingHomeMenuLaunch ? 1 : 0,
        static_cast<unsigned>(g_pendingHomeMenuMode));
    // Preserve the final state even if the sleep ends in a forced power loss.
    switchu::commitSdCard("sleep");
    // With Lock view on, the menu holds ~1.2s so the panel retains Lock for
    // wake. Without it, a short beat is enough to pause audio / stop presents.
    // Pump AE during the handoff so a pre-sleep LockScreen launch can land
    // ChangeIntoForeground (a blind svcSleepThread would miss it).
    const u64 handoffNs = g_lockScreenEnabled.load() ? 1'500'000'000ULL : 50'000'000ULL;
    const u64 deadline = armGetSystemTick() + armNsToTicks(handoffNs);
    bool sleepNotified = false;
    auto notifySleepIfMenuUp = [&]() {
        if (sleepNotified || !daemon::menu_la::isActive())
            return;
        pushNotification(smi::MenuMessage::SleepSequence);
        sleepNotified = true;
        switchu::FileLog::log("[power] SleepSequence pushed (menu active)");
    };
    notifySleepIfMenuUp();
    while (armGetSystemTick() < deadline) {
        handleGeneralChannel();
        u32 msg = 0;
        while (R_SUCCEEDED(appletGetMessage(&msg))) {
            if (msg == AppletMessage_OperationModeChanged
                || msg == AppletMessage_PerformanceModeChanged
                || msg == AppletMessage_FocusStateChanged) {
                appletProcessMessage(msg);
            }
            if (msg == 1) {
                switchu::FileLog::log("[ae] handoff ChangeIntoForeground");
                launchPendingHomeMenu();
                notifySleepIfMenuUp();
            } else if (msg == 22 || msg == 29 || msg == 32) {
                switchu::FileLog::log("[ae] handoff: ignore nested sleep msg=%u", msg);
            } else if (msg == 26) {
                switchu::FileLog::log("[ae] handoff: ignore wake msg during sleep prep");
            }
            // Other AE messages wait until after sleep — avoid re-entering sleep.
        }
        if (g_pendingHomeMenuLaunch
            && armTicksToNs(armGetSystemTick() - g_pendingHomeMenuStartedAt)
                >= kHomeForegroundHandoffDeadlineNs) {
            expirePendingHomeHandoff(source);
            notifySleepIfMenuUp();
        }
        notifySleepIfMenuUp();
        svcSleepThread(5'000'000ULL);
    }
    if (!sleepNotified)
        pushNotification(smi::MenuMessage::SleepSequence);
    appletStartSleepSequence(true);
}

static void startPowerSequence(const char* source, smi::SystemMessage action) {
    cancelViewPolling(source);
    takeForegroundFromRunningApp(source);

    // Sleep keeps the filesystem mounted and the daemon alive. Stopping its
    // workers here would leave notifications and metadata caching disabled
    // after wake, which is an unsafe side effect of the fork implementation.
    if (action == smi::SystemMessage::EnterSleep) {
        startSleepSequence(source);
        return;
    }

    g_powerSequenceStarted.store(true);

    // The menu committed its writers before sending this command. The daemon
    // can still write cache/catalog/log data in the small IPC gap, so join all
    // of its background writers and commit once more from this process.
    // The views worker only queries ns (no SD writes), so it is not joined here:
    // an in-flight query must not delay a power request.
    stopEventManager();
    stopControlCacheWorker();
    if (!switchu::commitSdCard("daemon power handoff")) {
        constexpr const char* failure =
            "[SwitchU-daemon] SD commit failed; power cancelled";
        svcOutputDebugString(failure, std::strlen(failure));
        g_powerSequenceStarted.store(false);
        startControlCacheWorker();
        startEventManager();
        return;
    }

    switch (action) {
        case smi::SystemMessage::Shutdown:
            requestPowerStateChange(source, false);
            break;
        case smi::SystemMessage::Reboot:
            requestPowerStateChange(source, true);
            break;
        default:
            break;
    }
}

static void openMenuFromHome(const char* source) {
    const uint64_t homeStartedAt = armGetSystemTick();
    switchu::FileLog::log("[%s] HOME request tick_ms=%lu", source, tickMsNow());
    logHomeState(source, "request");
    cancelViewPolling("home");

    if (g_pendingHomeMenuLaunch) {
        if (armTicksToNs(homeStartedAt - g_pendingHomeMenuStartedAt)
                >= kHomeForegroundHandoffDeadlineNs) {
            expirePendingHomeHandoff(source);
            return;
        }
        // Ask again: a lost or pre-empted request must not leave HOME dead.
        const Result fgRc = appletRequestToGetForeground();
        switchu::FileLog::log("[%s] HOME repeat while handoff pending: RequestToGetForeground rc=0x%X",
                              source, fgRc);
        return;
    }

    if (daemon::app::isRunning() && daemon::app::hasForeground()) {
        if (!takeForegroundFromRunningApp(source)) {
            switchu::FileLog::log("[%s] HOME aborted: foreground request failed", source);
            return;
        }

        // appletRequestToGetForeground() only queues the ownership transfer.
        // Creating an AllForeground library applet before AE confirms message 1
        // races qlaunch's own foreground transition and can crash the daemon.
        g_pendingHomeMenuLaunch = true;
        g_pendingHomeMenuSource = source;
        g_pendingHomeMenuStartedAt = homeStartedAt;
        g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
        g_pendingHomeMenuLockWake = 0;
        // Defer catalog rebuild until after the menu is up (PERF audit #1).
        armCatalogHold(kCatalogHoldAfterHomeNs);
        switchu::FileLog::log(
            "[%s] HOME waiting for ChangeIntoForeground tick_ms=%lu catalog_hold_ms=%lu",
            source, tickMsNow(),
            static_cast<unsigned long>(kCatalogHoldAfterHomeNs / 1'000'000ULL));
        return;
    }

    if (daemon::menu_la::isActive()) {
        switchu::FileLog::log("[%s] HOME forwarding HomeRequest to active menu", source);
        pushNotification(smi::MenuMessage::HomeRequest);
    } else if (g_foregroundAppletActive) {
        switchu::FileLog::log("[%s] HOME requested while foreground applet active", source);
        g_pendingForegroundAppletHome = true;
    } else {
        // Fresh HOME press: clear soft-recovery stop so the user can retry
        // after a died-before-ready / hung-watchdog halt.
        g_menuGfxRelaunchTries = 0;
        g_menuGfxRelaunchPending = false;
        g_menuRelaunchCooldown = 0;
        switchu::FileLog::log("[%s] HOME no app/menu active; launching MainMenu", source);
        Result menuRc = daemon::menu_la::launch(smi::MenuStartMode::MainMenu, buildSystemStatus());
        switchu::FileLog::log("[%s] HOME MainMenu launch rc=0x%X", source, menuRc);
        if (R_SUCCEEDED(menuRc))
            armCatalogHold(kCatalogHoldAfterMenuLaunchNs);
    }
}

static bool sendViewFlagsUpdates(bool* outStopPolling = nullptr) {
    if (outStopPolling)
        *outStopPolling = false;

    std::vector<switchu::ns::ExtApplicationRecord> records;
    if (!listApplicationRecords(records, "views"))
        return false;

    const s32 count = static_cast<s32>(records.size());

    if (!g_lastRecordSnapshotValid || count != g_lastRecordCount) {
        switchu::FileLog::log("[views] title count changed %d -> %d, full reload needed",
                              g_lastRecordCount, count);
        g_lastRecordSnapshotValid = false;
        g_appCatalogRefreshPending.store(true);
        return true;
    }

    // Build lookup from previous snapshot so we only query NS views for titles
    // whose record metadata actually changed (or that are downloading / on a
    // gamecard). Avoids stalling the daemon main thread for 18-22s on 500+
    // title libraries every time a game launches or exits.
    struct PrevEntry {
        uint32_t flags;
        uint64_t updated;
        uint16_t meta;
    };
    std::unordered_map<uint64_t, PrevEntry> prevMap;
    prevMap.reserve(static_cast<std::size_t>(g_lastRecordCount) * 2 + 1);
    for (s32 j = 0; j < g_lastRecordCount; ++j) {
        prevMap[g_lastRecordTids[j]] = PrevEntry{
            g_lastViewFlags[j], g_lastRecordUpdated[j], g_lastRecordMeta[j]};
    }

    std::vector<switchu::ns::ExtApplicationRecord> deltaRecords;
    std::vector<s32> deltaIndices;
    std::vector<uint32_t> resolvedFlags(static_cast<std::size_t>(count), 0);
    bool anyDownloading = false;

    for (s32 i = 0; i < count; ++i) {
        const auto it = prevMap.find(records[i].id);
        if (it == prevMap.end()) {
            switchu::FileLog::log("[views] new title 0x%016lX detected, full reload needed",
                                  static_cast<unsigned long>(records[i].id));
            g_lastRecordSnapshotValid = false;
            g_appCatalogRefreshPending.store(true);
            return true;
        }
        const PrevEntry& prev = it->second;
        resolvedFlags[static_cast<std::size_t>(i)] = prev.flags;
        const bool isDownloading =
            switchu::ns::viewHasFlag(prev.flags, switchu::ns::AppViewFlag_IsDownloading);
        const bool isGameCard =
            switchu::ns::viewHasFlag(prev.flags, switchu::ns::AppViewFlag_IsGameCard);
        if (isDownloading)
            anyDownloading = true;
        const uint16_t curMeta = packRecordMeta(records[i]);
        if (records[i].last_updated != prev.updated || curMeta != prev.meta ||
            isDownloading || isGameCard) {
            deltaRecords.push_back(records[i]);
            deltaIndices.push_back(i);
        }
    }

    int pushed = 0;
    if (!deltaRecords.empty()) {
        std::vector<switchu::ns::ExtApplicationView> deltaViews;
        if (queryApplicationViews(deltaRecords, deltaViews, "views")) {
            for (std::size_t k = 0; k < deltaRecords.size(); ++k) {
                const s32 idx = deltaIndices[k];
                const uint32_t oldFlags = resolvedFlags[static_cast<std::size_t>(idx)];
                const uint32_t newFlags = deltaViews[k].flags;
                resolvedFlags[static_cast<std::size_t>(idx)] = newFlags;
                if (switchu::ns::viewHasFlag(newFlags, switchu::ns::AppViewFlag_IsDownloading))
                    anyDownloading = true;
                if (newFlags != oldFlags) {
                    pushNotification(smi::MenuMessage::AppViewFlagsUpdate,
                                     deltaRecords[k].id, newFlags);
                    ++pushed;
                }
            }
        }
    }

    for (s32 i = 0; i < count; ++i) {
        g_lastRecordTids[i]    = records[i].id;
        g_lastViewFlags[i]     = resolvedFlags[static_cast<std::size_t>(i)];
        g_lastRecordUpdated[i] = records[i].last_updated;
        g_lastRecordMeta[i]    = packRecordMeta(records[i]);
    }
    g_lastRecordCount = count;

    if (pushed > 0)
        g_viewsFlagChangedSinceCatalog = true;
    if (outStopPolling && pushed == 0 && !anyDownloading)
        *outStopPolling = true;

    switchu::FileLog::log("[views] checked %d titles (delta=%zu), pushed %d flag updates",
                          count, deltaRecords.size(), pushed);
    return false;
}

static bool recordEventNeedsCatalogRebuild() {
    if (!g_lastRecordSnapshotValid || g_lastRecordCount <= 0)
        return true;
    if (g_viewsFlagChangedSinceCatalog)
        return true;

    std::vector<switchu::ns::ExtApplicationRecord> records;
    if (!listApplicationRecords(records, "catalog-check"))
        return true;

    const s32 count = static_cast<s32>(records.size());
    if (count != g_lastRecordCount)
        return true;

    struct PrevEntry {
        uint32_t flags;
        uint64_t updated;
        uint16_t meta;
    };
    std::unordered_map<uint64_t, PrevEntry> prevMap;
    prevMap.reserve(static_cast<std::size_t>(g_lastRecordCount) * 2 + 1);
    for (s32 j = 0; j < g_lastRecordCount; ++j) {
        prevMap[g_lastRecordTids[j]] = PrevEntry{
            g_lastViewFlags[j], g_lastRecordUpdated[j], g_lastRecordMeta[j]};
    }

    std::vector<switchu::ns::ExtApplicationRecord> deltaRecords;
    std::vector<uint32_t> deltaOldFlags;
    for (s32 i = 0; i < count; ++i) {
        const auto it = prevMap.find(records[i].id);
        if (it == prevMap.end())
            return true;
        const PrevEntry& prev = it->second;
        if (records[i].last_updated != prev.updated ||
            packRecordMeta(records[i]) != prev.meta) {
            deltaRecords.push_back(records[i]);
            deltaOldFlags.push_back(prev.flags);
        }
    }

    if (!deltaRecords.empty()) {
        std::vector<switchu::ns::ExtApplicationView> deltaViews;
        if (!queryApplicationViews(deltaRecords, deltaViews, "catalog-check"))
            return true;
        for (std::size_t k = 0; k < deltaRecords.size(); ++k) {
            if (deltaViews[k].flags != deltaOldFlags[k])
                return true;
        }
        // Update stored record timestamps/meta so subsequent checks stay idle.
        for (s32 i = 0; i < count; ++i) {
            const auto it = prevMap.find(records[i].id);
            g_lastRecordTids[i]    = records[i].id;
            g_lastViewFlags[i]     = it->second.flags;
            g_lastRecordUpdated[i] = records[i].last_updated;
            g_lastRecordMeta[i]    = packRecordMeta(records[i]);
        }
    }

    switchu::FileLog::log(
        "[catalog] skipped redundant record-event rebuild (%d titles unchanged, delta=%zu)",
        count, deltaRecords.size());
    return false;
}

static void handleGeneralChannel() {
    AppletStorage st;
    if (R_FAILED(appletPopFromGeneralChannel(&st))) return;

    struct SamsHeader {
        u32 magic;
        u32 version;
        u32 msg;
        u32 reserved;
    } hdr = {};

    s64 sz = 0;
    appletStorageGetSize(&st, &sz);
    if (sz > 0)
        appletStorageRead(&st, 0, &hdr, (size_t)sz < sizeof(hdr) ? (size_t)sz : sizeof(hdr));
    appletStorageClose(&st);

    if (hdr.magic != 0x534D4153) return;

    switchu::FileLog::log("[sams] msg=%u", hdr.msg);
    switch (hdr.msg) {
        case 2:
        switchu::FileLog::log("[sams] -> Home");
        openMenuFromHome("sams");
        break;
        case 3:
        switchu::FileLog::log("[sams] -> Sleep");
        startPowerSequence("sams-sleep", smi::SystemMessage::EnterSleep);
        break;
        case 5:
        switchu::FileLog::log("[sams] -> Shutdown");
        startPowerSequence("sams-shutdown", smi::SystemMessage::Shutdown);
        break;
        case 6:
        switchu::FileLog::log("[sams] -> Reboot");
        startPowerSequence("sams-reboot", smi::SystemMessage::Reboot);
        break;
    }
}

static void handleAppletMessages() {
    u32 msg = 0;
    Result rc = appletGetMessage(&msg);
    if (R_FAILED(rc))
        return;

    switchu::FileLog::log("[ae] msg=%u", msg);

    // appletGetMessage only dequeues — libnx caches (operation/performance/
    // focus) refresh in appletProcessMessage. Do that before we read mode.
    if (msg == AppletMessage_OperationModeChanged
        || msg == AppletMessage_PerformanceModeChanged
        || msg == AppletMessage_FocusStateChanged) {
        appletProcessMessage(msg);
    }

    switch (msg) {
        case 1:
        if (g_pendingHomeMenuLaunch && g_pendingHomeMenuStartedAt != 0) {
            switchu::FileLog::log(
                "[ae] -> ChangeIntoForeground pending_wait_ms=%lu tick_ms=%lu",
                elapsedMsSince(g_pendingHomeMenuStartedAt), tickMsNow());
        } else {
            switchu::FileLog::log("[ae] -> ChangeIntoForeground tick_ms=%lu", tickMsNow());
        }
        launchPendingHomeMenu();
        break;

        case 2:
        // AppletMessage_ChangeIntoBackground: another foreground participant is
        // taking over. The menu no longer stays alive in a hidden suspended
        // state, so there is no extra holder to clean up here.
        switchu::FileLog::log("[ae] -> ChangeIntoBackground");
        break;

        case 20:
        openMenuFromHome("ae");
        break;

        case 22:
        case 29:
        case 32:
        switchu::FileLog::log("[ae] -> Sleep (msg=%u)", msg);
        if (g_pendingHomeMenuLaunch) {
            // A HOME still waiting for the foreground must not survive sleep:
            // after wake the app resumes and a fresh HOME press starts over.
            switchu::FileLog::log("[ae] clearing pending HOME foreground handoff: sleep");
            g_pendingHomeMenuLaunch = false;
            g_pendingHomeMenuSource = nullptr;
            g_pendingHomeMenuStartedAt = 0;
            g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
            g_pendingHomeMenuLockWake = 0;
        }
        // With Lock on, steal FG from the game *before* sleep so the wake
        // framebuffer isn't the game (avoids the flash→leave-splash→Lock path).
        if (g_lockScreenEnabled.load() && daemon::app::isRunning()
                && !daemon::menu_la::isActive()) {
            switchu::FileLog::log(
                "[ae] pre-sleep Lock: take FG + open LockScreen before sleep");
            if (daemon::app::hasForeground()) {
                takeForegroundFromRunningApp("pre-sleep-lock");
            } else {
                daemon::app::onHomeSuspend();
                appletRequestToGetForeground();
            }
            g_pendingHomeMenuLaunch = true;
            g_pendingHomeMenuSource = "pre-sleep-lock";
            g_pendingHomeMenuStartedAt = armGetSystemTick();
            g_pendingHomeMenuMode = smi::MenuStartMode::LockScreen;
            g_pendingHomeMenuLockWake = 1;
            armCatalogHold(kCatalogHoldAfterHomeNs);
            startSleepSequence("applet-sleep-lock");
            break;
        }
        // The application keeps its IApplicationAccessor across system sleep,
        // but must reacquire the foreground after wake. Keep our session state
        // in sync so the Wakeup path is allowed to call app::resume().
        daemon::app::onHomeSuspend();
        // Horizon has already committed to sleep on these messages — we cannot
        // remap Power to Lock-only. Handoff Lock when enabled, then sleep.
        startSleepSequence("applet-sleep");
        break;

        case 26:
        switchu::FileLog::log("[ae] -> Wakeup");
        g_batteryRefreshPending.store(true);
        // True lock: with Lock Screen on (or PlayGuard parental lockout), never
        // drop straight into a suspended game. Open LockScreen; resume after unlock.
        if ((g_lockScreenEnabled.load() || g_parentalLockActive.load())
                && daemon::app::isRunning()
                && !daemon::menu_la::isActive()) {
            switchu::FileLog::log(
                "[ae] wake: Lock/parental — defer game resume, open LockScreen");
            if (daemon::app::hasForeground()) {
                if (!takeForegroundFromRunningApp("wake-lock")) {
                    switchu::FileLog::log("[ae] wake-lock: RequestToGetForeground failed");
                    appletRequestToGetForeground();
                }
            } else {
                appletRequestToGetForeground();
            }
            g_pendingHomeMenuLaunch = true;
            g_pendingHomeMenuSource = "wake-lock";
            g_pendingHomeMenuStartedAt = armGetSystemTick();
            g_pendingHomeMenuMode = smi::MenuStartMode::LockScreen;
            g_pendingHomeMenuLockWake = 1;
            armCatalogHold(kCatalogHoldAfterHomeNs);
            switchu::FileLog::log("[ae] wake-lock waiting for ChangeIntoForeground");
            break;
        }
        if (daemon::app::isRunning() && !daemon::menu_la::isActive()) {
            Result rc = daemon::app::resume();
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[ae] wake resume FAIL: 0x%X", rc);
                appletRequestToGetForeground();
            } else {
                switchu::FileLog::log("[ae] wake resume OK");
            }
        } else {
            appletRequestToGetForeground();
        }
        if (daemon::menu_la::isActive()) {
            pushNotification(smi::MenuMessage::WakeUp);
            // Menu libnx mode cache is stale across sleep; re-send current mode
            // so layer fit matches TV vs LCD after wake.
            const auto mode = static_cast<uint32_t>(appletGetOperationMode());
            pushNotification(smi::MenuMessage::OperationModeChanged, 0, mode);
        } else if (!daemon::app::isRunning()) {
            daemon::menu_la::launch(smi::MenuStartMode::MainMenu, buildSystemStatus());
        }
        break;

        case AppletMessage_OperationModeChanged: {
            // Live dock/undock: tell the menu so it can resize its VI layer.
            // payload carries Console(1)/Handheld(0) — menu libnx cache is stale.
            const auto mode = static_cast<uint32_t>(appletGetOperationMode());
            switchu::FileLog::log("[ae] -> OperationModeChanged mode=%u", mode);
            // Undock correctly drops APM to handheld; redock does not always
            // promote it back to Docked — sys-clk then sticks on Official charger.
            syncPerformanceModeFromOperation("operation-mode");
            pushNotification(smi::MenuMessage::OperationModeChanged, 0, mode);
            break;
        }
    }
}

static void pumpForegroundAppletMessages() {
    handleGeneralChannel();
    handleAppletMessages();
}

static bool consumeForegroundAppletHomeRequest() {
    if (!g_pendingForegroundAppletHome)
        return false;
    g_pendingForegroundAppletHome = false;
    return true;
}

static Result launchLibraryApplet(AppletId id, const char* name,
                                  const void* inData = nullptr, size_t inDataSize = 0,
                                  u32 libAppletVersion = 0,
                                  void (*onStarted)() = nullptr) {
    switchu::FileLog::log("[applet] launching %s id=0x%X version=0x%X in=%zu",
                          name, (u32)id, libAppletVersion, inDataSize);
    Result fgRc = appletRequestToGetForeground();
    switchu::FileLog::log("[applet] %s RequestToGetForeground rc=0x%X", name, fgRc);

    g_foregroundAppletActive = true;
    g_pendingForegroundAppletHome = false;
    daemon::LibraryAppletInput input{inData, inDataSize};
    const daemon::LibraryAppletRequest request{
        .id = id,
        .name = name,
        .version = libAppletVersion,
        .pushCommonArgs = libAppletVersion != 0,
        .playStartupSound = true,
        .inputs = inData && inDataSize ? &input : nullptr,
        .inputCount = inData && inDataSize ? 1U : 0U,
        .onStarted = onStarted,
    };
    const Result rc = daemon::runLibraryApplet(
        request, pumpForegroundAppletMessages,
        consumeForegroundAppletHomeRequest);
    g_foregroundAppletActive = false;
    return rc;
}

// fsp-ldr allows one session, and ldr already holds it. Mounting the stock
// Album ExeFS from this process fails with 0x615. Native Album instead holds
// Atmosphere's override key only until the Album process has started.
static bool g_nativeAlbumHiddbg = false;
static bool g_nativeAlbumHdls = false;
static bool g_nativeAlbumPad = false;
static HiddbgHdlsSessionId g_nativeAlbumHdlsSession = {};
static HiddbgHdlsHandle g_nativeAlbumHdlsHandle = {};
alignas(0x1000) static u8 g_nativeAlbumHdlsBuffer[0x1000];

static std::string trimCopy(std::string value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '\r'))
        value.erase(value.begin());
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
        value.pop_back();
    return value;
}

static u64 albumOverrideButton(const std::string& name) {
    if (name == "A") return HidNpadButton_A;
    if (name == "B") return HidNpadButton_B;
    if (name == "X") return HidNpadButton_X;
    if (name == "Y") return HidNpadButton_Y;
    if (name == "L") return HidNpadButton_L;
    if (name == "R") return HidNpadButton_R;
    if (name == "ZL") return HidNpadButton_ZL;
    if (name == "ZR") return HidNpadButton_ZR;
    if (name == "PLUS") return HidNpadButton_Plus;
    if (name == "MINUS") return HidNpadButton_Minus;
    return HidNpadButton_R;
}

// Returns true when Atmosphere opens hbmenu for Album unless the override key
// is held. That is the stock `!R` default.
static bool albumNeedsOverrideKeyHeld(u64* keyOut) {
    bool overrideByDefault = true;
    u64 key = HidNpadButton_R;
    u64 programId = smi::kMenuTakeoverProgramId;
    std::ifstream in("sdmc:/atmosphere/config/override_config.ini");
    if (in) {
        std::string line;
        bool inHbl = false;
        while (std::getline(in, line)) {
            line = trimCopy(line);
            if (line.empty() || line[0] == ';' || line[0] == '#')
                continue;
            if (line.front() == '[' && line.back() == ']') {
                std::string section = line.substr(1, line.size() - 2);
                for (char& ch : section)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                inHbl = section == "hbl_config";
                continue;
            }
            if (!inHbl)
                continue;
            const auto eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            std::string name = trimCopy(line.substr(0, eq));
            std::string value = trimCopy(line.substr(eq + 1));
            for (char& ch : name)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (name == "program_id" || name == "title_id" || name == "program_id_0") {
                programId = std::strtoull(value.c_str(), nullptr, 16);
            } else if (name == "override_key" || name == "override_key_0") {
                overrideByDefault = !value.empty() && value.front() == '!';
                std::string button = overrideByDefault ? value.substr(1) : value;
                for (char& ch : button)
                    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                key = albumOverrideButton(trimCopy(button));
            }
        }
    }
    if (keyOut)
        *keyOut = key;
    // A different HBL title means Album already launches as the stock applet.
    if (programId != smi::kMenuTakeoverProgramId)
        return false;
    return overrideByDefault;
}

static void releaseNativeAlbumKeyHold() {
    if (g_nativeAlbumPad) {
        hiddbgDetachHdlsVirtualDevice(g_nativeAlbumHdlsHandle);
        g_nativeAlbumPad = false;
        g_nativeAlbumHdlsHandle = {};
    }
    if (g_nativeAlbumHdls) {
        hiddbgReleaseHdlsWorkBuffer(g_nativeAlbumHdlsSession);
        g_nativeAlbumHdls = false;
        g_nativeAlbumHdlsSession = {};
    }
    if (g_nativeAlbumHiddbg) {
        hiddbgExit();
        g_nativeAlbumHiddbg = false;
    }
}

static Result holdNativeAlbumOverrideKey() {
    releaseNativeAlbumKeyHold();
    u64 key = HidNpadButton_R;
    if (!albumNeedsOverrideKeyHeld(&key)) {
        switchu::FileLog::log("[album] native launch needs no override key");
        return 0;
    }

    Result rc = hiddbgInitialize();
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[album] hiddbgInitialize FAIL: 0x%X", rc);
        return rc;
    }
    g_nativeAlbumHiddbg = true;

    rc = hiddbgAttachHdlsWorkBuffer(&g_nativeAlbumHdlsSession,
                                    g_nativeAlbumHdlsBuffer,
                                    sizeof(g_nativeAlbumHdlsBuffer));
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[album] Hdls work buffer FAIL: 0x%X", rc);
        releaseNativeAlbumKeyHold();
        return rc;
    }
    g_nativeAlbumHdls = true;

    HiddbgHdlsDeviceInfo info{};
    info.deviceType = HidDeviceType_FullKey3;
    info.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    rc = hiddbgAttachHdlsVirtualDevice(&g_nativeAlbumHdlsHandle, &info);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[album] Hdls virtual pad FAIL: 0x%X", rc);
        releaseNativeAlbumKeyHold();
        return rc;
    }
    g_nativeAlbumPad = true;

    HiddbgHdlsState state{};
    state.battery_level = 4;
    state.flags = BIT(0);
    state.buttons = key;
    rc = hiddbgSetHdlsState(g_nativeAlbumHdlsHandle, &state);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[album] Hdls state FAIL: 0x%X", rc);
        releaseNativeAlbumKeyHold();
        return rc;
    }
    // Give HID a moment to publish the virtual pad before Album starts.
    svcSleepThread(80'000'000ULL);
    switchu::FileLog::log("[album] holding override key 0x%llX for native Album",
                          static_cast<unsigned long long>(key));
    return 0;
}

static u32 controllerAppletVersion() {
    if (hosversionAtLeast(11, 0, 0)) return 0x8;
    if (hosversionAtLeast(8, 0, 0)) return 0x7;
    if (hosversionAtLeast(6, 0, 0)) return 0x5;
    if (hosversionAtLeast(3, 0, 0)) return 0x4;
    return 0x3;
}

static Result setupControllerPrivateArg(HidLaControllerSupportArgPrivate& privateArg,
                                        HidLaControllerSupportMode mode,
                                        size_t publicArgSize,
                                        bool homeMenuStyle) {
    privateArg.private_size = sizeof(privateArg);
    privateArg.arg_size = publicArgSize;
    privateArg.flag0 = homeMenuStyle ? 1 : 0;
    privateArg.flag1 = 1;
    privateArg.mode = mode;
    if (hosversionAtLeast(3, 0, 0)) {
        Result setupRc = hidGetSupportedNpadStyleSet(&privateArg.npad_style_set);
        // Always Horizontal for HOME-style Controllers so SL+SR single Joy-Con
        // registration matches qlaunch (issue #218).
        privateArg.npad_joy_hold_type = HidNpadJoyHoldType_Horizontal;
        return setupRc;
    } else {
        privateArg.npad_style_set = 0;
        privateArg.npad_joy_hold_type = HidNpadJoyHoldType_Horizontal;
    }
    return 0;
}

static Result runControllerApplet(const char* name,
                                  HidLaControllerSupportArgPrivate& privateArg,
                                  const void* publicArg,
                                  size_t publicArgSize) {
    HidLaControllerSupportResultInfoInternal output{};
    const daemon::LibraryAppletInput inputs[] = {
        {&privateArg, sizeof(privateArg)},
        {publicArg, publicArgSize},
    };
    daemon::LibraryAppletRequest request{
        .id = AppletId_LibraryAppletController,
        .name = name,
        .version = controllerAppletVersion(),
        .playStartupSound = true,
        .inputs = inputs,
        .inputCount = 2,
        .output = &output,
        .outputSize = sizeof(output),
    };

    appletRequestToGetForeground();
    g_foregroundAppletActive = true;
    g_pendingForegroundAppletHome = false;
    Result rc = daemon::runLibraryApplet(
        request, pumpForegroundAppletMessages,
        consumeForegroundAppletHomeRequest);
    g_foregroundAppletActive = false;
    switchu::FileLog::log(
        "[applet] %s output res=0x%X players=%d selected=%u runner=0x%X",
        name, output.res, output.info.player_count, output.info.selected_id, rc);
    if (R_SUCCEEDED(rc) && output.res == 1) {
        switchu::FileLog::log("[applet] %s completed outcome=cancelled", name);
    } else if (R_SUCCEEDED(rc) && output.res != 0) {
         rc = MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit);
    }
    return rc;
}

static Result launchControllerPairing() {
    switchu::FileLog::log("[applet] launching Controller pairing");
    HidLaControllerSupportArg arg;
    hidLaCreateControllerSupportArg(&arg);
    arg.hdr.player_count_max = 8;
    arg.hdr.enable_single_mode = false;

    HidLaControllerSupportArgV3 legacyArg{};
    const void* publicArg = &arg;
    size_t publicArgSize = sizeof(arg);
    if (hosversionBefore(8, 0, 0)) {
        legacyArg.hdr = arg.hdr;
        std::memcpy(legacyArg.identification_color, arg.identification_color,
                    sizeof(legacyArg.identification_color));
        legacyArg.enable_explain_text = arg.enable_explain_text;
        std::memcpy(legacyArg.explain_text, arg.explain_text,
                    sizeof(legacyArg.explain_text));
        legacyArg.hdr.player_count_min = std::min<s8>(legacyArg.hdr.player_count_min, 4);
        legacyArg.hdr.player_count_max = std::min<s8>(legacyArg.hdr.player_count_max, 4);
        publicArg = &legacyArg;
        publicArgSize = sizeof(legacyArg);
    }

    HidLaControllerSupportArgPrivate privateArg{};
    Result rc = setupControllerPrivateArg(
        privateArg, HidLaControllerSupportMode_ShowControllerSupport,
        publicArgSize, true);
    if (R_SUCCEEDED(rc))
        rc = runControllerApplet("Controllers", privateArg, publicArg, publicArgSize);
    if (R_FAILED(rc))
        switchu::FileLog::log("[applet] Controller FAIL: 0x%X", rc);
    else
        switchu::FileLog::log("[applet] Controller pairing done");
    return rc;
}

static Result launchControllerRemapping() {
    if (hosversionBefore(11, 0, 0))
        return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);

    HidLaControllerKeyRemappingArg arg{};
    hidLaCreateControllerKeyRemappingArg(&arg);
    HidLaControllerSupportArgPrivate privateArg{};
    privateArg.controller_support_caller = HidLaControllerSupportCaller_System;
    Result rc = setupControllerPrivateArg(
        privateArg,
        HidLaControllerSupportMode_ShowControllerKeyRemappingForSystem,
        sizeof(arg), false);
    // setup initializes individual fields but deliberately preserves caller.
    privateArg.controller_support_caller = HidLaControllerSupportCaller_System;
    if (R_SUCCEEDED(rc))
        rc = runControllerApplet("ControllerRemapping", privateArg, &arg, sizeof(arg));
    return rc;
}

static Result launchUserProfile(AccountUid uid) {
    FriendsLaArg current{};
    current.hdr.type = FriendsLaArgType_ShowMyProfile;
    current.hdr.uid = uid;

    FriendsLaArgV1 legacy{};
    const void* input = &current;
    size_t inputSize = sizeof(current);
    u32 version = 0x10000;
    if (hosversionBefore(9, 0, 0)) {
        legacy.hdr = current.hdr;
        legacy.data = current.data.common;
        input = &legacy;
        inputSize = sizeof(legacy);
        version = 0x1;
    }

    appletRequestToGetForeground();
    g_foregroundAppletActive = true;
    g_pendingForegroundAppletHome = false;
    const daemon::LibraryAppletInput appletInput{input, inputSize};
    const daemon::LibraryAppletRequest request{
        .id = AppletId_LibraryAppletMyPage,
        .name = "UserProfile",
        .version = version,
        .playStartupSound = true,
        .inputs = &appletInput,
        .inputCount = 1,
    };
    const Result rc = daemon::runLibraryApplet(
        request, pumpForegroundAppletMessages,
        consumeForegroundAppletHomeRequest);
    g_foregroundAppletActive = false;
    return rc;
}

static void pushCommandResult(uint64_t requestId, Result result, const char* command) {
    const smi::CommandHeader response{
        smi::kCommandMagic,
        static_cast<uint32_t>(result),
        requestId,
    };
    AppletStorage storage{};
    Result rc = appletCreateStorage(&storage, sizeof(response));
    const bool created = R_SUCCEEDED(rc);
    if (created)
        rc = appletStorageWrite(&storage, 0, &response, sizeof(response));
    if (R_SUCCEEDED(rc)) {
        daemon::menu_la::pushStorage(&storage);
        return;
    }
    if (created)
        appletStorageClose(&storage);
    switchu::FileLog::log(
        "[smi] %s response create FAIL: 0x%X", command, rc);
}

static void handleMenuCommand() {
    if (!daemon::menu_la::isActive()) return;

    AppletStorage st;
    if (R_FAILED(daemon::menu_la::popStorage(&st))) return;

    smi::StorageReader reader(st);
    if (!reader.valid()) return;

    auto msg = reader.systemMessage();
    const uint64_t requestId = reader.requestId();
    switchu::FileLog::log("[smi] command=%u", (u32)msg);

    Result result = 0;

    switch (msg) {
    case smi::SystemMessage::LaunchApplication: {
        auto args = reader.pop<smi::LaunchAppArgs>();
        if (switchu::pctl_honor::shouldBlockApplicationStart()) {
            switchu::FileLog::log(
                "[smi] launch blocked by pctl play timer tid=0x%016lX", args.title_id);
            g_parentalLockActive.store(true);
            recordOperationResult(requestId, msg,
                                  MAKERESULT(Module_Libnx, LibnxError_BadInput),
                                  args.title_id);
            pushNotification(smi::MenuMessage::ParentalLock, args.title_id, 1);
            return;
        }
        daemon::SystemAction action{};
        action.type = daemon::SystemActionType::LaunchApplication;
        action.requestId = requestId;
        action.titleId = args.title_id;
        std::memcpy(&action.uid, args.user_uid, sizeof(action.uid));
        result = g_actionQueue.enqueue(action);
        recordOperationResult(requestId, msg, result, args.title_id);
        switchu::FileLog::log("[smi] queued launch 0x%016lX (actions=%zu)", args.title_id, g_actionQueue.size());
        break;
    }

    case smi::SystemMessage::ResumeApplication:
        {
            if (switchu::pctl_honor::shouldBlockApplicationStart()) {
                switchu::FileLog::log("[smi] resume blocked by pctl play timer");
                g_parentalLockActive.store(true);
                recordOperationResult(requestId, msg,
                                      MAKERESULT(Module_Libnx, LibnxError_BadInput),
                                      daemon::app::suspendedTitleId());
                pushNotification(smi::MenuMessage::ParentalLock, 0, 1);
                return;
            }
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::ResumeApplication;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result,
                                  daemon::app::suspendedTitleId());
        }
        switchu::FileLog::logCommit("[smi] queued resume (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::ParentalAuthenticate: {
        auto args = reader.pop<smi::ParentalAuthArgs>();
        daemon::SystemAction action{};
        action.type = daemon::SystemActionType::ParentalAuthenticate;
        action.requestId = requestId;
        action.parentalAuthMode = args.mode;
        action.titleId = args.title_id;
        std::memcpy(&action.uid, args.user_uid, sizeof(action.uid));
        result = g_actionQueue.enqueue(action);
        recordOperationResult(requestId, msg, result);
        switchu::FileLog::log(
            "[smi] queued parental auth mode=%u tid=0x%016lX (actions=%zu)",
            (unsigned)args.mode, args.title_id, g_actionQueue.size());
        break;
    }

    case smi::SystemMessage::ParentalDismissLock: {
        // Unlock→HOME: allow browsing; launch/resume still gated by pctl.
        g_parentalLockActive.store(false);
        g_lastOperationFailure = {};
        switchu::FileLog::log("[smi] parental dismiss Lock (HOME browse; play still gated)");
        break;
    }

    case smi::SystemMessage::TerminateApplication:
        {
        // Default: RequestExit under a live menu can freeze AM (forwarders and
        // retail). Kick the menu out first; menu-exit handler terminates then
        // soft-returns HOME. Optional fast close keeps HOME resident and uses
        // 1.5-style caller-thread RequestExit — not the 1.6 worker, which
        // hard-froze AM while the menu library applet was still live.
        const uint64_t terminatingTitleId = daemon::app::suspendedTitleId();
        bool fastClose = false;
        if (reader.remaining() >= sizeof(smi::TerminateApplicationArgs)) {
            const auto args = reader.pop<smi::TerminateApplicationArgs>();
            fastClose = args.fast_close != 0;
        }
        if (!fastClose && daemon::menu_la::isActive()) {
            switchu::FileLog::logCommit(
                "[smi] terminate via menu-exit handoff title=0x%016lX",
                terminatingTitleId);
            g_pendingTerminateAfterMenuExit = true;
            g_pendingTerminateAfterMenuExitTitle = terminatingTitleId;
            result = daemon::menu_la::requestExit();
            recordOperationResult(requestId, msg, result, terminatingTitleId);
            if (R_FAILED(result)) {
                g_pendingTerminateAfterMenuExit = false;
                g_pendingTerminateAfterMenuExitTitle = 0;
                pushNotification(smi::MenuMessage::OperationFailed,
                                 terminatingTitleId,
                                 static_cast<uint32_t>(result));
            }
            break;
        }
        if (fastClose && daemon::menu_la::isActive()) {
            switchu::FileLog::logCommit(
                "[smi] terminate in place title=0x%016lX fast=1 menu=1 caller-thread",
                terminatingTitleId);
            g_terminateWorkerBusy.store(true, std::memory_order_release);
            result = daemon::app::terminateInPlace();
            g_terminateWorkerBusy.store(false, std::memory_order_release);
            clearFullRamHomebrewEcs("fast-close");
            restoreNormalPerformance("fast-close");
            recordOperationResult(requestId, msg, result, terminatingTitleId);
            if (R_SUCCEEDED(result)) {
                armCatalogHold(kCatalogHoldAfterAppExitNs);
                pushNotification(smi::MenuMessage::ApplicationExited);
            } else {
                pushNotification(smi::MenuMessage::OperationFailed,
                                 terminatingTitleId,
                                 static_cast<uint32_t>(result));
            }
            break;
        }
        switchu::FileLog::logCommit(
            "[smi] terminate in place title=0x%016lX fast=%d menu=%d",
            terminatingTitleId, fastClose ? 1 : 0,
            daemon::menu_la::isActive() ? 1 : 0);
        result = startTerminateWorker(terminatingTitleId);
        recordOperationResult(requestId, msg, result, terminatingTitleId);
        if (R_FAILED(result)) {
            pushNotification(smi::MenuMessage::OperationFailed,
                             terminatingTitleId,
                             static_cast<uint32_t>(result));
        }
        }
        break;

    case smi::SystemMessage::LaunchAlbum:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenAlbum;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued album launch (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchNativeAlbum:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenNativeAlbum;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued Nintendo Album launch (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchMiiEditor:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenMiiEditor;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued Mii Editor launch (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchNetConnect:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenNetConnect;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued NetConnect launch (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchUserPage: {
        auto args = reader.pop<smi::UserArgs>();
        daemon::SystemAction action{};
        action.type = daemon::SystemActionType::OpenUserPage;
        action.requestId = requestId;
        std::memcpy(&action.uid, args.user_uid, sizeof(action.uid));
        result = g_actionQueue.enqueue(action);
        recordOperationResult(requestId, msg, result);
        switchu::FileLog::log("[smi] queued User Page launch (actions=%zu)", g_actionQueue.size());
        break;
    }

    case smi::SystemMessage::LaunchUserCreator:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenUserCreator;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued user creator launch (actions=%zu)",
                              g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchControllers:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenControllers;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued Controller launch (actions=%zu)", g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchControllerRemapping:
        {
            daemon::SystemAction action{};
            action.type = daemon::SystemActionType::OpenControllerRemapping;
            action.requestId = requestId;
            result = g_actionQueue.enqueue(action);
            recordOperationResult(requestId, msg, result);
        }
        switchu::FileLog::log("[smi] queued controller remapping (actions=%zu)",
                              g_actionQueue.size());
        break;

    case smi::SystemMessage::LaunchHomebrewNro: {
        auto args = reader.pop<smi::LaunchHomebrewArgs>();
        daemon::SystemAction action{};
        action.type = daemon::SystemActionType::LaunchHomebrewNro;
        action.requestId = requestId;
        std::snprintf(action.homebrewPath, sizeof(action.homebrewPath), "%s",
                      args.path);
        result = g_actionQueue.enqueue(action);
        recordOperationResult(requestId, msg, result);
        switchu::FileLog::log("[smi] queued homebrew NRO path=%s (actions=%zu)",
                              action.homebrewPath, g_actionQueue.size());
        break;
    }

    case smi::SystemMessage::LaunchHomebrewFullRam: {
        auto args = reader.pop<smi::LaunchAppArgs>();
        daemon::SystemAction action{};
        action.type = daemon::SystemActionType::LaunchHomebrewFullRam;
        action.requestId = requestId;
        action.titleId = args.title_id;
        std::memcpy(&action.uid, args.user_uid, sizeof(action.uid));
        result = g_actionQueue.enqueue(action);
        recordOperationResult(requestId, msg, result, action.titleId);
        switchu::FileLog::log("[smi] queued Full-RAM homebrew donor=0x%016lX (actions=%zu)",
                              action.titleId, g_actionQueue.size());
        break;
    }

    case smi::SystemMessage::EnterSleep:
        startPowerSequence("smi-sleep", smi::SystemMessage::EnterSleep);
        break;

    case smi::SystemMessage::Shutdown:
        startPowerSequence("smi-shutdown", smi::SystemMessage::Shutdown);
        break;

    case smi::SystemMessage::Reboot:
        startPowerSequence("smi-reboot", smi::SystemMessage::Reboot);
        break;

    case smi::SystemMessage::RequestForeground:
        appletRequestToGetForeground();
        break;

    case smi::SystemMessage::GetAppList: {
        break;
    }

    case smi::SystemMessage::GetSystemStatus: {
        auto status = buildSystemStatus();
        smi::StorageWriter writer((Result)0);
        writer.push(status);
        AppletStorage respSt;
        Result respRc = writer.createStorage(respSt);
        if (R_SUCCEEDED(respRc))
            daemon::menu_la::pushStorage(&respSt);
        else
            switchu::FileLog::log("[smi] GetSystemStatus response create FAIL: 0x%X", respRc);
        return;
    }

    case smi::SystemMessage::SetManualDateTime: {
        auto args = reader.pop<smi::ManualDateTimeArgs>();
        result = setManualDateTime(args);
        pushCommandResult(requestId, result, "SetManualDateTime");
        return;
    }

    case smi::SystemMessage::SetPosixNetworkTime: {
        auto args = reader.pop<smi::PosixTimeArgs>();
        switchu::FileLog::log(
            "[settings-time] daemon SetPosixNetworkTime queued posix=%llu",
            (unsigned long long)args.posix_utc);
        requestClockApply(args.posix_utc);
        pushCommandResult(requestId, 0, "SetPosixNetworkTime");
        return;
    }

    case smi::SystemMessage::SetInternetTimeSync: {
        auto args = reader.pop<smi::InternetTimeSyncArgs>();
        result = setInternetTimeSync(args.enabled != 0);
        pushCommandResult(requestId, result, "SetInternetTimeSync");
        return;
    }

    case smi::SystemMessage::StartAudioDiscovery:
    case smi::SystemMessage::StopAudioDiscovery: {
        const bool start = msg == smi::SystemMessage::StartAudioDiscovery;
        result = setAudioDeviceDiscovery(start);
        switchu::FileLog::log("[smi] Bluetooth audio search %s rc=0x%X",
                              start ? "start" : "stop", result);
        pushCommandResult(requestId, result,
                          start ? "StartAudioDiscovery" : "StopAudioDiscovery");
        return;
    }

    case smi::SystemMessage::SetLockScreen: {
        auto args = reader.pop<smi::LockScreenArgs>();
        g_lockScreenEnabled.store(args.enabled != 0);
        const uint8_t pb = args.power_button > 2 ? 0 : args.power_button;
        g_powerButtonAction.store(pb);
        switchu::FileLog::log("[smi] lock screen %s power_button=%u",
                              args.enabled ? "enabled" : "disabled",
                              (unsigned)pb);
        pushCommandResult(requestId, 0, "SetLockScreen");
        g_bootLockScreenSeen = true;
        g_menuLockScreenTick = armGetSystemTick();
        return;
    }

    case smi::SystemMessage::SetBrightness: {
        auto args = reader.pop<smi::BrightnessArgs>();
        Result rc = MAKERESULT(Module_Libnx, 1);
        if (g_lblReady) {
            const float v = args.brightness < 0.05f ? 0.05f
                : (args.brightness > 1.f ? 1.f : args.brightness);
            lblDisableAutoBrightnessControl();
            rc = lblSetCurrentBrightnessSetting(v);
            if (R_SUCCEEDED(rc))
                rc = lblApplyCurrentBrightnessSettingToBacklight();
            if (R_SUCCEEDED(rc))
                lblSaveCurrentSetting();
        }
        switchu::FileLog::log("[smi] SetBrightness %.3f lbl=%d rc=0x%X",
                              args.brightness, g_lblReady ? 1 : 0, rc);
        pushCommandResult(requestId, rc, "SetBrightness");
        return;
    }

    case smi::SystemMessage::MenuReady:
        switchu::FileLog::log("[smi] menu ready");
        g_menuReadyThisSession = true;
        g_menuReadyTick = armGetSystemTick();
        g_menuGfxRelaunchTries = 0;
        g_menuGfxRelaunchDelay = 0;
        g_menuGfxRelaunchPending = false;
        g_menuGfxAwaitingReady = false;
        g_menuGfxReadyWatchdog = 0;
        clearLastGfxFailMarker();
        g_lastOperationFailure = {};
        g_batteryRefreshPending.store(true);
        g_batteryReadyPushesLeft = 3;
        shortenCatalogHold(kCatalogHoldAfterMenuReadyNs);
        restoreNormalPerformance("menu-ready");
        break;

    case smi::SystemMessage::MenuClosing:
        switchu::FileLog::log("[smi] menu closing");
        break;

    }

}

static Result relaunchMenuAfterApplet(const char* appletName) {
    const auto status = buildSystemStatus();
    const Result rc = daemon::menu_la::launch(smi::MenuStartMode::AppletReturn, status);
    switchu::FileLog::log(
        "[action] %s menu restore rc=0x%X module=%u desc=%u running=%d suspended=0x%016lX",
        appletName, rc, R_MODULE(rc), R_DESCRIPTION(rc), status.app_running ? 1 : 0,
        status.suspended_app_id);
    return rc;
}

static bool handleAction(daemon::SystemAction& action) {
    if (daemon::menu_la::hasHolder() || g_foregroundAppletActive)
        return false;

    switchu::FileLog::log("[action] handling type=%u", (u32)action.type);
    switch (action.type) {
        case daemon::SystemActionType::LaunchApplication: {
            clearFullRamHomebrewEcs("launch-app");
            if (switchu::pctl_honor::shouldBlockApplicationStart()) {
                switchu::FileLog::log(
                    "[action] launch blocked by pctl tid=0x%016lX", action.titleId);
                g_parentalLockActive.store(true);
                recordOperationResult(action.requestId, smi::SystemMessage::LaunchApplication,
                                      MAKERESULT(Module_Libnx, LibnxError_BadInput),
                                      action.titleId);
                daemon::menu_la::launch(smi::MenuStartMode::LockScreen, buildSystemStatus());
                return true;
            }
            Result rc = daemon::app::launch(action.titleId, action.uid);
            recordOperationResult(action.requestId, smi::SystemMessage::LaunchApplication,
                                  rc, action.titleId);
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[action] launch 0x%016lX FAIL: 0x%X", action.titleId, rc);
                daemon::menu_la::launch(smi::MenuStartMode::MainMenu,
                                        buildSystemStatus());
            } else {
                const Result startRc = switchu::pctl_honor::startPlayTimer();
                switchu::FileLog::log("[action] pctl StartPlayTimer rc=0x%X", startRc);
            }
            return true;
        }

        case daemon::SystemActionType::ResumeApplication: {
            if (switchu::pctl_honor::shouldBlockApplicationStart()) {
                switchu::FileLog::log("[action] resume blocked by pctl");
                g_parentalLockActive.store(true);
                recordOperationResult(action.requestId, smi::SystemMessage::ResumeApplication,
                                      MAKERESULT(Module_Libnx, LibnxError_BadInput),
                                      daemon::app::suspendedTitleId());
                daemon::menu_la::launch(smi::MenuStartMode::LockScreen, buildSystemStatus());
                return true;
            }
            switchu::FileLog::logCommit("[action] resume: calling app::resume()");
            Result rc = daemon::app::resume();
            switchu::FileLog::logCommit("[action] resume: app::resume() -> 0x%X", rc);
            recordOperationResult(action.requestId, smi::SystemMessage::ResumeApplication,
                                  rc, daemon::app::suspendedTitleId());
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[action] resume FAIL: 0x%X", rc);
                daemon::menu_la::launch(smi::MenuStartMode::MainMenu,
                                        buildSystemStatus());
            } else {
                const Result startRc = switchu::pctl_honor::startPlayTimer();
                switchu::FileLog::log("[action] pctl StartPlayTimer rc=0x%X", startRc);
            }
            return true;
        }

        case daemon::SystemActionType::ParentalAuthenticate: {
            const auto mode = static_cast<smi::ParentalAuthMode>(action.parentalAuthMode);
            switchu::FileLog::log("[action] parental auth (pctlauth) mode=%u tid=0x%016lX",
                                  (unsigned)action.parentalAuthMode, action.titleId);
            // Same foreground dance as launchLibraryApplet: PIN owns the display,
            // then we must reclaim FG before launch/resume or the title can start
            // invisible (black screen until HOME / relaunch).
            {
                const Result fgRc = appletRequestToGetForeground();
                switchu::FileLog::log(
                    "[action] parental auth RequestToGetForeground (pre) rc=0x%X", fgRc);
            }
            g_foregroundAppletActive = true;
            g_pendingForegroundAppletHome = false;
            // pctlauth needs the privileged session free — no held pctl handle here.
            Result rc = pctlauthShow(false);
            g_foregroundAppletActive = false;
            {
                const Result fgRc = appletRequestToGetForeground();
                switchu::FileLog::log(
                    "[action] parental auth RequestToGetForeground (post) rc=0x%X", fgRc);
            }
            handleAppletMessages();
            switchu::FileLog::log("[action] pctlauthShow rc=0x%X", rc);
            // 0x690 = library applet canceled (user backed out of PIN). Not a hard failure.
            constexpr Result kAppletCanceled = 0x690;
            if (rc == kAppletCanceled) {
                switchu::FileLog::log(
                    "[action] parental auth canceled — HOME usable, play still gated");
                recordOperationResult(action.requestId, smi::SystemMessage::ParentalAuthenticate, 0);
                g_lastOperationFailure = {};
                g_parentalLockActive.store(true);
                daemon::menu_la::launch(smi::MenuStartMode::MainMenu, buildSystemStatus());
                return true;
            }
            recordOperationResult(action.requestId, smi::SystemMessage::ParentalAuthenticate, rc);

            bool temporary = false;
            const Result tempRc = switchu::pctl_honor::isTemporaryUnlocked(&temporary);
            const bool unlocked = R_SUCCEEDED(rc)
                && (R_FAILED(tempRc) || temporary
                    || !switchu::pctl_honor::playCurrentlyBlocked());

            if (!unlocked) {
                g_parentalLockActive.store(true);
                g_nextStatusLockWake.store(1);
                daemon::menu_la::launch(smi::MenuStartMode::LockScreen, buildSystemStatus());
                return true;
            }

            g_parentalLockActive.store(false);
            if (mode == smi::ParentalAuthMode::Launch && action.titleId != 0) {
                // Intended title (e.g. PlayGuard) — not whatever was suspended.
                if (daemon::app::isRunning()
                    && daemon::app::suspendedTitleId() != action.titleId) {
                    const Result termRc = daemon::app::terminate();
                    switchu::FileLog::log(
                        "[action] parental auth terminate other before launch rc=0x%X", termRc);
                }
                Result launchRc = daemon::app::launch(action.titleId, action.uid);
                switchu::FileLog::log("[action] parental auth → launch 0x%016lX rc=0x%X",
                                      action.titleId, launchRc);
                if (R_SUCCEEDED(launchRc)) {
                    switchu::pctl_honor::startPlayTimer();
                    return true;
                }
            } else if (mode == smi::ParentalAuthMode::Resume && daemon::app::isRunning()) {
                Result resumeRc = daemon::app::resume();
                switchu::FileLog::log("[action] parental auth → resume rc=0x%X", resumeRc);
                if (R_SUCCEEDED(resumeRc)) {
                    switchu::pctl_honor::startPlayTimer();
                    return true;
                }
            }
            daemon::menu_la::launch(smi::MenuStartMode::MainMenu, buildSystemStatus());
            return true;
        }

        case daemon::SystemActionType::LaunchHomebrewNro: {
            const char* nroPath = action.homebrewPath[0]
                ? action.homebrewPath
                : smi::kManagerNroPath;
            switchu::FileLog::log("[action] homebrew NRO path=%s", nroPath);

            // PhotoViewer (100D) is SwitchU menu. Take over DataErase for uLoader.
            Result rc = daemon::unregisterExternalContent(smi::kHomebrewLoaderProgramId);
            switchu::FileLog::log("[action] homebrew clear prior ECS rc=0x%X", rc);
            rc = daemon::registerExternalContent(smi::kHomebrewLoaderProgramId,
                                                 smi::kHomebrewLoaderExefsPath);
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[action] homebrew ECS register FAIL: 0x%X", rc);
                recordOperationResult(action.requestId,
                                      smi::SystemMessage::LaunchHomebrewNro, rc);
                relaunchMenuAfterApplet("Homebrew");
                return true;
            }

            smi::HomebrewTargetInput target{};
            target.magic = smi::HomebrewTargetInput::Magic;
            target.target_once = 1;
            std::snprintf(target.nro_path, sizeof(target.nro_path), "%s", nroPath);
            std::snprintf(target.nro_argv, sizeof(target.nro_argv), "%s", nroPath);
            std::snprintf(target.menu_caption, sizeof(target.menu_caption), "%s",
                          "SwitchU");

            rc = launchLibraryApplet(AppletId_LibraryAppletDataErase,
                                     "HomebrewLoader",
                                     &target,
                                     sizeof(target),
                                     0x1);
            switchu::FileLog::log("[action] homebrew loader finished rc=0x%X", rc);
            daemon::unregisterExternalContent(smi::kHomebrewLoaderProgramId);
            recordOperationResult(action.requestId,
                                  smi::SystemMessage::LaunchHomebrewNro, rc);
            relaunchMenuAfterApplet("Homebrew");
            return true;
        }

        case daemon::SystemActionType::LaunchHomebrewFullRam: {
            clearFullRamHomebrewEcs("re-launch");
            const uint64_t donor = action.titleId;
            if (donor == 0) {
                recordOperationResult(action.requestId,
                                      smi::SystemMessage::LaunchHomebrewFullRam,
                                      MAKERESULT(Module_Libnx, LibnxError_BadInput), 0);
                daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                        buildSystemStatus());
                return true;
            }
            Result rc = daemon::unregisterExternalContent(donor);
            switchu::FileLog::log("[homebrew-fullram] clear prior ECS donor=0x%016lX rc=0x%X",
                                  donor, rc);
            rc = daemon::registerExternalContent(donor, smi::kHomebrewAppLoaderExefsPath);
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[homebrew-fullram] ECS register FAIL donor=0x%016lX rc=0x%X",
                                      donor, rc);
                recordOperationResult(action.requestId,
                                      smi::SystemMessage::LaunchHomebrewFullRam, rc, donor);
                daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                        buildSystemStatus());
                return true;
            }
            g_fullRamHomebrewDonorId = donor;
            rc = daemon::app::launch(donor, action.uid);
            recordOperationResult(action.requestId,
                                  smi::SystemMessage::LaunchHomebrewFullRam, rc, donor);
            if (R_FAILED(rc)) {
                switchu::FileLog::log("[homebrew-fullram] launch FAIL donor=0x%016lX rc=0x%X",
                                      donor, rc);
                clearFullRamHomebrewEcs("launch-fail");
                daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                        buildSystemStatus());
            }
            return true;
        }

        case daemon::SystemActionType::OpenAlbum:
        case daemon::SystemActionType::OpenNativeAlbum: {
            const bool native = action.type == daemon::SystemActionType::OpenNativeAlbum;
            const auto message = native ? smi::SystemMessage::LaunchNativeAlbum
                                        : smi::SystemMessage::LaunchAlbum;
            Result rc = 0;
            if (native) {
                rc = holdNativeAlbumOverrideKey();
                if (R_FAILED(rc)) {
                    recordOperationResult(action.requestId, message, rc);
                    relaunchMenuAfterApplet("Nintendo Album");
                    return true;
                }
            }
            const u8 albumArg = AlbumLaArg_ShowAllAlbumFilesForHomeMenu;
            rc = launchLibraryApplet(AppletId_LibraryAppletPhotoViewer,
                                     native ? "NintendoAlbum" : "Album",
                                     &albumArg,
                                     sizeof(albumArg),
                                     0x10000,
                                     native ? releaseNativeAlbumKeyHold : nullptr);
            if (native)
                releaseNativeAlbumKeyHold();
            recordOperationResult(action.requestId, message, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] album FAIL: 0x%X", rc);
            relaunchMenuAfterApplet(native ? "Nintendo Album" : "Album");
            return true;
        }

        case daemon::SystemActionType::OpenMiiEditor: {
            const auto miiVer = hosversionAtLeast(10, 2, 0) ? 0x4 : 0x3;
            const MiiLaAppletInput in = {
                .version = miiVer,
                .mode = MiiLaAppletMode_ShowMiiEdit,
                .special_key_code = MiiSpecialKeyCode_Normal,
            };
            Result rc = launchLibraryApplet(AppletId_LibraryAppletMiiEdit,
                                            "MiiEditor", &in, sizeof(in));
            recordOperationResult(action.requestId, smi::SystemMessage::LaunchMiiEditor, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] Mii Editor FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("MiiEditor");
            return true;
        }

        case daemon::SystemActionType::OpenControllers: {
            Result rc = launchControllerPairing();
            recordOperationResult(action.requestId, smi::SystemMessage::LaunchControllers, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] Controllers FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("Controllers");
            return true;
        }

        case daemon::SystemActionType::OpenControllerRemapping: {
            Result rc = launchControllerRemapping();
            recordOperationResult(action.requestId,
                                  smi::SystemMessage::LaunchControllerRemapping, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] Controller remapping FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("ControllerRemapping");
            return true;
        }

        case daemon::SystemActionType::OpenNetConnect: {
            const u32 netType = 1;
            Result rc = launchLibraryApplet(AppletId_LibraryAppletNetConnect,
                                            "NetConnect", &netType,
                                            sizeof(netType), 1);
            recordOperationResult(action.requestId, smi::SystemMessage::LaunchNetConnect, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] NetConnect FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("NetConnect");
            return true;
        }

        case daemon::SystemActionType::OpenUserPage: {
            Result rc = launchUserProfile(action.uid);
            recordOperationResult(action.requestId, smi::SystemMessage::LaunchUserPage, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] User Page FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("UserPage");
            return true;
        }

        case daemon::SystemActionType::OpenUserCreator: {
            switchu::FileLog::log("[applet] launching system user creator");
            appletRequestToGetForeground();
            g_foregroundAppletActive = true;
            g_pendingForegroundAppletHome = false;
            // pselShowUserCreator() first calls accountIsUserRegistrationRequestPermitted(),
            // which acc denies us and turns into 0x6159; drive the applet directly instead.
            PselUiSettings ui{};
            Result rc = pselUiCreate(&ui, PselUiMode_UserCreator);
            if (R_SUCCEEDED(rc))
                rc = pselUiShow(&ui, nullptr);
            if (rc == MAKERESULT(124, 1)) // nn::account::ResultCancelledByUser
                rc = 0;
            g_foregroundAppletActive = false;
            recordOperationResult(action.requestId,
                                  smi::SystemMessage::LaunchUserCreator, rc);
            if (R_FAILED(rc))
                switchu::FileLog::log("[action] user creator FAIL: 0x%X", rc);
            relaunchMenuAfterApplet("UserCreator");
            return true;
        }
    }

    return false;
}

static bool consumeOneAction() {
    if (g_actionQueue.empty() || daemon::menu_la::hasHolder() ||
        g_foregroundAppletActive)
        return false;

    daemon::SystemAction action{};
    if (!g_actionQueue.pop(action))
        return false;
    return handleAction(action);
}

static void mainLoop() {
    handleGeneralChannel();
    handleAppletMessages();
    handleMenuCommand();

    // SPSM terminates the process asynchronously. Do not schedule catalogue,
    // cache or logging work after the power request has begun.
    if (g_powerSequenceStarted.load())
        return;

    honorPlayTimerTick();

    bool didWork = false;

    if (g_eventRefreshPending.load() && shouldDeferViewPolling()) {
        g_eventPollCountdown = kViewPollIntervalTicks;
        g_eventPollsRemaining = 1;
    } else if (g_eventRefreshPending.exchange(false)) {
        if (!g_initialEventSkipped) {
            g_initialEventSkipped = true;
            g_appCatalogRefreshPending.store(false);
            clearCatalogHold();
            switchu::FileLog::log("[views] skipping initial catch-up event");
        } else {
            switchu::FileLog::log("[views] app record event — starting poll");
            // First poll runs almost immediately (~50ms) so gamecard
            // insert/eject reflects on HOME right away (#252).
            g_eventPollCountdown  = 5;
            g_eventPollsRemaining = kViewPollAttempts;
        }
    }

    // Worker finished ns list + views: bookkeeping + publish stay on main.
    if (g_asyncCatalogDone.load()) {
        const bool failed = g_asyncCatalogFailed.exchange(false);
        bool catalogChanged = false;
        bool ok = false;
        if (!failed) {
            applyCatalogRebuildBookkeeping(g_asyncCatalog);
            ok = finishCatalogRebuild(g_asyncCatalog, &catalogChanged);
        }
        g_asyncCatalog = CatalogRebuildCtx{};
        g_asyncCatalogDone.store(false);
        g_asyncCatalogInFlight.store(false);
        if (ok && catalogChanged) {
            if (daemon::menu_la::isActive())
                pushNotification(smi::MenuMessage::AppRecordsChanged);
            else
                g_catalogChangedWhileMenuAway.store(true);
        }
        didWork = true;
    }
    if (g_appCatalogRefreshPending.load() && !g_asyncCatalogInFlight.load() &&
        !shouldDeferCatalogRebuild() && catalogHoldRemainingNs() == 0) {
        g_appCatalogRefreshPending.store(false);
        clearCatalogHold();
        if (recordEventNeedsCatalogRebuild()) {
            if (g_catalogViewsStarted) {
                if (startAsyncCatalogRebuild("record-event"))
                    didWork = true;
            } else if (!(daemon::menu_la::isActive() && daemon::app::isRunning())) {
                bool catalogChanged = false;
                if (rebuildAppCatalog("record-event", &catalogChanged)) {
                    if (catalogChanged) {
                        if (daemon::menu_la::isActive())
                            pushNotification(smi::MenuMessage::AppRecordsChanged);
                        else
                            g_catalogChangedWhileMenuAway.store(true);
                    }
                    didWork = true;
                }
            }
        }
    }
    if (g_bootCatalogRebuildPending && !g_asyncCatalogInFlight.load() &&
        !shouldDeferCatalogRebuild() && catalogHoldRemainingNs() == 0 &&
        (g_bootLockScreenSeen ||
         elapsedNsSince(g_bootCatalogScheduledTick) >= kBootRebuildMaxWaitNs)) {
        g_bootCatalogRebuildPending = false;
        if (g_catalogViewsStarted) {
            if (startAsyncCatalogRebuild("boot-deferred"))
                didWork = true;
        } else {
            bool catalogChanged = false;
            if (rebuildAppCatalog("boot-deferred", &catalogChanged)) {
                if (catalogChanged) {
                    if (daemon::menu_la::isActive())
                        pushNotification(smi::MenuMessage::AppRecordsChanged);
                    else
                        g_catalogChangedWhileMenuAway.store(true);
                }
                didWork = true;
            }
        }
    }
    if (g_controlCacheRefreshPending.load() && !controlCacheHoldActive() &&
        g_controlCacheRefreshPending.exchange(false)) {
        g_controlCacheHoldStartTick.store(0);
        if (daemon::menu_la::isActive())
            pushNotification(smi::MenuMessage::AppRecordsChanged);
        else
            g_catalogChangedWhileMenuAway.store(true);
        didWork = true;
    }
    if (g_eventPollsRemaining > 0 && shouldDeferViewPolling()) {
        g_eventPollCountdown = kViewPollIntervalTicks;
    } else if (g_eventPollsRemaining > 0 && --g_eventPollCountdown == 0) {
        bool stopPolling = false;
        bool needFullReload = sendViewFlagsUpdates(&stopPolling);
        if (needFullReload) {
            // sendViewFlagsUpdates() already armed g_appCatalogRefreshPending;
            // let the async catalog rebuild write the fresh applist.bin before
            // notifying the menu (pushing AppRecordsChanged here makes the menu
            // reload the stale catalog — #252).
            g_eventPollsRemaining = 0;
        } else if (stopPolling) {
            g_eventPollsRemaining = 0;
        } else {
            --g_eventPollsRemaining;
            if (g_eventPollsRemaining > 0)
                g_eventPollCountdown = kViewPollIntervalTicks;
        }
    }
    if (g_eventGcMountFailure.exchange(false)) {
        if (daemon::menu_la::isActive()) {
            pushNotification(smi::MenuMessage::GameCardMountFailure, 0,
                             (uint32_t)g_eventGcMountRc.load());
            // Give a re-seated card a moment to settle, then force one fresh
            // catalog read (the record-event gate may see no change and skip).
            g_gcMountRetryStartTick = armGetSystemTick();
        }
    }
    if (g_gcMountRetryStartTick != 0) {
        if (!daemon::menu_la::isActive() ||
            elapsedNsSince(g_gcMountRetryStartTick) > kGcMountRetryGiveUpNs) {
            g_gcMountRetryStartTick = 0;
        } else if (elapsedNsSince(g_gcMountRetryStartTick) >= kGcMountRetryDelayNs &&
                   g_catalogViewsStarted && !g_asyncCatalogInFlight.load() &&
                   !shouldDeferCatalogRebuild()) {
            g_gcMountRetryStartTick = 0;
            if (startAsyncCatalogRebuild("gc-mount-retry")) {
                switchu::FileLog::log("[gc] mount-failure re-check queued");
                didWork = true;
            }
        }
    }
    // Keep the request until a menu is actually there AND PSM answers. Clearing
    // the flag on a failed query left HOME stuck at the widget's unknown→0%
    // render until the next dock/undock PSM event.
    if ((g_batteryRefreshPending.load() || g_batteryReadyPushesLeft > 0)
        && daemon::menu_la::isActive()) {
        if (pushBatteryStatusNotification(true)) {
            g_batteryRefreshPending.store(false);
            if (g_batteryReadyPushesLeft > 0)
                --g_batteryReadyPushesLeft;
        }
    } else if (daemon::menu_la::isActive()) {
        const uint64_t now = armGetSystemTick();
        if (g_lastBatteryPollTick == 0
            || armTicksToNs(now - g_lastBatteryPollTick) >= kBatteryHeartbeatNs) {
            // Force every ~2 min so a missed InteractiveInData still reconciles
            // even when PSM reports the same percent as the last successful push.
            static uint8_t s_batteryHeartbeatGen = 0;
            const bool forceReconcile = (++s_batteryHeartbeatGen % 4u) == 0u;
            pushBatteryStatusNotification(forceReconcile);
        }
    }

    if (g_catalogChangedWhileMenuAway.load() && daemon::menu_la::isActive()) {
        g_catalogChangedWhileMenuAway.store(false);
        switchu::FileLog::log(
            "[catalog] delivering coalesced refresh after menu relaunch");
        pushNotification(smi::MenuMessage::AppRecordsChanged);
        didWork = true;
    }

    if (g_menuRelaunchCooldown > 0)
        --g_menuRelaunchCooldown;
    if (g_menuGfxRelaunchDelay > 0)
        --g_menuGfxRelaunchDelay;
    if (g_menuGfxAwaitingReady && g_menuGfxReadyWatchdog > 0)
        --g_menuGfxReadyWatchdog;

    // Gfx-relaunch zombie: holder alive, never reached MenuReady. Tear down and
    // stop auto-opening Album - another launch here was seen to cascade into vi.
    if (g_menuGfxAwaitingReady
        && g_menuGfxReadyWatchdog == 0
        && daemon::menu_la::hasHolder()
        && !g_menuReadyThisSession
        && !g_menuGfxRelaunchPending) {
        const uint64_t suspended = daemon::app::suspendedTitleId();
        switchu::FileLog::logCommit(
            "[main] gfx ready watchdog; terminating hung menu try=%d/%d suspended=0x%016lX",
            g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries, suspended);
        g_menuGfxAwaitingReady = false;
        const Result termRc = daemon::menu_la::terminate(kMenuGfxWatchdogTerminateNs);
        switchu::FileLog::logCommit("[main] gfx ready watchdog terminate rc=0x%X", termRc);
        g_menuReadyThisSession = false;
        g_menuGfxRelaunchPending = false;
        if (g_menuGfxRelaunchTries < kMenuGfxRelaunchMaxTries)
            g_menuGfxRelaunchTries = kMenuGfxRelaunchMaxTries;
        if (g_menuRelaunchCooldown < 500)
            g_menuRelaunchCooldown = 500;
        switchu::FileLog::logCommit(
            "[main] gfx ready watchdog; NOT relaunching after hang (tries=%d/%d) "
            "press HOME again suspended=0x%016lX",
            g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries, suspended);
        didWork = true;
    }

    if (daemon::menu_la::checkFinished()) {
        g_menuGfxAwaitingReady = false;
        g_menuGfxReadyWatchdog = 0;
        const uint64_t runtimeNs = daemon::menu_la::lastRuntimeNs();
        const bool sawReady = g_menuReadyThisSession;
        g_menuReadyThisSession = false;
        const uint64_t suspended = daemon::app::suspendedTitleId();
        const unsigned long sinceLaunchMs = g_lastMenuLaunchTick
            ? static_cast<unsigned long>(
                  armTicksToNs(armGetSystemTick() - g_lastMenuLaunchTick) / 1'000'000ULL)
            : 0UL;
        char failStep[64] = {};
        Result failRc = 0;
        const bool haveGfxFail = !sawReady && readLastGfxFailMarker(failStep, sizeof(failStep), &failRc);
        switchu::FileLog::logCommit(
            "[main] menu exited (reason=%d runtime=%lums ready=%d suspended=0x%016lX "
            "since_launch=%lums source=%s gfx_fail=%d step=%s rc=0x%X)",
            (int)daemon::menu_la::exitReason(),
            static_cast<unsigned long>(runtimeNs / 1'000'000ULL),
            sawReady ? 1 : 0,
            suspended,
            sinceLaunchMs,
            g_lastMenuLaunchSource ? g_lastMenuLaunchSource : "unknown",
            haveGfxFail ? 1 : 0,
            haveGfxFail ? failStep : "-",
            haveGfxFail ? failRc : 0);

        // Close Software handoff: menu is gone — same safe order as
        // replace-before-launch. Terminate then soft-return HOME.
        if (g_pendingTerminateAfterMenuExit) {
            const uint64_t closingId = g_pendingTerminateAfterMenuExitTitle != 0
                ? g_pendingTerminateAfterMenuExitTitle
                : suspended;
            g_pendingTerminateAfterMenuExit = false;
            g_pendingTerminateAfterMenuExitTitle = 0;
            switchu::FileLog::logCommit(
                "[main] terminate after menu exit title=0x%016lX", closingId);
            const Result termRc = daemon::app::terminate();
            clearFullRamHomebrewEcs("close-software");
            switchu::FileLog::logCommit(
                "[main] terminate-after-menu-exit rc=0x%X — AppletReturn", termRc);
            restoreNormalPerformance("close-software");
            armCatalogHold(kCatalogHoldAfterAppExitNs);
            noteMenuLaunch("close-software");
            daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                    buildSystemStatus());
            didWork = true;
            // Skip gfx-relaunch / fast-exit handling for this intentional exit.
            return;
        }
        if (runtimeNs < 1'000'000'000ULL)
            ++g_menuFastExitCount;
        else
            g_menuFastExitCount = 0;
        if (g_menuFastExitCount >= 3) {
            g_menuRelaunchCooldown = 500;
            switchu::FileLog::log("[main] menu fast-exit guard active count=%d cooldown=%d",
                                  g_menuFastExitCount, g_menuRelaunchCooldown);
            g_menuFastExitCount = 0;
        }
        // Exit before MenuReady:
        // - Sticky gfx_fail (0xF601): do NOT auto-relaunch; press HOME again.
        // - Early exit without marker: one soft auto-retry (often recovers).
        // - Hung MenuReady path above never schedules another open.
        const bool softRetryCandidate = !sawReady && !haveGfxFail
            && runtimeNs < kMenuEarlyExitNs;
        const bool stickyGfxFailStop = !sawReady && haveGfxFail;
        if (softRetryCandidate
            && g_menuRelaunchCooldown <= 0
            && g_actionQueue.empty()
            && !g_pendingHomeMenuLaunch
            && !g_foregroundAppletActive
            && !g_menuGfxRelaunchPending
            && g_menuGfxRelaunchTries < kMenuGfxRelaunchMaxTries) {
            ++g_menuGfxRelaunchTries;
            g_menuGfxRelaunchDelay = kMenuGfxRelaunchDelayTicksTry1;
            g_menuGfxRelaunchPending = true;
            switchu::FileLog::logCommit(
                "[main] menu died before ready; scheduling gfx relaunch try=%d/%d "
                "delay_ticks=%d (~%dms) suspended=0x%016lX gfx_fail=0 runtime=%lums",
                g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries, g_menuGfxRelaunchDelay,
                g_menuGfxRelaunchDelay * 10, suspended,
                static_cast<unsigned long>(runtimeNs / 1'000'000ULL));
        } else if (sawReady) {
            g_menuGfxRelaunchTries = 0;
            g_menuGfxRelaunchPending = false;
        } else if (stickyGfxFailStop || softRetryCandidate) {
            if (g_menuGfxRelaunchTries < kMenuGfxRelaunchMaxTries)
                g_menuGfxRelaunchTries = kMenuGfxRelaunchMaxTries;
            if (g_menuRelaunchCooldown < 500)
                g_menuRelaunchCooldown = 500;
            switchu::FileLog::logCommit(
                "[main] menu died before ready; NOT relaunching "
                "(sticky_gfx_fail=%d tries=%d/%d cooldown=%d pending_home=%d "
                "fg_applet=%d actions=%zu step=%s rc=0x%X) press HOME again "
                "suspended=0x%016lX",
                stickyGfxFailStop ? 1 : 0,
                g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries, g_menuRelaunchCooldown,
                g_pendingHomeMenuLaunch ? 1 : 0, g_foregroundAppletActive ? 1 : 0,
                g_actionQueue.size(),
                haveGfxFail ? failStep : "-",
                haveGfxFail ? failRc : 0,
                suspended);
        } else if (!sawReady) {
            if (g_menuRelaunchCooldown < 500)
                g_menuRelaunchCooldown = 500;
            switchu::FileLog::logCommit(
                "[main] menu exited without ready; no gfx recovery "
                "(runtime=%lums gfx_fail=0) suspended=0x%016lX",
                static_cast<unsigned long>(runtimeNs / 1'000'000ULL), suspended);
        }
        didWork = true;
    }

    if (g_menuGfxRelaunchPending
        && g_menuGfxRelaunchDelay == 0
        && !daemon::menu_la::hasHolder()
        && !g_pendingHomeMenuLaunch
        && !g_foregroundAppletActive
        && g_actionQueue.empty()
        && g_menuRelaunchCooldown <= 0) {
        g_menuGfxRelaunchPending = false;
        switchu::FileLog::logCommit(
            "[main] gfx relaunch firing try=%d/%d suspended=0x%016lX settle_ms=%lu",
            g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries,
            daemon::app::suspendedTitleId(),
            static_cast<unsigned long>(kHomeMenuGfxFailSettleNs / 1'000'000ULL));
        g_menuReadyThisSession = false;
        g_menuGfxAwaitingReady = false;
        g_menuGfxReadyWatchdog = 0;
        svcSleepThread(kHomeMenuGfxFailSettleNs);
        noteMenuLaunch("gfx-relaunch");
        const Result rc = daemon::menu_la::launch(smi::MenuStartMode::MainMenu,
                                                  buildSystemStatus());
        switchu::FileLog::logCommit("[main] gfx relaunch rc=0x%X", rc);
        if (R_SUCCEEDED(rc)) {
            g_menuGfxAwaitingReady = true;
            g_menuGfxReadyWatchdog = kMenuGfxReadyWatchdogTicks;
        } else {
            switchu::FileLog::logCommit(
                "[main] gfx relaunch failed; NOT retrying automatically "
                "(tries=%d/%d) press HOME again",
                g_menuGfxRelaunchTries, kMenuGfxRelaunchMaxTries);
        }
        didWork = true;
    }

    if (g_pendingHomeMenuLaunch
        && armTicksToNs(armGetSystemTick() - g_pendingHomeMenuStartedAt)
               >= kHomeForegroundHandoffDeadlineNs) {
        expirePendingHomeHandoff("main");
        didWork = true;
    }

    didWork |= consumeOneAction();
    didWork |= finishTerminateWorker();

    // Skip while Close Software owns the Join (avoids racing the terminate worker).
    if (!g_terminateWorkerBusy.load(std::memory_order_acquire)
        && daemon::app::checkFinished()) {
        switchu::FileLog::log("[main] app exited");
        clearFullRamHomebrewEcs("app-exit");
        restoreNormalPerformance("app-exit");
        if (g_pendingHomeMenuLaunch) {
            switchu::FileLog::log("[main] clearing pending HOME foreground handoff: app exited");
            g_pendingHomeMenuLaunch = false;
            g_pendingHomeMenuSource = nullptr;
            g_pendingHomeMenuStartedAt = 0;
            g_pendingHomeMenuMode = smi::MenuStartMode::MainMenu;
            g_pendingHomeMenuLockWake = 0;
        }
        if (daemon::menu_la::isActive()) {
            // Menu stayed up — still keep catalog/views off the nav path briefly
            // while the closed title's FS teardown settles.
            armCatalogHold(kCatalogHoldAfterAppExitNs);
            pushNotification(smi::MenuMessage::ApplicationExited);
        } else {
            // AppletReturn: leave splash + lean init + no cold-boot Lock.
            armCatalogHold(kCatalogHoldAfterAppExitNs);
            noteMenuLaunch("app-exit");
            daemon::menu_la::launch(smi::MenuStartMode::AppletReturn, buildSystemStatus());
        }
        didWork = true;
    }

    if (!didWork && g_menuRelaunchCooldown <= 0 && g_actionQueue.empty() &&
        !daemon::app::isRunning() && !daemon::menu_la::hasHolder() &&
        !g_foregroundAppletActive
        && !g_menuGfxRelaunchPending
        && !g_menuGfxAwaitingReady
        && g_menuGfxRelaunchTries < kMenuGfxRelaunchMaxTries) {
        // Soft session restore (Close Software / homebrew Exit often lands here
        // after the menu holder dies). Prefer AppletReturn over MainMenu so we
        // do not treat it like StartupBoot (Lock + cold laggy init).
        switchu::FileLog::log("[main] no app/menu active; soft-relaunching menu (AppletReturn)");
        armCatalogHold(kCatalogHoldAfterAppExitNs);
        noteMenuLaunch("soft-relaunch");
        daemon::menu_la::launch(smi::MenuStartMode::AppletReturn, buildSystemStatus());
    }

    applyPendingMenuAlonePerformanceBump();
}

static bool mainLoopNeedsFastTick() {
    if (g_powerSequenceStarted.load())
        return false;
    if (shouldDeferViewPolling()) {
        return g_menuRelaunchCooldown > 0 || g_menuGfxRelaunchDelay > 0
            || g_menuGfxRelaunchPending || g_menuGfxAwaitingReady
            || !g_actionQueue.empty();
    }
    return g_eventPollsRemaining > 0
        || (g_bootCatalogRebuildPending && !g_asyncCatalogInFlight.load())
        || (g_appCatalogRefreshPending.load() && !g_asyncCatalogInFlight.load())
        || g_asyncCatalogDone.load()
        || g_controlCacheRefreshPending.load()
        || g_menuRelaunchCooldown > 0
        || g_menuGfxRelaunchDelay > 0
        || g_menuGfxRelaunchPending
        || g_menuGfxAwaitingReady
        || !g_actionQueue.empty();
}

static void waitForMainWork() {
    Waiter waiters[6]{};
    s32 waiterCount = 0;

    if (Event* messageEvent = appletGetMessageEvent())
        waiters[waiterCount++] = waiterForEvent(messageEvent);
    if (g_generalChannelEventReady)
        waiters[waiterCount++] = waiterForEvent(&g_generalChannelEvent);

    waiters[waiterCount++] = waiterForUEvent(&g_mainWakeEvent);

    if (Event* commandEvent = daemon::menu_la::commandEvent())
        waiters[waiterCount++] = waiterForEvent(commandEvent);
    if (Event* menuStateEvent = daemon::menu_la::stateChangedEvent())
        waiters[waiterCount++] = waiterForEvent(menuStateEvent);
    if (Event* appStateEvent = daemon::app::stateChangedEvent())
        waiters[waiterCount++] = waiterForEvent(appStateEvent);

    if (waiterCount == 0) {
        svcSleepThread(1'000'000'000ULL);
        return;
    }

    s32 signalledIndex = -1;
    const u64 timeout = mainLoopNeedsFastTick()
        ? 10'000'000ULL
        : 1'000'000'000ULL;
    static Result s_lastWaitFailure = 0;
    static uint32_t s_waitFailureRepeatCount = 0;
    const Result rc = waitObjects(&signalledIndex, waiters, waiterCount, timeout);
    if (R_FAILED(rc) && rc != KERNELRESULT(TimedOut)) {
        if (rc == s_lastWaitFailure) {
            ++s_waitFailureRepeatCount;
        } else {
            s_lastWaitFailure = rc;
            s_waitFailureRepeatCount = 1;
        }
        if (s_waitFailureRepeatCount <= 3 || (s_waitFailureRepeatCount % 120) == 0) {
            switchu::FileLog::log("[main] waitObjects FAIL: 0x%X count=%u waiters=%d",
                                  rc,
                                  (unsigned)s_waitFailureRepeatCount,
                                  (int)waiterCount);
        }
        // Applet holder or applet-manager events can be rejected by waitObjects
        // while foreground ownership is changing. The next main-loop tick polls
        // all holders and channels again, so keep a conservative backoff instead
        // of turning an invalid waiter into a hot loop.
        svcSleepThread(100'000'000ULL);
    } else {
        s_lastWaitFailure = 0;
        s_waitFailureRepeatCount = 0;
    }
}


static Thread g_eventThread = {};
static std::atomic<bool> g_eventRunning{false};

static void eventManagerThreadFunc(void* arg) {
    (void)arg;
    switchu::FileLog::log("[event] thread alive");

    Event recordEvent = {};
    Result rc = nsGetApplicationRecordUpdateSystemEvent(&recordEvent);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[event] nsGetApplicationRecordUpdateSystemEvent FAIL: 0x%X", rc);
        return;
    }
    switchu::FileLog::log("[event] registered ApplicationRecordUpdateSystemEvent");

    Event gcMountFailEvent = {};
    bool hasGcEvent = false;
    if (hosversionAtLeast(3, 0, 0)) {
        rc = nsGetGameCardMountFailureEvent(&gcMountFailEvent);
        if (R_SUCCEEDED(rc)) {
            hasGcEvent = true;
            switchu::FileLog::log("[event] registered GameCardMountFailureEvent");
        } else {
            switchu::FileLog::log("[event] nsGetGameCardMountFailureEvent FAIL: 0x%X", rc);
        }
    } else {
        switchu::FileLog::log("[event] GameCardMountFailureEvent not supported on this firmware");
    }

    PsmSession psmSession{};
    bool hasPsmEvent = false;
    if (g_psmReady) {
        rc = psmBindStateChangeEvent(&psmSession, true, true, true);
        if (R_SUCCEEDED(rc)) {
            hasPsmEvent = true;
            switchu::FileLog::log("[event] registered PSM state change event");
        } else {
            switchu::FileLog::log("[event] psmBindStateChangeEvent FAIL: 0x%X", rc);
        }
    } else {
        switchu::FileLog::log("[event] PSM unavailable; battery events disabled");
    }

    while (g_eventRunning.load()) {
        s32 evIdx = -1;
        Result waitRc;
        if (hasGcEvent && hasPsmEvent) {
            waitRc = waitMulti(&evIdx, 1'000'000'000ULL,
                waiterForEvent(&recordEvent),
                waiterForEvent(&gcMountFailEvent),
                waiterForEvent(&psmSession.StateChangeEvent));
        } else if (hasGcEvent) {
            waitRc = waitMulti(&evIdx, 1'000'000'000ULL,
                waiterForEvent(&recordEvent),
                waiterForEvent(&gcMountFailEvent));
        } else if (hasPsmEvent) {
            waitRc = waitMulti(&evIdx, 1'000'000'000ULL,
                waiterForEvent(&recordEvent),
                waiterForEvent(&psmSession.StateChangeEvent));
        } else {
            waitRc = waitMulti(&evIdx, 1'000'000'000ULL,
                waiterForEvent(&recordEvent));
        }

        if (waitRc == KERNELRESULT(TimedOut)) continue;
        if (R_FAILED(waitRc)) continue;

        if (evIdx == 0) {
            eventClear(&recordEvent);
            switchu::FileLog::log("[event] ApplicationRecordUpdateSystemEvent fired");

            g_appCatalogRefreshPending.store(true);
            g_eventRefreshPending.store(true);
            ueventSignal(&g_mainWakeEvent);
        } else if (evIdx == 1 && hasGcEvent) {
            eventClear(&gcMountFailEvent);

            Result failRc = switchu::ns::getLastGameCardMountFailure();
            switchu::FileLog::log("[event] GameCardMountFailure rc=0x%X", failRc);

            g_eventGcMountRc.store(failRc);
            g_eventGcMountFailure.store(true);
            ueventSignal(&g_mainWakeEvent);
        } else if ((hasGcEvent && hasPsmEvent && evIdx == 2) ||
                   (!hasGcEvent && hasPsmEvent && evIdx == 1)) {
            eventClear(&psmSession.StateChangeEvent);
            switchu::FileLog::log("[event] PSM state change fired");
            g_batteryRefreshPending.store(true);
            ueventSignal(&g_mainWakeEvent);
        }

        svcSleepThread(100'000ULL);
    }

    eventClose(&recordEvent);
    if (hasGcEvent) eventClose(&gcMountFailEvent);
    if (hasPsmEvent) psmUnbindStateChangeEvent(&psmSession);
    switchu::FileLog::log("[event] thread exiting");
}

static Result startEventManager() {
    g_eventRunning.store(true);
    Result rc = threadCreate(&g_eventThread, eventManagerThreadFunc, nullptr,
                             nullptr, 0x4000, 0x2C, -2);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[event] threadCreate FAIL: 0x%X", rc);
        return rc;
    }
    rc = threadStart(&g_eventThread);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[event] threadStart FAIL: 0x%X", rc);
        threadClose(&g_eventThread);
        return rc;
    }
    switchu::FileLog::log("[event] thread started");
    return 0;
}

static void stopEventManager() {
    g_eventRunning.store(false);
    threadWaitForExit(&g_eventThread);
    threadClose(&g_eventThread);
    switchu::FileLog::log("[event] thread stopped");
}

static Thread g_controlCacheThread = {};
static std::atomic<bool> g_controlCacheRunning{false};
static bool g_controlCacheStarted = false;

static void controlCacheThreadFunc(void* arg) {
    (void)arg;
    switchu::FileLog::log("[control-cache] thread alive");
    switchu::control_cache::ensureDirectory();

    while (g_controlCacheRunning.load()) {
        // Control-data reads also write icon/meta files. Defer them while a
        // game owns the foreground so they cannot contend with LayeredFS I/O.
        if (shouldDeferViewPolling()) {
            svcSleepThread(500'000'000ULL);
            continue;
        }

        uint64_t titleId = 0;
        if (!popControlCacheTitle(titleId)) {
            waitSingle(waiterForUEvent(&g_controlCacheWakeEvent), UINT64_MAX);
            continue;
        }

        if (titleId == 0 || switchu::control_cache::hasMeta(titleId))
            continue;

        auto* controlData = new NsApplicationControlData();
        if (!controlData) {
            switchu::FileLog::log("[control-cache] alloc FAIL title=0x%016lX", titleId);
            svcSleepThread(250'000'000ULL);
            continue;
        }

        size_t controlSize = 0;
        const uint64_t startTick = armGetSystemTick();
        Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage,
                                                titleId,
                                                controlData,
                                                sizeof(*controlData),
                                                &controlSize);
        // Switch 2 Edition titles can leave the legacy control slot without a
        // name; theirs sits in ACD slots 1..3, reachable only through
        // ControlData2. Keep the legacy data if no slot has a name either.
        if (R_FAILED(rc) || controlSize < sizeof(NacpStruct)
            || !switchu::control_cache::hasTitleName(*controlData)) {
            auto* alternate = new NsApplicationControlData();
            for (u8 acdIndex = 1; alternate && acdIndex <= 3; ++acdIndex) {
                u64 alternateSize = 0;
                u32 unk = 0;
                Result alternateRc = nsGetApplicationControlData2(NsApplicationControlSource_Storage,
                                                                  titleId,
                                                                  alternate,
                                                                  sizeof(*alternate),
                                                                  0,
                                                                  acdIndex,
                                                                  &alternateSize,
                                                                  &unk);
                if (R_SUCCEEDED(alternateRc) && alternateSize >= sizeof(NacpStruct)
                    && switchu::control_cache::hasTitleName(*alternate)) {
                    std::swap(controlData, alternate);
                    controlSize = alternateSize;
                    rc = alternateRc;
                    switchu::FileLog::log("[control-cache] 0x%016lX name from acd slot %u",
                                          titleId, acdIndex);
                    break;
                }
            }
            delete alternate;
        }
        const uint64_t elapsedMs = armTicksToNs(armGetSystemTick() - startTick) / 1'000'000ULL;
        if (R_SUCCEEDED(rc) && controlSize >= sizeof(NacpStruct)) {
            const bool ok = switchu::control_cache::writeFromControlData(
                titleId,
                *controlData,
                controlSize);
            switchu::FileLog::log("[control-cache] cached 0x%016lX size=%zu elapsed=%lums ok=%d",
                                  titleId,
                                  controlSize,
                                  static_cast<unsigned long>(elapsedMs),
                                  ok ? 1 : 0);
            if (ok) {
                invalidateControlMeta(titleId);
                if (!g_controlCacheRefreshPending.exchange(true))
                    g_controlCacheHoldStartTick.store(armGetSystemTick());
                ueventSignal(&g_mainWakeEvent);
            }
        } else {
            switchu::FileLog::log("[control-cache] GetControlData FAIL title=0x%016lX rc=0x%X size=%zu elapsed=%lums",
                                  titleId,
                                  rc,
                                  controlSize,
                                  static_cast<unsigned long>(elapsedMs));
        }

        delete controlData;
        svcSleepThread(10'000'000ULL);
    }

    switchu::FileLog::log("[control-cache] thread exiting");
}

static Result startControlCacheWorker() {
    g_controlCacheRunning.store(true);
    Result rc = threadCreate(&g_controlCacheThread, controlCacheThreadFunc, nullptr,
                             nullptr, 0x10000, 0x2D, -2);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[control-cache] threadCreate FAIL: 0x%X", rc);
        return rc;
    }

    rc = threadStart(&g_controlCacheThread);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[control-cache] threadStart FAIL: 0x%X", rc);
        threadClose(&g_controlCacheThread);
        return rc;
    }

    switchu::FileLog::log("[control-cache] thread started");
    g_controlCacheStarted = true;
    return 0;
}

static void stopControlCacheWorker() {
    if (!g_controlCacheStarted)
        return;
    g_controlCacheRunning.store(false);
    ueventSignal(&g_controlCacheWakeEvent);
    threadWaitForExit(&g_controlCacheThread);
    threadClose(&g_controlCacheThread);
    g_controlCacheStarted = false;
    switchu::FileLog::log("[control-cache] thread stopped");
}

static Thread g_catalogViewsThread = {};

// Close Software worker — keeps SMI/main responsive while RequestExit/Join run.
static Thread g_terminateThread = {};
static Result g_terminateWorkerResult = 0;
static uint64_t g_terminateWorkerTitleId = 0;

static void terminateThreadFunc(void* arg) {
    (void)arg;
    g_terminateWorkerResult = daemon::app::terminate();
    g_terminateWorkerDone.store(true, std::memory_order_release);
    ueventSignal(&g_mainWakeEvent);
}

static Result startTerminateWorker(uint64_t titleId) {
    if (g_terminateWorkerBusy.load(std::memory_order_acquire)) {
        switchu::FileLog::log("[app] terminate already in flight title=0x%016lX",
                              g_terminateWorkerTitleId);
        return MAKERESULT(Module_Libnx, 0x1FD);
    }
    if (titleId == 0 && !daemon::app::isRunning()) {
        switchu::FileLog::log("[app] terminate ignored — nothing running");
        return 0;
    }

    g_terminateWorkerBusy.store(true, std::memory_order_release);
    g_terminateWorkerDone.store(false, std::memory_order_release);
    g_terminateWorkerResult = 0;
    g_terminateWorkerTitleId = titleId;
    switchu::FileLog::log("[app] terminate worker start title=0x%016lX", titleId);

    Result rc = threadCreate(&g_terminateThread, terminateThreadFunc, nullptr,
                             nullptr, 0x10000, 0x2D, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&g_terminateThread);
    if (R_FAILED(rc)) {
        g_terminateWorkerBusy.store(false, std::memory_order_release);
        switchu::FileLog::log("[app] terminate worker FAIL: 0x%X — sync fallback", rc);
        const Result termRc = daemon::app::terminate();
        restoreNormalPerformance("terminate-sync");
        if (R_SUCCEEDED(termRc)) {
            armCatalogHold(kCatalogHoldAfterAppExitNs);
            if (daemon::menu_la::isActive())
                pushNotification(smi::MenuMessage::ApplicationExited);
            else {
                noteMenuLaunch("terminate-sync-return");
                daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                        buildSystemStatus());
            }
        }
        return termRc;
    }
    return 0;
}

static bool finishTerminateWorker() {
    if (!g_terminateWorkerDone.load(std::memory_order_acquire))
        return false;
    g_terminateWorkerDone.store(false, std::memory_order_release);
    threadWaitForExit(&g_terminateThread);
    threadClose(&g_terminateThread);
    g_terminateThread = {};

    const Result rc = g_terminateWorkerResult;
    const uint64_t titleId = g_terminateWorkerTitleId;
    g_terminateWorkerBusy.store(false, std::memory_order_release);
    clearFullRamHomebrewEcs("terminate-worker");
    switchu::FileLog::log("[app] terminate worker done title=0x%016lX rc=0x%X menu_active=%d",
                          titleId, rc, daemon::menu_la::isActive() ? 1 : 0);
    // Critical: when the menu stays resident through Close Software we never
    // hit checkFinished()'s app-exit path or a fresh MenuReady. FastLoad boost
    // then outlives the title and HOME crawls (~10fps) until a later relaunch.
    restoreNormalPerformance("terminate-done");

    if (R_SUCCEEDED(rc)) {
        armCatalogHold(kCatalogHoldAfterAppExitNs);
        if (daemon::menu_la::isActive()) {
            // Ideal Close Software path: menu stayed up — just clear suspended.
            pushNotification(smi::MenuMessage::ApplicationExited);
        } else {
            // Menu died during terminate (or Close raced a holder exit). Soft
            // return like HOME / applet handoff — leave splash, no Lock.
            noteMenuLaunch("terminate-return");
            daemon::menu_la::launch(smi::MenuStartMode::AppletReturn,
                                    buildSystemStatus());
        }
    } else if (daemon::menu_la::isActive()) {
        pushNotification(smi::MenuMessage::OperationFailed, titleId,
                         static_cast<uint32_t>(rc));
    } else {
        armCatalogHold(kCatalogHoldAfterAppExitNs);
        noteMenuLaunch("terminate-fail-return");
        daemon::menu_la::launch(smi::MenuStartMode::AppletReturn, buildSystemStatus());
    }
    return true;
}

// Runs ns list + application-view query for a posted rebuild; bookkeeping and
// applist publish stay on the main thread.
static void catalogViewsThreadFunc(void* arg) {
    (void)arg;
    while (g_catalogViewsRunning.load()) {
        if (!g_asyncCatalogInFlight.load() || g_asyncCatalogDone.load()) {
            waitSingle(waiterForUEvent(&g_catalogViewsWakeEvent), UINT64_MAX);
            continue;
        }
        switchu::FileLog::log("[catalog] rebuild start reason=%s tick_ms=%lu",
                              g_asyncCatalog.reason, tickMsNow());
        if (!listApplicationRecords(g_asyncCatalog.records, "catalog")) {
            switchu::FileLog::log(
                "[catalog] rebuild abort reason=%s list_failed duration_ms=%lu",
                g_asyncCatalog.reason, elapsedMsSince(g_asyncCatalog.startedAt));
            g_asyncCatalogFailed.store(true);
            g_asyncCatalogDone.store(true);
            ueventSignal(&g_mainWakeEvent);
            continue;
        }
        g_asyncCatalog.recordsDoneMs = elapsedMsSince(g_asyncCatalog.startedAt);
        if (g_asyncCatalog.reason && std::strcmp(g_asyncCatalog.reason, "boot-deferred") == 0) {
            queryApplicationViewsBootSeeded(g_asyncCatalog.records, g_asyncCatalog.views);
        } else {
            queryApplicationViewsDelta(g_asyncCatalog.records, g_asyncCatalog.views,
                                       g_asyncCatalog.knownViews);
        }
        g_asyncCatalog.viewsDoneMs = elapsedMsSince(g_asyncCatalog.startedAt);
        g_asyncCatalogDone.store(true);
        ueventSignal(&g_mainWakeEvent);
    }
}

static void startCatalogViewsWorker() {
    ueventCreate(&g_catalogViewsWakeEvent, true);
    g_catalogViewsRunning.store(true);
    Result rc = threadCreate(&g_catalogViewsThread, catalogViewsThreadFunc, nullptr,
                             nullptr, 0x10000, 0x2D, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&g_catalogViewsThread);
    if (R_FAILED(rc)) {
        g_catalogViewsRunning.store(false);
        switchu::FileLog::log("[catalog] views worker FAIL: 0x%X (rebuilds stay synchronous)", rc);
        return;
    }
    g_catalogViewsStarted = true;
    switchu::FileLog::log("[catalog] views worker started");
}

static void stopCatalogViewsWorker() {
    if (!g_catalogViewsStarted)
        return;
    g_catalogViewsRunning.store(false);
    ueventSignal(&g_catalogViewsWakeEvent);
    threadWaitForExit(&g_catalogViewsThread);
    threadClose(&g_catalogViewsThread);
    g_catalogViewsStarted = false;
}

int main(int argc, char* argv[]) {
    switchu::FileLog::log("[daemon] main() entry");

    ueventCreate(&g_mainWakeEvent, true);
    ueventCreate(&g_controlCacheWakeEvent, true);
    Result generalEventRc = appletGetPopFromGeneralChannelEvent(&g_generalChannelEvent);
    g_generalChannelEventReady = R_SUCCEEDED(generalEventRc);
    if (R_FAILED(generalEventRc))
        switchu::FileLog::log("[daemon] general channel event unavailable: 0x%X", generalEventRc);

    appletLoadAndApplyIdlePolicySettings();

    loadHomeSettleOverride();

    // Cold boot used to block here for 3-6s (per-title ns + SD reads) before the
    // menu was even launched. If last session's applist.bin is usable, launch
    // from it and refresh after MenuReady. First install / missing file keeps
    // the blocking build so the menu never starts with an empty catalog.
    if (seedCatalogFromDisk()) {
        g_bootCatalogRebuildPending = true;
        g_bootCatalogScheduledTick = armGetSystemTick();
        switchu::FileLog::log("[catalog] boot rebuild deferred until MenuReady tick_ms=%lu",
                              tickMsNow());
    } else {
        rebuildAppCatalog("boot");
    }

    startCatalogViewsWorker();

    Result rc = startControlCacheWorker();
    if (R_FAILED(rc))
        switchu::FileLog::log("[daemon] control cache worker failed: 0x%X (non-fatal)", rc);

    rc = startEventManager();
    if (R_FAILED(rc))
        switchu::FileLog::log("[daemon] event manager failed: 0x%X (non-fatal)", rc);

    rc = startClockWorker();
    if (R_FAILED(rc))
        switchu::FileLog::log("[daemon] clock worker failed: 0x%X (non-fatal)", rc);

    switchu::FileLog::log("[daemon] launching menu...");
    rc = daemon::menu_la::launch(smi::MenuStartMode::StartupBoot, buildSystemStatus());
    if (R_FAILED(rc))
        switchu::FileLog::log("[daemon] menu launch failed: 0x%X", rc);

    while (g_running.load()) {
        mainLoop();
        waitForMainWork();
    }

    stopEventManager();
    stopCatalogViewsWorker();
    stopControlCacheWorker();
    stopClockWorker();
    daemon::menu_la::terminate();
    daemon::app::cleanup();
    if (g_generalChannelEventReady) {
        eventClose(&g_generalChannelEvent);
        g_generalChannelEventReady = false;
    }
    switchu::FileLog::log("[daemon] shutdown complete");
    return 0;
}
