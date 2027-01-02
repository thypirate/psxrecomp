/* launcher_config_test — game.toml [launcher].
 *
 *   1. absent means no Quick Mods card and no look for a newer release;
 *   2. update_repo is taken as written and sets nothing else. */
#include "config_loader.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

static int failures = 0;
static void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}

int main() {
    const auto root = fs::temp_directory_path() /
        ("launcher-config-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    const auto config = root / "game.toml";
    auto load = [&](const std::string& launcher) {
        {
            std::ofstream f(config);
            f << "[game]\nname=\"Test\"\nid=\"SLUS-TEST\"\nexe=\"stock.exe\"\n"
                 "load_address=\"0x80010000\"\nentry_pc=\"0x80010000\"\ntext_size=\"0x1000\"\n"
                 "stack_base=\"0x801ffff0\"\n[recompiler]\nseeds=\"seeds.txt\"\n"
              << launcher;
        }
        return PSXRecompV4::load_game_config(config).runtime;
    };

    check(load("").launcher_update_repo.empty(), "absent: no look for a newer release");
    check(load("[launcher]\nquick_controls=true\n").launcher_update_repo.empty(),
          "a [launcher] block without the key: no look");
    const auto both = load("[launcher]\nupdate_repo=\"owner/game\"\n");
    check(both.launcher_update_repo == "owner/game", "update_repo is taken as written");
    check(!both.launcher_quick_controls, "update_repo does not turn the Quick Mods card on");

    std::error_code ec;
    fs::remove_all(root, ec);
    if (!failures) std::puts("launcher_config_test: ok");
    return failures ? 1 : 0;
}
