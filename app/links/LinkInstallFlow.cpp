#include "LinkInstallFlow.h"

#include "LinkUrl.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QSet>

#include <algorithm>

namespace {

const QString kIdle        = QStringLiteral("idle");
const QString kLoading     = QStringLiteral("loading");
const QString kReady       = QStringLiteral("ready");
const QString kUnreachable = QStringLiteral("unreachable");
const QString kInvalid     = QStringLiteral("invalid");
const QString kWorking     = QStringLiteral("working");
const QString kResults     = QStringLiteral("results");

const QString kAvailable = QStringLiteral("available");
const QString kInstalled = QStringLiteral("installed");
const QString kNoBuild   = QStringLiteral("no_build");
const QString kNotFound  = QStringLiteral("not_found");
const QString kNotApp    = QStringLiteral("not_app");
const QString kBlocked   = QStringLiteral("blocked");

// A progress item's states.
const QString kWaiting    = QStringLiteral("waiting");
const QString kInstalling = QStringLiteral("installing");
const QString kFailed     = QStringLiteral("failed");
const QString kSkipped    = QStringLiteral("skipped");

QString key(const char* k) { return QString::fromLatin1(k); }

// What a repository says about itself is shown beside what Basecamp knows
// (the package name, the address), never instead of it, and never at length.
QString shortText(const QVariant& v, int max)
{
    QString s = v.toString().simplified();
    if (s.size() > max) s = s.left(max - 1) + QChar(0x2026);
    return s;
}

// A web address the repository gives, shown as text to copy (never opened
// from here): https with a host, no user info, else nothing.
QString httpsAddress(const QVariant& v)
{
    const QString raw = v.toString().trimmed();
    if (raw.isEmpty() || raw.size() > 512) return {};
    const QUrl url(raw, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty()
        || !url.userInfo().isEmpty())
        return {};
    return url.toString(QUrl::FullyEncoded);
}

// Major.minor.patch, numerically; anything after is ignored. Enough to pick
// the newest of a package's versions the way a person reads them. The install
// itself resolves its version through package_downloader, and App Manager
// shows that one.
bool newerThan(const QString& a, const QString& b)
{
    const auto parts = [](const QString& v) {
        QList<int> out;
        const QString core = v.section(QLatin1Char('-'), 0, 0).section(QLatin1Char('+'), 0, 0);
        for (const QString& p : core.split(QLatin1Char('.')))
            out.append(p.toInt());
        while (out.size() < 3) out.append(0);
        return out;
    };
    const QList<int> pa = parts(a), pb = parts(b);
    for (int i = 0; i < 3; ++i)
        if (pa.at(i) != pb.at(i)) return pa.at(i) > pb.at(i);
    return false;
}

// The OS this Basecamp runs on, as variant keys start ("linux-amd64").
QString hostOs()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("darwin");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#else
    return QStringLiteral("linux");
#endif
}

// The systems a manifest has a native part for; none for an app that is QML
// only and runs wherever Basecamp does.
QStringList platformsOf(const QVariantMap& manifest)
{
    const QVariant main = manifest.value(QStringLiteral("main"));
    if (main.typeId() != QMetaType::QVariantMap) return {};
    QStringList out;
    for (const QString& k : main.toMap().keys()) out << shortText(k, 32);
    out.sort();
    return out;
}

// No build for this OS at all, by what the manifest itself lists. Only the
// certain negative: an architecture or flavour mismatch is left to the install,
// which knows the host's variants (G8: no guess shown as a fact).
bool noBuildForThisOs(const QVariantMap& manifest)
{
    const QStringList platforms = platformsOf(manifest);
    if (platforms.isEmpty()) return false;
    for (const QString& p : platforms)
        if (p.startsWith(hostOs())) return false;
    return true;
}

// A manifest's dependencies by name: entries are names or {name, version}.
QStringList dependenciesOf(const QVariantMap& manifest)
{
    QStringList out;
    for (const QVariant& d : manifest.value(QStringLiteral("dependencies")).toList()) {
        const QString n = d.typeId() == QMetaType::QVariantMap
                              ? d.toMap().value(QStringLiteral("name")).toString()
                              : d.toString();
        if (LinkUrl::isValidAppName(n) && !out.contains(n)) out << n;
    }
    return out;
}

bool parseObject(const QByteArray& body, QVariantMap* out)
{
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return false;
    *out = doc.object().toVariantMap();
    return true;
}

// The same verdict is the same words: compared as canonical JSON.
QByteArray verdictKey(const QVariantMap& verdict)
{
    return QJsonDocument(QJsonObject::fromVariantMap(verdict)).toJson(QJsonDocument::Compact);
}

bool unsure(const QString& status)
{
    return status.isEmpty() || status == QLatin1String("unknown") || status == QLatin1String("invalid");
}

