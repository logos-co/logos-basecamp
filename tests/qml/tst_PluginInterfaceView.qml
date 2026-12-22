import QtQuick
import QtTest

import Logos.Controls
import Logos.Theme

// Directory import: see tst_IntentChooserDialog.qml.
import "../../shell-common/Basecamp/Settings"

// basecamp#562: a module's Interface called every method with no arguments,
// so a method that takes any could not be called. Each parameter gets a field,
// and Call sends what was typed with the method's parameters.
// The view takes data and asks for the rest; SettingsPage answers it
// (showInterface, showCallResult), so here a test does.
TestCase {
    id: testCase
    name: "PluginInterfaceView"
    visible: true
    when: windowShown
    width: 800
    height: 600

    readonly property string blockchainMethods: JSON.stringify([
        { name: "get_blocks", signature: "get_blocks(qulonglong,qulonglong)",
          parameters: [{ name: "from_slot", type: "qulonglong" },
                       { name: "to_slot", type: "qulonglong" }] },
        { name: "get_chain_id", signature: "get_chain_id()" }
    ])

    Component {
        id: viewComp
        PluginInterfaceView { width: testCase.width; height: testCase.height }
    }

    // Made already showing a module: it asks as it is made, so only a handler
    // declared here hears it.
    Component {
        id: presetComp
        PluginInterfaceView {
            property var asked: []
            width: testCase.width; height: testCase.height
            pluginName: "storage_module"
            onInterfaceRequested: name => asked = asked.concat([name])
        }
    }

    SignalSpy { id: askSpy; signalName: "interfaceRequested" }
    SignalSpy { id: callSpy; signalName: "callRequested" }

    // A view showing blockchain_module, answered as SettingsPage would.
    function makeView() {
        const view = createTemporaryObject(viewComp, testCase)
        askSpy.target = view
        callSpy.target = view
        askSpy.clear()
        callSpy.clear()
        view.pluginName = "blockchain_module"
        view.showInterface("blockchain_module", blockchainMethods, "[]")
        waitForRendering(view)
        return view
    }

    function call(index) {
        const args = callSpy.signalArguments[index]
        return { module: args[0], method: args[1], parameters: JSON.parse(args[2]), args: JSON.parse(args[3]) }
    }

    function test_each_parameter_gets_a_field_and_call_sends_them() {
        const view = makeView()
        const from = findChild(view, "pluginInterface.arg.get_blocks.0")
        const to = findChild(view, "pluginInterface.arg.get_blocks.1")
        verify(from && from.visible, "a field for from_slot")
        verify(to && to.visible, "a field for to_slot")
        verify(!findChild(view, "pluginInterface.arg.get_chain_id.0"), "none for a method without")

        from.text = "10"
        to.text = "20"
        findChild(view, "pluginInterface.call.get_blocks").clicked()
        compare(callSpy.count, 1)
        compare(call(0).module, "blockchain_module")
        compare(call(0).method, "get_blocks")
        compare(call(0).args, ["10", "20"])
        compare(call(0).parameters.map(p => p.type), ["qulonglong", "qulonglong"])
        compare(view.resultText, "", "nothing until it is answered")
        view.showCallResult("blockchain_module", JSON.stringify({ result: "ok" }))
        compare(view.resultText, JSON.stringify({ result: "ok" }))
    }

    function test_a_method_without_parameters_sends_none() {
        const view = makeView()
        findChild(view, "pluginInterface.call.get_chain_id").clicked()
        compare(callSpy.count, 1)
        compare(call(0).args, [])
        compare(call(0).parameters, [])
    }

    // It asks for each module it is shown, once, and nothing for none.
    function test_it_asks_for_the_module_it_shows() {
        const view = createTemporaryObject(viewComp, testCase)
        askSpy.target = view
        askSpy.clear()
        compare(askSpy.count, 0)
        view.pluginName = "storage_module"
        compare(askSpy.count, 1)
        compare(askSpy.signalArguments[0][0], "storage_module")
        view.pluginName = ""
        compare(askSpy.count, 1)

        compare(createTemporaryObject(presetComp, testCase).asked, ["storage_module"])
    }

    // An answer for another module than the one shown is dropped, and nothing
    // of the previous module stays once another is shown.
    function test_answers_for_another_module_are_dropped() {
        const view = makeView()
        compare(view.methods.length, 2)
        view.showCallResult("blockchain_module", "ok")

        view.pluginName = "storage_module"
        compare(view.methods, [])
        compare(view.events, [])
        compare(view.resultText, "")
        view.showInterface("blockchain_module", blockchainMethods, "[]")
        view.showCallResult("blockchain_module", "late")
        compare(view.methods, [])
        compare(view.resultText, "")

        view.showInterface("storage_module", "not json", JSON.stringify([{ name: "stored" }]))
        compare(view.methods, [], "an answer that doesn't parse shows none")
        compare(view.events.length, 1)
    }
}
