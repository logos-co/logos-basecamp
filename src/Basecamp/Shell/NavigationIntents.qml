import QtQuick

// The shell's own capabilities *that are pure navigation* (ShellIntents.h):
// no state, no IPC, answerable on the spot. `ok` means "you are there": a
// section this Basecamp doesn't offer, or Repositories where they aren't
// managed here, is `failed` (both brokers turn a provider's `unavailable`
// into it). Adding the next one is one more `case`. Anything unrecognised
// must still be answered, or the requester waits out the full deadline for
// a reply never coming.
//
// NOT EVERY SHELL INTENT REACHES HERE. `basecamp.packages.confirm_*` and
// `basecamp.apps.launch` are serviced in C++ before this signal is emitted
// (MainUIBackend::deliverShellIntent): check there before concluding an
// intent is unhandled.
QtObject {
    id: root

    // basecamp.repositories.manage, once Settings is shown.
    signal repositoriesAsked()

    function answer(requestId, shown) {
        backend.respondToShellIntent(requestId, shown, ({}), shown ? "" : "failed")
    }

    readonly property Connections relay: Connections {
        target: backend
        function onShellIntentRequested(requestId, intent, params, requesterName) {
            switch (intent) {
            case "basecamp.repositories.manage": {
                // Standalone mode has no Repositories page to show.
                const shown = backend.settings.repositoryManagement
                    && backend.frame.go("settings")
                if (shown) root.repositoriesAsked()
                root.answer(requestId, shown)
                return
            }
            case "basecamp.settings.open":
                root.answer(requestId, backend.frame.go("settings"))
                return
            case "basecamp.apps.open":
                root.answer(requestId, backend.frame.go("app_manager"))
                return
            case "basecamp.packages.open":
                root.answer(requestId, backend.frame.go("package_manager"))
                return
            }
            console.warn("NavigationIntents: unhandled shell intent", intent,
                         "from", requesterName)
            root.answer(requestId, false)
        }
    }
}