QVariantMap rowByName(const QVariantList& rows, const QString& name)
{
    for (const QVariant& r : rows)
        if (r.toMap().value(QStringLiteral("name")).toString() == name) return r.toMap();
    return {};
}

} // namespace

LinkInstallFlow::LinkInstallFlow(Host host, QObject* parent)
    : QObject(parent)
    , m_host(std::move(host))
{
    m_state.insert(QStringLiteral("phase"), kIdle);
}

QString LinkInstallFlow::normalizedRepositoryUrl(const QString& raw)
{
    QUrl url(raw, QUrl::StrictMode);
    if (!url.isValid()) return raw;
    url.setScheme(url.scheme().toLower());
    url.setHost(url.host().toLower());
    if (url.scheme() == QStringLiteral("https") && url.port() == 443) url.setPort(-1);
    return url.toString(QUrl::FullyEncoded);
}

bool LinkInstallFlow::start(const QString& repositoryUrl, const QStringList& apps)
{
    m_refusal.clear();
    // The parser checked it; checked again where it is acted on.
    const QString problem = LinkUrl::repositoryUrlProblem(repositoryUrl);
    if (!problem.isEmpty() || apps.size() > LinkUrl::kMaxLinkApps) {
        qWarning().noquote() << "LinkInstallFlow: refusing" << repositoryUrl << problem;
        m_refusal = tr("Basecamp can't use the repository address in that link.");
        return false;
    }
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    if (phase == kWorking) {
        // An add or install is running: never swapped (G2).
        qWarning().noquote() << "LinkInstallFlow: installing from" << m_url << "; not opening" << repositoryUrl;
        if (progress().value(QStringLiteral("hidden")).toBool()) {
            m_refusal = tr("Apps from another link are still installing. Open this link again when they're done.");
            return false;
        }
        m_state.insert(key("anotherLink"), true);
        emit stateChanged();
        return true;
    }
    // Nothing started: the new link replaces this one, as Cancel would (the
    // epoch drops the old one's late answers). No idle in between, so the
    // dialog stays up and shows the new link.
    if (phase != kIdle)
        qInfo().noquote() << "LinkInstallFlow: replaced" << m_url << "(" << phase << ") with" << repositoryUrl;
    ++m_epoch;
    m_url = normalizedRepositoryUrl(repositoryUrl);
    m_requested = apps;
    m_packageOwner.clear();
    m_bytes.clear();
    const QUrl url(m_url);
    m_state = {
        {QStringLiteral("phase"), kLoading},
        {QStringLiteral("message"), QString()},
        {QStringLiteral("single"), apps.size() == 1},
        {QStringLiteral("judging"), false},
        {QStringLiteral("repository"), QVariantMap{
             {QStringLiteral("url"), m_url},
             {QStringLiteral("host"), url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port())
                                                     : url.host()}}},
        {QStringLiteral("apps"), QVariantList{}},
    };
    emit stateChanged();

    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.whenReady([self, epoch]() {
        if (self && self->m_epoch == epoch) self->read();
    });
    return true;
}

void LinkInstallFlow::setPhase(const QString& phase, const QString& message)
{
    m_state.insert(QStringLiteral("phase"), phase);
    m_state.insert(QStringLiteral("message"), message);
    emit stateChanged();
}

void LinkInstallFlow::setProgress(const QVariantMap& progress)
{
    m_state.insert(QStringLiteral("progress"), progress);
    emit stateChanged();
}

void LinkInstallFlow::read()
{
    setPhase(kLoading);
    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.fetch(QUrl(m_url), kMaxDescriptorBytes,
                 [self, epoch](bool ok, const QByteArray& body, const QString& error) {
        if (!self || self->m_epoch != epoch) return;
        if (!ok) {
            self->setPhase(kUnreachable, error);
            return;
        }
        QVariantMap descriptor;
        if (!parseObject(body, &descriptor)) {
            self->setPhase(kInvalid, tr("It didn't answer with a repository description."));
            return;
        }
        const QString indexUrl = descriptor.value(QStringLiteral("indexUrl")).toString();
        const QString problem = LinkUrl::repositoryUrlProblem(indexUrl);
        if (!problem.isEmpty()) {
            self->setPhase(kInvalid, tr("Its index address is %1.")
                                         .arg(indexUrl.isEmpty() ? tr("missing") : problem));
            return;
        }
        self->readIndex(QUrl(indexUrl), descriptor);
    });
}

void LinkInstallFlow::readIndex(const QUrl& indexUrl, const QVariantMap& descriptor)
{
    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.fetch(indexUrl, kMaxIndexBytes,
                 [self, epoch, descriptor](bool ok, const QByteArray& body, const QString& error) {
        if (!self || self->m_epoch != epoch) return;
        if (!ok) {
            self->setPhase(kUnreachable, error);
            return;
        }
        QVariantMap index;
        if (!parseObject(body, &index)
            || index.value(QStringLiteral("packages")).typeId() != QMetaType::QVariantList) {
            self->setPhase(kInvalid, tr("Its index isn't a list of packages."));
            return;
        }
        self->build(descriptor, index.value(QStringLiteral("packages")).toList());
    });
}

