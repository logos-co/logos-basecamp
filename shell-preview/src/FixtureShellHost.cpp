#include "FixtureShellHost.h"

#include <QDebug>
#include <QDir>

FixtureShellHost::FixtureShellHost(const QJsonObject& fixture)
    : m_backend(fixture) {}

QObject* FixtureShellHost::backendObject() { return &m_backend; }

// Throwaway: a preview never touches the user's real themes.
QString FixtureShellHost::themesDirectory() const
{
    return QDir::tempPath() + QStringLiteral("/basecamp-shell-preview/themes");
}

// No view ever arrives (FixtureShellHost.h): nothing to tell an observer.
void FixtureShellHost::setObserver(IShellObserver*) {}
