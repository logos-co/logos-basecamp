#pragma once
// What the shell's check right before an approved change found (Fable's F5 ruling, and A1 on 8d64782).
// Right before the store step of an approved install, and before an approved uninstall, the shell
// lists intents_module's pending requests once. "Could not tell" is its own outcome: the request may
// still be pending, so the shell neither carries the change out nor says the app withdrew.

namespace logos::lcn {

enum class PendingCheck {
    Listed,   // read whole, and the request is still there
    Gone,     // read whole and not there, or its delivery ended already (answered, cancelled, expired)
    Unknown,  // the list could not be read: intents_module not ready, or the call failed
};

// What the change does after the check: go on, stop because the request ended (its delivery is over,
// so nobody is answered), or stop and answer the request `failed` (A1: nobody else ends it).
enum class PendingRoute { Run, Ended, AnswerFailed };

constexpr PendingRoute routePending(PendingCheck check) {
    switch (check) {
    case PendingCheck::Listed: return PendingRoute::Run;
    case PendingCheck::Gone: return PendingRoute::Ended;
    case PendingCheck::Unknown: break;
    }
    return PendingRoute::AnswerFailed;
}

}  // namespace logos::lcn
