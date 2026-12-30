#pragma once
// A window that the person has closed by its X is hidden, and Basecamp goes on. The shell leaves this file in the session's folder for
// as long. When logosd starts the window again, as after a crash, it stays hidden then: on Windows and macOS the apps' pages are in the
// window's own process, so an app could bring the window up by ending it. The launcher takes the file away before it starts a logosd,
// for whoever starts Basecamp wants to see it. In the file stands whether the person was told meanwhile that an app waits, since that
// is said once for each time that the window is hidden, and an app could have it said again by the same way. No Qt.

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace logos::lcn {

inline constexpr const char* kHiddenFile = "window-hidden";
inline constexpr const char* kToldWord = "told";

// What an app is told that asks while the window is hidden and nothing can tell the person: `unavailable`, with these words. The first
// is the shell's own word for it.
inline constexpr const char* kWindowClosed = "window-closed";
inline constexpr const char* kOpenTheWindow = "Logos Basecamp's window is closed. Open it and try again.";

inline bool wasHidden(const std::filesystem::path& session) {
    std::error_code ec;
    return !session.empty() && std::filesystem::exists(session / kHiddenFile, ec);
}

inline bool wasTold(const std::filesystem::path& session) {
    std::ifstream in(session / kHiddenFile, std::ios::binary);
    std::string word;
    return in >> word && word == kToldWord;
}

inline void forgetHidden(const std::filesystem::path& session) {
    std::error_code ec;
    if (!session.empty()) std::filesystem::remove(session / kHiddenFile, ec);
}

}  // namespace logos::lcn
