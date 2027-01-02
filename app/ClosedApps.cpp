#include "ClosedApps.h"

#include "lcn/WorkerThreads.h"

#include <QCoreApplication>
#include <QDebug>
#include <QPointer>

#include <utility>

namespace {
constexpr int kViewEndsWithinMs = 12'000;   // a view has ten seconds for its end
}

ClosedApps::ClosedApps(Ways ways, QObject* parent) : QObject(parent), m_ways(std::move(ways)) {}
ClosedApps::~ClosedApps() { shutdown(); }

void ClosedApps::shutdown()
{
    *m_isOver = true;
    m_apps.clear();
}

void ClosedApps::close(App app)
{
    if (*m_isOver || !m_ways.core()) return;
    const QString name = app.name;
    m_apps.insert(name, {.app = std::move(app), .turn = ++m_turn});
    look(name);
}

std::function<void(ClosedApps::Then)> ClosedApps::openedAgain(const QString& app)
{
    const auto ending = m_apps.take(app).ending;
    if (!ending) return {};
    return [ending](Then then) {
        if (ending->isOver) then();
        else ending->then.push_back(std::move(then));
    };
}

void ClosedApps::look(const QString& name)
{
    Entry& entry = m_apps[name];
    entry.isUsed = false;
    logos::lcn::workers::start([self = QPointer<ClosedApps>(this), core = m_ways.core(), app = entry.app, turn = entry.turn, known = entry.runs,
                                 isOver = m_isOver] {
        auto runs = known ? *known : core->runsOf(app.modules);   // first of all: a start after this is somebody else's
        const QSet<QString> running = core->runningOnceEnded(app.view, kViewEndsWithinMs, *isOver);
        QMetaObject::invokeMethod(qApp, [self, name = app.name, turn, runs = std::move(runs), running] {
            if (self) self->looked(name, turn, runs, running);
        }, Qt::QueuedConnection);
    });
}

void ClosedApps::looked(const QString& name, quint64 turn, std::vector<logos::lcn::ModuleRun> runs, const QSet<QString>& running)
{
    const auto it = m_apps.find(name);
    if (it == m_apps.end() || it->turn != turn) return;   // opened again meanwhile
    it->runs = runs;
    if (runs.empty()) return ended(name, turn);
    QStringList modules;
    for (const auto& run : runs) modules << run.module;
    if (const QString by = m_ways.usedBy(name, running); !by.isEmpty()) {
        it->isUsed = true;
        qInfo().noquote() << name << "was closed;" << modules.join(QLatin1Char(' ')) << "goes on, since" << by << "needs it";
        return;
    }
    qInfo().noquote() << name << "was closed, and is stopped:" << modules.join(QLatin1Char(' '));
    it->ending = std::make_shared<Ending>();
    logos::lcn::workers::start([self = QPointer<ClosedApps>(this), core = m_ways.core(), name, turn, runs = std::move(runs), ending = it->ending,
                                 isOver = m_isOver] {
        for (const auto& run : runs)
            if (!*isOver) core->stopRun(run, name, *isOver);
        QMetaObject::invokeMethod(qApp, [self, name, turn, ending] {
            if (!self || *self->m_isOver) return;
            ending->isOver = true;
            for (const Then& then : std::exchange(ending->then, {})) then();
            self->ended(name, turn);
            self->m_ways.stopped();
        }, Qt::QueuedConnection);
    });
}

void ClosedApps::ended(const QString& name, quint64 turn)
{
    if (const auto it = m_apps.constFind(name); it != m_apps.cend() && it->turn == turn) m_apps.erase(it);
    lookAgain();
}

QHash<QString, QStringList> ClosedApps::notEnded() const
{
    QHash<QString, QStringList> apps;
    for (const Entry& entry : m_apps) apps.insert(entry.app.name, entry.app.modules);
    return apps;
}

void ClosedApps::lookAgain()
{
    for (const QString& other : m_apps.keys())
        if (m_apps.value(other).isUsed) look(other);
}
