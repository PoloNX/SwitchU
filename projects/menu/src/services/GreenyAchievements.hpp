#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

/// Read-only view of the achievement progress that Greeny leaves on the SD card.
///
/// Greeny (https://github.com/JhondyDario/Greeny) is a separate homebrew. Its public
/// integration page documents these files; nothing here writes to them, and without
/// Greeny installed every query answers "no data", so the menu looks as it always did.
namespace switchu::greeny {

inline constexpr const char* kRoot = "sdmc:/config/greeny";

struct Summary {
    int unlocked = 0;
    int total = 0;
    int points = 0;       ///< earned while playing; achievements already met give none
    int pointsTotal = 0;

    bool empty() const { return total <= 0; }
    bool complete() const { return total > 0 && unlocked >= total; }
    float progress() const {
        return total > 0 ? static_cast<float>(unlocked) / static_cast<float>(total) : 0.f;
    }
    /// "12/40"
    std::string label() const {
        return std::to_string(unlocked) + "/" + std::to_string(total);
    }

    bool operator==(const Summary&) const = default;
};

/// One achievement the player earned, with its texts as the list has them.
struct Unlock {
    std::int64_t when = 0;
    int points = 0;
    bool stamp = false;
    std::string name, nameEn;
    std::string description, descriptionEn;

    bool operator==(const Unlock&) const = default;
};

inline constexpr std::size_t kLatestPerGame = 4;

/// Greeny keeps two lists per game, and a game may have only one of them.
struct Game {
    Summary live;   ///< unlocked while playing
    Summary stamps; ///< read from the player's own save data
    std::vector<Unlock> latest; ///< newest first, from both lists

    bool empty() const { return live.empty() && stamps.empty(); }
    /// The list to show where only one fits.
    const Summary& main() const { return live.empty() ? stamps : live; }

    bool operator==(const Game&) const = default;
};

using Library = std::unordered_map<std::uint64_t, Game>;

/// `info` is the text of info/<TITLE_ID>.txt, `unlocked` that of unlocked/<TITLE_ID>.txt.
/// stamps/<TITLE_ID>.inf and stamped/<TITLE_ID>.txt have the same format.
/// `earned`, when given, receives every achievement that was unlocked while playing.
Summary summarize(const std::string& info, const std::string& unlocked,
                  std::vector<Unlock>* earned = nullptr);

/// "0100F2C0115B6000.txt" → title id; 0 when the name is not one.
std::uint64_t titleIdFromFileName(const std::string& name, const char* extension = ".txt");

/// Every game Greeny has a list for. Reads the SD card: call it from a worker thread.
Library scan(const std::string& root = kRoot);

/// What the player has across every game (only lists with something unlocked count).
Summary totals(const Library& library);
/// The same for one of the two lists: &Game::live or &Game::stamps.
Summary totals(const Library& library, Summary Game::*list);

/// The newest achievements across every game.
std::vector<Unlock> latest(const Library& library, std::size_t count = kLatestPerGame);

bool installed(const std::string& root = kRoot);

/// Path of the Greeny app, or empty when it is not on the SD card.
std::string appPath();

} // namespace switchu::greeny
