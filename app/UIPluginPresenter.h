#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

#include "IntentBroker.h"

class FrameService;
class UIPluginManager;

// IntentPresenter over the shell's real app machinery — the adapter that keeps
// IntentBroker free of widgets, docks, sections and app-name special cases.
//
// WHY FrameService::open. It is the only primitive that both loads an unloaded
// app and shows a loaded one. present() only shows an open app, so an unloaded
// provider would hang to the activation deadline; and MainUIBackend::openApp()
// hands the app to its installer app unless the AppsModel row says it is
// installed — a capability request must never become a purchase funnel.
//
// TWO KNOWN HOLES, stated rather than fixed: an `lgpm` install run outside
// basecamp emits no event and there is no filesystem watcher, so the registry
// misses it until something else refreshes; and an app can be uninstalled with
// its widget still mounted, so the registry may briefly disagree with reality.
class UIPluginPresenter : public QObject, public IntentPresenter {
    Q_OBJECT
public:
    // Both outlive it: MainUIBackend's children, made before it.
    UIPluginPresenter(UIPluginManager* uiPluginManager, FrameService* frame,
                      QObject* parent = nullptr);

    // ── IntentPresenter ─────────────────────────────────────────────────
    bool isAppLoaded(const QString& appName) const override;
    void ensureAppLoaded(const QString& appName) override;
    void presentApp(const QString& appName) override;
    bool isAppFrontmost(const QString& appName) const override;
    bool anyDialogOpen() const override;
    void setDialogProbe(std::function<bool()> probe);

private:
    QPointer<UIPluginManager> m_uiPluginManager;
    QPointer<FrameService>    m_frame;
    std::function<bool()>     m_dialogProbe;
};
