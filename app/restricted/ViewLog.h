#pragma once
// A view's own output in Basecamp's log: one line each, named, bounded (planning's log-filter item;
// Fable's review of the plan, tier5-plans/fable-checks/view-log-plan-review.md).
//
// One message handler, in both mains right after the application, before the previous one (Qt's: to
// stderr, which LogSink writes to the log and the terminal). For every message it asks two questions:
//
// 1. Is it the shell's? Yes when the message's category points into the shell's own program files: the
//    program, and the main_ui plugin once window.cpp names it. A view controls the text of a category
//    (`LoggingCategory { name: "logos.basecamp.sandbox" }`), never where it lives: a category made in
//    QML keeps its name on the heap, Qt's own (`qml`, `js`, the `default` of console.count) are in
//    Qt's libraries, and the shell's `default` (a plain qWarning()) is in the shell. The shell's line is
//    passed on as it was, on one line.
// 2. Which view? A line that isn't the shell's, logged on a view engine's thread while that engine is
//    at work: its JavaScript stack is above where it was when configure() named the engine. Or logged
//    on a thread Qt made for a view's engine: a WorkerScript's, which every view can make (`import
//    QtQml` is enough, tst_qml_sandbox), or the image reader's. Such a thread's parent is the engine,
//    compared by address, so also while the engine is being deleted. It reads
//    `basecamp.view: "<label>": <text>`, with ` (as "<category>")` when the view gave one other than
//    qml, js or default. Two engines at work at once (one view's call runs another's handler): the
//    one whose running frame is the message's, else both by name.
//
// A line that is neither gets the fixed prefix `other: <category>: `, so a miss shows as a miss, never
// as the shell's line: Qt's own messages outside any view's script (a view that fails to load is
// logged by Qt's QQuickWidget, with no script running), and the shell's own QML (its console lines are
// Qt's `qml`).
//
// Every line: what QChar::isPrint refuses, and U+2028 and U+2029, escaped (tab kept); escaped first,
// then cut: a view's text at 1,500 bytes of UTF-8, any other at 16 KiB, a category in `(as "…")` at 64
// (its quotes escaped), each with a note of how many bytes are not shown. A view's engine logs at most 1 MiB, whole lines
// counted, then one `more output dropped`. A line with two names counts against each view with room,
// and is dropped only when neither has any. Its QML warnings and errors (bindings, thrown errors) come
// through the engine's `warnings` signal, one line each, named the same way, also outside script.
//
// Nested event loops: while a view's script waits in one (a dialog's exec(), a QEventLoop the shell runs
// inside the view's call), its stack stays above rest, so Qt's own lines and the shell's own QML console
// lines logged meanwhile read as that view's, and count against its limit, dropped once it is used up.
// The shell's C++ lines stay the shell's (question 1). Accepted (Fable's view-log review §5).
//
// The engine is a view's from configure() until ~QQmlEngine deletes its root context, after the view's
// onDestruction handlers and before the engine's JavaScript engine is freed.
//
// What it does not cover: only lines that pass through Qt's message handler. logosd's output goes
// into the same file another way (LcnCoreRuntime's forwarded channels), so what it passes on from a
// module is not checked here. The log helps to find a fault; it does not prove who wrote a line.
//
// QtQml's private API (qv4engine_p.h: the engine's JavaScript stack and running frame), re-checked on
// a Qt upgrade by view_log_test.

#include <QString>

class QQmlEngine;

namespace QmlSandbox {

// Installs the handler over the current one. Once per process; later calls do nothing.
void installViewLog();
bool viewLogInstalled();

// Code at `address` is the shell's too: main_ui's plugin (window.cpp names it by its meta-object).
void addShellModule(const void* address);

// configure(): `engine` is a view's, `label` in the log (its app's name, else its folder). Measures the
// engine's stack at rest, so call it outside script, last in configure(). Turns the engine's own
// printing of QML warnings off and logs them one line each.
void logViewEngine(QQmlEngine* engine, const QString& label);

// `text` on one line: escaped as above, then cut at `maxBytes` of UTF-8 with the note (tests).
QString oneLogLine(QStringView text, qsizetype maxBytes);

// Tests: code at `address` is no longer the shell's.
void removeShellModuleForTesting(const void* address);

}  // namespace QmlSandbox
