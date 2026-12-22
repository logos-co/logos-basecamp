#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// Each way UIPluginManager says an app asked to load won't come: its load
// failed, was refused for missing dependencies, or, waiting for the installed
// packages to be read, was replaced by a later one. Whoever waits for an app
// (the frame's service, both intents brokers) hears all three through this,
// so a new way reaches each of them. A template, so a test can hand it a fake.
template <typename Manager, typename Receiver, typename Then>
void onAppNotComing(Manager* manager, Receiver* receiver, Then then)
{
    QObject::connect(manager, &Manager::pluginLoadFailedNotice, receiver,
                     [then](const QString& name, const QString&) { then(name); });
    QObject::connect(manager, &Manager::missingDepsPopupRequested, receiver,
                     [then](const QString& name, const QVariantList&, const QString&) {
                         then(name);
                     });
    QObject::connect(manager, &Manager::parkedLoadDropped, receiver,
                     [then](const QString& name) { then(name); });
}
