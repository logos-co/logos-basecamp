#pragma once
// The launcher's small windows, for a person who clicked an icon and has no terminal to read in.
// The system's own window on macOS and Windows; on Linux the package's `basecamp-notice`, since the launcher has no Qt.
//
// They show nothing where a terminal has the message already, where there is no screen (QT_QPA_PLATFORM=offscreen, or no
// display on Linux), and with LOGOS_LAUNCHER_NO_ALERT set. `programs` is the package's bin/.

#include <filesystem>
#include <functional>
#include <string>

namespace logos::launcher {

struct Notice {
    std::string title;   // empty: nothing to say
    std::string text;
};

// Waits until the person closes it. A window that cannot open is no failure: the message is in the log too.
void showNotice(const Notice& notice, const std::filesystem::path& programs);

inline constexpr const char* kStillStartingTitle = "Logos Basecamp is still starting";
inline constexpr const char* kStillStartingText =
    "After an update, or on a slow disk, this can take some minutes. The window opens by itself.";

enum class Answer { NotShown, Closed, Quit };   // NotShown also when it could not open: another start may have more luck
// The window with these words, "OK" and "Quit", until the person answers or `over` says that it is not needed any more. The
// Return key is "OK", for a person who is writing just then; on macOS the window does not take the keyboard at all. In a
// terminal it is one line. Runs beside the start: on macOS the main thread shows it (macos_launcher.h).
Answer tellStillStarting(const std::filesystem::path& programs, const std::function<bool()>& over);

}  // namespace logos::launcher
