#pragma once

#include "IShellHost.h"
#include "FixtureBackend.h"

#include <QJsonObject>

// IShellHost backed by a fixture.
//
// The shell (main_ui.so) links no Logos and talks to the host only through this
// vtable, so a host that never mentions Logos runs the real, shipped UI.
//
// Plugin loading is out of scope: the frame's open() logs and returns, so no
// view ever arrives. PluginLoader lives on the host side, and reinstating it
// would pull in LogosAPI, ui-host and the whole runtime this exists to avoid.
class FixtureShellHost : public IShellHost {
public:
    explicit FixtureShellHost(const QJsonObject& fixture);

    QObject* backendObject() override;
    QString  themesDirectory() const override;
    void     setObserver(IShellObserver* observer) override;

private:
    FixtureBackend  m_backend;
    IShellObserver* m_observer = nullptr;
};
