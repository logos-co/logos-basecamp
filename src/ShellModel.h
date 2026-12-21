#pragma once

#include "ShellSections.h"

#include <QAbstractListModel>
#include <QList>
#include <QPointF>
#include <QString>

// ShellModel — the shell's state, and what a frame asks of it. One row per
// open app; the app in front; where the shell is (`destination`, a
// ShellSection). No widgets and no host: ShellCore keeps it true to the host,
// and a frame binds to it and asks through its slots. Rows are only added and
// removed, never moved or reset.
class ShellModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString front READ front NOTIFY frontChanged)
    Q_PROPERTY(int destination READ destination NOTIFY destinationChanged)

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        TitleRole,
        // Where the app shows: ShellSection::Workspace, or the section it is.
        SectionRole,
        // Its backend stopped; a reload comes as a new row.
        StoppedRole,
    };
    Q_ENUM(Role)

    struct App {
        QString name;
        QString title;
        int section = ShellSection::Workspace;
        bool stopped = false;
    };

    explicit ShellModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Null if the app isn't open.
    const App* app(const QString& name) const;
    const App& at(int row) const { return m_apps.at(row); }
    QString front() const { return m_front; }
    int destination() const { return m_destination; }

    // The core's. An app already open is removed first, then added.
    void add(const App& app);
    void remove(const QString& name);
    void setStopped(const QString& name);
    // An open app, or none; announced even if it is already: the frame's own
    // word of what is in front may come a turn late.
    void setFront(const QString& name);
    void setDestination(int section);

public slots:
    // The frame's: slots, so its QML's signals connect to them as well.
    // Start an app, or bring it to the front (a launcher).
    void open(const QString& name);
    void close(const QString& name);
    // The app the user put in front; none for the frame's home.
    void bringToFront(const QString& name);
    // To a section; `destination` follows once the host agrees.
    void navigate(int section);
    // `at`: the tooltip's left edge, in the frame's coordinates. Empty text
    // hides it.
    void showTooltip(const QString& text, const QPointF& at);

signals:
    void frontChanged();
    void destinationChanged();
    void openRequested(const QString& name);
    void closeRequested(const QString& name);
    void navigateRequested(int section);
    void tooltipRequested(const QString& text, const QPointF& at);

private:
    int rowOf(const QString& name) const;
    // False if `name` isn't open (nor empty).
    bool canBeFront(const QString& name) const;

    QList<App> m_apps;
    QString m_front;
    int m_destination = ShellSection::Workspace;
};