void LinkInstallFlow::build(const QVariantMap& descriptor, const QVariantList& packages)
{
    // ── The repository ──────────────────────────────────────────────────
    const QString name = shortText(descriptor.value(QStringLiteral("name")), 64);
    const QString displayName = shortText(descriptor.value(QStringLiteral("displayName")), 64);
    bool added = false, enabled = false;
    QString sameNameAs;
    for (const QVariant& v : m_host.repositories()) {
        const QVariantMap repo = v.toMap();
        const QString url = normalizedRepositoryUrl(repo.value(QStringLiteral("url")).toString());
        if (url == m_url) {
            added = true;
            enabled = repo.value(QStringLiteral("enabled"), true).toBool();
            continue;
        }
        const QString otherName = repo.value(QStringLiteral("name")).toString().trimmed();
        const QString otherDisplay = repo.value(QStringLiteral("displayName")).toString().trimmed();
        if ((!name.isEmpty() && otherName.compare(name, Qt::CaseInsensitive) == 0)
            || (!displayName.isEmpty() && otherDisplay.compare(displayName, Qt::CaseInsensitive) == 0))
            sameNameAs = otherDisplay.isEmpty() ? otherName : otherDisplay;
    }

    // ── Every package, at its newest version ────────────────────────────
    struct Entry {
        QVariantMap newest;     // the index's entry
        QVariantMap manifest;
        QVariantList versions;  // all of its entries, for Basecamp's trust check
    };
    QHash<QString, Entry> byName;
    for (const QVariant& p : packages) {
        const QVariantMap pkg = p.toMap();
        const QString pkgName = pkg.value(QStringLiteral("name")).toString();
        if (!LinkUrl::isValidAppName(pkgName) || byName.contains(pkgName)) continue;
        Entry e;
        e.versions = pkg.value(QStringLiteral("versions")).toList();
        for (const QVariant& v : std::as_const(e.versions)) {
            const QVariantMap version = v.toMap();
            const QString number = version.value(QStringLiteral("manifest")).toMap()
                                       .value(QStringLiteral("version")).toString();
            if (e.newest.isEmpty()
                || newerThan(number, e.manifest.value(QStringLiteral("version")).toString())) {
                e.newest = version;
                e.manifest = version.value(QStringLiteral("manifest")).toMap();
            }
        }
        if (!e.newest.isEmpty()) byName.insert(pkgName, e);
    }
    const auto isApp = [&byName](const QString& n) {
        return byName.contains(n)
               && byName.value(n).manifest.value(QStringLiteral("type")).toString() == QStringLiteral("ui_qml");
    };

    // What installing `app` brings: from this repository what isn't installed
    // (and what that brings), what is installed already, and what this
    // repository doesn't have (another repository may; the install asks).
    const auto packagesOf = [this, &byName](const QString& app) {
        QVariantList out;
        QStringList seen{app};
        QStringList queue = dependenciesOf(byName.value(app).manifest);
        while (!queue.isEmpty()) {
            const QString n = queue.takeFirst();
            if (seen.contains(n)) continue;
            seen << n;
            const QString have = m_host.installedVersion(n);
            if (!have.isEmpty()) {
                out << QVariantMap{{key("name"), n}, {key("version"), shortText(have, 32)},
                                   {key("state"), QStringLiteral("have")}};
            } else if (byName.contains(n)) {
                const Entry& e = byName[n];
                out << QVariantMap{{key("name"), n},
                                   {key("version"), shortText(e.manifest.value(QStringLiteral("version")), 32)},
                                   {key("size"), e.newest.value(QStringLiteral("size")).toLongLong()},
                                   {key("state"), QStringLiteral("install")}};
                queue << dependenciesOf(e.manifest);
            } else {
                out << QVariantMap{{key("name"), n}, {key("state"), QStringLiteral("outside")}};
            }
        }
        return out;
    };

    const auto appRow = [&](const QString& n) {
        const Entry& e = byName[n];
        const QString shown = shortText(e.manifest.value(QStringLiteral("display_name")), 64);
        QString status = kAvailable;
        if (!m_host.installedVersion(n).isEmpty()) status = kInstalled;
        else if (noBuildForThisOs(e.manifest)) status = kNoBuild;
        const QVariantList brings = packagesOf(n);
        const qint64 size = e.newest.value(QStringLiteral("size")).toLongLong();
        qint64 download = size;
        for (const QVariant& p : brings) download += p.toMap().value(QStringLiteral("size")).toLongLong();
        QVariantMap row{
            {key("name"), n},
            {key("displayName"), shown.isEmpty() ? n : shown},
            {key("version"), shortText(e.manifest.value(QStringLiteral("version")), 32)},
            {key("size"), size},
            {key("downloadSize"), download},
            {key("description"), shortText(e.manifest.value(QStringLiteral("description")), 400)},
            {key("homepage"), httpsAddress(e.manifest.value(QStringLiteral("homepage")))},
            {key("releasedAt"), shortText(e.newest.value(QStringLiteral("releasedAt")), 40)},
            {key("platforms"), platformsOf(e.manifest)},
            {key("packages"), brings},
            {key("status"), status},
        };
        // Judged by Basecamp below; until then it is not installable (G2).
        if (status == kAvailable) row.insert(key("trust"), QVariantMap{{key("pending"), true}});
        // Decoration: only an installed copy's own icon, never the index's.
        if (status == kInstalled) row.insert(key("iconSource"), m_host.installedIcon(n));
        return row;
    };
    const auto missing = [&](const QString& n) {
        return QVariantMap{{key("name"), n}, {key("displayName"), n},
                           {key("status"), byName.contains(n) ? kNotApp : kNotFound}};
    };

    int appCount = 0;
    QStringList others;
    for (auto it = byName.cbegin(); it != byName.cend(); ++it)
        if (isApp(it.key())) {
            ++appCount;
            if (!m_requested.contains(it.key())) others << it.key();
        }

    QVariantList rows;
    const bool single = m_requested.size() == 1;
    // What the link named first, in its order (one it can't have is seen
    // without scrolling), then, unless it named one, the rest by name.
    for (const QString& n : std::as_const(m_requested))
        rows.append(isApp(n) ? appRow(n) : missing(n));
    if (!single) {
        QList<QVariantMap> rest;
        for (const QString& n : std::as_const(others)) rest << appRow(n);
        std::sort(rest.begin(), rest.end(), [](const QVariantMap& a, const QVariantMap& b) {
            const int c = a.value(QStringLiteral("displayName")).toString().compare(
                b.value(QStringLiteral("displayName")).toString(), Qt::CaseInsensitive);
            return c != 0 ? c < 0 : a.value(QStringLiteral("name")).toString()
                                        < b.value(QStringLiteral("name")).toString();
        });
        for (const QVariantMap& a : rest) rows.append(a);
    }

    // Checked: what the link named, or the whole repository when it named
    // nothing and that is not more than one batch takes.
    int available = 0;
    for (const QVariant& r : std::as_const(rows))
        if (r.toMap().value(QStringLiteral("status")).toString() == kAvailable) ++available;
    for (QVariant& r : rows) {
        QVariantMap row = r.toMap();
        const bool canCheck = row.value(QStringLiteral("status")).toString() == kAvailable;
        const bool named = m_requested.contains(row.value(QStringLiteral("name")).toString());
        row.insert(key("checked"),
                   canCheck && (named || (m_requested.isEmpty() && available <= LinkUrl::kMaxLinkApps)));
        r = row;
    }

    QVariantMap repository = m_state.value(QStringLiteral("repository")).toMap();
    repository.insert(key("name"), name);
    repository.insert(key("displayName"), displayName.isEmpty() ? (name.isEmpty() ? QUrl(m_url).host() : name)
                                                                 : displayName);
    repository.insert(key("description"), shortText(descriptor.value(QStringLiteral("description")), 400));
    repository.insert(key("homepage"), httpsAddress(descriptor.value(QStringLiteral("homepage"))));
    repository.insert(key("added"), added);
    repository.insert(key("enabled"), enabled);
    repository.insert(key("sameNameAs"), sameNameAs);
    repository.insert(key("trust"), QVariantMap{});
    repository.insert(key("appCount"), appCount);
    m_state.insert(key("repository"), repository);
    m_state.insert(key("apps"), rows);

    // ── Basecamp's own trust check, for each app as it would install ────
    QVariantMap plans;
    for (const QVariant& r : std::as_const(rows)) {
        const QVariantMap row = r.toMap();
        if (row.value(QStringLiteral("status")).toString() != kAvailable) continue;
        const QString app = row.value(QStringLiteral("name")).toString();
        const auto planRow = [&](const QString& n) {
            const Entry& e = byName[n];
            return QVariantMap{{key("name"), n},
                               {key("version"), e.manifest.value(QStringLiteral("version"))},
                               {key("rootHash"), e.newest.value(QStringLiteral("rootHash"))},
                               {key("repositoryUrl"), m_url},
                               {key("versions"), e.versions}};
        };
        QVariantList plan{planRow(app)};
        for (const QVariant& p : row.value(QStringLiteral("packages")).toList())
            if (p.toMap().value(QStringLiteral("state")).toString() == QLatin1String("install"))
                plan << planRow(p.toMap().value(QStringLiteral("name")).toString());
        plans.insert(app, plan);
    }
    m_state.insert(key("judging"), !plans.isEmpty());
    setPhase(kReady);
    if (plans.isEmpty()) return;

    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.judge(plans, [self, epoch](const QVariantMap& byApp) {
        if (self && self->m_epoch == epoch) self->judged(byApp);
    });
}

