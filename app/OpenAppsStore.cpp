#include "OpenAppsStore.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace {
constexpr auto kAppsKey = "apps";
constexpr auto kFrontKey = "front";
constexpr auto kReopeningKey = "reopening";
}

OpenAppsStore::OpenAppsStore(QString filePath)
    : m_path(std::move(filePath))
{
    const QSettings settings(m_path, QSettings::IniFormat);
    // A hand-edited file: no blanks, no app twice, a front that is open.
    for (const QString& name : settings.value(kAppsKey).toStringList()) {
        if (!name.isEmpty() && !m_apps.names.contains(name)) m_apps.names << name;
    }
    const QString front = settings.value(kFrontKey).toString();
    if (m_apps.names.contains(front)) m_apps.front = front;
    m_reopening = settings.value(kReopeningKey, false).toBool();
}

void OpenAppsStore::setApps(const Apps& apps)
{
    if (apps == m_apps && !m_unsaved) return;
    m_apps = apps;
    save();
}

bool OpenAppsStore::setReopening(bool reopening)
{
    if (reopening == m_reopening && !m_unsaved) return true;
    m_reopening = reopening;
    if (save()) return true;
    if (reopening) m_reopening = false;
    return false;
}

bool OpenAppsStore::save()
{
    // QSettings makes no folder, and fails silently without one.
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSettings settings(m_path, QSettings::IniFormat);
    settings.setValue(kAppsKey, m_apps.names);
    settings.setValue(kFrontKey, m_apps.front);
    if (m_reopening)
        settings.setValue(kReopeningKey, true);
    else
        settings.remove(kReopeningKey);
    settings.sync();
    m_unsaved = settings.status() != QSettings::NoError;
    if (m_unsaved)
        qWarning() << "OpenAppsStore: failed to write" << m_path << "status:" << settings.status();
    return !m_unsaved;
}
