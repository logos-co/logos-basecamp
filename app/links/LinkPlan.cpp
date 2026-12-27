#include "LinkPlan.h"

#include "LinkUrl.h"

#include <logos/semver.hpp>

#include <algorithm>
#include <optional>

namespace linkplan {

namespace {

QString text(const QVariantMap& m, const char* key) { return m.value(QLatin1String(key)).toString(); }

// A version that is just its three numbers, as nearly all are: read without
// the regular expression every other costs (kReadWork).
std::optional<logos::semver::version> plainVersion(const QString& version)
{
    uint64_t parts[3] = {};
    int at = 0, digits = 0;
    for (const QChar c : version) {
        if (c == QLatin1Char('.')) {
            if (digits == 0 || ++at > 2) return std::nullopt;
            digits = 0;
            continue;
        }
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return std::nullopt;
        if (digits > 0 && parts[at] == 0) return std::nullopt;   // 01
        if (++digits > 15) return std::nullopt;
        parts[at] = parts[at] * 10 + uint64_t(c.unicode() - '0');
    }
    if (at != 2 || digits == 0) return std::nullopt;
    return logos::semver::version(parts[0], parts[1], parts[2]);
}

// How many versions a range holds, at most: each is read when it is.
int versionsIn(const QString& range)
{
    int count = 0;
    bool in = false;
    for (const QChar c : range) {
        const bool between = c.isSpace() || c == QLatin1Char('|');
        if (!between && !in) ++count;
        in = !between;
    }
    return count;
}

} // namespace

const Row* Plan::row(const QString& name) const
{
    for (const Row& r : rows)
        if (r.name == name) return &r;
    return nullptr;
}

QVariantList Plan::resolved(const QString& repositoryUrl) const
{
    QVariantList out;
    for (const QString& name : order) {
        const Row* r = row(name);
        if (!r) continue;
        out << QVariantMap{{QStringLiteral("name"), r->name},
                           {QStringLiteral("version"), r->version},
                           {QStringLiteral("rootHash"), r->rootHash},
                           {QStringLiteral("repositoryUrl"), repositoryUrl}};
    }
    return out;
}

Planner::Planner(QString repositoryUrl, Releases releases, Installed installed)
    : m_repositoryUrl(std::move(repositoryUrl))
    , m_releases(std::move(releases))
    , m_installed(std::move(installed))
{
}

std::vector<Planner::Release>& Planner::releasesOf(const QString& name)
{
    const auto known = m_byName.find(name);
    if (known != m_byName.end()) return known->second;

    struct Ranked {
        Release release;
        std::optional<logos::semver::version> number;
        QString releasedAt;
    };
    std::vector<Ranked> ranked;
    const QVariantList listed = m_releases(name);
    for (const QVariant& v : listed) {
        if (ranked.size() >= size_t(kMaxReleases) || !spend(1)) break;
        const QVariantMap entry = v.toMap();
        const QVariantMap manifest = entry.value(QStringLiteral("manifest")).toMap();
        // Another package's release under this name, or one the download
        // source can't serve.
        if (manifest.contains(QStringLiteral("name")) && text(manifest, "name") != name) continue;
        if (!entry.value(QStringLiteral("sourceAvailable"), true).toBool()) continue;
        Ranked r;
        r.release.version = text(manifest, "version");
        // Reading a version is a regular expression's work: never on a text
        // of any length.
        if (r.release.version.size() > kMaxVersionChars) continue;
        r.release.entry = entry;
        r.release.rootHash = text(entry, "rootHash");
        r.release.signer = text(entry.value(QStringLiteral("signature")).toMap(), "did");
        r.releasedAt = text(entry, "releasedAt");
        ranked.push_back(std::move(r));
    }
    if (ranked.size() > 1) {
        for (Ranked& r : ranked) {
            r.number = plainVersion(r.release.version);
            if (r.number) continue;
            if (!spend(kReadWork)) break;
            r.number = logos::semver::parse_lenient(r.release.version.toStdString());
        }
        // package_downloader's order: SemVer precedence, one that is no
        // version below every one that is, then the latest released.
        std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
            if (a.number.has_value() != b.number.has_value()) return a.number.has_value();
            const int c = a.number ? logos::semver::compare(*a.number, *b.number)
                                   : a.release.version.compare(b.release.version);
            return c != 0 ? c > 0 : a.releasedAt > b.releasedAt;
        });
    }
    std::vector<Release>& releases = m_byName[name];
    // Not all read, not in order: which is the best isn't known.
    if (spent()) return releases;
    releases.reserve(ranked.size());
    for (Ranked& r : ranked) releases.push_back(std::move(r.release));
    return releases;
}

