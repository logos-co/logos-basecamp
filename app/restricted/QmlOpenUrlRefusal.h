#pragma once
// Qt.openUrlExternally answers false in every QML engine of the process (probe 2; planning workspace
// tier5-plans/fable-checks/qml-surface-design-review.md, "Addendum: the worker probes, and the opener").
//
// `Qt.openUrlExternally`, in any engine and on any thread (a view's, and a WorkerScript's, which the URL
// interceptor is never asked by), calls one object: QtQml's "GUI provider". Qt Quick installs its own
// when its library loads, and that one calls QDesktopServices::openUrl, which hands the URL to the
// system's opener: a program started, or an address fetched. A handler per scheme cannot close that
// (any scheme reaches the opener). This installs a provider of the shell's own over Qt Quick's: it
// passes the other five calls to the one it replaced and answers false to openUrlExternally. It logs the
// first 200 refusals of the process, the URL's scheme cut at 64 bytes, then one line saying the rest are
// not (Fable's view-log review §3): a view calling it in a loop would otherwise fill the log with lines
// in the shell's own category.
//
// Rule: the shell's own QML never calls Qt.openUrlExternally (tst_qml_sandbox checks it). A link the
// shell opens goes through C++ (RevealInFileManager.cpp: `open -R`, `explorer.exe`,
// QDesktopServices::openUrl), which never passes through the provider.
//
// The provider is QtQml's private API (private/qqmlglobal_p.h), the shell's first private Qt header.
// tst_qml_sandbox's probe of it runs at every change of the Qt pin.

namespace logos::restricted {

// Installs the refusing provider over the current one. Call in main before any QML engine. Once per
// process; later calls do nothing.
void installQmlOpenUrlRefusal();

// Whether the refusing provider is the one installed (as far as this file knows: QtQml exports no
// reader of the provider outside its developer builds).
bool qmlOpenUrlRefusalInstalled();

// Tests: put back the provider it replaced, so a control can measure Qt's own path.
void removeQmlOpenUrlRefusalForTesting();

// Tests: a fresh limit of 200 logged refusals. Not thread-safe: no engine may be running.
void resetQmlOpenUrlRefusalBudgetForTesting();

}  // namespace logos::restricted
