#pragma once

#include <QString>

class QObject;
class QWidget;

// ─────────────────────────────────────────────────────────────────────────────
// IShellHost / IShellObserver — the whole surface between the Basecamp host and
// its UI shell plugin.
//
// The shell is handed one IShellHost* and nothing else: no LogosAPI*, no
// QtLogosCore*, no TokenManager, so it cannot mint identities, read the token
// store or drive the core lifecycle even by accident.
//
// Only QObject*, QWidget* and Qt value types cross, which is what lets the
// shell link Qt and nothing else — no logos runtime, hence no second copy of
// any runtime singleton. The symbol gate enforces that: widening this surface
// with a logos type fails the build. backendObject() is the escape hatch and is
// safe for the same reason — QML resolves it through the metaobject, so the
// shell never has to name a host C++ type. Basecamp's API reaches the shell
// on it: `frame` (FrameService: the open apps, the one in front, the section
// shown, and what to do with them), `home`, `settings`.
//
// IShellHost_abi is compiled into BOTH sides; bump it on ANY vtable change —
// added, removed, reordered or re-signatured methods. A stale plugin is a
// silent vtable mismatch rather than a link error, and the version check is the
// only thing standing between that and a jump through a garbage slot.
//
// The `component-interfaces` INTERFACE library carries this header to both
// targets, so there is exactly one copy and source drift is impossible by
// construction — no guard script needed here, unlike
// logos-module-builder/tests/view-interface-abi.py, which covers two
// independently maintained copies. Binary drift is the real risk, and that is
// what IShellHost_abi covers.
// ─────────────────────────────────────────────────────────────────────────────

// Bump on ANY vtable change to IShellHost or IShellObserver.
constexpr int IShellHost_abi = 6;

// Host → shell notifications. Implemented shell-side by ShellCore.
//
// Plain virtuals rather than signals: a signal/slot connection would make the
// two sides agree on a metaobject, exactly the coupling this boundary avoids.
// Called synchronously on the GUI thread.
class IShellObserver {
public:
    virtual ~IShellObserver() = default;

    // An app's view, the widget behind its row in the frame's apps: given
    // before the row arrives, taken back once the row has gone. The host
    // owns it; the shell places it and must not delete it.
    virtual void onPluginWindowRequested(QWidget* widget, const QString& name) = 0;
    virtual void onPluginWindowRemoveRequested(QWidget* widget) = 0;
};

// Shell → host operations. Implemented host-side by ShellHostAdapter.
class IShellHost {
public:
    virtual ~IShellHost() = default;

    // The object QML binds as the `backend` context property. Bare QObject* so
    // the shell never names a host C++ type; QML resolves properties, signals
    // and slots on it through the metaobject.
    virtual QObject* backendObject() = 0;

    // Absolute directory for installed themes and the theme choice. The host
    // owns paths, so it follows --user-dir like the rest of the user's data.
    virtual QString themesDirectory() const = 0;

    // nullptr detaches. The shell MUST call setObserver(nullptr) before it is
    // destroyed: host-side callbacks are dispatched from a
    // QTimer::singleShot(0, ...) and from a 30s ViewModuleHost timeout, so they
    // can land after teardown begins. QPointer cannot help — IShellObserver is
    // not a QObject.
    virtual void setObserver(IShellObserver* observer) = 0;
};
