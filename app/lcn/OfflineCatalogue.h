#pragma once
// Adding an offline catalogue to the session, and taking it out again [G1479]. A catalogue is a folder with `catalog.cbor` and a
// signed package for each app in `objects/`, named by its BLAKE3-256 (nix/catalogue). The person chooses it in the settings, and
// nothing else leads here: no start, update, attach, link, intent or app.
//
//   check()    copies the folder into the session and reads only the copy. Every package has to be signed with the one key that
//              this Basecamp was built with, and `lcn-pkg`, a program of its own, says so. Nothing of the session changes.
//   add()      what the person saw on the sheet: the packages into the local store, the key into the trust file for these
//              names, and the list into the Package Manager.
//   remove()   an empty list. What is installed stays, and the key stays trusted.
//
// The number of the list is the window's own, one above the last. The folder's is not signed, and a high one would shut out every
// later list. The Package Manager reads a new list only after logosd has said ok, so add() and remove() look whether it is in
// use, and otherwise go back to the one before, which is in use at once. If the new one is taken in the meantime, it stays.
//
// No widgets, and no thread of its own: each call can take a while, so none runs on the GUI thread.

#include "../utils/CatalogueKey.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace logos::lcn {

struct CatalogueEntry {
    QString package, version;
    QString storage;
    QByteArray object;
    bool provenance = false;   // it names a provenance object too
    bool operator==(const CatalogueEntry&) const = default;
};
// The Package Manager's `logos-core-nim.catalog.v1`.
struct CatalogueDocument {
    std::uint64_t number = 0;
    std::vector<CatalogueEntry> entries;
};
std::optional<CatalogueDocument> readCatalogueDocument(const QByteArray& bytes, QString* why = nullptr);
QByteArray emptyCatalogueDocument(std::uint64_t number);

// Which list the Package Manager is to use: the three fields of logosd's `reload-package-catalog`.
struct CataloguePin {
    QString storage;
    QByteArray object, digest;
    bool operator==(const CataloguePin&) const = default;
};

struct ChildAnswer {
    bool ended = false;   // by itself, within the time and the output that it had
    int exit = -1;
    QByteArray out, err;
    QString failure;      // why it did not end so
};
// Runs a program to its end with no input, nothing of this one's environment and a bound on time and output.
ChildAnswer runBounded(const QString& program, const QStringList& args, const QString& folder, int timeoutMs, qint64 mostBytes);
// Basecamp's own `lcn-pkg`, which stands beside logosctl; empty when this package has none. Never one from PATH.
QString lcnPkgBeside(const QString& folder);

struct CatalogueOps {
    std::function<ChildAnswer(const QStringList& args, const QString& folder)> lcnPkg;   // empty where this package has none
    std::function<bool(const std::vector<std::uint8_t>& trustCbor, QString* err)> reloadTrust;
    std::function<bool(const CataloguePin& pin, QString* err)> reloadCatalog;
    // What the Package Manager offers now, each as "name version"; nullopt when it has no list in use.
    std::function<std::optional<QStringList>(QString* err)> listed;
    std::function<void(int ms)> pause;
};

struct CatalogueLimits {
    qint64 documentBytes = qint64{4} << 20;    // the Package Manager's own
    qint64 packageBytes = qint64{1} << 30;     // the same
    qint64 allBytes = qint64{4} << 30;
    int packages = 256;
    int lookMs = 20'000;                       // for a new list to be in use
};

// What the sheet shows, and what add() then writes.
struct CatalogueOffer {
    struct App {
        QString package, version;
        QString before;    // the version that the list has now, when it is another one
        QString object;    // 64 hex digits
    };
    logos::catalogue::Key key;
    QString fingerprint;   // computed from the key
    std::vector<App> apps;
    QStringList leaving;   // in the list now, and not after this
    std::uint64_t number = 0;
    QString document;      // the object of the new list
    CataloguePin before;
};

struct CatalogueCheck {
    std::optional<CatalogueOffer> offer;
    bool same = false;     // it is there already, and nothing would be written
    QString refusal;       // in words, when there is neither
};
struct CatalogueOutcome {
    bool ok = false;
    QString message;       // in words, when it is not
};

struct CatalogueState {
    enum class Kind {
        Nowhere,    // this session has no place for one
        Empty,      // no app is in the list
        InUse,
        NotInUse,   // there is one, and the Package Manager does not use it
    };
    Kind kind = Kind::Nowhere;
    QStringList apps;   // "name version"
};

class OfflineCatalogue {
public:
    // `reserved`: names that no app may have (InstallTrust.h).
    OfflineCatalogue(QString sessionDir, QString pmStateDir, QStringList reserved, CatalogueOps ops,
                     logos::catalogue::Key key = logos::catalogue::builtInKey(), CatalogueLimits limits = {});

    CatalogueState state() const;
    CatalogueCheck check(const QString& folder);
    CatalogueOutcome add(const CatalogueOffer& offer);
    CatalogueOutcome remove();
    // The copy that check() made: the person said no, or an earlier window ended before the answer.
    void dropCopy();
    // The command that ends the trust in the key. The window has none: a node takes such a change only while it does not run.
    QString takeKeyOut() const;

private:
    struct Now;
    struct Kept;
    std::optional<Kept> kept() const;
    std::optional<Now> read(QString* why) const;
    QStringList placedByUs() const;
    bool notePlaced(const QStringList& objects) const;
    bool place(const QString& store, const QString& object, QStringList* put, QString* why) const;
    CatalogueOutcome use(const Now& now, const QString& document, const QStringList& expected, const QStringList& keep,
                         const QStringList& ours, const QStringList& put);
    bool waitFor(const std::function<bool(const QStringList&)>& fits, QString* err) const;

    QString m_session, m_pmState;
    QStringList m_reserved;
    CatalogueOps m_ops;
    logos::catalogue::Key m_key;
    CatalogueLimits m_limits;
};

}  // namespace logos::lcn
