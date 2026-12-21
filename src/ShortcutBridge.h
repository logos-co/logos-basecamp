#pragma once

#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QMultiHash>
#include <QObject>
#include <QPointer>

#include <functional>

class QQuickWidget;
class QShortcut;
class QWidget;

// Mirrors QML `Shortcut { }` blocks inside the current pane's QQuickWidget
// as real C++ QShortcuts on the host, so they fire despite the offscreen
// QQuickWindow limitation. Plugin authors write ordinary QML — the bridge
// does the rest automatically on pane switch.
class ShortcutBridge : public QObject {
    Q_OBJECT
public:
    // The pane in front (the shell frame's viewInFront()); null for none.
    using PaneProvider = std::function<QQuickWidget*()>;

    ShortcutBridge(QWidget* host, PaneProvider pane);

    // Re-scan the pane in front. Call when it changes or new QML
    // materialises in it (plugin arrival, dock swap).
    void rebindDeferred();

private slots:
    void onWiredShortcut();
    void onQmlShortcutEnabledChanged();
    void onQmlShortcutDestroyed(QObject* qml);

private:
    void rebind();
    void clearMirrors();
    // Scan a pane's QML tree and mirror its Shortcuts. Returns false if
    // the QML wasn't Ready yet (a statusChanged hook was installed).
    bool scanPane(QQuickWidget* pane);
    void mirrorOneShortcut(QObject* qmlShortcut);

    QWidget*                             m_host;
    PaneProvider                         m_pane;

    QList<QPointer<QShortcut>>           m_mirrors;
    QHash<QObject*, QPointer<QObject>>   m_mirrorToQml;
    QHash<QObject*, QPointer<QQuickWidget>> m_qmlToPane;
    QMultiHash<QObject*, QPointer<QShortcut>> m_qmlToMirrors;
    QList<QMetaObject::Connection>       m_transientConns;
};
