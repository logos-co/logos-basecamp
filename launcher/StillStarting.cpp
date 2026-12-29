#include "StillStarting.h"

#include "OwnDaemon.h"
#include "StartupNotice.h"

#include <system_error>
#include <utility>

namespace logos::launcher {

namespace fs = std::filesystem;

StillStarting::StillStarting(fs::path programs, fs::path file, std::chrono::steady_clock::time_point at)
    : programs_(std::move(programs)), file_(std::move(file)), at_(at), quitsBefore_(quits()), thread_([this] { wait(); }) {}

void StillStarting::end() {
    over_ = true;
    if (thread_.joinable()) thread_.join();
    mine_.unlock();
}

std::uintmax_t StillStarting::quits() const {
    std::error_code ec;
    const auto n = fs::file_size(file_, ec);
    return ec ? 0u : n;
}

void StillStarting::wait() {
    for (bool told = false; !over_; std::this_thread::sleep_for(std::chrono::milliseconds(100))) {
        if (quits() > quitsBefore_) return askToStop();
        if (told || std::chrono::steady_clock::now() < at_ || !mine_.lock(file_)) continue;
        if (quits() > quitsBefore_) continue;
        told = true;
        const Answer answer = tellStillStarting(programs_, [this] { return over_.load(); });
        if (answer == Answer::NotShown) mine_.unlock();   // another start may have a screen
        if (answer != Answer::Quit) continue;
        mine_.grow();
        return askToStop();
    }
}

}  // namespace logos::launcher
