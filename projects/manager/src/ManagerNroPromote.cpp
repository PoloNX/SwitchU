#include "ManagerNroPromote.hpp"

#include <switchu/file_log.hpp>
#include <switch.h>

#include <filesystem>
#include <fstream>
#include <system_error>

namespace switchu::manager {
namespace {

constexpr const char* kLive =
    "sdmc:/switch/SwitchU-Manager/SwitchU-Manager.nro";
constexpr const char* kPending =
    "sdmc:/switch/SwitchU-Manager/SwitchU-Manager.nro.new";
constexpr const char* kRelaunchFlag =
    "sdmc:/config/SwitchU/manager-relaunch-needed";

bool g_promotedThisProcess = false;

} // namespace

ManagerNroPromoteResult promoteManagerNroIfPending(const char* sourceTag) {
    namespace fs = std::filesystem;
    std::error_code promoteEc;
    if (!fs::is_regular_file(kPending, promoteEc))
        return ManagerNroPromoteResult::None;

    const fs::path live = kLive;
    const fs::path pending = kPending;
    const fs::path backup = live.string() + ".old";

    fs::remove(backup, promoteEc);
    promoteEc.clear();
    fs::rename(live, backup, promoteEc);
    promoteEc.clear();
    fs::rename(pending, live, promoteEc);
    if (promoteEc) {
        switchu::FileLog::log(
            "[%s] Manager NRO promote rename FAIL ec=%d — trying copy",
            sourceTag ? sourceTag : "promote", promoteEc.value());
        promoteEc.clear();
        fs::copy_file(pending, live, fs::copy_options::overwrite_existing, promoteEc);
        if (!promoteEc) {
            fs::remove(pending, promoteEc);
        } else {
            // Restore live if we moved it aside but couldn't finalize.
            promoteEc.clear();
            if (!fs::exists(live) && fs::exists(backup))
                fs::rename(backup, live, promoteEc);
            switchu::FileLog::log(
                "[%s] Manager NRO promote FAILED",
                sourceTag ? sourceTag : "promote");
            return ManagerNroPromoteResult::Failed;
        }
    } else {
        fs::remove(backup, promoteEc);
    }

    fsdevCommitDevice("sdmc");
    markManagerRelaunchNotice();
    g_promotedThisProcess = true;
    switchu::FileLog::log("[%s] Manager NRO promote done live=%s",
                          sourceTag ? sourceTag : "promote",
                          live.string().c_str());
    return ManagerNroPromoteResult::Applied;
}

void markManagerRelaunchNotice() {
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/SwitchU", ec);
    std::ofstream out(kRelaunchFlag, std::ios::trunc);
    if (out)
        out << "1\n";
    fsdevCommitDevice("sdmc");
}

bool consumeManagerRelaunchNotice() {
    std::error_code ec;
    const bool flagged = std::filesystem::is_regular_file(kRelaunchFlag, ec);
    // Only prompt when we promoted during *this* process. A leftover flag after
    // a successful relaunch means the new binary is already running — clear it.
    const bool prompt = g_promotedThisProcess;
    g_promotedThisProcess = false;
    if (flagged) {
        std::filesystem::remove(kRelaunchFlag, ec);
        fsdevCommitDevice("sdmc");
    }
    return prompt;
}

} // namespace switchu::manager
