#pragma once

#include "ShellFrame.h"

#include <QHash>

#include <functional>

class QQuickItem;
class QStackedWidget;

// Basecampium's layout: a tab bar (Basecamp/Basecampium/TabStrip.qml) over
// a page per section. The workspace page shows the app in front, or the New
// tab (Home's Welcome page) when none is; Settings is Settings; a section's
// app is its section's page, "Loading…" until it arrives. A stopped app's
// panel takes its view's place. Basecamp's frame service says what is open,
// in front and shown; this places the views and tells the tab bar which one
// shows.
class BasecampiumFrame : public ShellFrame
{
    Q_OBJECT

public:
    explicit BasecampiumFrame(const ShellFrameParts& parts);

    QQuickWidget* viewInFront() const override;
    QWidget* contentArea() const override;

private slots:
    // A click on the New tab.
    void showNewTab();

private:
    // A view of this shell's QML, bound to Basecamp's services. `wire` gets
    // its root item, again after each hot reload.
    using Wire = std::function<void(QQuickWidget* view, QQuickItem* root)>;
    QQuickWidget* makeView(const QString& objectName, const QString& file, const Wire& wire = {});

    void placeApps(int first, int last);
    void takeOutApps(int first, int last);
    void showStopped(int first, int last);
    void showFront();
    void showSection();
    // Marks the tab of what shows, by its key (TabStrip.qml).
    void markShown();
    // The workspace's stack for a workspace app, the pages for a section's.
    QStackedWidget* stackFor(int section) const;
    // The view, or its stopped panel in its place.
    QWidget* shownFor(const QString& name) const;

    QQuickWidget* m_tabs = nullptr;
    QStackedWidget* m_pages = nullptr;       // the workspace, Settings, then sections
    QStackedWidget* m_workspace = nullptr;   // the New tab, then the apps
    QQuickWidget* m_newTab = nullptr;
    QWidget* m_waiting = nullptr;            // "Loading…": a section whose app hasn't come
    QHash<int, QString> m_sectionApps;       // section → its open app
};
