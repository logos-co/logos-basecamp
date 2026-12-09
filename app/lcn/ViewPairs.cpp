#include "ViewPairs.h"

#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

namespace logos::lcn {

namespace {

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

std::optional<std::vector<ViewPair>> parseViewPairs(std::span<const std::uint8_t> cbor, QString* errorOut,
                                                    QStringList* dropped) {
    auto dec = logos::sdk::cbor::decode(cbor);
    if (!dec) {
        if (errorOut) *errorOut = QStringLiteral("the pair record is not deterministic CBOR: %1")
                                      .arg(QString::fromLatin1(dec.error().what));
        return std::nullopt;
    }
    // logosd's `lcn.view_pairs` (logos_daemon/ui_views/view_pairs.cddl): {format, revision, pairs}.
    if (!dec->is(Kind::Map) || textOf(*dec, "format") != QLatin1String(kViewPairsFormat)) {
        if (errorOut) *errorOut = QStringLiteral("the pair record is not %1").arg(QLatin1String(kViewPairsFormat));
        return std::nullopt;
    }
    const Value* list = dec->find("pairs");
    if (!list || !list->is(Kind::Array)) {
        if (errorOut) *errorOut = QStringLiteral("the pair record holds no list of pairs");
        return std::nullopt;
    }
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
        if (const Value* c = e.find("commitment"); c && c->is(Kind::Bytes)) {
            p.commitment = QByteArray(reinterpret_cast<const char*>(c->data().data()),
                                      static_cast<qsizetype>(c->data().size()));
        }
        // backend and view are absent until created; a ready pair has both, and they differ. The
        // view instance's id is the Runtime's (G975), so nothing here derives it from the pair; the
        // shell checks it against the instance's own `ready` when it connects. It serves v<pair>.sock.
        const bool knownState = p.state == QLatin1String("creating") || p.state == QLatin1String("ready") ||
                                p.state == QLatin1String("removing");
        const bool namesAgree = isValidPairId(p.pair) && !p.app.isEmpty() && knownState &&
                                p.socket == QLatin1Char('v') + p.pair && p.commitment.size() == 32 &&
                                (p.view.isEmpty() || p.view != p.backend) &&
                                (!p.ready() || (!p.backend.isEmpty() && !p.view.isEmpty()));
        if (!namesAgree) {
            if (dropped) dropped->append(p.pair.isEmpty() ? QStringLiteral("(an entry without a pair id)") : p.pair);
            continue;
        }
        out.push_back(std::move(p));
    }
    // An instance is in one pair and one role, and a pair id and an app each name one entry (G971);
    // logosd fails closed on a record that breaks this, so every entry that shares a name is dropped.
    QHash<QString, int> seen;
    auto count = [&seen](const QString& key) {
        if (!key.isEmpty()) ++seen[key];
    };
    for (const ViewPair& p : out) {
        count(QStringLiteral("p:") + p.pair);
        count(QStringLiteral("i:") + p.backend);
        count(QStringLiteral("i:") + p.view);
    }
    std::vector<ViewPair> kept;
    for (ViewPair& p : out) {
        const bool shared = seen.value(QStringLiteral("p:") + p.pair) > 1 ||
                            (!p.backend.isEmpty() && seen.value(QStringLiteral("i:") + p.backend) > 1) ||
                            (!p.view.isEmpty() && seen.value(QStringLiteral("i:") + p.view) > 1);
        if (shared) {
            if (dropped) dropped->append(p.pair);
            continue;
        }
        kept.push_back(std::move(p));
    }
    return kept;
}

std::optional<std::vector<ViewPair>> readViewPairs(const QString& sessionDir, QString* errorOut) {
    const QString path = QDir(sessionDir).filePath(QLatin1String(kViewPairsFile));
    if (!QFileInfo::exists(path)) return std::vector<ViewPair>{};
    const auto bytes = readSmallFile(path, errorOut);
    if (!bytes) return std::nullopt;
    QStringList dropped;
    auto pairs = parseViewPairs(bytesOf(*bytes), errorOut, &dropped);
    if (pairs && !dropped.isEmpty() && errorOut) {
        *errorOut = QStringLiteral("ignored malformed pairs: %1").arg(dropped.join(QStringLiteral(", ")));
    }
    return pairs;
}

std::optional<ViewPair> readyPairFor(const std::vector<ViewPair>& pairs, const QString& app, QString* errorOut) {
    std::optional<ViewPair> found;
    for (const ViewPair& p : pairs) {
        if (p.app != app || !p.ready()) continue;
        if (found) {
            if (errorOut) *errorOut = QStringLiteral("%1 has more than one view pairing").arg(app);
            return std::nullopt;
        }
        found = p;
    }
    if (!found && errorOut) *errorOut = QStringLiteral("%1 has no view pairing; install it again").arg(app);
    return found;
}

QString viewSocketPath(const QString& runDir, const ViewPair& pair) {
    return QDir(QDir(runDir).filePath(QLatin1String(kViewsDirName))).filePath(pair.socket + QStringLiteral(".sock"));
}

std::optional<UiViewsSettings> parseUiViews(std::span<const std::uint8_t> daemonConfigCbor, QString* errorOut) {
    auto dec = logos::sdk::cbor::decode(daemonConfigCbor);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("the daemon-config is not a deterministic CBOR map");
        return std::nullopt;
    }
    UiViewsSettings s;
    const Value* uv = dec->find("ui_views");
    if (!uv) return s;
    if (!uv->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("daemon-config ui_views is not a map");
        return std::nullopt;
    }
    s.present = true;
    s.inProcess = textList(uv->find("in_process"));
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
