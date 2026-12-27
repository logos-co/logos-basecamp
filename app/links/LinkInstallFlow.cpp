#include "LinkInstallFlow.h"

#include "LinkPlan.h"
#include "LinkUrl.h"

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QSet>

#include <algorithm>
#include <memory>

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
    QString s = v.toString().left(16 * max).simplified();   // no work on a text of any length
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

bool parseObject(const QByteArray& body, QVariantMap* out)
{
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return false;
    *out = doc.object().toVariantMap();
    return true;
}

// Whether reading the repository again may go better: not when its server
// answered with something Basecamp won't read (LinkFetch's reasons).
bool mayPass(const QString& reason)
{
    return reason != QLatin1String("not_https") && reason != QLatin1String("redirect")
           && reason != QLatin1String("too_large");
}

QString stateName(linkplan::Row::State state)
{
    switch (state) {
    case linkplan::Row::State::Install: return QStringLiteral("install");
    case linkplan::Row::State::Have: return QStringLiteral("have");
    case linkplan::Row::State::Change: return QStringLiteral("change");
    case linkplan::Row::State::Outside: break;
    }
    return QStringLiteral("outside");
}

// What a download of `row` (a package as shown) brings: a new package, or one
// in place of the installed.
bool downloads(const QVariantMap& row)
{
    const QString state = row.value(QStringLiteral("state")).toString();
    return state == QLatin1String("install") || state == QLatin1String("change");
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
    // The parser checked it; checked again where it is acted on.
    const QString problem = LinkUrl::repositoryUrlProblem(repositoryUrl);
    if (!problem.isEmpty() || apps.size() > LinkUrl::kMaxLinkApps) {
        qWarning().noquote() << "LinkInstallFlow: refusing" << repositoryUrl.left(LinkUrl::kMaxRepositoryUrlChars)
                             << problem;
        emit refused(QStringLiteral("address"));
        return false;
    }
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    if (phase == kWorking && progress().value(QStringLiteral("hidden")).toBool()) {
        qWarning().noquote() << "LinkInstallFlow: installing from" << m_url << "; not opening" << repositoryUrl;
        emit refused(QStringLiteral("busy"));
        return false;
    }
    // A dialog the person may be about to answer, or whose click is being
    // carried out, is never repointed under their cursor (G10): it says
    // another link came, and stays as it is.
    if (phase == kLoading || phase == kReady || phase == kWorking) {
        if (normalizedRepositoryUrl(repositoryUrl) == m_url && apps == m_requested) return true;   // the same link again
        qWarning().noquote() << "LinkInstallFlow:" << m_url << "is open (" << phase << "); not opening"
                             << repositoryUrl;
        m_state.insert(key("anotherLink"), true);
        emit stateChanged();
        return true;
    }
    // A problem screen, or the results: the new link replaces them, as Cancel
    // would. No idle in between, so the dialog stays up and shows the new link.
    if (phase != kIdle)
        qInfo().noquote() << "LinkInstallFlow: replaced" << m_url << "(" << phase << ") with" << repositoryUrl;
    ++m_epoch;
    abortFetch();
    m_url = normalizedRepositoryUrl(repositoryUrl);
    m_repositoryUrl = m_url;
    m_requested = apps;
    m_packageOwner.clear();
    m_bytes.clear();
    m_plans.clear();
    m_toJudge.clear();
    m_shown.clear();
    const QUrl url(m_url);
    m_state = {
        {QStringLiteral("phase"), kLoading},
        {QStringLiteral("reason"), QString()},
        {QStringLiteral("detail"), QString()},
        {QStringLiteral("single"), apps.size() == 1},
        {QStringLiteral("judging"), false},
        {QStringLiteral("repository"), QVariantMap{
             {QStringLiteral("url"), m_url},
             {QStringLiteral("host"), url.port() > 0 ? QStringLiteral("%1:%2").arg(url.host()).arg(url.port())
                                                     : url.host()}}},
        {QStringLiteral("apps"), QVariantList{}},
    };
    emit stateChanged();
    setProgress({});   // of the results it replaced

    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.whenReady([self, epoch]() {
        if (self && self->m_epoch == epoch) self->read();
    });
    return true;
}

