#pragma once

#include <QSortFilterProxyModel>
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
//   1. every word starts a word of the title or the name; else every word
//      starts a word of the title, name or description; else a match inside
//      a word;
//   2. more of the words starting a word of the title;
//   3. a title whose first word starts with the first word typed;
//   4. title, ignoring case, then name.
// Without a search, the model's own order.
class AppsFilterProxy : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString typeFilter         READ typeFilter         WRITE setTypeFilter         NOTIFY typeFilterChanged)
    Q_PROPERTY(QString searchText         READ searchText         WRITE setSearchText         NOTIFY searchTextChanged)
    Q_PROPERTY(bool    excludeMainUi      READ excludeMainUi      WRITE setExcludeMainUi      NOTIFY excludeMainUiChanged)
    Q_PROPERTY(int  visibleCount         READ visibleCount    NOTIFY visibleCountChanged)
public:
    explicit AppsFilterProxy(QObject* parent = nullptr);

    QString typeFilter()         const { return m_typeFilter; }
    QString searchText()         const { return m_searchText; }
    bool    excludeMainUi()      const { return m_excludeMainUi; }

    void setTypeFilter(const QString& t);
    void setSearchText(const QString& s);
    void setExcludeMainUi(bool e);

    int  visibleCount() const { return rowCount(); }

signals:
    void typeFilterChanged();
    void searchTextChanged();
    void excludeMainUiChanged();
    void visibleCountChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

private:
    QString m_typeFilter;
    QString m_searchText;
    QStringList m_searchWords;   // m_searchText, lower-cased, split into words
    bool    m_excludeMainUi      = true;
};
