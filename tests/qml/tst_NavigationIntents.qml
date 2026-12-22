import QtQuick
import QtTest

// Directory import: see tst_IntentInstallDialog.qml.
import "../../shell-common/Basecamp/Shell"

// The shell's navigation intents answer whether the person got there: a
// section this Basecamp doesn't offer (standalone mode's Package Manager),
// or Repositories where they aren't managed here, has failed, not a success
// with nothing shown.
TestCase {
    id: testCase
    name: "NavigationIntents"

    property var backend: QtObject {
        signal shellIntentRequested(string requestId, string intent, var params, string requesterName)
        property var answers: []
        function respondToShellIntent(requestId, ok, result, error) {
            answers = answers.concat([{ requestId: requestId, ok: ok, error: error }])
            return true
        }
        property var settings: QtObject {
            property bool repositoryManagement: true
        }
        // Basecamp's frame service: go() answers whether the section is offered.
        property var frame: QtObject {
            property var sections: []
            property var shown: []
            function go(section) {
                if (!sections.includes(section)) return false
                shown = shown.concat([section])
                return true
            }
        }
    }

    Component { id: intentsComp; NavigationIntents {} }

    function init() {
        backend.answers = []
        backend.frame.shown = []
        backend.settings.repositoryManagement = true
    }

    function test_answer_data() {
        const all = ["workspace", "app_manager", "package_manager", "settings"]
        const standalone = ["workspace", "settings"]
        return [
            { tag: "packages", sections: all, intent: "basecamp.packages.open", ok: true, shown: ["package_manager"] },
            { tag: "packages, not offered", sections: standalone, intent: "basecamp.packages.open", ok: false, shown: [] },
            { tag: "apps", sections: all, intent: "basecamp.apps.open", ok: true, shown: ["app_manager"] },
            { tag: "apps, not offered", sections: standalone, intent: "basecamp.apps.open", ok: false, shown: [] },
            { tag: "settings", sections: standalone, intent: "basecamp.settings.open", ok: true, shown: ["settings"] },
            { tag: "repositories", sections: all, intent: "basecamp.repositories.manage", ok: true, shown: ["settings"], asked: 1 },
            { tag: "repositories, not managed here", sections: standalone, managed: false,
              intent: "basecamp.repositories.manage", ok: false, shown: [] },
            { tag: "unknown", sections: all, intent: "basecamp.nowhere", ok: false, shown: [] },
        ]
    }

    function test_answer(data) {
        backend.frame.sections = data.sections
        backend.settings.repositoryManagement = data.managed !== false
        const intents = createTemporaryObject(intentsComp, testCase)
        verify(intents)
        let repositories = 0
        intents.repositoriesAsked.connect(() => repositories++)
        if (data.tag === "unknown")
            ignoreWarning(/unhandled shell intent basecamp\.nowhere from some_app/)

        backend.shellIntentRequested("req-1", data.intent, ({}), "some_app")
        compare(backend.answers.length, 1)
        compare(backend.answers[0].requestId, "req-1")
        compare(backend.answers[0].ok, data.ok)
        compare(backend.answers[0].error, data.ok ? "" : "failed")
        compare(backend.frame.shown, data.shown)
        compare(repositories, data.asked || 0)
    }
}
