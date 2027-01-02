#pragma once
// On Linux the apps' views run on when the window's program crashes, and the next window opens these apps again [G1517]. One of them may be
// what it crashed on, and would end each next window too: after eight of them logosd starts none any more. So they come back once: a
// window that starts soon after that does not open them. A file in the session's folder says for which logosd a window has been there, and
// when the apps came back to one that followed it. Views that the first window of a logosd finds do not count: that logosd has started
// them itself, as after a power cut, and no window has crashed on them yet. No Qt.

#include "ReopenApp.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace logos::lcn {

inline constexpr const char* kAppsCameBackFile = "apps-came-back";
// Core waits up to a minute before it starts a module that crashes again and again, and forgets its crashes after a quiet minute.
inline constexpr std::int64_t kOnceWithinMs = 120'000;

class AppsComeBack {
public:
    // At a window's start, before it takes any view. `logosd` is when this logosd started: no other one has the same.
    AppsComeBack(std::filesystem::path session, std::uint64_t logosd, WriteWhole write)
        : m_session(std::move(session)), m_logosd(logosd), m_write(std::move(write)) {
        if (m_session.empty()) return;
        std::uint64_t whose = 0;
        std::int64_t at = 0;
        if (std::ifstream in(m_session / kAppsCameBackFile); in >> whose >> at && whose == m_logosd) {
            m_isFirst = false;
            m_at = at;
        }
        m_written = save();
    }

    // Whether the apps that ran on may be opened. It is written down before they come: a window that crashes on them says nothing afterwards.
    // What cannot be written down may not be.
    bool may(std::int64_t nowMs) {
        if (!m_written || m_isFirst) return m_written;
        if (m_at != 0 && nowMs >= m_at && nowMs - m_at < kOnceWithinMs) return false;
        m_at = nowMs;
        return m_written = save();
    }

private:
    bool save() const {
        const std::string text = std::to_string(m_logosd) + ' ' + std::to_string(m_at) + '\n';
        return m_write(m_session / kAppsCameBackFile, {text.begin(), text.end()});
    }

    std::filesystem::path m_session;
    std::uint64_t m_logosd;
    WriteWhole m_write;
    bool m_isFirst = true;
    std::int64_t m_at = 0;
    bool m_written = false;
};

}  // namespace logos::lcn