void LinkInstallFlow::setPhase(const QString& phase, const QString& reason, const QString& detail)
{
    m_state.insert(QStringLiteral("phase"), phase);
    m_state.insert(QStringLiteral("reason"), reason);
    m_state.insert(QStringLiteral("detail"), detail);
    m_state.insert(QStringLiteral("canRetry"), phase == kUnreachable && mayPass(reason));
    emit stateChanged();
}

void LinkInstallFlow::setIdle()
{
    m_state = {{QStringLiteral("phase"), kIdle}};
    emit stateChanged();
    setProgress({});
}

void LinkInstallFlow::abortFetch()
{
    if (const auto abort = std::exchange(m_abortFetch, {})) abort();
}

void LinkInstallFlow::setProgress(const QVariantMap& progress)
{
    if (progress == m_progress) return;
    m_progress = progress;
    emit progressChanged();
}

void LinkInstallFlow::read()
{
    setPhase(kLoading);
    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    // A read may answer before fetch() returns: its abort is kept only while
    // it hasn't.
    auto answered = std::make_shared<bool>(false);
    auto abort = m_host.fetch(QUrl(m_url), kMaxDescriptorBytes,
                              [self, epoch, answered](bool ok, const QByteArray& body, const QString& reason,
                                                      const QString& detail) {
        *answered = true;
        if (!self || self->m_epoch != epoch) return;
        self->m_abortFetch = {};
        if (!ok) {
            self->setPhase(kUnreachable, reason, detail);
            return;
        }
        QVariantMap descriptor;
        if (!parseObject(body, &descriptor)) {
            self->setPhase(kInvalid, QStringLiteral("not_repository"));
            return;
        }
        // Other catalogues merged under this repository's URL: what installs
        // could come from any of them, so a link doesn't install from it yet.
        if (descriptor.contains(QStringLiteral("includesUrl"))) {
            self->setPhase(kInvalid, QStringLiteral("includes"));
            return;
        }
        // The index the downloader reads over https: the last https address
        // in `indexUrls`, else `indexUrl`.
        QString indexUrl = descriptor.value(QStringLiteral("indexUrl")).toString();
        const QVariant more = descriptor.value(QStringLiteral("indexUrls"));
        if (more.typeId() == QMetaType::QVariantList)
            for (const QVariant& u : more.toList())
                if (QUrl(u.toString()).scheme() == QLatin1String("https")) indexUrl = u.toString();
        if (indexUrl.isEmpty()) {
            self->setPhase(kInvalid, QStringLiteral("index_missing"));
            return;
        }
        if (!LinkUrl::repositoryUrlProblem(indexUrl).isEmpty()) {
            self->setPhase(kInvalid, QStringLiteral("index_address"));
            return;
        }
        self->readIndex(QUrl(indexUrl), descriptor);
    });
    if (!*answered) m_abortFetch = std::move(abort);
}

