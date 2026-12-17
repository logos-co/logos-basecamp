#pragma once
// A view's console calls always have a JavaScript frame under them.
//
// Qt 6.10.2's console.count, assert, trace, profile and profileEnd read the calling JavaScript frame
// without checking that there is one (qqmlbuiltinfunctions.cpp, ConsoleObject::method_*). Qt calls a
// function itself, with no frame, in three ways a view controls: Qt.callLater(console.count, "x"), a
// signal connected straight to it (`timer.triggered.connect(console.count)`), and a promise's then.
// The process then dies of a null read: with the view in the shell (the Mac, Windows), Basecamp; in a
// Linux view host, that host.
//
// configure() calls this for each view's engine. Each function member of that engine's console becomes
// a function of the shell's own with the same name. Called from JavaScript, it calls Qt's member at
// once, so the file, line and stack Qt reads are the caller's, as before. Called by Qt with no frame,
// it calls Qt's member through a one-line JavaScript function named "basecamp-console-frame" (Qt
// makes the name the URL file:basecamp-console-frame), whose frame is then the caller's. Qt locks the
// console (ExecutionEngine::lockObject: every member read-only, not configurable): the swap writes
// each member's slot through QtQml's private API, and a view still cannot replace a member, nor reach
// Qt's own.
//
// Not covered: a Qt.binding() that a built-in Qt calls itself assigns to a property
// (`Qt.callLater(Object.assign, item, {width: Qt.binding(f)})`) reads the missing frame the same way
// (QQmlBindingFunction::currentLocation), and is not a console member. Nor a WorkerScript's engine:
// any view can make one (`import QtQml` is enough), and `Promise.resolve("x").then(console.count)` in
// the worker's script ends the process the same way, on the worker's thread (Qt 6.10.2, and 6.12.1
// still). Qt makes a worker's engine itself, on that thread, and runs its script at once: the shell has
// no place to swap that console's members first. Both wait for Qt's fix.
//
// QtQml's private API (qv4engine_p.h, qv4object_p.h, qv4functionobject_p.h), re-checked on a Qt
// upgrade: view_console_test fails when this no longer holds.

class QQmlEngine;

namespace QmlSandbox {

// Swaps the members of `engine`'s console. Once per engine, before the view loads.
void giveConsoleCallsAFrame(QQmlEngine* engine);

// Whether `engine`'s console members are the shell's (tests).
bool consoleCallsHaveAFrame(QQmlEngine* engine);

}  // namespace QmlSandbox
