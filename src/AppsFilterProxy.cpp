#include "AppsFilterProxy.h"

#include "BasecampModelRoles.h"

#include <QRegularExpression>

#include <algorithm>

namespace {

// Words are split at whitespace and ASCII punctuation, so "lez_wallet_ui" and
// "LEZ Wallet" both have a word starting "wal".
QStringList words(const QString& text)
{
    static const QRegularExpression separators(QStringLiteral("[\\s!-/:-@\\[-`{-~]+"),
                                               QRegularExpression::UseUnicodePropertiesOption);
    return text.toLower().split(separators, Qt::SkipEmptyParts);
}

bool anyStartsWith(const QStringList& words, const QString& prefix)
{
    return std::any_of(words.cbegin(), words.cend(),
                       [&prefix](const QString& w) { return w.startsWith(prefix); });
}

struct Rank {
    int  tier = 0;          // weakest word: 0 starts a title or name word,
                            // 1 inside one, 2 starts a description word, 3 inside one
    int  wordsInTitle = 0;
    bool titleLeads = false;
};

Rank rank(const QStringList& query, const QString& title, const QString& name,
          const QString& description)
{
    const QStringList titleWords = words(title);
    const QStringList nameWords  = words(name);
    const QString titleLower = title.toLower();
    const QString nameLower  = name.toLower();
    QStringList descriptionWords;   // split only when needed
    bool descriptionSplit = false;

    Rank r;
    for (const QString& q : query) {
        if (anyStartsWith(titleWords, q)) { ++r.wordsInTitle; continue; }
        if (anyStartsWith(nameWords, q)) continue;
        if (titleLower.contains(q) || nameLower.contains(q)) { r.tier = std::max(r.tier, 1); continue; }
        if (!descriptionSplit) { descriptionWords = words(description); descriptionSplit = true; }
        r.tier = std::max(r.tier, anyStartsWith(descriptionWords, q) ? 2 : 3);
    }
    r.titleLeads = !query.isEmpty() && !titleWords.isEmpty()
                   && titleWords.first().startsWith(query.first());
    return r;
}

} // namespace

AppsFilterProxy::AppsFilterProxy(QObject* parent)
    : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
    sort(0);

    auto bump = [this]() { emit visibleCountChanged(); };
    connect(this, &QAbstractItemModel::rowsInserted,  this, bump);
    connect(this, &QAbstractItemModel::rowsRemoved,   this, bump);
    connect(this, &QAbstractItemModel::modelReset,    this, bump);
    connect(this, &QAbstractItemModel::layoutChanged, this, bump);
}

void AppsFilterProxy::setTypeFilter(const QString& t)
{
    if (m_typeFilter == t) return;
    m_typeFilter = t;
    invalidateFilter();
    emit typeFilterChanged();
}

void AppsFilterProxy::setSearchText(const QString& s)
{
    if (m_searchText == s) return;
    m_searchText = s;
    m_searchWords = words(s);
    // Running and installed as they are now; they change the order only at
    // the next query change, so shown results never move under the pointer.
    m_rankRunning = QSet<QString>(m_runningNames.cbegin(), m_runningNames.cend());
    m_rankInstalled.clear();
    if (QAbstractItemModel* src = sourceModel()) {
        for (int i = 0; i < src->rowCount(); ++i) {
            const QModelIndex idx = src->index(i, 0);
            if (src->data(idx, AppsModelRoles::IsInstalledRole).toBool())
                m_rankInstalled.insert(src->data(idx, AppsModelRoles::NameRole).toString());
        }
    }
    // The order depends on the query too: refilter and re-sort.
    invalidate();
    emit searchTextChanged();
}

void AppsFilterProxy::setExcludeMainUi(bool e)
{
    if (m_excludeMainUi == e) return;
    m_excludeMainUi = e;
    invalidateFilter();
    emit excludeMainUiChanged();
}

void AppsFilterProxy::setRunningNames(const QStringList& names)
{
    if (m_runningNames == names) return;
    m_runningNames = names;   // ranks from the next query change
    emit runningNamesChanged();
}

bool AppsFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const
{
    QAbstractItemModel* src = sourceModel();
    if (!src) return false;
    const QModelIndex idx = src->index(sourceRow, 0, sourceParent);

    // main_ui exclusion — basecamp's own placeholder
    if (m_excludeMainUi) {
        const QString name = src->data(idx, AppsModelRoles::NameRole).toString();
        if (name == QStringLiteral("main_ui")) return false;
    }

    // Type filter.
    if (!m_typeFilter.isEmpty()) {
        const QString t = src->data(idx, AppsModelRoles::TypeRole).toString();
        if (t != m_typeFilter) return false;
    }

    if (!src->data(idx, AppsModelRoles::HasInstallableVersionRole).toBool()
        && !src->data(idx, AppsModelRoles::IsInstalledRole).toBool()) {
        return false;
    }

    // Search the visible fields — users type what they see, not the internal
    // package name. (DisplayNameRole falls back to name, so name search works.)
    if (!m_searchText.isEmpty()) {
        const QString n  = src->data(idx, AppsModelRoles::NameRole).toString();
        const QString dn = src->data(idx, AppsModelRoles::DisplayNameRole).toString();
        const QString ds = src->data(idx, AppsModelRoles::DescriptionRole).toString();
        if (!n.contains(m_searchText, Qt::CaseInsensitive)
            && !dn.contains(m_searchText, Qt::CaseInsensitive)
            && !ds.contains(m_searchText, Qt::CaseInsensitive))
            return false;
    }

    return true;
}

bool AppsFilterProxy::lessThan(const QModelIndex& left, const QModelIndex& right) const
{
    // No query: equal, so the stable sort keeps the model's order.
    if (m_searchWords.isEmpty()) return false;

    const QString lt = left.data(AppsModelRoles::DisplayNameRole).toString();
    const QString rt = right.data(AppsModelRoles::DisplayNameRole).toString();
    const QString ln = left.data(AppsModelRoles::NameRole).toString();
    const QString rn = right.data(AppsModelRoles::NameRole).toString();
    const auto state = [this](const QString& n) {
        return m_rankRunning.contains(n) ? 0 : m_rankInstalled.contains(n) ? 1 : 2;
    };
    const int ls = state(ln), rs = state(rn);
    if (ls != rs) return ls < rs;
    const Rank l = rank(m_searchWords, lt, ln, left.data(AppsModelRoles::DescriptionRole).toString());
    const Rank r = rank(m_searchWords, rt, rn, right.data(AppsModelRoles::DescriptionRole).toString());

    if (l.tier != r.tier) return l.tier < r.tier;
    if (l.wordsInTitle != r.wordsInTitle) return l.wordsInTitle > r.wordsInTitle;
    if (l.titleLeads != r.titleLeads) return l.titleLeads;
    const int byTitle = QString::compare(lt, rt, Qt::CaseInsensitive);
    if (byTitle != 0) return byTitle < 0;
    return ln < rn;
}
