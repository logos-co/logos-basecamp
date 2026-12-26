#pragma once
// macos_launcher.h: Minimal AppKit helpers for `LogosBasecamp.app/Contents/MacOS/LogosBasecamp`
// (`B1-B`, `G1269`, `docs/presentation-profile.md` §2.1 & §6).
//
// Captures a cold-start `kAEGetURL` (`basecamp://`) Apple Event before the launcher hands off
// to `logosd` + `lcn-qt-host` and exits cleanly, and displays a minimal native `NSAlert` when
// startup fails in a GUI session.

#include <optional>
#include <string>

namespace logos::launcher {

// Pumps AppKit's Apple Event handler briefly (up to `pollMs`) to capture any cold-start
// `kAEGetURL` (`basecamp://`) URL delivered by LaunchServices on macOS.
std::optional<std::string> captureMacColdStartUrl(int pollMs = 150);

// Displays a minimal native `NSAlert` and waits until it is closed.
void showMacNotice(const std::string& title, const std::string& text);

}  // namespace logos::launcher
