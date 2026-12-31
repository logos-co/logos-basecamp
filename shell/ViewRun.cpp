#include "ViewRun.h"

#include "ShellRuntimeAdapter.h"

#include <QDebug>
#include <QTimer>

#include <utility>

namespace logos::shell {

namespace {

QString numberOf(const std::optional<std::uint64_t>& wish) {
    return wish ? QString::number(*wish) : QStringLiteral("unknown");
}

}  // namespace

ViewRun::ViewRun(ShellRuntimeAdapter* runtime, QObject* parent, int lookAgainMs)
    : QObject(parent), m_runtime(runtime), m_lookAgainMs(lookAgainMs) {}

void ViewRun::shown(const QString& instance) {
    m_instance = instance;
    m_wish.reset();
    m_shown = true;
    const quint64 turn = ++m_turn;
    if (!m_runtime) return;
    m_runtime->refreshModulesAsync([self = QPointer<ViewRun>(this), turn](bool ok) {
        if (!self || self->m_turn != turn || !self->m_shown || !ok || !self->m_runtime) return;
        if (const auto now = self->m_runtime->findByInstance(self->m_instance)) self->m_wish = now->intentRevision;
    });
}

void ViewRun::close(const std::function<void()>& atTheStop) {
    m_shown = false;
    ++m_turn;
    if (m_instance.isEmpty()) return;
    const QString instance = std::exchange(m_instance, {});
    if (atTheStop) atTheStop();
    if (m_runtime) m_runtime->stopModuleAsync(instance);
}

void ViewRun::stopEnded(std::function<void()> onceStopped) {
    if (!m_shown && !m_instance.isEmpty()) look(1, onceStopped);
}

void ViewRun::look(int looks, const std::function<void()>& onceStopped) {
    if (!m_runtime) return;
    m_runtime->refreshModulesAsync([self = QPointer<ViewRun>(this), turn = m_turn, looks, onceStopped](bool ok) {
        if (!self || self->m_turn != turn || !self->m_runtime) return;
        if (!ok) {
            self->lookAgain(looks, onceStopped, "the modules could not be listed");
            return;
        }
        const auto now = self->m_runtime->findByInstance(self->m_instance);
        const auto wish = now ? now->intentRevision : std::nullopt;
        const auto step = logos::lcn::lateStop(wish, now && now->state == QLatin1String("error"), self->m_wish);
        if (step == logos::lcn::LateStop::LookAgain) {
            self->lookAgain(looks, onceStopped, "it runs, and by whose wish the ended view ran is not known");
            return;
        }
        const bool sends = step == logos::lcn::LateStop::Send;
        qInfo().noquote() << "basecamp_shell: the view" << self->m_instance << "has ended:" << (sends ? "it is stopped" : "it is left as it is")
                          << "(state" << (now ? now->state : QStringLiteral("none")) << "wish" << numberOf(wish) << "ended" << numberOf(self->m_wish)
                          << "revision" << (now ? now->executionRevision : 0u) << ")";
        if (!sends) return;
        self->m_runtime->stopModuleAsync(self->m_instance, [self, turn, looks, onceStopped](bool stopped, const QString& why) {
            if (!self || self->m_turn != turn) return;
            if (stopped && onceStopped) onceStopped();
            if (!stopped && why == QLatin1String(logos::lcn::kStaleRevision)) self->lookAgain(looks, onceStopped, "it has changed meanwhile");
        }, now->executionRevision);
    });
}

void ViewRun::lookAgain(int looks, const std::function<void()>& onceStopped, const char* why) {
    if (looks >= logos::lcn::kMostLooks) {
        qWarning().noquote() << "basecamp_shell: the view" << m_instance << "has ended and is not stopped:" << why;
        return;
    }
    QTimer::singleShot(m_lookAgainMs, this, [this, turn = m_turn, looks, onceStopped]() {
        if (m_turn == turn) look(looks + 1, onceStopped);
    });
}

}  // namespace logos::shell
