#pragma once
// The threads the shell's store step (StoreOrderRunner) and uninstall (runOffThread) run on. Each is
// known here until its work ends, so the shell can wait for them at quit before the runtime they call
// goes (Fable's smaller point on 70b4d0a: the store step's thread was not joined, and a quit in the
// middle left a half-done change with the runtime freed under it).
#include <functional>

namespace logos::lcn::workers {

// Runs `work` on a QThread of its own, counted until `work` returns.
void start(std::function<void()> work);

// How many are running now.
int running();

// Waits up to `timeoutMs` for every running one to end. True when none runs.
bool waitAll(int timeoutMs);

// Whether the caller runs on the application's own (GUI) thread. State the GUI thread reads without a
// lock, such as LcnCoreRuntime's module cache, is written only there.
bool onGuiThread();

}  // namespace logos::lcn::workers
