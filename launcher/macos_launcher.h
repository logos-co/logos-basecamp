#pragma once
// macos_launcher.h: Minimal AppKit helpers for `LogosBasecamp.app/Contents/MacOS/LogosBasecamp`
// (`B1-B`, `G1269`, `docs/presentation-profile.md` §2.1 & §6).
//
// While the launcher runs, macOS sends it what is for Basecamp: each `basecamp://` link that is opened, and Quit, at a logout for
// example. It starts no second launcher for them. Only the main thread can take them, and show a window, so the start itself runs
// beside it.

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace logos::launcher {

// Runs `start` in a thread and, until it has ended, takes on the main thread what macOS sends and shows what the start asks for.
// Quit asks the start to stop, as Ctrl+C does. Returns what `start` returns, which throws nothing.
int runMacStart(const std::function<int()>& start);

// For the start's thread: the links that macOS has handed over since the last call. Waits up to `waitMs` for the first one.
// None where no `runMacStart` runs.
std::vector<std::string> takeMacLinks(int waitMs = 0);

// For the start's thread: the window of StartupNotice.h's tellStillStarting. True when the person chose "Quit"; nothing where no
// `runMacStart` runs, and so no window came.
std::optional<bool> showMacStillStarting(const std::string& title, const std::string& text, const std::function<bool()>& over);

// Displays a minimal native `NSAlert` and waits until it is closed. For the main thread, once the start has ended.
void showMacNotice(const std::string& title, const std::string& text);

}  // namespace logos::launcher
