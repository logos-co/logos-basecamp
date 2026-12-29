#include "Progress.h"

#include <algorithm>
#include <system_error>

namespace logos::launcher {

namespace fs = std::filesystem;

Progress::Progress(fs::path session, std::chrono::milliseconds limit, Clock::time_point now)
    : session_(std::move(session)), limit_(limit), seen_(files()), looked_(now) {}

Progress::Files Progress::files() const {
    Files all;
    for (const fs::path& folder : {session_, session_ / "state" / "store"}) {
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().filename() == kStartingLock) continue;
            std::error_code gone;   // a file that is replaced just now: the next look finds the new one
            if (!it->is_regular_file(gone) || gone) continue;
            const auto size = it->file_size(gone);
            if (gone) continue;
            const auto at = it->last_write_time(gone);
            if (!gone) all.insert_or_assign(it->path().native(), std::pair(size, at));
        }
    }
    return all;
}

bool Progress::over(Clock::time_point now) {
    still_ += std::min<Clock::duration>(now - looked_, std::chrono::seconds(1));
    looked_ = now;
    if (Files there = files(); there != seen_) {
        seen_ = std::move(there);
        again();
    }
    return still_ > limit_;
}

}  // namespace logos::launcher
