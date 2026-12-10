// Staged as <root>/outside/settings.js: a file outside the view's folder that parses as JavaScript
// (Qt.include, the worker probes' probe 3). In a worker a bare `NAME = "value"` line reads the same;
// a script the view imports runs strict, where that line throws, so the control needs the `var`.
var NAME = "outside-include"