void LinkInstallFlow::judged(const QVariantMap& byApp)
{
    QVariantList rows = m_state.value(QStringLiteral("apps")).toList();
    for (QVariant& r : rows) {
        QVariantMap row = r.toMap();
        if (!row.value(QStringLiteral("trust")).toMap().value(QStringLiteral("pending")).toBool()) continue;
        const QString app = row.value(QStringLiteral("name")).toString();
        const QVariantMap summary = byApp.value(app).toMap();
        QVariantMap verdict = summary.value(QStringLiteral("byName")).toMap().value(app).toMap();
        if (verdict.isEmpty()) verdict = {{key("status"), QStringLiteral("unknown")}};
        // G2: damaged, wrongly signed, or not checked, the app or anything it
        // brings, and it is not installable from here.
        QString blockedBy;
        if (unsure(verdict.value(QStringLiteral("status")).toString())) blockedBy = app;
        for (const QVariant& p : summary.value(QStringLiteral("packages")).toList()) {
            if (!blockedBy.isEmpty()) break;
            const QVariantMap pkg = p.toMap();
            if (unsure(pkg.value(QStringLiteral("status")).toString()))
                blockedBy = pkg.value(QStringLiteral("name")).toString();
        }
        if (blockedBy.isEmpty() && summary.value(QStringLiteral("blocked")).toBool()) blockedBy = app;
        row.insert(key("trust"), verdict);
        // What the install dialog's warning says for it, in its words
        // (InstallTrustNotice). A link never offers to trust a publisher.
        row.insert(key("notice"), QVariantMap{
            {key("needsPrompt"), summary.value(QStringLiteral("needsPrompt")).toBool()},
            {key("blocked"), summary.value(QStringLiteral("blocked")).toBool()},
            {key("packages"), summary.value(QStringLiteral("packages")).toList()},
            {key("publishers"), summary.value(QStringLiteral("publishers")).toList()}});
        // Each package it brings, with its own verdict, for its mark.
        const QVariantMap byName = summary.value(QStringLiteral("byName")).toMap();
        QVariantList packages = row.value(QStringLiteral("packages")).toList();
        for (QVariant& p : packages) {
            QVariantMap pkg = p.toMap();
            const QVariant own = byName.value(pkg.value(QStringLiteral("name")).toString());
            if (own.isValid()) pkg.insert(key("trust"), own);
            p = pkg;
        }
        row.insert(key("packages"), packages);
        if (!blockedBy.isEmpty()) {
            row.insert(key("status"), kBlocked);
            row.insert(key("checked"), false);
            row.insert(key("blockedBy"), blockedBy);
        }
        r = row;
    }

    // The verdict most of its apps share is the repository's, said once;
    // an app that differs says its own.
    QHash<QByteArray, int> counts;
    QByteArray shared;
    QVariantMap sharedVerdict;
    for (const QVariant& r : std::as_const(rows)) {
        const QVariantMap row = r.toMap();
        const QString status = row.value(QStringLiteral("status")).toString();
        if (status != kAvailable && status != kBlocked) continue;
        const QVariantMap verdict = row.value(QStringLiteral("trust")).toMap();
        if (verdict.value(QStringLiteral("pending")).toBool()) continue;
        const QByteArray k = verdictKey(verdict);
        if (++counts[k] > counts.value(shared)) {
            shared = k;
            sharedVerdict = verdict;
        }
    }
    for (QVariant& r : rows) {
        QVariantMap row = r.toMap();
        if (row.contains(QStringLiteral("trust")))
            row.insert(key("ownTrust"), verdictKey(row.value(QStringLiteral("trust")).toMap()) != shared);
        r = row;
    }
    QVariantMap repository = m_state.value(QStringLiteral("repository")).toMap();
    repository.insert(key("trust"), sharedVerdict);
    m_state.insert(key("repository"), repository);
    m_state.insert(key("apps"), rows);
    m_state.insert(key("judging"), false);
    emit stateChanged();
}

