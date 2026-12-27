#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <unordered_map>
#include <vector>

// ── What an app brings from one repository ──────────────────────────────────
//
// The one resolver behind a link's install (#626): the link dialog plans with
// it over the index it read, and the install gate plans with it again over
// Basecamp's own catalogue of that repository, so the two can't disagree about
// the same releases. (package_downloader's resolver reads only repositories
// already added, and a link adds none before the person's click.)
//
// Its rules are package_downloader's: a release counts for a package when its
// manifest names it and it can be downloaded; the best is the highest by
// SemVer, then the latest released; a dependency is a name or {name, version
// (a range), signer, rootHash}; an installed copy in range is kept. Beyond
// them: every package comes from the one repository, at one release that suits
// everything in the plan that needs it, and nothing optional is taken.
//
// The index is a stranger's, and planning runs on the GUI thread before any
// click: what one Planner does is bounded, whatever the index says (G1, G12).
namespace linkplan {

// Releases a repository's index may list, all packages together.
inline constexpr int kMaxReleases = 10000;
// Dependencies one release may list.
inline constexpr int kMaxDependencies = 64;
// Packages one app may bring, itself included.
inline constexpr int kMaxPackages = 100;
// A version or a range longer than this is not read.
inline constexpr int kMaxVersionChars = 128;
// All of one Planner's work, in units of about a microsecond: looking at one
// thing (a release, a need of one) counts 1, reading one version kReadWork. A
// range holds many versions, and reading it reads each. Past it, nothing more
// is planned.
inline constexpr int kReadWork = 250;
inline constexpr int kMaxWork = 300000;

// An installed package's; an empty version when it isn't installed.
struct Copy {
    QString version;
    QString rootHash;
};

struct Row {
    enum class State {
        Install,   // not installed; this release comes
        Have,      // installed, and it suits
        Change,    // installed at `from`, which doesn't suit, or is the app asked for;
                   // this release would replace it
        Outside,   // the repository has no release that suits, nor is one installed
    };
    QString name;
    State state = State::Outside;
    QString version;    // of the release, or of the installed copy (Have)
    QString rootHash;
    qint64 size = 0;    // Install and Change
    QString from;       // Change: the installed version
    bool older = false; // Change: this release is older than that
};

struct Plan {
    // Why there is no plan, or "":
    //   "not_listed"  the repository has no release of the app
    //   "unreadable"  a release lists a dependency that can't be read
    //   "too_large"   it needs more packages than the bounds allow
    //   "too_much"    the repository, up to here, took all of kMaxWork: that
    //                 says nothing about this app
    QString problem;
    // The app, then what it needs, nearest first.
    QList<Row> rows;
    // What would be downloaded (Install, Change), in the order it installs:
    // what a package needs before the package.
    QStringList order;
    // Names it can also use, and works without. Not in `rows`.
    QStringList optional;

    const Row* row(const QString& name) const;
    // `order`'s rows as the resolver gives them: {name, version, rootHash,
    // repositoryUrl}, for logos::trust::judgePlan().
    QVariantList resolved(const QString& repositoryUrl) const;
};

class Planner {
public:
    // The releases the repository lists of a package, as its index has them
    // ({manifest, rootHash, releasedAt, signature, size, ...}).
    using Releases = std::function<QVariantList(const QString& name)>;
    using Installed = std::function<Copy(const QString& name)>;

    Planner(QString repositoryUrl, Releases releases, Installed installed);

    // The best release of `name`, as the index has it; {} if none, or once
    // spent().
    QVariantMap best(const QString& name);
    Plan plan(const QString& app);
    // The work done, and whether that is all this Planner does (kMaxWork).
    int work() const { return m_work; }
    bool spent() const { return m_work > kMaxWork; }

private:
    // What one release asks of another package.
    struct Need {
        QString name, range, signer, rootHash, repositoryUrl;
        friend bool operator==(const Need& a, const Need& b)
        {
            return a.name == b.name && a.range == b.range && a.signer == b.signer && a.rootHash == b.rootHash
                   && a.repositoryUrl == b.repositoryUrl;
        }
        friend size_t qHash(const Need& n, size_t seed = 0)
        {
            return qHashMulti(seed, n.name, n.range, n.signer, n.rootHash, n.repositoryUrl);
        }
    };
    struct Release {
        QVariantMap entry;
        QString version, rootHash, signer;
        // Read on first use, once.
        bool read = false;
        QString problem;
        QList<Need> needs;
        QStringList optional;
    };
    // A package's place in a plan being made.
    struct Placed {
        qsizetype row = 0;
        const Release* release = nullptr;   // Install, Change
        QString installed;                  // Have
    };

    std::vector<Release>& releasesOf(const QString& name);
    void read(Release& release);
    bool inRange(const QString& version, const QString& range);
    bool suits(const Release& release, const Need& need);
    // One pass; false when a need ruled out a release already picked, and
    // `asked` now holds it: another pass picks with it.
    bool walk(const QString& app, QHash<QString, QSet<Need>>& asked, Plan& plan);
    // Asked before the work is done: false is not to do it.
    bool spend(int work) { return !spent() && (m_work += work) <= kMaxWork; }

    const QString m_repositoryUrl;
    const Releases m_releases;
    const Installed m_installed;
    std::unordered_map<QString, std::vector<Release>> m_byName;   // best first
    QHash<QPair<QString, QString>, bool> m_inRange;               // {version, range}
    int m_work = 0;
};

} // namespace linkplan
