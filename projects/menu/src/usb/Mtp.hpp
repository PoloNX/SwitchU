#pragma once

#include <cstdint>

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace switchu::usb {

// True when optional SwitchU-MTP (01000000000008FE) is installed on the SD.
bool mtpModuleInstalled();

// Ask the optional SwitchU-MTP sysmodule to serve the SD over USB (no-op if absent).
void mtpStart();

// Clear the enable flag so SwitchU-MTP releases USB for games / Sphaira / applets.
void mtpStop();

// Checks if the console is actively connected to a USB host.
bool mtpConnected();

enum class MtpOp { None, Receive, Send, Delete };

struct MtpStatus {
    bool     connected = false;
    MtpOp    op = MtpOp::None;
    uint64_t done = 0;
    uint64_t total = 0;
    uint64_t bytes = 0;
    uint32_t received = 0;
    uint32_t sent = 0;
    uint32_t deleted = 0;
    char     name[128] = {};
};

void mtpGetStatus(MtpStatus& out);

} // namespace switchu::usb
