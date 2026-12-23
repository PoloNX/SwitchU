#include "TabBuilders.hpp"
#include "core/DebugLog.hpp"
#include <nxui/core/I18n.hpp>
#include <switch.h>
#include <cstdio>
#include <cstring>

static std::string settings_ipToString(u32 addr) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  addr & 0xFF, (addr >> 8) & 0xFF,
                  (addr >> 16) & 0xFF, (addr >> 24) & 0xFF);
    return buf;
}

static std::string settings_macToString(const u8* mac) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}

namespace {

class InternetNifmSystemSession {
public:
    ~InternetNifmSystemSession() {
        serviceClose(&m_general);
        serviceClose(&m_static);
    }

    Result open() {
        Result rc = smGetService(&m_static, "nifm:s");
        if (R_SUCCEEDED(rc))
            rc = serviceConvertToDomain(&m_static);
        if (R_SUCCEEDED(rc)) {
            const u64 reserved = 0;
            serviceAssumeDomain(&m_static);
            rc = serviceDispatchIn(&m_static, 5, reserved,
                .in_send_pid = true,
                .out_num_objects = 1,
                .out_objects = &m_general,
            );
        }
        return rc;
    }

    Result getWirelessEnabled(bool* out) {
        u8 val = 0;
        serviceAssumeDomain(&m_general);
        Result rc = serviceDispatchOut(&m_general, 17, val);
        if (R_SUCCEEDED(rc) && out)
            *out = (val & 1) != 0;
        return rc;
    }

    Result setWirelessEnabled(bool enabled) {
        const u8 val = enabled ? 1 : 0;
        serviceAssumeDomain(&m_general);
        return serviceDispatchIn(&m_general, 16, val);
    }

private:
    Service m_static{};
    Service m_general{};
};

bool queryLiveWifiEnabled() {
    InternetNifmSystemSession session;
    bool val = true;
    if (R_SUCCEEDED(session.open()) && R_SUCCEEDED(session.getWirelessEnabled(&val)))
        return val;
    setsysGetWirelessLanEnableFlag(&val);
    return val;
}

void setLiveWifiEnabled(bool enabled) {
    InternetNifmSystemSession session;
    Result nifmRc = session.open();
    if (R_SUCCEEDED(nifmRc))
        nifmRc = session.setWirelessEnabled(enabled);
    const Result sysRc = setsysSetWirelessLanEnableFlag(enabled);
    if (R_FAILED(nifmRc) || R_FAILED(sysRc)) {
        DebugLog::log("[internet] setLiveWifiEnabled(%d) nifmRc=0x%08X sysRc=0x%08X",
                      enabled ? 1 : 0, nifmRc, sysRc);
    }
}

} // namespace

SettingsScreen::Tab settings::tabs::InternetTab::build(SettingsScreen& screen) {
    using Tab = SettingsScreen::Tab;
    using SettingItem = SettingsScreen::SettingItem;
    using ItemType = SettingsScreen::ItemType;
    auto& i18n = nxui::I18n::instance();
    Tab t;
    t.name = i18n.tr("settings.tabs.internet", "Internet");

    u32 ip = 0;
    std::string ssid;
    bool nifmOk = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    DebugLog::log("[internet] nifmInit: %s", nifmOk ? "OK" : "FAIL");
    if (nifmOk) {
        nifmGetCurrentIpAddress(&ip);

        NifmNetworkProfileData prof{};
        if (R_SUCCEEDED(nifmGetCurrentNetworkProfile(&prof))) {
            char ssidBuf[33]{};
            std::memcpy(ssidBuf, prof.wireless_setting_data.ssid, 32);
            ssid = ssidBuf;
        }

        nifmExit();
    }

    {
        SettingItem it; it.label = i18n.tr("settings.internet.wifi_ssid", "WiFi Network"); it.type = ItemType::Action;
        it.buttonLabel = i18n.tr("button.connect", "Connect");
        it.description = !ssid.empty() ? ssid : i18n.tr("settings.internet.not_connected", "Not connected");
        it.onChange = [&screen](SettingItem&) {
            if (screen.m_netConnectCb) screen.m_netConnectCb();
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.internet.wifi", "WiFi"); it.type = ItemType::Toggle;
        it.description = i18n.tr("settings.internet.wifi_desc", "Enable or disable the wireless LAN radio.");
        const bool val = queryLiveWifiEnabled();
        it.boolVal = val;
        it.anim01 = val ? 1.f : 0.f;
        it.onChange = [](SettingItem& self) {
            setLiveWifiEnabled(self.boolVal);
        };
        t.items.push_back(std::move(it));
    }

    {
        SettingItem it; it.label = i18n.tr("settings.internet.auto_app_download", "Nintendo Auto Download"); it.type = ItemType::Toggle;
        it.description = i18n.tr("settings.internet.auto_app_download_desc",
                                 "Stock Nintendo setting. Game updates download over Nintendo Network, not SwitchU.");
        bool val = true;
        setsysGetAutomaticApplicationDownloadFlag(&val);
        it.boolVal = val;
        it.anim01 = val ? 1.f : 0.f;
        it.onChange = [](SettingItem& self) {
            setsysSetAutomaticApplicationDownloadFlag(self.boolVal);
        };
        t.items.push_back(std::move(it));
    }

    {
        // Read-only network facts — DNS is display-only here (no editor yet).
        SettingItem deck;
        deck.label = i18n.tr("settings.internet.status_deck", "Network");
        deck.type = ItemType::InfoDeck;
        deck.deckEntries.reserve(3);

        {
            SettingsScreen::InfoDeckEntry e;
            e.label = i18n.tr("settings.internet.ip_address", "IP Address");
            if (nifmOk && ip != 0)
                e.value = settings_ipToString(ip);
            else
                e.value = i18n.tr("settings.internet.not_connected", "Not connected");
            deck.deckEntries.push_back(std::move(e));
        }
        {
            SettingsScreen::InfoDeckEntry e;
            e.label = i18n.tr("settings.internet.mac_address", "MAC Address");
            SetCalMacAddress mac{};
            if (R_SUCCEEDED(setcalInitialize())) {
                if (R_SUCCEEDED(setcalGetWirelessLanMacAddress(&mac)))
                    e.value = settings_macToString(mac.addr);
                setcalExit();
            }
            if (e.value.empty())
                e.value = i18n.tr("common.na", "N/A");
            deck.deckEntries.push_back(std::move(e));
        }
        {
            SettingsScreen::InfoDeckEntry e;
            e.label = i18n.tr("settings.internet.dns", "DNS");
            e.value = i18n.tr("settings.internet.dns_auto", "Auto (DHCP)");
            deck.deckEntries.push_back(std::move(e));
        }
        t.items.push_back(std::move(deck));
    }

    return t;
}
