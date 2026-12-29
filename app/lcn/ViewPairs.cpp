#include "ViewPairs.h"

#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QHash>

#include <algorithm>
#include <chrono>
#include <thread>

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

constexpr qint64 kMaxStateFileBytes = 16 * 1024 * 1024;

QString textOf(const Value& m, std::string_view key) {
    const Value* v = m.find(key);
    if (!v || !v->is(Kind::Text)) return {};
    const auto t = v->text_view();
    return QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
}

std::optional<QByteArray> readSmallFile(const QString& path, QString* errorOut) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("cannot read %1: %2").arg(path, f.errorString());
        return std::nullopt;
    }
    if (f.size() > kMaxStateFileBytes) {
        if (errorOut) *errorOut = QStringLiteral("%1 is larger than 16 MiB").arg(path);
        return std::nullopt;
    }
    return f.readAll();
}

std::span<const std::uint8_t> bytesOf(const QByteArray& b) {
    return {reinterpret_cast<const std::uint8_t*>(b.constData()), static_cast<std::size_t>(b.size())};
}

QStringList textList(const Value* v) {
    QStringList out;
    if (!v || !v->is(Kind::Array)) return out;
    for (const Value& x : v->items()) {
        if (!x.is(Kind::Text)) continue;
        const auto t = x.text_view();
        out << QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
    }
    return out;
}

}  // namespace

bool isValidPairId(const QString& pair) {
    if (pair.size() != 8) return false;
    for (const QChar c : pair) {
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))))
            return false;
    }
    return true;
}

std::optional<ViewPairsSnapshot> parseViewPairsResult(std::span<const std::uint8_t> cbor, QString* errorOut,
                                                      QStringList* dropped) {
    auto dec = logos::sdk::cbor::decode(cbor);
    if (!dec) {
        if (errorOut) *errorOut = QStringLiteral("logosd's view-pairs answer is not deterministic CBOR: %1")
                                      .arg(QString::fromLatin1(dec.error().what));
        return std::nullopt;
    }
    const Value* list = dec->is(Kind::Map) ? dec->find("pairs") : nullptr;
    const Value* revision = dec->is(Kind::Map) ? dec->find("revision") : nullptr;
    if (!list || !list->is(Kind::Array) || !revision || !revision->is(Kind::Uint)) {
        if (errorOut) *errorOut = QStringLiteral("logosd's view-pairs answer is not {revision, in_process, pairs}");
        return std::nullopt;
    }
    ViewPairsSnapshot snap;
    snap.revision = revision->arg();
    snap.inProcess = textList(dec->find("in_process"));
    std::vector<ViewPair> out;
    for (const Value& e : list->items()) {
        if (!e.is(Kind::Map)) {
            if (dropped) dropped->append(QStringLiteral("(an entry that is not a map)"));
            continue;
        }
        ViewPair p;
        p.pair = textOf(e, "pair");
        p.app = textOf(e, "app");
        p.backend = textOf(e, "backend");
        p.view = textOf(e, "view");
        p.socket = textOf(e, "socket");
        p.state = textOf(e, "state");
        p.reason = textOf(e, "reason");
        const Value* usable = e.find("usable");
        const bool usableKnown = usable && usable->is(Kind::Bool);
        p.usable = usableKnown && usable->as_bool();
        // `configured` is absent on a pair `module create --package` made (G984).
        const Value* configured = e.find("configured");
        const bool configuredWellFormed = !configured || configured->is(Kind::Bool);
        p.configured = configured && configured->is(Kind::Bool) && configured->as_bool();
        // backend and view are absent until created; a ready pair has both, and they differ. The
        // view instance's id is the Runtime's (G975), so nothing here derives it from the pair; the
        // shell checks it against the instance's own `ready` when it connects. The socket is where
        // logosd made it, under the session's run/views/.
        const bool knownState = p.state == QLatin1String("creating") || p.state == QLatin1String("ready") ||
                                p.state == QLatin1String("removing");
        const QFileInfo sock(p.socket);
        const bool namesAgree = isValidPairId(p.pair) && !p.app.isEmpty() && knownState && usableKnown &&
                                sock.isAbsolute() && sock.fileName() == QStringLiteral("v%1.sock").arg(p.pair) &&
                                (p.view.isEmpty() || p.view != p.backend) &&
                                (!p.ready() || (!p.backend.isEmpty() && !p.view.isEmpty())) &&
                                configuredWellFormed && (!p.configured || p.ready());
        if (!namesAgree) {
            if (dropped) dropped->append(p.pair.isEmpty() ? QStringLiteral("(an entry without a pair id)") : p.pair);
            continue;
        }
        out.push_back(std::move(p));
    }
    // An instance is in one pair and one role, and a pair id names one entry (G971); logosd fails
    // closed on a record that breaks this, so every entry that shares a name is dropped.
    QHash<QString, int> seen;
    auto count = [&seen](const QString& key) {
        if (!key.isEmpty()) ++seen[key];
    };
    for (const ViewPair& p : out) {
        count(QStringLiteral("p:") + p.pair);
        if (!p.backend.isEmpty()) count(QStringLiteral("i:") + p.backend);
        if (!p.view.isEmpty()) count(QStringLiteral("i:") + p.view);
    }
    for (ViewPair& p : out) {
        const bool shared = seen.value(QStringLiteral("p:") + p.pair) > 1 ||
                            (!p.backend.isEmpty() && seen.value(QStringLiteral("i:") + p.backend) > 1) ||
                            (!p.view.isEmpty() && seen.value(QStringLiteral("i:") + p.view) > 1);
        if (shared) {
            if (dropped) dropped->append(p.pair);
            continue;
        }
        snap.pairs.push_back(std::move(p));
    }
    return snap;
}

