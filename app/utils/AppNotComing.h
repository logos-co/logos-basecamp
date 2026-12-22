#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>

// Each way UIPluginManager says an app asked to load won't come: its load
// failed, was refused for missing dependencies, or, waiting for the installed
// packages to be read, was replaced by a later one. Whoever waits for an app
// (the frame's service, both intents brokers) hears all three through this,
// so a new way reaches each of them. A replaced load is not told while the app
// is on its way again (`stillLoading`): asked for since, its load comes or is
// told on its own. Templates, so a test can hand them a fake.
template <typename Manager, typename Receiver, typename StillLoading, typename Then>
void onAppNotComing(Manager* manager, Receiver* receiver, StillLoading stillLoading, Then then)
{
    QObject::connect(manager, &Manager::pluginLoadFailedNotice, receiver,
                     [then](const QString& name, const QString&) { then(name); });
    QObject::connect(manager, &Manager::missingDepsPopupRequested, receiver,
                     [then](const QString& name, const QVariantList&, const QString&) {
                         then(name);
                     });
    QObject::connect(manager, &Manager::parkedLoadDropped, receiver,
                     [stillLoading, then](const QString& name) {
                         if (!stillLoading(name)) then(name);
                     });
}

// The frame's count: an app asked for and not yet asked of the host, or
// loading. A frame gone counts none.
template <typename Frame>
auto frameStillLoading(Frame* frame)
{
    return [frame = QPointer<Frame>(frame)](const QString& name) {
        return frame && frame->loadingApps().contains(name);
    };
}
