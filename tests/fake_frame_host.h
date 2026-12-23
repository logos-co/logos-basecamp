#pragma once

// Basecamp's frame service over a host of the test's own, which records what
// the service asks of it. Needs FrameService.cpp and OpenAppsStore.cpp in
// the test's srcdeps.

#include "DefaultApps.h"
#include "FrameService.h"
#include "ShellSections.h"

#include <QHash>
#include <QStringList>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

class FakeFrameHost final : public FrameHost {
public:
    QStringList calls;
    QStringList loading;
    QVariantList launcher;
    QHash<QString, QString> titles;
    // A default app is shown as its section only where it is offered.
    QList<int> offered;
    // Runs inside load(): a load refused there and then.
    std::function<void(const QString&)> onLoad;

    QVariantList launcherApps() const override { return launcher; }
    QStringList loadingApps() const override { return loading; }
    QString displayNameFor(const QString& name) const override { return titles.value(name, name); }
    int sectionOf(const QString& name) const override
    {
        const int section = logos::defaultapps::sectionOf(name);
        return section >= 0 && offered.contains(section) ? section : -1;
    }
    void load(const QString& name) override
    {
        calls << "load " + name;
        if (onLoad) onLoad(name);
    }
    void unload(const QString& name) override { calls << "unload " + name; }
    void restart(const QString& name) override { calls << "restart " + name; }
    void reopened(const QString& name) override { calls << "reopened " + name; }
    // Held until the test says the installed apps are known.
    void whenAppsKnown(std::function<void()> then) override { waiting.push_back(std::move(then)); }
    void appsKnown()
    {
        for (const auto& then : std::exchange(waiting, {})) then();
    }
    std::vector<std::function<void()>> waiting;
};

inline QList<int> allSections()
{
    return {ShellSection::Workspace, ShellSection::AppManager, ShellSection::PackageManager,
            ShellSection::Settings};
}

// A FrameService with a FakeFrameHost. `host` lives as long as `service`.
struct TestFrame {
    FakeFrameHost* host = nullptr;
    std::unique_ptr<FrameService> service;

    explicit TestFrame(const QList<int>& sections = allSections(), const QVariantMap& build = {})
    {
        auto fake = std::make_unique<FakeFrameHost>();
        fake->offered = sections;
        host = fake.get();
        service = std::make_unique<FrameService>(sections, build, std::move(fake));
    }
};

inline QString sectionApp(int section)
{
    const auto* app = logos::defaultapps::appInSection(section);
    return app ? app->app : QString();
}
