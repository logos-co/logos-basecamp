#pragma once

#include <QString>

#include <utility>

// The one app load waiting for the installed packages to be read
// (UIPluginManager::loadUiModule). The last one asked for waits; the one it
// replaces won't come, so it is named. Header-only, so it is under test.
class ParkedLoad {
public:
    // Parks `name`; answers the other app's load it replaced, if any.
    QString park(const QString& name)
    {
        const QString replaced = std::exchange(m_name, name);
        return replaced == name ? QString() : replaced;
    }

    bool holds(const QString& name) const { return !name.isEmpty() && m_name == name; }
    void clear() { m_name.clear(); }

private:
    QString m_name;
};
