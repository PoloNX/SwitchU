#include "services/GreenyAchievements.hpp"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using switchu::greeny::Summary;
using switchu::greeny::summarize;

namespace {

void write(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

} // namespace

int main(int argc, char** argv) {
    const std::string info =
        "# greeny info 1\r\n"
        "game = Example\r\n"
        "points = 999\r\n"          // before the first section: not an achievement
        "[first]\r\nname = One [1]\r\npoints = 5\r\n"
        "\n[second]\nname = Two\npoints=25\n"
        "[third]\nname = Three\ndesc = points = 80\n"; // no points line: 10

    assert((summarize(info, "") == Summary{0, 3, 0, 40}));
    // Verified, already met when the game opened, unknown id, repeated line, and an
    // old line without marks.
    assert((summarize(info, "first|1700000000|1\nsecond|1700000001|0\r\ngone|5|1\n"
                            "first|1700000002|1\nthird\n") == Summary{3, 3, 15, 40}));
    assert(summarize(info, "first|1|1\nsecond|1|1\nthird|1|1").complete());
    assert(summarize(info, "first|1|1").label() == "1/3");
    assert(!summarize(info, "first|1|1").complete());

    // Damaged or empty files never count as progress.
    assert(summarize("", "first|1|1").empty());
    assert(summarize("no sections here\n= = =\n[]\n[broken\npoints = 5\n", "|||\n\n|").empty());
    assert(summarize("[a]\npoints = -4\n", "a").points == 0);

    // The ones earned while playing come with their texts; the others are left out.
    std::vector<switchu::greeny::Unlock> earned;
    assert((summarize("[a]\nname = Uno\nname.en = One\ndesc = Haz algo\ndesc.en = Do it\npoints = 20\n"
                      "[b]\nname = Dos\n[c]\npoints = 5\n",
                      "b|1700000005|1\na|1700000009|1\nc|1700000010|1\n", &earned)
            == Summary{3, 3, 35, 35}));
    assert(earned.size() == 2); // "c" has no name to show
    assert((earned[1] == switchu::greeny::Unlock{1700000009, 20, false, "Uno", "One",
                                                 "Haz algo", "Do it"}));
    earned.clear();
    summarize(info, "first|1700000000|0\n", &earned);
    assert(earned.empty());

    using switchu::greeny::titleIdFromFileName;
    assert(titleIdFromFileName("010028600EBDA000.txt") == 0x010028600EBDA000ULL);
    assert(titleIdFromFileName("010028600ebda000.txt") == 0x010028600EBDA000ULL);
    assert(titleIdFromFileName("010028600EBDA00.txt") == 0);
    assert(titleIdFromFileName("010028600EBDA000.grx") == 0);
    assert(titleIdFromFileName("010028600EBDA000.inf", ".inf") == 0x010028600EBDA000ULL);
    assert(titleIdFromFileName("0100286G0EBDA000.txt") == 0);

    const auto root = std::filesystem::temp_directory_path() / "switchu-greeny-test";
    std::filesystem::remove_all(root);
    assert(!switchu::greeny::installed(root.string()));
    assert(switchu::greeny::scan(root.string()).empty());
    write(root / "info/0100000000000001.txt", info);
    write(root / "info/0100000000000002.txt", info);
    write(root / "info/0100000000000003.txt", std::string(300 * 1024, 'x'));
    write(root / "info/readme.txt", info);
    write(root / "unlocked/0100000000000002.txt", "second|1|1\n");
    write(root / "unlocked/0100000000000009.txt", "second|1|1\n"); // no list for it
    write(root / "stamps/0100000000000002.inf", info);
    write(root / "stamps/0100000000000004.inf", info);
    write(root / "stamps/0100000000000005.gsx", info); // not a readable list
    write(root / "stamped/0100000000000004.txt", "first|1|1\nsecond|1|0\n");
    assert(switchu::greeny::installed(root.string()));
    const auto library = switchu::greeny::scan(root.string());
    assert(library.size() == 3);
    assert((library.at(0x0100000000000001ULL).live == Summary{0, 3, 0, 40}));
    assert(library.at(0x0100000000000001ULL).stamps.empty());
    assert((library.at(0x0100000000000002ULL).main() == Summary{1, 3, 25, 40}));
    assert((library.at(0x0100000000000002ULL).stamps == Summary{0, 3, 0, 40}));
    assert(library.at(0x0100000000000004ULL).live.empty());
    assert((library.at(0x0100000000000004ULL).main() == Summary{2, 3, 5, 40}));
    assert((switchu::greeny::totals(library) == Summary{3, 6, 30, 80}));
    assert((switchu::greeny::totals(library, &switchu::greeny::Game::live) == Summary{1, 3, 25, 40}));
    assert((switchu::greeny::totals(library, &switchu::greeny::Game::stamps)
            == Summary{2, 3, 5, 40}));
    write(root / "unlocked/0100000000000002.txt", "second|50|1\nfirst|90|1\n");
    write(root / "stamped/0100000000000002.txt", "third|70|1\nfirst|10|1\nsecond|20|1\n");
    const auto newer = switchu::greeny::scan(root.string());
    const auto& game = newer.at(0x0100000000000002ULL);
    assert(game.latest.size() == switchu::greeny::kLatestPerGame);
    assert(game.latest[0].name == "One [1]" && !game.latest[0].stamp);
    assert(game.latest[1].name == "Three" && game.latest[1].stamp);
    const auto latest = switchu::greeny::latest(newer, 2);
    assert(latest.size() == 2 && latest[0].when == 90 && latest[1].when == 70);
    std::filesystem::remove_all(root);

    // Optional: print a real Greeny folder.
    if (argc > 1) {
        for (const auto& [titleId, game] : switchu::greeny::scan(argv[1]))
            std::printf("%016llX %d/%d %d/%d stamps %d/%d\n",
                        static_cast<unsigned long long>(titleId), game.live.unlocked,
                        game.live.total, game.live.points, game.live.pointsTotal,
                        game.stamps.unlocked, game.stamps.total);
    }
}