QVariantMap Planner::best(const QString& name)
{
    const std::vector<Release>& releases = releasesOf(name);
    return releases.empty() ? QVariantMap{} : releases.front().entry;
}

// What a release asks for. One entry that can't be read is a plan with a hole
// in it: the release can't be planned.
void Planner::read(Release& release)
{
    if (release.read) return;
    release.read = true;
    const QVariantMap manifest = release.entry.value(QStringLiteral("manifest")).toMap();
    const QVariantList listed = manifest.value(QStringLiteral("dependencies")).toList();
    if (listed.size() > kMaxDependencies) {
        release.problem = QStringLiteral("too_large");
        return;
    }
    if (!spend(int(listed.size()))) return;
    QSet<Need> seen;
    for (const QVariant& v : listed) {
        Need need;
        bool readable = true;
        if (v.typeId() == QMetaType::QVariantMap) {
            const QVariantMap m = v.toMap();
            need = {text(m, "name"), text(m, "version"), text(m, "signer"), text(m, "rootHash"),
                    text(m, "repositoryUrl")};
            // There, a signer names a key: anything else would pick a release
            // by something it isn't.
            readable = !m.contains(QStringLiteral("signer")) || need.signer.startsWith(QLatin1String("did:jwk:"));
        } else {
            readable = v.typeId() == QMetaType::QString;
            need.name = v.toString();
        }
        if (!readable || !LinkUrl::isValidAppName(need.name) || need.range.size() > kMaxVersionChars) {
            release.problem = QStringLiteral("unreadable");
            release.needs.clear();
            return;
        }
        if (seen.contains(need)) continue;
        seen.insert(need);
        release.needs << need;
    }
    for (const QVariant& v : manifest.value(QStringLiteral("optional_dependencies")).toList()) {
        const QString name = v.typeId() == QMetaType::QVariantMap ? text(v.toMap(), "name") : v.toString();
        if (LinkUrl::isValidAppName(name) && !release.optional.contains(name)) release.optional << name;
        if (release.optional.size() >= kMaxDependencies) break;
    }
}

bool Planner::inRange(const QString& version, const QString& range)
{
    if (!spend(1)) return false;
    if (range.isEmpty()) return true;
    if (version.size() > kMaxVersionChars) return false;
    const QPair<QString, QString> key{version, range};
    const auto known = m_inRange.constFind(key);
    if (known != m_inRange.constEnd()) return *known;
    if (!spend((1 + versionsIn(range)) * kReadWork)) return false;
    const bool in = logos::semver::satisfies(version.toStdString(), range.toStdString());
    m_inRange.insert(key, in);
    return in;
}

bool Planner::suits(const Release& release, const Need& need)
{
    if (!spend(1)) return false;
    if (!need.repositoryUrl.isEmpty() && need.repositoryUrl != m_repositoryUrl) return false;
    if (!need.rootHash.isEmpty() && need.rootHash != release.rootHash) return false;
    if (!need.signer.isEmpty() && need.signer != release.signer) return false;
    return inRange(release.version, need.range);
}

Plan Planner::plan(const QString& app)
{
    // Each pass that doesn't finish adds a need no pass had: they end, and
    // kMaxWork ends them sooner.
    QHash<QString, QSet<Need>> asked;
    Plan plan;
    while (!walk(app, asked, plan)) {}
    return plan;
}

