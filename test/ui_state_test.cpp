// SPDX-License-Identifier: GPL-2.0
#include "ui_state.hpp"
#include "log_file.hpp"
#include <cassert>
#include <filesystem>

int main() {
    Shortcut key;
    assert(!key.pressed(false, true));
    assert(!key.pressed(true, true));
    assert(!key.pressed(true, false));
    assert(key.pressed(true, true));
    assert(!key.pressed(true, true));
    assert(!key.pressed(false, false));
    assert(!key.pressed(true, true));

    using namespace std::chrono;
    SettingsSave save(0);
    int calls = 0;
    auto tick = [&](int sec) {
        return save.update(1, steady_clock::time_point{} + seconds(sec),
                           [&] { return ++calls > 1; });
    };
    assert(tick(0) && calls == 0);
    assert(!tick(3) && calls == 1);
    assert(tick(4) && calls == 1);
    assert(tick(6) && calls == 2);
    assert(tick(10) && calls == 2);

    namespace fs = std::filesystem;
    char dir[] = "/tmp/umbra-log-XXXXXX";
    assert(mkdtemp(dir));
    fs::current_path(dir);
    std::ofstream("settings.cfg") << "# test\n";
    {
        LogFile log("test.log", 48);
        log.say("first record for rotation");
        log.say("second");
        assert(fs::file_size("test.log.old") <= 48);
        assert(fs::file_size("test.log") < 32);
    }
    fs::current_path("/");
    fs::remove_all(dir);
}
