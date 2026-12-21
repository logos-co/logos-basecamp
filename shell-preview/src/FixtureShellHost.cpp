#include "FixtureShellHost.h"

#include <QDebug>
#include <QDir>

FixtureShellHost::FixtureShellHost(const QJsonObject& fixture)
    : m_backend(fixture) {}

QObject* FixtureShellHost::backendObject() { return &m_backend; }

int  FixtureShellHost::currentSectionIndex() const { return m_backend.currentActiveSectionIndex(); }

void FixtureShellHost::setCurrentSectionIndex(int index)
{
    m_backend.setCurrentActiveSectionIndex(index);
    if (m_observer) m_observer->onSectionIndexChanged(index);
}

void FixtureShellHost::openApp(const QString& name)
{
    qInfo() << "FixtureShellHost: openApp" << name
            << "— no plugin loading in the preview host";
}

void FixtureShellHost::loadUiModule(const QString& name)
{
    qInfo() << "FixtureShellHost: loadUiModule" << name
            << "— no plugin loading in the preview host";
}

void FixtureShellHost::unloadUiModule(const QString& name)
{
    qInfo() << "FixtureShellHost: unloadUiModule" << name;
}

void FixtureShellHost::restartUiModule(const QString& name)
{
    qInfo() << "FixtureShellHost: restartUiModule" << name;
}

void FixtureShellHost::setCurrentVisibleApp(const QString& name)
{
    m_backend.setCurrentVisibleApp(name);
}

QString FixtureShellHost::displayNameFor(const QString& name) const
{
    return m_backend.displayNameFor(name);
}

// Throwaway: a preview never touches the user's real themes.
QString FixtureShellHost::themesDirectory() const
{
    return QDir::tempPath() + QStringLiteral("/basecamp-shell-preview/themes");
}

void FixtureShellHost::setObserver(IShellObserver* observer) { m_observer = observer; }
