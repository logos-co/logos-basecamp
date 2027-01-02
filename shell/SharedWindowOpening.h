#pragma once
// How an app's view gets into the window's shared program, the host group "ui" [G1476]. Installing the app was the person's
// consent, so nothing here asks for trust, and the shell keeps no list of its own: logosd and core answer, and this says what
// each answer means for the opening. No Qt, no calls.

#include <string_view>

namespace logos::shell {

// Core's words (engine.nim) when the running program cannot take the view: an app that has ended could not leave it, or it was
// started for another definition of the group. It has no code of its own for that.
inline constexpr std::string_view kProgramIsOlder = "predates the group's current definition";
// The class of a start that the Module Loader ended. A start that the group's change overtook is decided again by core itself [G1477],
// so this is for the Loader's other ends.
inline constexpr std::string_view kLoaderEnded = "loader-realization-failed";

// Core's words for a view that still ends, and the adapter's for a refusal in other words that means the same (ShellRuntimeAdapter::answerStart).
inline constexpr std::string_view kStillEnds = "the module instance is stopping";
// A refusal that passes by itself. Core takes nobody new into the running program while another app is just leaving it, while the
// authority gives no answer about an app in it, or while those answers go stale again and again [G1477]. And it starts no view whose own
// last run has not ended yet [SPEC RUNTIME §9.1 start_module]: the app was closed and is opened again at once [G1515]. That holds for a view
// in a process of its own too.
inline constexpr bool passesByItself(std::string_view why) {
    const auto says = [why](std::string_view words) { return why.find(words) != std::string_view::npos; };
    return (says("a member of host group ") && (says(" is stopping") || says(" could not be asked for again"))) ||
           says("the decisions on the members of its host group kept going stale") ||
           why == kStillEnds || why == "cleanup of the previous realization is pending";
}
inline constexpr bool isKnownRefusal(std::string_view why) { return passesByItself(why) || why.find(kProgramIsOlder) != std::string_view::npos; }
// An app has ten seconds to leave (core's default, and Basecamp sets no other). If it cannot, core says so, for another app with
// `kProgramIsOlder`. The tries last a little longer than that, so they end with a real answer.
inline constexpr int kTryEveryMs = 500;
inline constexpr int kMostTries = 24;

enum class OpeningStep {
    Start,          // the view may be started
    Wait,           // it was started: its picture comes
    StartAgain,     // once more, at once
    TryAgainSoon,   // the same start again after `kTryEveryMs`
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

    // After `admit-group-member`. `restart_required` says that the running program cannot take the view [G1478]; before that decision
    // logosd said it whenever a program ran. So it counts for a view that was let in just now. For one that was let in before, core
    // says it at the start.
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
        if (passesByItself(why) && m_tries < kMostTries) {
            ++m_tries;
            return OpeningStep::TryAgainSoon;
        }
        return OpeningStep::Failed;
    }

private:
    OpeningStep restart() const { return m_restartedForIt ? OpeningStep::RestartInVain : OpeningStep::NeedsRestart; }

    bool m_restartedForIt = false;
    bool m_startedAgain = false;
    int m_tries = 0;
};

}  // namespace logos::shell
