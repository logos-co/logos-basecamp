#pragma once

#include <QHash>
#include <QPointer>
#include <QString>
#include <QWidget>

// ShellViews — the widgets behind ShellModel's names, for a frame made of
// widgets: each open app's view, the panel shown once it stopped, and
// Settings. ShellCore fills it; a frame only reads it. The views are the
// host's. The panels are the core's: one goes when its app does, whoever
// holds it then.
class ShellViews
{
public:
    QWidget* view(const QString& name) const { return m_views.value(name); }
    QWidget* stoppedPanel(const QString& name) const { return m_panels.value(name); }
    QWidget* settings() const { return m_settings; }

    // The name a view is open under; empty if none.
    QString nameOf(const QWidget* view) const
    {
        if (!view) return {};
        for (auto it = m_views.cbegin(); it != m_views.cend(); ++it) {
            if (it.value() == view) return it.key();
        }
        return {};
    }

    void setSettings(QWidget* settings) { m_settings = settings; }
    void setView(const QString& name, QWidget* view) { m_views.insert(name, view); }
    void setStoppedPanel(const QString& name, QWidget* panel) { m_panels.insert(name, panel); }

    void remove(const QString& name)
    {
        m_views.remove(name);
        if (QWidget* panel = m_panels.take(name)) panel->deleteLater();
    }

private:
    // QPointer: the host deleteLater()s a view on unload.
    QHash<QString, QPointer<QWidget>> m_views;
    QHash<QString, QPointer<QWidget>> m_panels;
    QPointer<QWidget> m_settings;
};
