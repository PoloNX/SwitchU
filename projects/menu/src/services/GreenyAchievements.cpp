#include "GreenyAchievements.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <memory>
#include <string_view>
#include <sys/stat.h>

namespace switchu::greeny {
namespace {

// A list is a few KB; anything far larger is not one of Greeny's files.
constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxGames = 1024;

struct Achievement {
    int points = 10; // Greeny's default when the list does not say
    bool counted = false;
    std::string name, nameEn, description, descriptionEn;
};

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

template <typename Fn>
void forEachLine(std::string_view text, Fn&& fn) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        fn(trim(text.substr(0, end)));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
}

std::string readFile(const std::string& path) {
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(std::fopen(path.c_str(), "rb"),
                                                         &std::fclose);
    std::string text;
    if (!file) return text;
    char buffer[4096];
    std::size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file.get())) > 0) {
        if (text.size() + got > kMaxFileBytes) return {};
        text.append(buffer, got);
    }
    return text;
}

bool isFile(const char* path) {
    struct stat info{};
    return ::stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

void keepNewest(std::vector<Unlock>& list, std::size_t count) {
    std::stable_sort(list.begin(), list.end(),
                     [](const Unlock& a, const Unlock& b) { return a.when > b.when; });
    if (list.size() > count) list.resize(count);
}

} // namespace

Summary summarize(const std::string& info, const std::string& unlocked,
                  std::vector<Unlock>* earned) {
    std::unordered_map<std::string, Achievement> list;
    Achievement* current = nullptr;
    forEachLine(info, [&](std::string_view line) {
        if (line.empty() || line.front() == '#') return;
        if (line.front() == '[') {
            const auto close = line.find(']');
            const auto id = close == std::string_view::npos
                ? std::string_view{} : trim(line.substr(1, close - 1));
            current = id.empty() ? nullptr : &list[std::string(id)];
            return;
        }
        const auto equals = line.find('=');
        if (!current || equals == std::string_view::npos) return;
        const auto key = trim(line.substr(0, equals));
        const auto value = trim(line.substr(equals + 1));
        if (key == "points")
            current->points = std::clamp(std::atoi(std::string(value).c_str()), 0, 100000);
        else if (!earned) return;
        else if (key == "name") current->name = value;
        else if (key == "name.en") current->nameEn = value;
        else if (key == "desc") current->description = value;
        else if (key == "desc.en") current->descriptionEn = value;
    });

    Summary summary;
    summary.total = static_cast<int>(list.size());
    for (const auto& [id, achievement] : list)
        summary.pointsTotal += achievement.points;

    // id|unix_time|verified — older lines may stop after the id.
    forEachLine(unlocked, [&](std::string_view line) {
        const auto bar = line.find('|');
        const auto found = list.find(std::string(trim(line.substr(0, bar))));
        // Skip achievements a newer list dropped, and repeated lines.
        if (found == list.end() || found->second.counted) return;
        found->second.counted = true;
        ++summary.unlocked;
        const auto second = bar == std::string_view::npos
            ? bar : line.find('|', bar + 1);
        const auto mark = second == std::string_view::npos
            ? std::string_view{} : trim(line.substr(second + 1));
        if (!mark.empty() && mark.front() == '0') return;
        auto& achievement = found->second;
        summary.points += achievement.points;
        if (!earned || achievement.name.empty()) return;
        const long long when = bar == std::string_view::npos
            ? 0 : std::atoll(std::string(line.substr(bar + 1)).c_str());
        earned->push_back({when, achievement.points, false, achievement.name, achievement.nameEn,
                           achievement.description, achievement.descriptionEn});
    });
    return summary;
}

std::uint64_t titleIdFromFileName(const std::string& name, const char* extension) {
    if (name.size() != 20 || name.compare(16, 4, extension) != 0) return 0;
    std::uint64_t value = 0;
    for (int i = 0; i < 16; ++i) {
        const char c = name[static_cast<std::size_t>(i)];
        int digit = 0;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else return 0;
        value = (value << 4) | static_cast<std::uint64_t>(digit);
    }
    return value;
}

Library scan(const std::string& root) {
    Library library;
    const auto readLists = [&](const char* lists, const char* extension,
                               const char* unlocked, Summary Game::*slot) {
        std::unique_ptr<DIR, int (*)(DIR*)> dir(::opendir((root + lists).c_str()), &::closedir);
        if (!dir) return;
        while (const dirent* entry = ::readdir(dir.get())) {
            const std::string name = entry->d_name;
            const std::uint64_t titleId = titleIdFromFileName(name, extension);
            if (titleId == 0) continue;
            if (library.size() >= kMaxGames && !library.contains(titleId)) continue;
            std::vector<Unlock> earned;
            const Summary summary = summarize(readFile(root + lists + name),
                                              readFile(root + unlocked + name.substr(0, 16) + ".txt"),
                                              &earned);
            if (summary.empty()) continue;
            Game& game = library[titleId];
            game.*slot = summary;
            for (Unlock& unlock : earned) {
                unlock.stamp = slot == &Game::stamps;
                game.latest.push_back(std::move(unlock));
            }
            keepNewest(game.latest, kLatestPerGame);
        }
    };
    readLists("/info/", ".txt", "/unlocked/", &Game::live);
    readLists("/stamps/", ".inf", "/stamped/", &Game::stamps);
    return library;
}

Summary totals(const Library& library, Summary Game::*list) {
    Summary all;
    for (const auto& [titleId, game] : library) {
        const Summary& summary = game.*list;
        if (summary.unlocked == 0) continue;
        all.unlocked += summary.unlocked;
        all.total += summary.total;
        all.points += summary.points;
        all.pointsTotal += summary.pointsTotal;
    }
    return all;
}

Summary totals(const Library& library) {
    Summary all = totals(library, &Game::live);
    const Summary stamps = totals(library, &Game::stamps);
    all.unlocked += stamps.unlocked;
    all.total += stamps.total;
    all.points += stamps.points;
    all.pointsTotal += stamps.pointsTotal;
    return all;
}

std::vector<Unlock> latest(const Library& library, std::size_t count) {
    std::vector<Unlock> all;
    for (const auto& [titleId, game] : library)
        all.insert(all.end(), game.latest.begin(), game.latest.end());
    keepNewest(all, count);
    return all;
}

bool installed(const std::string& root) {
    struct stat info{};
    return ::stat(root.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

std::string appPath() {
    for (const char* path : {"sdmc:/switch/greeny.nro", "sdmc:/switch/greeny/greeny.nro",
                             "sdmc:/switch/Greeny/greeny.nro"}) {
        if (isFile(path)) return path;
    }
    return {};
}

} // namespace switchu::greeny
