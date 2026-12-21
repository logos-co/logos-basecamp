#include "ShellModel.h"

ShellModel::ShellModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int ShellModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_apps.size());
}

QVariant ShellModel::data(const QModelIndex& index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const App& app = m_apps.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole: return app.title;
    case NameRole: return app.name;
    case SectionRole: return app.section;
    case StoppedRole: return app.stopped;
    }
    return {};
}

QHash<int, QByteArray> ShellModel::roleNames() const
{
    return {{NameRole, "name"}, {TitleRole, "title"},
            {SectionRole, "section"}, {StoppedRole, "stopped"}};
}

int ShellModel::rowOf(const QString& name) const
{
    for (int row = 0; row < m_apps.size(); ++row) {
        if (m_apps.at(row).name == name) return row;
    }
    return -1;
}

const ShellModel::App* ShellModel::app(const QString& name) const
{
    const int row = rowOf(name);
    return row < 0 ? nullptr : &m_apps.at(row);
}

void ShellModel::add(const App& app)
{
    if (app.name.isEmpty()) return;
    remove(app.name);
    const int row = int(m_apps.size());
    beginInsertRows({}, row, row);
    m_apps.append(app);
    endInsertRows();
}

void ShellModel::remove(const QString& name)
{
    const int row = rowOf(name);
    if (row < 0) return;
    beginRemoveRows({}, row, row);
    m_apps.removeAt(row);
    endRemoveRows();
    if (m_front == name) bringToFront({});
}

void ShellModel::setStopped(const QString& name)
{
    const int row = rowOf(name);
    if (row < 0 || m_apps.at(row).stopped) return;
    m_apps[row].stopped = true;
    emit dataChanged(index(row), index(row), {StoppedRole});
}

bool ShellModel::canBeFront(const QString& name) const
{
    return name.isEmpty() || rowOf(name) >= 0;
}

void ShellModel::setFront(const QString& name)
{
    if (!canBeFront(name)) return;
    m_front = name;
    emit frontChanged();
}

void ShellModel::setDestination(int section)
{
    if (section == m_destination) return;
    m_destination = section;
    emit destinationChanged();
}

void ShellModel::open(const QString& name)
{
    if (!name.isEmpty()) emit openRequested(name);
}

void ShellModel::close(const QString& name)
{
    if (!name.isEmpty()) emit closeRequested(name);
}

void ShellModel::bringToFront(const QString& name)
{
    if (name == m_front || !canBeFront(name)) return;
    m_front = name;
    emit frontChanged();
}

void ShellModel::navigate(int section)
{
    emit navigateRequested(section);
}

void ShellModel::showTooltip(const QString& text, const QPointF& at)
{
    emit tooltipRequested(text, at);
}
