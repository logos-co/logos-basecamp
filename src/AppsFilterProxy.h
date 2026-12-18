#pragma once

#include <QSortFilterProxyModel>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtQml/qqml.h>

class AppsModel;

// Filter proxy over AppsModel, for the welcome page's search. One proxy = one
// configured view; all filters are AND-ed per-row and setters refilter
// automatically. A package this host can't install is left out unless it is
// installed.
//
// With a search, the best match comes first (the page shows only the first
// few). The query splits into words, and a row ranks by:
//   1. running (runningNames), then installed, then the rest of the catalog;
//   2. where its words match, taking the weakest word: the start of a word of
//      the title or name; inside a word of the title or name; the start of a
//      word of the description; inside a word of the description;
//   3. more of the words starting a word of the title;
//   4. a title whose first word starts with the first word typed;
//   5. title, ignoring case, then name.
// Running and installed are read when the query changes, so results move on
// the next input, never while they are shown. Without a search, the model's
// own order.
class AppsFilterProxy : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString typeFilter         READ typeFilter         WRITE setTypeFilter         NOTIFY typeFilterChanged)
    Q_PROPERTY(QString searchText         READ searchText         WRITE setSearchText         NOTIFY searchTextChanged)
    Q_PROPERTY(bool    excludeMainUi      READ excludeMainUi      WRITE setExcludeMainUi      NOTIFY excludeMainUiChanged)
    Q_PROPERTY(QStringList runningNames   READ runningNames       WRITE setRunningNames       NOTIFY runningNamesChanged)
    Q_PROPERTY(int  visibleCount         READ visibleCount    NOTIFY visibleCountChanged)
public:
    explicit AppsFilterProxy(QObject* parent = nullptr);

    QString typeFilter()         const { return m_typeFilter; }
    QString searchText()         const { return m_searchText; }
    bool    excludeMainUi()      const { return m_excludeMainUi; }
    QStringList runningNames()   const { return m_runningNames; }

    void setTypeFilter(const QString& t);
    void setSearchText(const QString& s);
    void setExcludeMainUi(bool e);
    void setRunningNames(const QStringList& names);

    int  visibleCount() const { return rowCount(); }

signals:
    void typeFilterChanged();
    void searchTextChanged();
    void excludeMainUiChanged();
    void runningNamesChanged();
    void visibleCountChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

private:
    QString m_typeFilter;
    QString m_searchText;
    QStringList m_searchWords;   // m_searchText, lower-cased, split into words
    bool    m_excludeMainUi      = true;
    QStringList m_runningNames;
    QSet<QString> m_rankRunning;     // as at the last query change
    QSet<QString> m_rankInstalled;   // as at the last query change
};
