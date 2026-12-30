#pragma once
// Whether a session gets on, seen from outside.
//
// logosd's Runtime answers nobody while it writes, which takes seconds on a slow disk. But each step of a start, and of an end,
// is in the session's store before the next one begins, and what the launcher itself does there is in the session's folder. At
// rest logosd writes nothing into either. So a file that changed there is a step, and nobody has to be asked. The logs do not
// count: a line comes at rest too.
//
// The store is one for all instances. A second group of modules that logosd starts again each time it fails would take steps for
// ever; the configuration that the launcher makes has the shell's group alone, and a shell that fails ends the start.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <utility>

namespace logos::launcher {

// How long without a step is too long. logosd ends each step that takes too long by itself, with a reason, after 120 s at most
// (the Runtime's limits for the start of a module, of the Loader and for a configuration). This is one minute more, so that its
// reason comes first. Who sets those limits higher in logosd's configuration needs a higher one here too (--timeout-ms).
inline constexpr std::uint32_t kLongestStepMs = 180000u;

class Progress {
public:
    using Clock = std::chrono::steady_clock;

    Progress(std::filesystem::path session, std::chrono::milliseconds limit, Clock::time_point now = Clock::now());

    // Looks, and says whether there was no step for the limit. Time in which nobody looked counts as one second at most: the
    // computer slept, or was too busy for the launcher too.
    bool over(Clock::time_point now = Clock::now());
    // As after a step just now.
    void again(Clock::time_point now = Clock::now()) {
        looked_ = now;
        still_ = {};
    }

private:
    using Files = std::map<std::filesystem::path::string_type, std::pair<std::uintmax_t, std::filesystem::file_time_type>>;
    Files files() const;

    std::filesystem::path session_;
    std::chrono::milliseconds limit_;
    Files seen_;
    Clock::time_point looked_;
    Clock::duration still_{};   // since the last step
};

}  // namespace logos::launcher
