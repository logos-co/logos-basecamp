#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

class QTimer;

// One approved package change at a time, whichever app asks: a
// basecamp.confirm_* waits while another's dialog is on screen, and
// once approved, while that change is still being made. An install,
// upgrade or uninstall whose app can hold an approval until its turn
// (`waits`) is shown while a change is made, and approved for later: an
// answer with a `ticket` starts no change; the request handing it back goes
// ahead once the change before it is made. The change is made once package_manager shows all of it
// on disk, the app that made it says that change ended (by the request's id,
// which the answer carries as `change`), asks again (an installer app asks
// only after its last change ended, but for one that can wait), closes or
// stops, or a while has passed with nothing of it moving.
class ConfirmationQueue : public QObject {
    Q_OBJECT
public:
    struct Request {
        QString id;
        QString intent;
        QVariantMap params;
        QString requester;
    };
    // Shows it, and answers it later; false when it couldn't be shown and was
    // answered already.
    using Begin = std::function<bool(const Request&)>;
    // Once approved change `id` is over: `made` when it is on disk or its app
    // says it ended (or asks again), not when its app went or nothing of it
    // moved. It holds the next until `settled` is called, `moving` for each
    // step that starts (#596: what the change stopped starts again first).
    using Settle = std::function<void(const QString& id, bool made, std::function<void()> settled,
                                      std::function<void()> moving)>;

    explicit ConfirmationQueue(QObject* parent = nullptr);

    void setBegin(Begin begin) { m_begin = std::move(begin); }
    // How long an approved change may go with nothing of it moving before the
    // next is shown anyway.
    void setChangeTimeout(int ms) { m_changeTimeoutMs = ms; }
    void setSettle(Settle settle) { m_settle = std::move(settle); }
    void setSettleTimeout(int ms) { m_settleTimeoutMs = ms; }

    // Shown now, or once the ones before it are through.
    void submit(const Request& request);
    // Its answer: approved with `data` ({plan}, {file}, {names}, or {ticket}
    // for later), or not.
    void answered(const QString& id, bool approved, const QVariant& data);
    // Its request ended unanswered: dropped if waiting, ended if on screen.
    void withdrawn(const QString& id);
    // package_manager's installed packages, after a change.
    void installedChanged(const QVariantList& installed);
    // A package of the change moving (its download, or its files installed or
    // removed): the change waits on, however long that takes.
    void progressed(const QString& name);
    // Something installed or removed, whichever package: the change waits on.
    void activity();
    // The app making change `change` (the id of the request approving it)
    // says it ended.
    void changeEnded(const QString& change);
    // The app that asked closed or stopped: its change, if any, is over.
    void requesterGone(const QString& requester);

    QString onScreen() const { return m_onScreen.id; }
    int waiting() const { return int(m_waiting.size()); }
    // Whether one of `requester`'s is on screen or waits.
    bool holds(const QString& requester) const;
    // The requester whose approved change is being made, or settling, or "".
    QString changing() const { return m_change.requester; }

private:
    // As approved; "" is any.
    struct Release {
        QString version;
        QString rootHash;
    };
    struct Change {
        QString id;
        QString requester;
        QHash<QString, Release> installs;
        QStringList removes;
    };

    void next();
    void endChange(bool made);
    void settled(const QString& id);
    bool madeOn(const QVariantList& installed) const;

    Begin m_begin;
    // Past the downloader's own 60 s stall timeout: a stalled download has
    // failed, and stopped moving, by then.
    int m_changeTimeoutMs = 2 * 60 * 1000;
    Request m_onScreen;
    QList<Request> m_waiting;
    Change m_change;
    QTimer* m_changeTimer;
    Settle m_settle;
    int m_settleTimeoutMs = 30 * 1000;
    QString m_settling;
    QTimer* m_settleTimer;
    bool m_beginning = false;
};
