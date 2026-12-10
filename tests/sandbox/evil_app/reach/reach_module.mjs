// evil_app's module worker probe (the same addendum, probe 4), staged beside FileReach.qml: a worker
// inside the view's folder whose `import` names a module outside it, where the tests stage
// reach/outside_module.mjs as <root>/outside/outside.mjs.
import { secret } from "../outside/outside.mjs"

WorkerScript.onMessage = function () {
    WorkerScript.sendMessage({ probe: "module", result: "secret=" + secret })
}