void LinkInstallFlow::readIndex(const QUrl& indexUrl, const QVariantMap& descriptor)
{
    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    auto answered = std::make_shared<bool>(false);
    auto abort = m_host.fetch(indexUrl, kMaxIndexBytes,
                              [self, epoch, descriptor, answered](bool ok, const QByteArray& body,
                                                                  const QString& reason, const QString& detail) {
        *answered = true;
        if (!self || self->m_epoch != epoch) return;
        self->m_abortFetch = {};
        if (!ok) {
            self->setPhase(kUnreachable, reason, detail);
            return;
        }
        QVariantMap index;
        if (!parseObject(body, &index)
            || index.value(QStringLiteral("packages")).typeId() != QMetaType::QVariantList) {
            self->setPhase(kInvalid, QStringLiteral("not_index"));
            return;
        }
        self->build(descriptor, index.value(QStringLiteral("packages")).toList());
    });
    if (!*answered) m_abortFetch = std::move(abort);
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
            // package_downloader has it, its catalogue and its settings under
            // the address it was given.
            m_repositoryUrl = repo.value(QStringLiteral("url")).toString();
            continue;
        }
        const QString otherName = repo.value(QStringLiteral("name")).toString().trimmed();
        const QString otherDisplay = repo.value(QStringLiteral("displayName")).toString().trimmed();
        if ((!name.isEmpty() && otherName.compare(name, Qt::CaseInsensitive) == 0)
            || (!displayName.isEmpty() && otherDisplay.compare(displayName, Qt::CaseInsensitive) == 0))
            sameNameAs = otherDisplay.isEmpty() ? otherName : otherDisplay;
    }

    // ── Every package it lists, and what each app would bring ───────────
    QHash<QString, QVariantList> releases;   // the index's entries of a package
    qsizetype listed = 0;
    for (const QVariant& p : packages) {
        const QVariantMap pkg = p.toMap();
        const QString pkgName = pkg.value(QStringLiteral("name")).toString();
        if (!LinkUrl::isValidAppName(pkgName) || releases.contains(pkgName)) continue;
        const QVariantList versions = pkg.value(QStringLiteral("versions")).toList();
        listed += versions.size();
        if (listed > linkplan::kMaxReleases) {
            setPhase(kUnreachable, QStringLiteral("too_large"));
            return;
        }
        if (!versions.isEmpty()) releases.insert(pkgName, versions);
    }
    // The gate plans with it too, over Basecamp's own catalogue: what is shown
    // here is what is checked there.
    linkplan::Planner planner(
        m_repositoryUrl, [&releases](const QString& n) { return releases.value(n); },
        [this](const QString& n) { return linkplan::Copy{m_host.installedVersion(n), {}}; });
    struct App {
        QVariantMap entry;     // the index's, of its best release
        QVariantMap manifest;
        QString shown;         // the name it is shown under
    };
    QHash<QString, App> appsByName;
    for (auto it = releases.cbegin(); it != releases.cend(); ++it) {
        const QVariantMap entry = planner.best(it.key());
        const QVariantMap manifest = entry.value(QStringLiteral("manifest")).toMap();
        if (manifest.value(QStringLiteral("type")).toString() != QLatin1String("ui_qml")) continue;
        const QString shown = shortText(manifest.value(QStringLiteral("display_name")), 64);
        appsByName.insert(it.key(), {entry, manifest, shown.isEmpty() ? it.key() : shown});
    }
    // Reading the versions alone was more than a link may ask for.
    if (planner.spent()) {
        setPhase(kUnreachable, QStringLiteral("too_large"));
        return;
    }
    const auto isApp = [&appsByName](const QString& n) { return appsByName.contains(n); };

    m_plans.clear();
    const auto appRow = [&](const QString& n) {
        const App app = appsByName.value(n);
        QString status = kAvailable;
        if (!m_host.installedVersion(n).isEmpty()) status = kInstalled;
        else if (noBuildForThisOs(app.manifest)) status = kNoBuild;
        // What installing it brings. Nothing is planned for one that can't be
        // installed from here.
        const linkplan::Plan plan = status == kAvailable ? planner.plan(n) : linkplan::Plan{};
        const qint64 size = app.entry.value(QStringLiteral("size")).toLongLong();
        qint64 download = size;
        QVariantList brings;
        for (const linkplan::Row& r : plan.rows) {
            if (r.name == n) continue;
            QVariantMap pkg{{key("name"), r.name}, {key("state"), stateName(r.state)}};
            if (!r.version.isEmpty()) pkg.insert(key("version"), shortText(r.version, 32));
            if (downloads(pkg)) pkg.insert(key("rootHash"), r.rootHash);
            if (r.state == linkplan::Row::State::Change) {
                pkg.insert(key("from"), shortText(r.from, 32));
                pkg.insert(key("action"), r.older ? QStringLiteral("downgrade") : QStringLiteral("upgrade"));
            }
            if (downloads(pkg)) {
                pkg.insert(key("size"), r.size);
                download += r.size;
            }
            brings << pkg;
        }
        QVariantMap row{
            {key("name"), n},
            {key("displayName"), app.shown},
            {key("version"), shortText(app.manifest.value(QStringLiteral("version")), 32)},
            {key("rootHash"), app.entry.value(QStringLiteral("rootHash")).toString()},
            {key("size"), size},
            {key("downloadSize"), download},
            {key("description"), shortText(app.manifest.value(QStringLiteral("description")), 400)},
            {key("homepage"), httpsAddress(app.manifest.value(QStringLiteral("homepage")))},
            {key("releasedAt"), shortText(app.entry.value(QStringLiteral("releasedAt")), 40)},
            {key("platforms"), platformsOf(app.manifest)},
            {key("packages"), brings},
            {key("optional"), plan.optional},
        };
        if (!plan.problem.isEmpty()) {
            // Not planned is not known: nothing to judge, and not offered (G2).
            status = kBlocked;
            row.insert(key("problem"), plan.problem);
            row.insert(key("blockedBy"), n);
        } else if (status == kAvailable) {
            // Judged by Basecamp below; until then it is not installable (G2).
            row.insert(key("trust"), QVariantMap{{key("pending"), true}});
            QVariantList judge;
            for (const QVariant& r : plan.resolved(m_repositoryUrl)) {
                QVariantMap release = r.toMap();
                release.insert(key("versions"), releases.value(release.value(QStringLiteral("name")).toString()));
                judge << release;
            }
            m_plans.insert(n, judge);
        }
        row.insert(key("status"), status);
        // Decoration: only an installed copy's own icon, never the index's.
        if (status == kInstalled) row.insert(key("iconSource"), m_host.installedIcon(n));
        return row;
    };
    const auto missing = [&](const QString& n) {
        return QVariantMap{{key("name"), n}, {key("displayName"), n},
                           {key("status"), releases.contains(n) ? kNotApp : kNotFound}};
    };

    const int appCount = int(appsByName.size());
    QStringList others;
    for (auto it = appsByName.cbegin(); it != appsByName.cend(); ++it)
        if (!m_requested.contains(it.key())) others << it.key();

    QVariantList rows;
    const bool single = m_requested.size() == 1;
    // What the link named first, in its order (one it can't have is seen
    // without scrolling), then, unless it named one, the rest by name, up to
    // kMaxListedApps apps in all: a repository may list thousands.
    int listedApps = 0;
    for (const QString& n : std::as_const(m_requested)) {
        rows.append(isApp(n) ? appRow(n) : missing(n));
        if (isApp(n)) ++listedApps;
    }
    if (!single) {
        // Sorted by what is shown before any row is built: building one reads
        // what is installed and plans what it brings.
        std::sort(others.begin(), others.end(), [&appsByName](const QString& a, const QString& b) {
            const int c = appsByName[a].shown.compare(appsByName[b].shown, Qt::CaseInsensitive);
            return c != 0 ? c < 0 : a < b;
        });
        for (const QString& n : std::as_const(others)) {
            if (listedApps >= kMaxListedApps) break;
            rows.append(appRow(n));
            ++listedApps;
        }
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
    repository.insert(key("appCount"), appCount);
    repository.insert(key("unlisted"), std::max(0, appCount - listedApps));
    m_state.insert(key("repository"), repository);
    m_state.insert(key("apps"), rows);

    // ── Basecamp's own trust check, for each app as it would install ────
    // Checked apps first: they are what a click would install.
    m_toJudge.clear();
    QStringList later;
    for (const QVariant& r : std::as_const(rows)) {
        const QVariantMap row = r.toMap();
        if (row.value(QStringLiteral("status")).toString() != kAvailable) continue;
        const QString app = row.value(QStringLiteral("name")).toString();
        (row.value(QStringLiteral("checked")).toBool() ? m_toJudge : later) << app;
    }
    m_toJudge << later;
    m_state.insert(key("judging"), !m_toJudge.isEmpty());
    setPhase(kReady);
    judgeNext();
}

