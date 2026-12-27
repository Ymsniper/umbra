// SPDX-License-Identifier: GPL-2.0
#include "settings.hpp"

#include <csignal>
#include <filesystem>
#include <iterator>
#include <sys/resource.h>
#include <sys/wait.h>

namespace fs = std::filesystem;

static int failures;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL %s\n", #expr); ++failures; } } while (0)

static std::string contents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

int main() {
    char dir[] = "/tmp/settings-test-XXXXXX";
    if (!mkdtemp(dir)) return 1;
    const fs::path file = fs::path(dir) / "menu.cfg";
    const fs::path backup = file.string() + ".bak";

    g_menuAlpha = 170;
    g_menuW = 390;
    g_espBoxes = true;
    std::ofstream(file) << "menu_alpha = 25px\nmenu_alpha = 99999999999999999999\n"
                           "menu_w = 12x\nmenu_w = 1e999\nmenu_w = inf\nmenu_w = nan\n"
                           "esp_boxes = off\nmenu_h = 425.5 \r\n";
    CHECK(loadSettings(file.c_str()));
    CHECK(g_menuAlpha == 170);
    CHECK(g_menuW == 390);
    CHECK(g_espBoxes);
    CHECK(g_menuH == 425.5f);
    std::ofstream(file) << "menu_alpha = \nmenu_w = .\nesp_boxes = 2\n";
    CHECK(!loadSettings(file.c_str()));

    fs::remove(file);
    g_menuAlpha = 180;
    CHECK(saveSettings(file.c_str()));
    const auto first = contents(file);
    CHECK(!first.empty());
    CHECK(!fs::exists(backup));
    g_menuAlpha = 190;
    CHECK(saveSettings(file.c_str()));
    const auto second = contents(file);
    CHECK(first != second);
    CHECK(contents(backup) == first);
    CHECK(saveSettings(file.c_str()));
    CHECK(contents(backup) == first);

    g_menuAlpha = 200;
    const pid_t child = fork();
    if (child == 0) {
        const rlimit limit{32, 32};
        if (std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR || setrlimit(RLIMIT_FSIZE, &limit)) _exit(2);
        _exit(saveSettings(file.c_str()) ? 1 : 0);
    }
    int status = 0;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(contents(file) == second);
    CHECK(contents(backup) == first);
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 2);
    CHECK(loadSettings(file.c_str()));
    CHECK(g_menuAlpha == 190);
    fs::remove(backup);
    fs::create_directory(backup);
    g_menuAlpha = 210;
    CHECK(!saveSettings(file.c_str()));
    CHECK(contents(file) == second);
    CHECK(fs::is_directory(backup));
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 2);
    fs::remove_all(dir);
    return failures != 0;
}