bool Planner::walk(const QString& app, QHash<QString, QSet<Need>>& asked, Plan& plan)
{
    plan = {};
    const auto refuse = [&plan](const QString& problem) {
        plan = {};
        plan.problem = problem;
        return true;
    };
    std::vector<Release>& own = releasesOf(app);
    if (spent()) return refuse(QStringLiteral("too_much"));
    if (own.empty()) return refuse(QStringLiteral("not_listed"));

    QHash<QString, Placed> placed;
    QList<Release*> queue;
    const auto bring = [&](const QString& name, Row::State state, Release& release, const QString& from) {
        placed.insert(name, {plan.rows.size(), &release, {}});
        plan.rows << Row{name, state, release.version, release.rootHash,
                         release.entry.value(QStringLiteral("size")).toLongLong(), from};
        if (!from.isEmpty() && spend(2 * kReadWork))
            plan.rows.last().older =
                logos::semver::compare(release.version.toStdString(), from.left(kMaxVersionChars).toStdString()) < 0;
        queue << &release;
    };
    // Asked for whatever is on disk, at its best release: that replaces a copy
    // that is there.
    const QString there = m_installed(app).version;
    bring(app, there.isEmpty() ? Row::State::Install : Row::State::Change, own.front(), there);

    for (qsizetype head = 0; head < queue.size(); ++head) {
        Release& release = *queue.at(head);
        read(release);
        if (spent()) return refuse(QStringLiteral("too_much"));
        if (!release.problem.isEmpty()) return refuse(release.problem);
        if (head == 0) plan.optional = release.optional;
        for (const Need& need : std::as_const(release.needs)) {
            if (!spend(1)) return refuse(QStringLiteral("too_much"));
            if (need.name == app) continue;   // the app itself is what was asked for
            QSet<Need>& asks = asked[need.name];
            const bool fresh = !asks.contains(need);
            if (fresh) asks.insert(need);

            const auto at = placed.constFind(need.name);
            if (at != placed.constEnd()) {
                const bool holds = !fresh || (at->release ? suits(*at->release, need)
                                              : at->installed.isEmpty() || inRange(at->installed, need.range));
                if (holds) continue;
                if (spent()) return refuse(QStringLiteral("too_much"));
                return false;   // picked before this need was known
            }
            if (plan.rows.size() >= kMaxPackages) return refuse(QStringLiteral("too_large"));

            const Copy copy = m_installed(need.name);
            const bool installed = !copy.version.isEmpty();
            if (installed && std::all_of(asks.cbegin(), asks.cend(), [&](const Need& n) {
                    return inRange(copy.version, n.range);
                })) {
                placed.insert(need.name, {plan.rows.size(), nullptr, copy.version});
                plan.rows << Row{need.name, Row::State::Have, copy.version, copy.rootHash};
                continue;
            }
            std::vector<Release>& releases = releasesOf(need.name);
            const auto pick = std::find_if(releases.begin(), releases.end(), [&](const Release& r) {
                return std::all_of(asks.cbegin(), asks.cend(), [&](const Need& n) { return suits(r, n); });
            });
            if (spent()) return refuse(QStringLiteral("too_much"));
            if (pick == releases.end()) {
                placed.insert(need.name, {plan.rows.size(), nullptr, {}});
                plan.rows << Row{need.name, Row::State::Outside};
                continue;
            }
            bring(need.name, installed ? Row::State::Change : Row::State::Install, *pick, copy.version);
        }
    }

    // What a package needs before the package; a circle is broken where it
    // was entered.
    QSet<QString> entered;
    const std::function<void(const QString&)> emitWithNeeds = [&](const QString& name) {
        const auto at = placed.constFind(name);
        if (at == placed.constEnd() || !at->release || entered.contains(name)) return;
        entered.insert(name);
        for (const Need& need : at->release->needs) emitWithNeeds(need.name);
        plan.order << name;
    };
    emitWithNeeds(app);
    return true;
}

} // namespace linkplan