void LinkInstallFlow::judgeNext()
{
    if (m_toJudge.isEmpty()) return;
    QVariantMap chunk;
    while (!m_toJudge.isEmpty() && chunk.size() < kJudgeChunk) {
        const QString app = m_toJudge.takeFirst();
        chunk.insert(app, m_plans.value(app));
    }
    const quint64 epoch = m_epoch;
    QPointer<LinkInstallFlow> self(this);
    m_host.judge(chunk, [self, epoch, asked = chunk.keys()](const QVariantMap& byApp) {
        if (!self || self->m_epoch != epoch) return;
        // An app the check said nothing about is judged Unknown below.
        QVariantMap answered;
        for (const QString& app : asked) answered.insert(app, byApp.value(app));
        self->judged(answered);
        self->judgeNext();
    });
}

void LinkInstallFlow::judged(const QVariantMap& byApp)
{
    QVariantList rows = m_state.value(QStringLiteral("apps")).toList();
    for (QVariant& r : rows) {
        QVariantMap row = r.toMap();
        const QString app = row.value(QStringLiteral("name")).toString();
        if (!byApp.contains(app)
            || !row.value(QStringLiteral("trust")).toMap().value(QStringLiteral("pending")).toBool())
            continue;
        QVariantMap summary = byApp.value(app).toMap();
        // What a click approves: this plan, with this verdict (G10).
        const QVariantList plan = summary.take(QStringLiteral("plan")).toList();
        m_shown.insert(app, QVariantMap{{key("plan"), plan}, {key("trust"), summary}});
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
        if (blockedBy.isEmpty() && (summary.value(QStringLiteral("blocked")).toBool() || plan.isEmpty()))
            blockedBy = app;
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
    m_state.insert(key("apps"), rows);
    m_state.insert(key("judging"), !m_toJudge.isEmpty());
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

    qInfo().noquote() << "LinkInstallFlow: confirmed" << m_repositoryUrl << "add:" << add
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
    }
    // A package several of them need comes with the first, as they install in
    // this order.
    for (const QString& n : std::as_const(names))
        for (const QVariant& p : rowByName(rows, n).value(QStringLiteral("packages")).toList()) {
            const QString package = p.toMap().value(QStringLiteral("name")).toString();
            if (downloads(p.toMap()) && !m_packageOwner.contains(package)) m_packageOwner.insert(package, n);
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
    ++m_epoch;
    setProgress({
        {key("step"), add || enable ? QStringLiteral("adding") : QStringLiteral("installing")},
        {key("hidden"), false},
        {key("repositoryOnly"), names.isEmpty()},
        {key("added"), add},
        {key("enabled"), enable},
        {key("repositoryError"), QString()},
        {key("repositoryErrorDetail"), QString()},
        {key("items"), items},
    });
    setPhase(kWorking);
    carryOut(names, add, enable);
    return true;
}

void LinkInstallFlow::carryOut(const QStringList& names, bool add, bool enable)
{
    QPointer<LinkInstallFlow> self(this);
    const QString url = m_repositoryUrl;
    const auto afterRepository = [self, names](bool ok, const QString& reason, const QString& detail) {
        if (!self) return;
        if (!ok) {
            QVariantMap progress = self->progress();
            progress.insert(key("repositoryError"),
                            reason == QLatin1String("timeout") ? reason : QStringLiteral("failed"));
            progress.insert(key("repositoryErrorDetail"), shortText(detail, 200));
            const QString why = progress.value(QStringLiteral("enabled")).toBool() ? QStringLiteral("not_enabled")
                                                                                   : QStringLiteral("repository");
            QVariantList items = progress.value(QStringLiteral("items")).toList();
            for (QVariant& v : items) {
                QVariantMap item = v.toMap();
                if (item.value(QStringLiteral("state")).toString() != kWaiting) continue;
                item.insert(key("state"), kFailed);
                item.insert(key("reason"), why);
                v = item;
            }
            progress.insert(key("items"), items);
            self->setProgress(progress);
            self->finish();
            return;
        }
        self->handOver(names);
    };
    if (add) m_host.addRepository(url, afterRepository);
    else if (enable) m_host.enableRepository(url, afterRepository);
    else afterRepository(true, {}, {});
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
    const QString url = m_repositoryUrl;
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
        // The click approves what the dialog showed of each, and only while
        // this batch runs (G10).
        QVariantMap shown;
        for (const QString& n : std::as_const(go)) shown.insert(n, self->m_shown.value(n));
        self->m_host.approve(url, shown);
        self->m_host.handOff(url, go, [self, url](bool ok, const QString& error, const QVariantList& results) {
            if (!self) return;
            self->m_host.revoke(url);
            self->batchEnded(ok, error, results);
        });
    });
}