bool LinkInstallFlow::confirm(const QStringList& picked)
{
    if (m_state.value(QStringLiteral("phase")).toString() != kReady) return false;

    // G3, where it is acted on: only names this dialog listed as available,
    // and only once Basecamp's check judged them (G2).
    const QVariantList rows = m_state.value(QStringLiteral("apps")).toList();
    QSet<QString> offered;
    for (const QVariant& r : rows) {
        const QVariantMap row = r.toMap();
        if (row.value(QStringLiteral("status")).toString() == kAvailable
            && !row.value(QStringLiteral("trust")).toMap().value(QStringLiteral("pending")).toBool())
            offered.insert(row.value(QStringLiteral("name")).toString());
    }
    QStringList names;
    for (const QString& n : picked) {
        if (!offered.contains(n)) {
            qWarning().noquote() << "LinkInstallFlow: refusing a confirm naming" << n
                                 << "which the dialog did not offer";
            return false;
        }
        if (!names.contains(n)) names.append(n);
    }
    if (names.size() > LinkUrl::kMaxLinkApps) {
        qWarning() << "LinkInstallFlow: refusing" << names.size() << "apps in one batch";
        return false;
    }
    const QVariantMap repo = m_state.value(QStringLiteral("repository")).toMap();
    const bool add = !repo.value(QStringLiteral("added")).toBool();
    const bool enable = !add && !repo.value(QStringLiteral("enabled")).toBool();
    if (names.isEmpty() && !add && !enable) return false;   // nothing to do

    qInfo().noquote() << "LinkInstallFlow: confirmed" << m_url << "add:" << add
                      << "enable:" << enable << "install:" << names.join(QLatin1Char(','));

    // What the results will speak of: the chosen apps, then what the link
    // named that couldn't be installed from here, with why.
    QVariantList items;
    m_packageOwner.clear();
    m_bytes.clear();
    for (const QString& n : std::as_const(names)) {
        const QVariantMap row = rowByName(rows, n);
        items << QVariantMap{{key("name"), n}, {key("displayName"), row.value(QStringLiteral("displayName"))},
                             {key("version"), row.value(QStringLiteral("version"))},
                             {key("state"), kWaiting}, {key("reason"), QString()},
                             {key("error"), QString()}, {key("fraction"), 0.0}};
        m_packageOwner.insert(n, n);
        for (const QVariant& p : row.value(QStringLiteral("packages")).toList())
            if (p.toMap().value(QStringLiteral("state")).toString() == QLatin1String("install"))
                m_packageOwner.insert(p.toMap().value(QStringLiteral("name")).toString(), n);
    }
    for (const QString& n : std::as_const(m_requested)) {
        const QVariantMap row = rowByName(rows, n);
        const QString status = row.value(QStringLiteral("status")).toString();
        if (names.contains(n) || status == kAvailable || row.isEmpty()) continue;
        items << QVariantMap{{key("name"), n}, {key("displayName"), row.value(QStringLiteral("displayName"))},
                             {key("version"), row.value(QStringLiteral("version"))},
                             {key("state"), kSkipped}, {key("reason"), status},
                             {key("error"), QString()}, {key("fraction"), 0.0}};
    }
    m_state.insert(key("progress"), QVariantMap{
        {key("step"), add || enable ? QStringLiteral("adding") : QStringLiteral("installing")},
        {key("hidden"), false},
        {key("repositoryOnly"), names.isEmpty()},
        {key("added"), add},
        {key("enabled"), enable},
        {key("repositoryError"), QString()},
        {key("items"), items},
    });
    ++m_epoch;
    setPhase(kWorking);
    carryOut(names, add, enable);
    return true;
}