QString openingStillHolds(const ViewPairsSnapshot& before, const ViewPairsSnapshot& after, const QString& app,
                          bool open) {
    if (before.revision == after.revision) return {};
    const QString when = open ? QStringLiteral("while it was open") : QStringLiteral("while it was opening");
    auto pairOf = [&app](const ViewPairsSnapshot& s) -> const ViewPair* {
        for (const ViewPair& p : s.pairs)
            if (p.app == app) return &p;
        return nullptr;
    };
    if (before.inProcess.contains(app) && !after.inProcess.contains(app))
        return QStringLiteral("The node's operator removed the mark on %1 %2.").arg(app, when);
    const ViewPair* was = pairOf(before);
    const ViewPair* now = pairOf(after);
    const bool same = (!was && !now)
                      || (was && now && was->pair == now->pair && was->backend == now->backend && was->view == now->view);
    if (!same) return QStringLiteral("%1 was removed or installed again %2.").arg(app, when);
    return {};
}

void OpenViewDecisions::opened(const QString& app, const ViewPairsSnapshot& on) {
    closed(app);
    m_open.emplace_back(app, on);
}

void OpenViewDecisions::closed(const QString& app) {
    std::erase_if(m_open, [&app](const auto& e) { return e.first == app; });
}

bool OpenViewDecisions::isOpen(const QString& app) const {
    return std::any_of(m_open.begin(), m_open.end(), [&app](const auto& e) { return e.first == app; });
}

std::vector<std::pair<QString, QString>> OpenViewDecisions::noLongerHolding(const ViewPairsSnapshot& now) const {
    std::vector<std::pair<QString, QString>> out;
    for (const auto& [app, on] : m_open)
        if (QString why = openingStillHolds(on, now, app, /*open=*/true); !why.isEmpty()) out.emplace_back(app, why);
    return out;
}

void OpenViewDecisions::readSucceeded() {
    m_failedReads = 0;
}

std::vector<std::pair<QString, QString>> OpenViewDecisions::readFailed(qint64 atMs, const QString& error) {
    std::vector<std::pair<QString, QString>> out;
    if (m_open.empty()) {
        m_failedReads = 0;
        return out;
    }
    // N1 across a sleep: a failure long after the one before is the first of a new run.
    if (m_failedReads > 0 && atMs - m_lastFailedReadMs > kFailingToCloseMs) m_failedReads = 0;
    if (++m_failedReads == 1) m_firstFailedReadMs = atMs;
    m_lastFailedReadMs = atMs;
    const qint64 failingFor = atMs - m_firstFailedReadMs;
    if (m_failedReads < kFailedReadsToClose || failingFor < kFailingToCloseMs) return out;
    for (const auto& open : m_open)
        out.emplace_back(open.first, QStringLiteral("Logos Basecamp could not check that %1 is still the app it "
                                                    "opened, %2 times in %3 s: %4")
                                         .arg(open.first)
                                         .arg(m_failedReads)
                                         .arg(failingFor / 1000)
                                         .arg(error));
    m_failedReads = 0;
    return out;
}

QString viewNotOpenedMessage(const QString& app) {
    return QStringLiteral("%1 was not opened. Its screens would run with Logos Basecamp's own authority, since this "
                          "system has no confined view host. The node's operator has not marked %1 to run inside Logos "
                          "Basecamp (daemon-config ui_views.in_process). If marked, its screens are not confined: they "
                          "can do what you can, such as read and write your files, start programs and reach the "
                          "network.")
        .arg(app);
}