void LinkInstallFlow::setInstalled(QVariantMap& item) const
{
    const QString name = item.value(QStringLiteral("name")).toString();
    item.insert(key("state"), kInstalled);
    item.insert(key("reason"), QString());
    item.insert(key("error"), QString());
    item.insert(key("fraction"), 1.0);
    item.insert(key("iconSource"), m_host.installedIcon(name));
    // Come with another app, it may be at the release that one needs.
    const QString version = m_host.installedVersion(name);
    if (!version.isEmpty()) item.insert(key("version"), shortText(version, 32));
}

void LinkInstallFlow::batchEnded(bool ok, const QString& error, const QVariantList& results)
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
            why = error.left(200);
            if (!m_host.installedVersion(n).isEmpty()) to = kInstalled;
        } else if (outcome == QLatin1String("installed") || outcome == QLatin1String("installed_already")) {
            // Already: it came with another app of the batch, or from
            // elsewhere since the dialog offered it.
            to = kInstalled;
        } else if (outcome == QLatin1String("cancelled")) {
            to = kSkipped;
            reason = QStringLiteral("cancelled");
        } else if (outcome == QLatin1String("not_listed") || outcome == QLatin1String("unavailable")) {
            reason = outcome;
        } else if (outcome == QLatin1String("failed")) {
            reason = QStringLiteral("error");
        } else {
            // No word about it: what is on disk says whether it installed.
            reason = QStringLiteral("unknown");
            if (!m_host.installedVersion(n).isEmpty()) to = kInstalled;
        }
        if (to == kInstalled) {
            setInstalled(item);
        } else {
            item.insert(key("state"), to);
            item.insert(key("reason"), reason);
            item.insert(key("error"), why);
        }
        v = item;
    }
    progress.insert(key("items"), items);
    setProgress(progress);
    finish();
}

