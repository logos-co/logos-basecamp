#pragma once

// A host for the shell's tests: records what the shell asks of it, and tells
// the observer of a section change as MainUIBackend does.

#include "IShellHost.h"
#include "ShellSections.h"

#include <QObject>
#include <QStringList>
#include <QTemporaryDir>

class FakeShellHost : public IShellHost {
public:
    // Dynamic properties stand in for MainUIBackend's (availableSections,
    // online, currentVisibleApp).
    QObject backend;
    int section = ShellSection::Workspace;
    QStringList opened, loaded, unloaded, restarted;
    QString visibleApp;
    IShellObserver* observer = nullptr;
    QTemporaryDir themes;

    QObject* backendObject() override { return &backend; }
    int currentSectionIndex() const override { return section; }
    // Told only of a change.
    void setCurrentSectionIndex(int index) override
    {
        if (index == section) return;
        section = index;
        if (observer) observer->onSectionIndexChanged(index);
    }
    void openApp(const QString& name) override { opened << name; }
    void loadUiModule(const QString& name) override { loaded << name; }
    void unloadUiModule(const QString& name) override { unloaded << name; }
    void restartUiModule(const QString& name) override { restarted << name; }
    void setCurrentVisibleApp(const QString& name) override { visibleApp = name; }
    QString displayNameFor(const QString& name) const override { return name; }
    QString themesDirectory() const override { return themes.path(); }
    void setObserver(IShellObserver* o) override { observer = o; }
};