ViewOpening decideViewOpening(const ViewHostFacts& host, bool listedInProcess, bool configuredPair) {
    if (host.canRun() && (host.gatePassed || listedInProcess || configuredPair)) return {true, true};
    if (!host.canRun() && listedInProcess) return {true, false};
    return {};
}

std::optional<ViewPairsSnapshot> viewPairsFromCtlReply(const CtlReply& reply, QString* errorOut) {
    if (!reply.ok) {
        if (errorOut) {
            const QString why = QString::fromStdString(reply.error_message.empty() ? reply.error_reason
                                                                                   : reply.error_message);
            *errorOut = QStringLiteral("logosd did not answer view-pairs: %1").arg(why);
        }
        return std::nullopt;
    }
    QStringList dropped;
    auto snap = parseViewPairsResult(reply.result_cbor, errorOut, &dropped);
    if (snap && !dropped.isEmpty()) {
        qWarning().noquote() << "ViewPairs: ignored malformed pairs:" << dropped.join(QStringLiteral(", "));
    }
    return snap;
}

std::optional<ViewPairsSnapshot> CtlViewPairSource::snapshot(QString* errorOut) const {
    if (m_ctl.socketPath().empty()) {
        if (errorOut) *errorOut = QStringLiteral("Not connected to a node");
        return std::nullopt;
    }
    using Clock = std::chrono::steady_clock;
    constexpr long long kMinRetryBudgetMs = 50;
    const auto deadline = Clock::now() + std::chrono::milliseconds(m_readMs);
    const Value op = Value::map({Entry{Value::text("op"), Value::text(kViewPairsOp)}});
    auto pause = std::chrono::milliseconds(100);
    std::optional<CtlReply> lastBusy;
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (lastBusy && left < kMinRetryBudgetMs) return viewPairsFromCtlReply(*lastBusy, errorOut);
        const CtlReply reply = m_ctl.roundTrip(op, static_cast<int>(std::max<long long>(left, 1)));
        const bool busy = reply.is_refused && reply.error_reason == "busy";
        if (!busy || Clock::now() + pause + std::chrono::milliseconds(kMinRetryBudgetMs) >= deadline) {
            return viewPairsFromCtlReply(reply, errorOut);
        }
        lastBusy = reply;
        std::this_thread::sleep_for(pause);
        pause = std::min(pause * 2, std::chrono::milliseconds(1000));
    }
}

std::optional<ViewPair> readyPairFor(const std::vector<ViewPair>& pairs, const QString& app, QString* errorOut) {
    std::optional<ViewPair> found;
    const ViewPair* unusable = nullptr;
    const ViewPair* changing = nullptr;
    for (const ViewPair& p : pairs) {
        if (p.app != app) continue;
        if (!p.available()) {
            if (p.ready()) unusable = &p;
            else changing = &p;
            continue;
        }
        if (found) {
            if (errorOut) *errorOut = QStringLiteral("%1 has more than one view pairing").arg(app);
            return std::nullopt;
        }
        found = p;
    }
    if (found || !errorOut) return found;
    if (unusable) {
        *errorOut = QStringLiteral("%1's view is unavailable: %2")
                        .arg(app, unusable->reason.isEmpty() ? QStringLiteral("logosd gave no reason") : unusable->reason);
    } else if (changing) {
        *errorOut = changing->state == QLatin1String("creating")
                        ? QStringLiteral("%1 is still being installed").arg(app)
                        : QStringLiteral("%1 is being removed").arg(app);
    } else {
        *errorOut = QStringLiteral("%1 has no view pairing; install it again").arg(app);
    }
    return std::nullopt;
}

std::optional<UiViewsSettings> parseUiViews(std::span<const std::uint8_t> daemonConfigCbor, QString* errorOut) {
    auto dec = logos::sdk::cbor::decode(daemonConfigCbor);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("the daemon-config is not a deterministic CBOR map");
        return std::nullopt;
    }
    UiViewsSettings s;
    s.packageManager = dec->find("package_manager") != nullptr;
    const Value* uv = dec->find("ui_views");
    if (!uv) return s;
    if (!uv->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("daemon-config ui_views is not a map");
        return std::nullopt;
    }
    s.present = true;
    s.systemPackages = textList(uv->find("system_packages"));
    s.socketDir = textOf(*uv, "socket_dir");
    return s;
}

std::optional<UiViewsSettings> readUiViews(const QString& sessionDir, QString* errorOut) {
    const auto bytes = readSmallFile(QDir(sessionDir).filePath(QLatin1String(kDaemonConfigFile)), errorOut);
    if (!bytes) return std::nullopt;
    return parseUiViews(bytesOf(*bytes), errorOut);
}

}  // namespace logos::lcn
