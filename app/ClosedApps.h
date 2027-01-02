#pragma once
// An app whose tab was closed runs no more [G1547]: once its view has ended, the modules that its own package brought are stopped. Who opens
// the app again before the first stop is sent keeps them as they run. After that the opening goes on once they have ended
// (`PluginLoadRequest::after`), and then they are started. What another package needs that still runs goes on, and is looked at again each
// time another app has ended, or the installed packages have been read. All of this is the window's thread's, which waits for none of it.

#include "lcn/LcnCoreRuntime.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class ClosedApps : public QObject {
public:
    struct App {
        QString name;
        QString view;          // its module
        QStringList modules;   // the others that its package brought, in the order in which they are stopped
    };
    struct Ways {
        std::function<logos::lcn::LcnCoreRuntime*()> core;
        // Which other package needs this one and runs still, by the modules that run; empty: none.
        std::function<QString(const QString& app, const QSet<QString>& running)> usedBy;
        std::function<void()> stopped;
    };
    using Then = std::function<void()>;

    explicit ClosedApps(Ways ways, QObject* parent = nullptr);
    ~ClosedApps() override;

    void close(App app);
    // The app is opened. Empty if it can go on at once; else its modules are being stopped, and this calls what it is given once they have ended.
    std::function<void(Then)> openedAgain(const QString& app);
    void lookAgain();   // at those that another package needed
    QHash<QString, QStringList> notEnded() const;   // the apps that were closed and run still, each with its modules
    // The window ends. Nothing more is stopped: after a crash or a stop by command its apps come back, and a Quit ends them all.
    void shutdown();

private:
    struct Ending {
        bool isOver = false;
        std::vector<Then> then;
    };
    struct Entry {
        App app;
        quint64 turn = 0;
        std::shared_ptr<Ending> ending;   // once its modules are being stopped
        std::optional<std::vector<logos::lcn::ModuleRun>> runs;   // those that ran when it was closed
        bool isUsed = false;   // by another package
    };

    void look(const QString& name);
    void looked(const QString& name, quint64 turn, std::vector<logos::lcn::ModuleRun> runs, const QSet<QString>& running);
    void ended(const QString& name, quint64 turn);

    const Ways m_ways;
    QHash<QString, Entry> m_apps;
    quint64 m_turn = 0;
    const std::shared_ptr<std::atomic<bool>> m_isOver = std::make_shared<std::atomic<bool>>(false);
};
