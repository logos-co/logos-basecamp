#pragma once
// On Linux the apps' views run on when the window's program crashes, and the next window opens these apps again [G1517]. One of them may be
// what it crashed on, and would end each next window too: after eight of them logosd starts none any more. So they come back once: this
// file in the session's folder says when, and a window that starts soon after that does not open them. The launcher takes the file away
// before it starts a logosd. No Qt.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace logos::lcn {

inline constexpr const char* kAppsCameBackFile = "apps-came-back";
// Core waits up to a minute before it starts a module that crashes again and again, and forgets its crashes after a quiet minute.
inline constexpr std::chrono::minutes kOnceWithin{2};

// Written down before they come: a window that crashes on them says nothing afterwards. What cannot be written down may not be.
inline bool appsMayComeBack(const std::filesystem::path& session) {
    if (session.empty()) return false;
    const std::filesystem::path file = session / kAppsCameBackFile;
    const auto now = std::filesystem::file_time_type::clock::now();
    std::error_code none, failed;
    const auto before = std::filesystem::last_write_time(file, none);
    if (!none && before <= now && now - before < kOnceWithin) return false;
    std::ofstream(file, std::ios::app).close();
    std::filesystem::last_write_time(file, now, failed);
    return !failed;
}

inline void forgetAppsCameBack(const std::filesystem::path& session) {
    std::error_code ec;
    if (!session.empty()) std::filesystem::remove(session / kAppsCameBackFile, ec);
}

}  // namespace logos::lcn
