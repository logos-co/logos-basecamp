#pragma once

#include <QPointF>
#include <QString>
#include <QUrl>
#include <QWidget>

class IShellHost;
class QQuickWidget;

// ShellFrame — a shell's layout: where apps, Settings and the navigation go.
// ShellCore holds the rest, the same in every shell (dialogs, onboarding, the
// offline notice, "app stopped", the theme, shortcuts, Settings and its
// intents), and drives the frame by app name. Legacy's is LegacyFrame; a test
// drives the core with its own (tests/shell_core_test.cpp).
//
// The frame may tell the host about its own navigation (a section picked, an
// app launched); what the core does, it leaves to the core.
class ShellFrame : public QWidget
{
    Q_OBJECT

public:
    using QWidget::QWidget;
    ~ShellFrame() override;

    // An app's view, new or reloaded: place it, and show it if new apps come
    // to the front in this layout.
    virtual void showApp(const QString& name, QWidget* view) = 0;
    // To the front. May come before showApp, for an app still loading.
    virtual void focusApp(const QString& name) = 0;
    // The view goes once this returns (the host deletes it): take it out.
    virtual void removeApp(const QString& name) = 0;
    // The app stopped: show `panel` where its view is, and own it. False if
    // nothing holds the app; the core then deletes the panel.
    virtual bool showStopped(const QString& name, QWidget* panel) = 0;
    // An app the layout always has a place for: its stopped panel offers
    // Reopen, not Close.
    virtual bool keepsOpen(const QString& name) const = 0;
    // The open apps, or home when none.
    virtual void showWorkspace() = 0;
    // The core's Settings view, which the frame was given when made.
    virtual void showSettings() = 0;

    // The QML view in front, whose shortcuts work; null if none.
    virtual QQuickWidget* viewInFront() const = 0;
    // Where notices float: over the apps, not the navigation.
    virtual QWidget* contentArea() const = 0;
    // Help for this layout, under Settings → Appearance; empty for none.
    virtual QUrl layoutHelp() const { return {}; }

signals:
    // The user closed an app (its tab's ×).
    void closeRequested(const QString& name);
    // The app now in front; empty for none.
    void appInFront(const QString& name);
    // viewInFront() may be another view, or have new QML.
    void viewInFrontChanged();
    // A tooltip, its left edge at `at` (this widget's coordinates), centred
    // on it; empty text hides it.
    void tooltipRequested(const QString& text, const QPointF& at);
};

// What a frame is made from: the host, for its own navigation, and the core's
// Settings view to place. The frame is the core's child.
struct ShellFrameParts {
    IShellHost* host;
    QWidget* settingsView;
    QWidget* parent;
};