void LinkInstallFlow::carryOut(const QStringList& names, bool add, bool enable)
{
    QPointer<LinkInstallFlow> self(this);
    const QString url = m_url;
    const auto afterRepository = [self, names](bool ok, const QString& error) {
        if (!self) return;
        if (!ok) {
            QVariantMap progress = self->progress();
            progress.insert(key("repositoryError"), error.isEmpty() ? tr("it didn't answer") : error);
            QVariantList items = progress.value(QStringLiteral("items")).toList();
            for (QVariant& v : items) {
                QVariantMap item = v.toMap();
                if (item.value(QStringLiteral("state")).toString() != kWaiting) continue;
                item.insert(key("state"), kFailed);
                item.insert(key("reason"), QStringLiteral("repository"));
                v = item;
            }
            progress.insert(key("items"), items);
            self->m_state.insert(key("progress"), progress);
            self->finish();
            return;
        }
        self->handOver(names);
    };
    if (add) m_host.addRepository(url, afterRepository);
    else if (enable) m_host.enableRepository(url, afterRepository);
    else afterRepository(true, {});
}

void LinkInstallFlow::handOver(const QStringList& names)
{
    if (names.isEmpty()) {
        finish();
        return;
    }
    QVariantMap progress = this->progress();
    progress.insert(key("step"), QStringLiteral("listing"));
    setProgress(progress);
    QPointer<LinkInstallFlow> self(this);
    const QString url = m_url;
    m_host.awaitCatalog(url, names, [self, url, names](const QStringList& listed) {
        if (!self) return;
        // G3 again: Basecamp's own catalog, from this URL, is what installs.
        QStringList go;
        QVariantMap progress = self->progress();
        QVariantList items = progress.value(QStringLiteral("items")).toList();
        for (QVariant& v : items) {
            QVariantMap item = v.toMap();
            const QString n = item.value(QStringLiteral("name")).toString();
            if (!names.contains(n)) continue;
            if (listed.contains(n)) {
                go << n;
                continue;
            }
            item.insert(key("state"), kFailed);
            item.insert(key("reason"), QStringLiteral("not_listed"));
            v = item;
        }
        progress.insert(key("items"), items);
        progress.insert(key("step"), QStringLiteral("installing"));
        self->setProgress(progress);
        if (go.isEmpty()) {
            self->finish();
            return;
        }
        self->m_host.approve(url, go);
        self->m_host.handOff(url, go, [self](bool ok, const QString& error, const QVariantList& results) {
            if (self) self->ended(ok, error, results);
        });
    });
}

