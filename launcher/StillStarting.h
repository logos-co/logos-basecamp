#pragma once
// A start that takes longer than some seconds says so, in a small window with a button to quit; in a terminal in one line, since
// there Ctrl+C quits.
//
// Several starts of one session can wait at the same time: a person who sees nothing clicks again, or opens a link. One of them
// has the window, and Quit ends them all. They have a file for that: the start that has the window holds it, and each Quit makes it
// longer by one byte. It is not in the session's folder, which may not be made yet and has to stay empty until then.

#include "FileLock.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <thread>

namespace logos::launcher {

class StillStarting {
public:
    // After this time a person looks for what went wrong, or clicks again. The first start of all takes five seconds or six.
    static constexpr std::chrono::milliseconds kAfter{10000};

    // `programs` is the package's bin/; `file`: the one of this session; `at`: when the window is due.
    StillStarting(std::filesystem::path programs, std::filesystem::path file, std::chrono::steady_clock::time_point at);
    ~StillStarting() { end(); }
    StillStarting(const StillStarting&) = delete;
    StillStarting& operator=(const StillStarting&) = delete;

    // Basecamp's own window is there, or the start is over: takes this one away.
    void end();

private:
    void wait();
    std::uintmax_t quits() const;

    std::filesystem::path programs_, file_;
    std::chrono::steady_clock::time_point at_;
    std::uintmax_t quitsBefore_;
    FileLock mine_;
    std::atomic<bool> over_{false};
    std::thread thread_;
};

}  // namespace logos::launcher
