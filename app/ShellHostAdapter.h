#pragma once

#include "IShellHost.h"

#include <QObject>
#include <QPointer>
#include <QString>

class MainUIBackend;

// ─────────────────────────────────────────────────────────────────────────────
// ShellHostAdapter — the host's side of the shell boundary. Implements
// IShellHost over MainUIBackend and translates its two view signals into
// IShellObserver calls. Everything else the shell asks goes through Basecamp's
// API on the backend object (`frame`, `home`, `settings`).
//
// It exists so the shell never names MainUIBackend, whose header pulls in
// the models and logos_api.h — none of which a Qt-only shell could compile
// against.
//
// Owned by Window, alongside the MainUIBackend it wraps.
// ─────────────────────────────────────────────────────────────────────────────
class ShellHostAdapter : public QObject, public IShellHost {
    Q_OBJECT

public:
    // `backend` is borrowed; Window owns both and destroys this adapter first.
    explicit ShellHostAdapter(MainUIBackend* backend, QObject* parent = nullptr);
    ~ShellHostAdapter() override;

    // ── IShellHost ──────────────────────────────────────────────────────────
    QObject* backendObject() override;
    QString  themesDirectory() const override;
    void     setObserver(IShellObserver* observer) override;

private:
    // QPointer: Window deletes the backend during teardown, and a queued
    // backend signal can still be in flight when it does.
    QPointer<MainUIBackend> m_backend;

    // Raw: IShellObserver is not a QObject, so QPointer cannot track it.
    // destroyShell() nulls it; forwards are guarded anyway, since
    // QTimer::singleShot(0, ...) and a 30s ViewModuleHost timeout can both
    // fire after teardown has begun.
    IShellObserver* m_observer = nullptr;
};
