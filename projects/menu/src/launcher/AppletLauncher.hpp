#pragma once
#include <functional>
#include <atomic>
#include <switch.h>

class AppletLauncher {
public:
    struct Callbacks {
        std::function<void()>     playSfxModalHide;
        std::function<void()>     requestExit;
        std::function<bool()>     beforePowerAction;
    };

    void init(Callbacks cbs);

    void launchAlbum();
    void launchNativeAlbum();
    void launchMiiEditor();
    void launchControllerPairing();
    void launchControllerRemapping();
    void launchNetConnect();
    void launchUserPage(AccountUid uid);
    void launchUserCreator();
    void launchHomebrewNro(const char* path);
    void launchHomebrewFullRam(uint64_t donorTitleId, AccountUid uid = {});
    void launchSwitchUManager();
    void enterSleep();
    void shutdown();
    void reboot();

    void launchApplication(uint64_t titleId, AccountUid uid);
    void resumeApplication();
    void terminateApplication(bool fastClose = false);

    void checkRunningApplication();

    bool     isAppRunning()  const;
    bool     appHasForeground() const;
    bool     isAppSuspended(uint64_t titleId) const;
    uint64_t suspendedTitleId() const;
    bool     isTerminatePending() const;

    void setAppRunning(bool v);
    void setAppHasForeground(bool v);
    void setSuspendedTitleId(uint64_t v);
    void clearTerminatePending();

#ifdef SWITCHU_MENU
    void setStartupStatus(uint64_t suspendedTitleId, bool appRunning);
#endif

private:
#ifdef SWITCHU_MENU
    bool preparePowerAction();
#endif
#ifdef SWITCHU_MENU
    std::atomic<bool>     m_appRunning{false};
    std::atomic<bool>     m_appHasForeground{false};
    std::atomic<uint64_t> m_suspendedTitleId{0};
    std::atomic<bool>     m_terminatePending{false};
#endif

    Callbacks m_cb;
};
