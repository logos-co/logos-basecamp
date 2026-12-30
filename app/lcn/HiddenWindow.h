#pragma once
// A window that the person has closed by its X is hidden, and Basecamp goes on. The shell leaves this file in the session's folder for
// as long. When logosd starts the window again, as after a crash, it stays hidden then: on Windows and macOS the apps' pages are in the
// window's own process, so an app could bring the window up by ending it. The launcher takes the file away before it starts a logosd,
// for whoever starts Basecamp wants to see it. Only that the file is there counts, not what is in it. No Qt.

#include <filesystem>
#include <system_error>

namespace logos::lcn {

inline constexpr const char* kHiddenFile = "window-hidden";

inline bool wasHidden(const std::filesystem::path& session) {
    std::error_code ec;
    return !session.empty() && std::filesystem::exists(session / kHiddenFile, ec);
}

inline void forgetHidden(const std::filesystem::path& session) {
    std::error_code ec;
    if (!session.empty()) std::filesystem::remove(session / kHiddenFile, ec);
}

}  // namespace logos::lcn
