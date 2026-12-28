#pragma once
// The window's own restart, which logosd makes [G1474]: asked for in the usual way, and by force where that did not end the window's
// program. No Qt.

#include "DaemonCtlClient.h"

#include <optional>
#include <string>

namespace logos::lcn {

struct WindowRestart {
    bool started = false;
    bool noAnswer = false;   // it may still come
    std::string why;         // of one that did not start
};

// `ask(force, error, noAnswer)` sends one request, as DaemonCtlClient::stopGroup does.
template <class Ask>
WindowRestart restartWindow(const Ask& ask) {
    WindowRestart r;
    for (const bool force : {false, true}) {
        std::string error;
        r.noAnswer = false;
        const std::optional<StopGroupResult> res = ask(force, &error, &r.noAnswer);
        r.started = res && res->started_again.value_or(false);
        r.why = res ? res->not_ready : error;
        // Not after a refusal: an app that does not take the usual stop ends that request, and others have ended by then.
        if (r.noAnswer || (res && res->host_ended)) break;
    }
    return r;
}

}  // namespace logos::lcn