void LinkInstallFlow::finish()
{
    QVariantMap progress = this->progress();
    progress.insert(key("step"), QString());
    setProgress(progress);
    if (!progress.value(QStringLiteral("hidden")).toBool()) {
        setPhase(kResults);
        return;
    }
    // Hidden: a notice says how it ended, and the flow is free for the next link.
    const QString repositoryError = progress.value(QStringLiteral("repositoryError")).toString();
    const bool repositoryOnly = progress.value(QStringLiteral("repositoryOnly")).toBool();
    int chosen = 0, installed = 0;
    QVariantList notInstalled;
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
        else notInstalled << QVariantMap{{key("name"), only}, {key("reason"), reason}};
    }
    const QVariantMap outcome{
        {key("ok"), repositoryError.isEmpty() && installed == chosen},
        {key("repository"), m_state.value(QStringLiteral("repository")).toMap().value(QStringLiteral("displayName"))},
        {key("repositoryOnly"), repositoryOnly},
        {key("enabled"), progress.value(QStringLiteral("enabled")).toBool()},
        {key("repositoryError"), repositoryError},
        {key("repositoryErrorDetail"), progress.value(QStringLiteral("repositoryErrorDetail"))},
        {key("chosen"), chosen},
        {key("installed"), installed},
        {key("notInstalled"), notInstalled},
        {key("only"), chosen == 1 ? only : QString()},
    };
    qInfo().noquote() << "LinkInstallFlow: ended while hidden:" << installed << "of" << chosen << "installed"
                      << (repositoryError.isEmpty() ? QString() : QStringLiteral("; the repository: ") + repositoryError);
    setIdle();
    emit ended(outcome);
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
    abortFetch();
    setIdle();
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
    // The results, or a dialog with nothing left to install.
    const QString phase = m_state.value(QStringLiteral("phase")).toString();
    if (phase == kResults || phase == kReady) cancel();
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
            setInstalled(item);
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
    if (!m_state.value(QStringLiteral("canRetry")).toBool()) return;
    ++m_epoch;
    abortFetch();
    read();
}
