#pragma once

#include "lcn/OfflineCatalogue.h"
#include "lcn/UninstallOrder.h"

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

class QTimer;

// The settings' "Offline catalogue": the copy and the checks, the sheet, the change, one after the other and off the GUI thread
// (lcn/OfflineCatalogue.h). Only the person's click in the settings calls add() and remove().
//
// Each change stops the Package Manager twice. So it begins only when nothing is being installed or removed, and it waits for
// that; and from the click to the end nothing else may begin: whoever starts such a thing, or connects the window to another
// session, asks busy() first.
class OfflineCatalogueController : public QObject {
    Q_OBJECT
public:
    struct Parts {
        // For the session that the window is connected to now; null when there is none.
        std::function<std::shared_ptr<logos::lcn::OfflineCatalogue>()> catalogue;
        std::function<QString()> session;
        // Whether something is being installed or removed, or the person is being asked about it.
        std::function<bool()> changing;
        // Away from the GUI thread; empty: a thread of its own. Tests run it in place.
        logos::lcn::WorkExecutor executor;
    };
    explicit OfflineCatalogueController(Parts parts, QObject* parent = nullptr);

    // For the page: { kind: "nowhere" | "empty" | "inUse" | "notInUse", apps: ["name version"],
    //                 step: "" | "waiting" | "checking" | "asking" | "adding" | "removing", said }
    QVariantMap state() const;
    bool busy() const { return m_step != Step::None; }
    static QString busyText();

    void look();
    void add(const QString& folder);
    void answer(bool yes);
    void remove();

signals:
    void stateChanged();
    void offered(const logos::lcn::CatalogueOffer& offer);
    void refused(const QString& title, const QString& message);
    // The list of apps or the trusted publishers may be others now.
    void changed();

private:
    enum class Step { None, Waiting, Checking, Asking, Adding, Removing };

    void setStep(Step step);
    void whenNothingChanges(std::function<void()> then);
    void end(const QString& said);
    // Runs `work` with the catalogue, then `done` here, unless this is gone.
    void run(std::function<void()> work, std::function<void()> done);

    Parts m_parts;
    Step m_step = Step::None;
    QString m_said;
    logos::lcn::CatalogueState m_state;
    std::shared_ptr<logos::lcn::OfflineCatalogue> m_catalogue;   // of the change that is being made
    QString m_session;
    logos::lcn::CatalogueOffer m_offer;
    std::function<void()> m_then;
    QTimer* m_wait = nullptr;
};
