#pragma once

namespace switchu::manager {

enum class ManagerNroPromoteResult {
    None,     // no .nro.new pending
    Applied,  // disk binary replaced; this process is still the old image
    Failed,   // pending remains; daemon / next launch can retry
};

// Promote SwitchU-Manager.nro.new → SwitchU-Manager.nro when nothing holds the
// live file lock. Safe to call from Manager startup (SwitchU disabled) or the
// daemon (SwitchU enabled). When Applied, the caller must ask the user to exit
// and reopen Manager — the running process is still the previous binary.
ManagerNroPromoteResult promoteManagerNroIfPending(const char* sourceTag);

// One-shot flag: Manager updated on disk during this/previous session and the
// UI should tell the user to relaunch once.
bool consumeManagerRelaunchNotice();
void markManagerRelaunchNotice();

} // namespace switchu::manager
