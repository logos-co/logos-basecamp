#pragma once
// A small window with a message of the launcher, for a person who clicked an icon and has no terminal to read it in.
// The system's own window on macOS and Windows; on Linux the package's `basecamp-notice`, since the launcher has no Qt.

#include <filesystem>
#include <string>

namespace logos::launcher {

struct Notice {
    std::string title;   // empty: nothing to say
    std::string text;
};

// Waits until the person closes it. Shows nothing where a terminal has the message already, where there is no screen
// (QT_QPA_PLATFORM=offscreen, or no display on Linux), and with LOGOS_LAUNCHER_NO_ALERT set. `programs` is the
// package's bin/. A window that cannot open is no failure: the message is in the log too.
void showNotice(const Notice& notice, const std::filesystem::path& programs);

}  // namespace logos::launcher
