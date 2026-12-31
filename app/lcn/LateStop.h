#pragma once
// A stop that comes late: a run of a module has ended, and Basecamp stops the module so that logosd does not try on behind an app that
// nobody sees. Somebody may have started the module again meanwhile, and that run is not the one that is meant [G1501]. A stop that was
// refused, or not answered, is followed by another look: only that tells whether it is still needed. No Qt, no calls.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace logos::lcn {

// [SPEC RUNTIME §9.1] The answer to a stop or a recovery that names a revision when something has changed since. Nothing was done then.
inline constexpr std::string_view kStaleRevision = "stale-revision";

enum class LateStop {
    Leave,
    Send,       // with the revision that was just read
    LookAgain,  // after `kLookAgainMs`
};

// [SPEC RUNTIME §9.3] `intent_revision` names the wish to have a module run: a start gives a new one, a try of logosd's own keeps it, and
// it is there exactly while the wish is. `wish` is the one of now, `failed` whether the module is in `error` now, and `ended` the wish
// that the run had which has ended, when Basecamp has learnt it.
constexpr LateStop lateStop(std::optional<std::uint64_t> wish, bool failed, std::optional<std::uint64_t> ended) {
    if (!wish) return LateStop::Leave;
    if (ended) return *wish == *ended ? LateStop::Send : LateStop::Leave;
    return failed ? LateStop::Send : LateStop::LookAgain;
}

// What a look has shown, for the log.
inline std::string lateStopSaw(std::string_view state, std::optional<std::uint64_t> wish, std::optional<std::uint64_t> ended,
                               std::optional<std::uint64_t> revision) {
    const auto number = [](std::optional<std::uint64_t> n, const char* without) { return n ? std::to_string(*n) : std::string(without); };
    return "(state " + std::string(state) + ", wish " + number(wish, "none") + ", ended " + number(ended, "unknown") + ", revision " +
           number(revision, "none") + ")";
}

// After an end the revision moves several times within a moment, so tries without a pause would all be stale.
inline constexpr int kLookAgainMs = 1000;
inline constexpr int kMostLooks = 6;

}  // namespace logos::lcn
