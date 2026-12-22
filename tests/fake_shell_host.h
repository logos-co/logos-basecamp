#pragma once

// A host for the shell's tests: a backend with Basecamp's frame service on it
// (a real FrameService over a fake host, fake_frame_host.h), and an app's view
// coming and going in the order MainUIBackend has them.

#include "IShellHost.h"
#include "fake_frame_host.h"

#include <QObject>
#include <QTemporaryDir>

class FakeShellHost : public IShellHost {
public:
    // Dynamic properties stand in for MainUIBackend's (online,
    // onboardingRequired), and `frame` for its frame service.
    QObject backend;
    TestFrame frame;
    IShellObserver* observer = nullptr;
    QTemporaryDir themes;

    explicit FakeShellHost(const QList<int>& sections = allSections())
        : frame(sections)
    {
        backend.setProperty("frame", QVariant::fromValue<QObject*>(frame.service.get()));
    }

    FrameService& service() { return *frame.service; }
    FakeFrameHost& frameHost() { return *frame.host; }

    // An open app's old row goes, the view goes to the shell, then its row.
    void openView(QWidget* view, const QString& name)
    {
        frame.service->appGoing(name);
        if (observer) observer->onPluginWindowRequested(view, name);
        frame.service->appOpened(name);
    }
    // The row goes, then the view.
    void closeView(QWidget* view, const QString& name)
    {
        frame.service->appClosed(name);
        if (observer) observer->onPluginWindowRemoveRequested(view);
    }

    QObject* backendObject() override { return &backend; }
    QString themesDirectory() const override { return themes.path(); }
    void setObserver(IShellObserver* o) override { observer = o; }
};
