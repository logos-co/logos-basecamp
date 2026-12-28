#include "OfflineCatalogueController.h"

#include <QDebug>
#include <QTimer>

#include <utility>

using logos::lcn::CatalogueCheck;
using logos::lcn::CatalogueOutcome;
using logos::lcn::CatalogueState;
using logos::lcn::OfflineCatalogue;

OfflineCatalogueController::OfflineCatalogueController(Parts parts, QObject* parent)
    : QObject(parent), m_parts(std::move(parts)), m_wait(new QTimer(this)) {
    m_wait->setInterval(500);
    connect(m_wait, &QTimer::timeout, this, [this]() {
        if (m_parts.changing && m_parts.changing()) return;
        m_wait->stop();
        if (const auto then = std::exchange(m_then, {})) then();
    });
}

QString OfflineCatalogueController::busyText() {
    return QStringLiteral("Logos Basecamp is changing its list of apps. Try again in a moment.");
}

QVariantMap OfflineCatalogueController::state() const {
    static const char* const kinds[] = {"nowhere", "empty", "inUse", "notInUse"};
    static const char* const steps[] = {"", "waiting", "checking", "asking", "adding", "removing"};
    return {{QStringLiteral("kind"), QLatin1String(kinds[static_cast<int>(m_state.kind)])},
            {QStringLiteral("apps"), m_state.apps},
            {QStringLiteral("step"), QLatin1String(steps[static_cast<int>(m_step)])},
            {QStringLiteral("said"), m_said}};
}

void OfflineCatalogueController::setStep(Step step) {
    m_step = step;
    emit stateChanged();
}

void OfflineCatalogueController::run(std::function<void()> work, std::function<void()> done) {
    logos::lcn::runOffThread(
        this, [work = std::move(work)](QString*) { work(); return true; },
        [done = std::move(done)](bool, const QString&) { done(); }, m_parts.executor);
}

void OfflineCatalogueController::look() {
    if (busy()) return;
    const auto catalogue = m_parts.catalogue();
    if (!catalogue) {
        m_state = {};
        emit stateChanged();
        return;
    }
    auto seen = std::make_shared<CatalogueState>();
    run([catalogue, seen]() { *seen = catalogue->state(); },
        [this, seen]() {
            m_state = *seen;
            emit stateChanged();
        });
}

void OfflineCatalogueController::whenNothingChanges(std::function<void()> then) {
    if (!m_parts.changing || !m_parts.changing()) {
        then();
        return;
    }
    m_then = std::move(then);
    setStep(Step::Waiting);
    m_wait->start();
}

void OfflineCatalogueController::end(const QString& said) {
    m_said = said;
    m_catalogue.reset();
    m_offer = {};
    setStep(Step::None);
    look();
}

void OfflineCatalogueController::add(const QString& folder) {
    if (busy() || folder.isEmpty()) return;
    m_catalogue = m_parts.catalogue();
    if (!m_catalogue) {
        emit refused(tr("The catalogue was not added"), tr("Logos Basecamp is not connected to Logos Core."));
        return;
    }
    m_session = m_parts.session();
    m_said.clear();
    setStep(Step::Checking);
    whenNothingChanges([this, folder]() {
        setStep(Step::Checking);
        auto check = std::make_shared<CatalogueCheck>();
        run([catalogue = m_catalogue, folder, check]() { *check = catalogue->check(folder); },
            [this, check]() {
                if (check->offer) {
                    m_offer = *check->offer;
                    setStep(Step::Asking);
                    emit offered(m_offer);
                    return;
                }
                if (check->same) {
                    end(tr("This catalogue was added already. Nothing has changed."));
                    return;
                }
                qWarning().noquote() << "Offline catalogue refused:" << check->refusal;
                end({});
                emit refused(tr("The catalogue was not added"), check->refusal);
            });
    });
}

void OfflineCatalogueController::answer(bool yes) {
    if (m_step != Step::Asking) return;
    const auto catalogue = m_catalogue;
    if (!yes) {
        setStep(Step::Checking);   // the next one makes its copy in the same place
        run([catalogue]() { catalogue->dropCopy(); }, [this]() { end({}); });
        return;
    }
    if (m_parts.session() != m_session) {
        end({});
        emit refused(tr("The catalogue was not added"), tr("Logos Basecamp is connected to another session now. Add the catalogue once more."));
        return;
    }
    setStep(Step::Adding);
    auto outcome = std::make_shared<CatalogueOutcome>();
    const auto apps = static_cast<int>(m_offer.apps.size());
    run([catalogue, offer = m_offer, outcome]() { *outcome = catalogue->add(offer); },
        [this, outcome, apps]() {
            qInfo().noquote() << "Offline catalogue:" << (outcome->ok ? QStringLiteral("added, %1 apps").arg(apps) : outcome->message);
            end(outcome->ok ? tr("The catalogue was added.") : QString());
            emit changed();
            if (!outcome->ok) emit refused(tr("The catalogue was not added"), outcome->message);
        });
}

void OfflineCatalogueController::remove() {
    if (busy()) return;
    m_catalogue = m_parts.catalogue();
    if (!m_catalogue) {
        emit refused(tr("The catalogue was not removed"), tr("Logos Basecamp is not connected to Logos Core."));
        return;
    }
    m_said.clear();
    setStep(Step::Removing);
    whenNothingChanges([this]() {
        setStep(Step::Removing);
        auto outcome = std::make_shared<CatalogueOutcome>();
        run([catalogue = m_catalogue, outcome]() { *outcome = catalogue->remove(); },
            [this, outcome, command = m_catalogue->takeKeyOut()]() {
                qInfo().noquote() << "Offline catalogue:" << (outcome->ok ? QStringLiteral("removed") : outcome->message);
                end(outcome->ok ? tr("The catalogue was removed. The apps that you installed are still there, and the publisher's key is still "
                                     "trusted for them. You can take the key out too, and then these apps no longer start: quit Logos Basecamp and "
                                     "run this in a terminal: %1").arg(command)
                                : QString());
                emit changed();
                if (!outcome->ok) emit refused(tr("The catalogue was not removed"), outcome->message);
            });
    });
}