void LinkInstallFlow::ended(bool ok, const QString& error, const QVariantList& results)
{
    QHash<QString, QVariantMap> byName;
    for (const QVariant& r : results) byName.insert(r.toMap().value(QStringLiteral("name")).toString(), r.toMap());

    QVariantMap progress = this->progress();
    QVariantList items = progress.value(QStringLiteral("items")).toList();
    for (QVariant& v : items) {
        QVariantMap item = v.toMap();
        const QString state = item.value(QStringLiteral("state")).toString();
        if (state != kWaiting && state != kInstalling && state != kInstalled) continue;
        const QString n = item.value(QStringLiteral("name")).toString();
        const QVariantMap result = byName.value(n);
        const QString outcome = result.value(QStringLiteral("outcome")).toString();
        QString to = kFailed, reason, why = result.value(QStringLiteral("error")).toString().left(2000);
        if (!ok) {
            // Refused at once, or Basecamp stopped waiting: what is on disk says.
            reason = QStringLiteral("handoff");
            why = error;
            if (!m_host.installedVersion(n).isEmpty()) to = kInstalled;
        } else if (outcome == QLatin1String("installed")) {
            to = kInstalled;
        } else if (outcome == QLatin1String("cancelled")) {
            to = kSkipped;
            reason = QStringLiteral("cancelled");
        } else if (outcome == QLatin1String("installed_already")) {
            to = kSkipped;
            reason = kInstalled;
        } else if (outcome == QLatin1String("not_listed") || outcome == QLatin1String("unavailable")) {
            reason = outcome;
        } else if (outcome == QLatin1String("failed")) {
            reason = QStringLiteral("error");
        } else {
            // No word about it: what is on disk says whether it installed.
            reason = QStringLiteral("unknown");
            if (!m_host.installedVersion(n).isEmpty()) to = kInstalled;
        }
        item.insert(key("state"), to);
        item.insert(key("reason"), to == kInstalled ? QString() : reason);
        item.insert(key("error"), to == kInstalled ? QString() : why);
        item.insert(key("fraction"), to == kInstalled ? 1.0 : item.value(QStringLiteral("fraction")).toDouble());
        if (to == kInstalled) item.insert(key("iconSource"), m_host.installedIcon(n));
        v = item;
    }
    progress.insert(key("items"), items);
    m_state.insert(key("progress"), progress);
    finish();
}

void LinkInstallFlow::finish()
{
    QVariantMap progress = this->progress();
    progress.insert(key("step"), QString());
    m_state.insert(key("progress"), progress);
    if (!progress.value(QStringLiteral("hidden")).toBool()) {
        setPhase(kResults);
        return;
    }
    // Hidden: a notice says how it ended, and the flow is free for the next link.
    const QString repo = m_state.value(QStringLiteral("repository")).toMap()
                             .value(QStringLiteral("displayName")).toString();
    QString title, message;
    bool ok = true;
    const QString repositoryError = progress.value(QStringLiteral("repositoryError")).toString();
    if (!repositoryError.isEmpty()) {
        ok = false;
        title = tr("Couldn't add %1").arg(repo);
        message = tr("Nothing was installed. %1").arg(repositoryError);
    } else if (progress.value(QStringLiteral("repositoryOnly")).toBool()) {
        title = tr("%1 added").arg(repo);
    } else {
        int chosen = 0, installed = 0;
        QStringList notInstalled;
        QString only;
        for (const QVariant& v : progress.value(QStringLiteral("items")).toList()) {
            const QVariantMap item = v.toMap();
            const QString reason = item.value(QStringLiteral("reason")).toString();
            const QString state = item.value(QStringLiteral("state")).toString();
            // What the link named and the dialog showed as not installable
            // wasn't chosen.
            if (state == kSkipped && reason != QLatin1String("cancelled")) continue;
            ++chosen;
            only = item.value(QStringLiteral("displayName")).toString();
            if (state == kInstalled) ++installed;
            else notInstalled << item.value(QStringLiteral("displayName")).toString();
        }
        ok = installed == chosen;
        if (chosen == 1)
            title = ok ? tr("Installed %1").arg(only) : tr("Couldn't install %1").arg(only);
        else
            title = ok ? tr("Installed %1 apps from %2").arg(QString::number(chosen), repo)
                       : tr("Installed %1 of %2 apps from %3").arg(QString::number(installed), QString::number(chosen), repo);
        if (!ok) message = tr("Not installed: %1. Applications says why.").arg(notInstalled.join(QStringLiteral(", ")));
    }
    qInfo().noquote() << "LinkInstallFlow: ended while hidden:" << title;
    m_state = {{QStringLiteral("phase"), kIdle}};
    emit stateChanged();
    emit notice(title, message, ok);
}

