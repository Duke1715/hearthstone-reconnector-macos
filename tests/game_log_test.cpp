#include "../src/GameLog.h"
#include <cassert>
#include <fstream>
#include <iostream>

int main() {
    auto hint = game_log::parse("Network.GotoGameServe() - address= 5.42.176.141:1119, game=1\n", "test");
    assert(hint && hint->address == inet_addr("5.42.176.141") && hint->port == 1119);
    const std::string first = "Network.GotoGameServer() address= 34.91.100.224:1119\n";
    assert(!game_log::parse(first + "Network.GotoGameServe() address= 999.1.2.3:1119\n", "test"));
    assert(!game_log::parse(first + "Network.GotoGameServe() address= 5.42.176.141:11", "test"));
    auto latest = game_log::parse(first + "Network.GotoGameServe() address= 5.42.176.141:3724\n", "test");
    assert(latest && latest->port == 3724 && latest->address == inet_addr("5.42.176.141"));
    char name[] = "/private/tmp/hsr-log-test-XXXXXX";
    assert(mkdtemp(name)); const std::filesystem::path root(name);
    std::filesystem::create_directory(root / "Logs");
    std::filesystem::create_directory(root / "Logs/current");
    const auto file = root / "Logs/current/Hearthstone.log";
    { std::ofstream out(file); out << first; }
    struct stat s{}; assert(stat(file.c_str(), &s) == 0);
    auto result = game_log::discover({root / "Logs"}, uint64_t(s.st_birthtimespec.tv_sec));
    assert(result.hint && result.hint->address == inet_addr("34.91.100.224"));
    assert(!game_log::discover({root / "Logs"}, uint64_t(s.st_birthtimespec.tv_sec + 1)).hint);
    std::filesystem::create_directory(root / "Other");
    { std::ofstream out(root / "Other/Hearthstone.log"); out << "Network.GotoGameServe() address= 5.42.176.141:1119\n"; }
    auto conflict = game_log::discover({root / "Logs", root / "Other"}, uint64_t(s.st_birthtimespec.tv_sec));
    assert(conflict.conflict && !conflict.hint);
    std::filesystem::remove(file);
    std::filesystem::create_symlink(root / "Other/Hearthstone.log", file);
    assert(!game_log::discover({root / "Logs"}, uint64_t(s.st_birthtimespec.tv_sec)).hint);
    std::filesystem::remove_all(root);
    std::cout << "PASS: log endpoint, latest event, malformed/partial line, session freshness, conflicting logs, symlink rejection\n";
}
