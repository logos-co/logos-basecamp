#pragma once
// How an app's view gets into the window's shared program, the host group "ui" [G1476]. Installing the app was the person's
// consent, so nothing here asks for trust, and the shell keeps no list of its own: logosd and core answer, and this says what
// each answer means for the opening. No Qt, no calls.

#include <string_view>

namespace logos::shell {

// Core's words (engine.nim) when the running program was started before the view was let in. It has no code of its own for that.
inline constexpr std::string_view kProgramIsOlder = "predates the group's current definition";
// The class of a start that the Module Loader ended. The group changing while the start was on its way is one of those, and that
// is over at once; the Loader's words for it stay in core's log.
inline constexpr std::string_view kLoaderEnded = "loader-realization-failed";

enum class OpeningStep {
    Start,          // the view may be started
    Wait,           // it was started: its picture comes
    StartAgain,     // once more, at once
    NeedsRestart,   // the window has to restart first, and the person is asked for that
    RestartInVain,  // it has just restarted for this very app: said, and not asked again
    Failed,
};

// Whether the restart for an app has done its work with this answer: the app starts, or something else is wrong with it. From then on
// the window is an older one like any other.
inline constexpr bool endsTheRestart(OpeningStep step) { return step == OpeningStep::Wait || step == OpeningStep::Failed; }

class SharedWindowOpening {
public:
    // `restartedForIt`: the window before this one was restarted to open this app.
    explicit SharedWindowOpening(bool restartedForIt = false) : m_restartedForIt(restartedForIt) {}

    // After `admit-group-member`. A view that was let in before may be in the running program's group or not: core says so at the
    // start. `restart_required` says only that the program runs, so it counts for a view that was let in just now.
    OpeningStep admitted(bool alreadyAdmitted, bool restartRequired) const {
        return !alreadyAdmitted && restartRequired ? restart() : OpeningStep::Start;
    }

    // After the start: whether it went well, else core's words or the failure's class.
    OpeningStep started(bool ok, std::string_view why) {
        if (ok) return OpeningStep::Wait;
        if (why.find(kProgramIsOlder) != std::string_view::npos) return restart();
        if (why == kLoaderEnded && !m_startedAgain) {
            m_startedAgain = true;
            return OpeningStep::StartAgain;
        }
        return OpeningStep::Failed;
    }

private:
    OpeningStep restart() const { return m_restartedForIt ? OpeningStep::RestartInVain : OpeningStep::NeedsRestart; }

    bool m_restartedForIt = false;
    bool m_startedAgain = false;
};

}  // namespace logos::shell