void LinkInstallFlow::cancel()
{
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    if (phase == kIdle) return;
    if (phase == kWorking) {   // the click was given: nothing to take back
        hide();
        return;
    }
    if (phase != kResults) qInfo().noquote() << "LinkInstallFlow: cancelled" << m_url;
    ++m_epoch;
    m_state = {{QStringLiteral("phase"), kIdle}};
    emit stateChanged();
}

void LinkInstallFlow::hide()
{
    if (setHidden())
        m_host.showApps();   // where the installs show while the dialog is away
}

bool LinkInstallFlow::setHidden()
{
    if (m_state.value(QStringLiteral("phase")).toString() != kWorking) return false;
    QVariantMap progress = this->progress();
    if (progress.value(QStringLiteral("hidden")).toBool()) return false;
    progress.insert(key("hidden"), true);
    setProgress(progress);
    return true;
}

bool LinkInstallFlow::openApp(const QString& name)
{
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    bool shown = false;
    if (phase == kReady)
        shown = rowByName(m_state.value(QStringLiteral("apps")).toList(), name)
                    .value(QStringLiteral("status")).toString() == kInstalled;
    else if (phase == kWorking || phase == kResults)
        shown = rowByName(progress().value(QStringLiteral("items")).toList(), name)
                    .value(QStringLiteral("state")).toString() == kInstalled;
    if (!shown || name.isEmpty()) return false;
    m_host.openApp(name);
    // The app is what the person asked to see: the dialog goes. While others
    // still install it hides (they go on, and a notice ends them); otherwise
    // it closes.
    if (phase == kWorking)
        setHidden();
    else
        cancel();
    return true;
}

void LinkInstallFlow::showApplications()
{
    m_host.showApps();
    if (m_state.value(QStringLiteral("phase")).toString() == kResults) cancel();
}

void LinkInstallFlow::packageProgress(const QString& name, qint64 received, qint64 total)
{
    if (m_state.value(QStringLiteral("phase")).toString() != kWorking) return;
    const QString owner = m_packageOwner.value(name);
    if (owner.isEmpty()) return;
    m_bytes.insert(name, {std::max<qint64>(0, received), std::max<qint64>(0, total)});
    qint64 got = 0, all = 0;
    for (auto it = m_packageOwner.cbegin(); it != m_packageOwner.cend(); ++it) {
        if (it.value() != owner || !m_bytes.contains(it.key())) continue;
        const auto bytes = m_bytes.value(it.key());
        got += std::min(bytes.first, bytes.second);
        all += bytes.second;
    }
    QVariantMap progress = this->progress();
    QVariantList items = progress.value(QStringLiteral("items")).toList();
    for (QVariant& v : items) {
        QVariantMap item = v.toMap();
        if (item.value(QStringLiteral("name")).toString() != owner) continue;
        const QString state = item.value(QStringLiteral("state")).toString();
        if (state != kWaiting && state != kInstalling) return;
        item.insert(key("state"), kInstalling);
        // The download is most of it; what is left is the install.
        item.insert(key("fraction"), all > 0 ? 0.9 * double(got) / double(all) : 0.0);
        item.insert(key("received"), got);
        item.insert(key("total"), all);
        v = item;
    }
    progress.insert(key("items"), items);
    setProgress(progress);
}

void LinkInstallFlow::installedChanged()
{
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    if (phase != kWorking && phase != kResults) return;
    QVariantMap progress = this->progress();
    QVariantList items = progress.value(QStringLiteral("items")).toList();
    bool changed = false;
    for (QVariant& v : items) {
        QVariantMap item = v.toMap();
        const QString name = item.value(QStringLiteral("name")).toString();
        const QString state = item.value(QStringLiteral("state")).toString();
        if (phase == kWorking && (state == kWaiting || state == kInstalling)
            && !m_host.installedVersion(name).isEmpty()) {
            item.insert(key("state"), kInstalled);
            item.insert(key("fraction"), 1.0);
            changed = true;
        }
        // An app's icon is known once Basecamp has read the installed copy,
        // which may be after the install ended.
        if (item.value(QStringLiteral("state")).toString() == kInstalled
            && item.value(QStringLiteral("iconSource")).toString().isEmpty()) {
            const QString icon = m_host.installedIcon(name);
            if (!icon.isEmpty() || !item.contains(QStringLiteral("iconSource"))) {
                item.insert(key("iconSource"), icon);
                changed = true;
            }
        }
        v = item;
    }
    if (!changed) return;
    progress.insert(key("items"), items);
    setProgress(progress);
}

void LinkInstallFlow::retry()
{
    if (m_state.value(QStringLiteral("phase")).toString() != kUnreachable) return;
    ++m_epoch;
    read();
}
