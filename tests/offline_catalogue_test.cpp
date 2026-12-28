// srcdeps: lcn/OfflineCatalogue.cpp utils/CatalogueKey.cpp utils/PublisherKeyring.cpp utils/InstallTrust.cpp utils/BuiltInApps.cpp utils/InstalledPlacement.cpp
// libdeps: basecamp_installer_trust
//
// Adding an offline catalogue to a session [G1479]: what it refuses, each before anything of the session changes, what it writes, and
// that a session whose node does not take the new list has the old one again.

#include "offline_catalogue_fixture.h"

#include "lcn/PackagePages.h"

#include <QStorageInfo>
#include <QtTest>

#include <limits>

#if !defined(Q_OS_WIN)
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif

using namespace catalogue_fixture;
using logos::lcn::CatalogueCheck;
using logos::lcn::CatalogueState;
using logos::lcn::runBounded;

class OfflineCatalogueTest : public QObject {
    Q_OBJECT

    // Refused, with `says` in the reason, and the session is as it was.
    static void refused(Session& s, const QString& folder, const QString& says) {
        const auto before = s.all();
        const CatalogueCheck c = s.catalogue()->check(folder);
        QVERIFY2(!c.offer && !c.same, qPrintable(c.refusal));
        QVERIFY2(c.refusal.contains(says), qPrintable(c.refusal));
        QCOMPARE(s.all(), before);
        QVERIFY(s.copyIsGone());
        QVERIFY(!s.calls.contains(QStringLiteral("trust")) && !s.calls.contains(QStringLiteral("list")));
    }
    static void added(Session& s, const QString& folder) {
        const auto c = s.catalogue();
        const CatalogueCheck checked = c->check(folder);
        QVERIFY2(checked.offer.has_value(), qPrintable(checked.refusal));
        const auto outcome = c->add(*checked.offer);
        QVERIFY2(outcome.ok, qPrintable(outcome.message));
    }

private slots:
    // The Package Manager's list, page by page, and an answer that is an error.
    void everyPageAndTheError()
    {
        QStringList asked;
        QString why;
        const auto two = logos::lcn::everyPackage([&asked](const QVariantMap& request, QString*) {
            asked << request.value(QStringLiteral("cursor")).toString();
            return asked.size() == 1 ? QVariantMap{{QStringLiteral("packages"), QVariantList{1, 2}}, {QStringLiteral("next_cursor"), QStringLiteral("p2")}}
                                     : QVariantMap{{QStringLiteral("packages"), QVariantList{3}}};
        }, &why);
        QCOMPARE(two, (QVariantList{1, 2, 3}));
        QCOMPARE(asked, (QStringList{QString(), QStringLiteral("p2")}));
        QVERIFY(why.isEmpty());

        const QVariantMap error{{QStringLiteral("code"), QStringLiteral("package-unavailable")}, {QStringLiteral("message"), QStringLiteral("no catalog is in use")}};
        QVERIFY(logos::lcn::everyPackage([&error](const QVariantMap&, QString*) { return QVariantMap{{QStringLiteral("error"), error}}; }, &why).isEmpty());
        QCOMPARE(why, QStringLiteral("package-unavailable: no catalog is in use"));
        why.clear();
        QVERIFY(logos::lcn::everyPackage([](const QVariantMap&, QString*) { return QVariantMap{}; }, &why).isEmpty() && !why.isEmpty());
        why.clear();
        int times = 0;
        const auto again = [&times](const QVariantMap&, QString*) {
            ++times;
            return QVariantMap{{QStringLiteral("packages"), QVariantList{1}}, {QStringLiteral("next_cursor"), QStringLiteral("p")}};
        };
        QVERIFY(logos::lcn::everyPackage(again, &why).isEmpty());
        QCOMPARE(why, QStringLiteral("the Package Manager's list does not end"));
        QCOMPARE(times, 2);   // the page that leads to itself is not asked for again
    }

    void aGoodFolder()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0"), QStringLiteral("wallet_ui 0.2.0")}, 9);
        const auto before = s.all();
        const auto c = s.catalogue();
        const CatalogueCheck checked = c->check(folder);
        QVERIFY2(checked.offer.has_value(), qPrintable(checked.refusal));
        QCOMPARE(s.all(), before);   // nothing before the person's yes
        QCOMPARE(checked.offer->apps.size(), std::size_t{2});
        QCOMPARE(checked.offer->apps[0].package, QStringLiteral("chat_ui"));
        QCOMPARE(checked.offer->fingerprint, logos::trust::fingerprintOfKey(s.key.publicKey));
        QCOMPARE(checked.offer->number, std::uint64_t{2});   // one more than the session's, whatever the folder says

        const auto outcome = c->add(*checked.offer);
        QVERIFY2(outcome.ok, qPrintable(outcome.message));
        QVERIFY(s.inUse);
        QCOMPARE(s.kept().number, std::uint64_t{2});
        QCOMPARE(s.trustedNames(), QStringList({QStringLiteral("chat_ui"), QStringLiteral("wallet_ui")}));
        QVERIFY(s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.0.0")).toHex())));
        QVERIFY(s.copyIsGone());
        for (const QString& f : s.stored()) QCOMPARE(f.size(), 64);   // no temporary name is left
        const CatalogueState state = c->state();
        QCOMPARE(state.kind, CatalogueState::Kind::InUse);
        QCOMPARE(state.apps, QStringList({QStringLiteral("chat_ui 1.0.0"), QStringLiteral("wallet_ui 0.2.0")}));
        // The publisher before the list: what the new list offers can be installed from its first moment.
        QCOMPARE(s.calls.mid(s.calls.size() - 2), QStringList({QStringLiteral("trust"), QStringLiteral("list")}));
    }

    void aSessionBeginsEmpty()
    {
        Session s;
        QCOMPARE(s.catalogue()->state().kind, CatalogueState::Kind::Empty);
        QFile::remove(s.dir + QStringLiteral("/daemon-config.cbor"));
        QCOMPARE(s.catalogue()->state().kind, CatalogueState::Kind::Nowhere);
    }

    void noCatalogueInTheFolder()
    {
        Session s;
        QDir().mkpath(s.root + QStringLiteral("/other"));
        refused(s, s.root + QStringLiteral("/other"), QStringLiteral("no offline catalogue in this folder"));
        refused(s, QString(), QStringLiteral("no offline catalogue in this folder"));
        write(s.root + QStringLiteral("/other/catalog.cbor"), "no list");
        refused(s, s.root + QStringLiteral("/other"), QStringLiteral("cannot be read"));
        refused(s, s.folder(QStringLiteral("none"), {}), QStringLiteral("is empty"));
    }

    void aChangedObject()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        const QByteArray object = Session::objectOf(QStringLiteral("chat_ui 1.0.0"));
        write(Session::objectAt(folder, object), "chat_ui 1.0.0 something else");
        refused(s, folder, QStringLiteral("objects/%1 is damaged or was changed").arg(QString::fromLatin1(object.toHex())));
    }

    void aMissingObject()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        const QByteArray object = Session::objectOf(QStringLiteral("chat_ui 1.0.0"));
        QFile::remove(Session::objectAt(folder, object));
        refused(s, folder, QStringLiteral("objects/%1 is missing").arg(QString::fromLatin1(object.toHex())));
    }

    void anotherKey()
    {
        Session s;
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}, 1, 0x22), QStringLiteral("\"chat_ui\" is not signed with the key"));
        // One of several is enough.
        Session t;
        const QString mixed = t.folder(QStringLiteral("mixed"), {QStringLiteral("chat_ui 1.0.0")});
        const QByteArray foreign = "wallet_ui 1.0.0 " + keyHex(0x22).toUtf8();
        write(Session::objectAt(mixed, digest(foreign)), foreign);
        write(mixed + QStringLiteral("/catalog.cbor"),
              document(1, {{QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), Session::objectOf(QStringLiteral("chat_ui 1.0.0"))},
                           {QStringLiteral("wallet_ui"), QStringLiteral("1.0.0"), digest(foreign)}}));
        refused(t, mixed, QStringLiteral("\"wallet_ui\" is not signed"));
    }

    void anOlderFolder()
    {
        Session s;
        added(s, s.folder(QStringLiteral("new"), {QStringLiteral("chat_ui 1.10.0")}));
        s.calls.clear();
        refused(s, s.folder(QStringLiteral("old"), {QStringLiteral("chat_ui 1.9.0"), QStringLiteral("wallet_ui 2.0.0")}, 99),
                QStringLiteral("older than the one you have"));
    }

    void aNewerFolderReplacesTheList()
    {
        Session s;
        added(s, s.folder(QStringLiteral("a"), {QStringLiteral("chat_ui 1.9.0"), QStringLiteral("mail_ui 1.0.0")}));
        const QString foreign = s.store + QLatin1Char('/') + QString(64, QLatin1Char('a'));
        write(foreign, "somebody else's");
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("b"), {QStringLiteral("chat_ui 1.10.0"), QStringLiteral("wallet_ui 1.0.0")}));
        QVERIFY2(checked.offer.has_value(), qPrintable(checked.refusal));
        QCOMPARE(checked.offer->apps[0].before, QStringLiteral("1.9.0"));
        QCOMPARE(checked.offer->apps[1].before, QString());
        QCOMPARE(checked.offer->leaving, QStringList{QStringLiteral("mail_ui")});
        QVERIFY(c->add(*checked.offer).ok);
        // What this put there and the new list does not need is gone, and nothing else.
        QVERIFY(!s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("mail_ui 1.0.0")).toHex())));
        QVERIFY(!s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.9.0")).toHex())));
        QVERIFY(s.stored().contains(QString(64, QLatin1Char('a'))));
        QVERIFY(s.stored().contains(QString::fromLatin1(digest(document(1, {})).toHex())));   // the session's first list is not ours
        // The publisher is trusted for what it was trusted for, too.
        QCOMPARE(s.trustedNames(), QStringList({QStringLiteral("chat_ui"), QStringLiteral("mail_ui"), QStringLiteral("wallet_ui")}));
    }

    void aVeryHighNumber()
    {
        Session s;
        added(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}, std::numeric_limits<std::uint64_t>::max()));
        QCOMPARE(s.kept().number, std::uint64_t{2});
        added(s, s.folder(QStringLiteral("next"), {QStringLiteral("chat_ui 1.0.1")}, 1));   // and the next one still fits
        QCOMPARE(s.kept().number, std::uint64_t{3});
    }

    void aSessionAtTheHighestNumber()
    {
        Session s;
        const QByteArray last = document(std::numeric_limits<std::uint64_t>::max(), {});
        write(s.store + QLatin1Char('/') + QString::fromLatin1(digest(last).toHex()), last);
        s.pinTo({QStringLiteral("local"), digest(last), digest(last)});
        s.take();
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), QStringLiteral("highest number"));
        QVERIFY(!s.catalogue()->remove().ok);
    }

    void anEntryThatPointsOutside()
    {
        const Package good{QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), Session::objectOf(QStringLiteral("chat_ui 1.0.0"))};
        for (int i = 0; i < 3; ++i) {
            Session s;
            const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
            Package p = good;
            if (i == 0) p.storage = QStringLiteral("https");
            if (i == 1) p.object = "https://example.org/chat_ui.lgx";
            if (i == 2) p.provenance = true;
            write(folder + QStringLiteral("/catalog.cbor"), document(1, {p}));
            refused(s, folder, QStringLiteral("does not lead to a file in its folder"));
        }
#if !defined(Q_OS_WIN)
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        const QString object = Session::objectAt(folder, good.object), outside = s.root + QStringLiteral("/outside");
        QVERIFY(QFile::rename(object, outside) && QFile::link(outside, object));
        refused(s, folder, QStringLiteral("is a link or something else that is not a file"));
        QVERIFY(QFile::remove(object) && QFile::rename(outside, object));
        QVERIFY(QFile::rename(folder + QStringLiteral("/objects"), outside) && QFile::link(outside, folder + QStringLiteral("/objects")));
        refused(s, folder, QStringLiteral("is a link"));
#endif
    }

    void aListThatSaysSomethingElseThanThePackages()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        write(folder + QStringLiteral("/catalog.cbor"),
              document(1, {{QStringLiteral("chat_ui"), QStringLiteral("2.0.0"), Session::objectOf(QStringLiteral("chat_ui 1.0.0"))}}));
        refused(s, folder, QStringLiteral("do not agree"));
        write(folder + QStringLiteral("/catalog.cbor"),
              document(1, {{QStringLiteral("bank_ui"), QStringLiteral("1.0.0"), Session::objectOf(QStringLiteral("chat_ui 1.0.0"))}}));
        refused(s, folder, QStringLiteral("do not agree"));
    }

    void aNameOfBasecampItself()
    {
        Session s;
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("App_Manager_UI 9.0.0")}), QStringLiteral("a part of Logos Basecamp"));
    }

    void tooMuch()
    {
        Session s;
        logos::lcn::CatalogueLimits limits;
        limits.packageBytes = 20;
        const auto small = std::make_shared<logos::lcn::OfflineCatalogue>(s.dir, s.pm, QStringList{}, s.ops(), s.key, limits);
        const auto before = s.all();
        QVERIFY(small->check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")})).refusal.contains(QStringLiteral("is too large")));
        limits = {};
        limits.packages = 1;
        const auto one = std::make_shared<logos::lcn::OfflineCatalogue>(s.dir, s.pm, QStringList{}, s.ops(), s.key, limits);
        QVERIFY(one->check(s.folder(QStringLiteral("two"), {QStringLiteral("a_ui 1.0.0"), QStringLiteral("b_ui 1.0.0")})).refusal.contains(QStringLiteral("2 packages")));
        QCOMPARE(s.all(), before);
        QVERIFY(s.copyIsGone());
    }

    void aReaderThatFails()
    {
        for (const char* step : {"catalog-from", "verify"}) {
            Session s;
            ChildAnswer a;
            a.failure = QStringLiteral("it did not end within 120 s");
            s.readerSays[QString::fromLatin1(step)] = a;
            refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), a.failure);
            a.failure.clear();
            a.ended = true;
            a.exit = 0;
            a.out = "something else";
            s.readerSays[QString::fromLatin1(step)] = a;
            refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), QStringLiteral("not"));
        }
    }

    // Before anything is copied, which can take a while.
    void aPackageWithoutTheReader()
    {
        Session s;
        auto ops = s.ops();
        ops.lcnPkg = {};
        const auto before = s.all();
        logos::lcn::OfflineCatalogue c(s.dir, s.pm, {}, ops, s.key);
        const auto checked = c.check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        QVERIFY(!checked.offer && !checked.same);
        QVERIFY2(checked.refusal.contains(QStringLiteral("comes without lcn-pkg")), qPrintable(checked.refusal));
        QCOMPARE(s.all(), before);
        QVERIFY(!QFileInfo::exists(s.dir + QStringLiteral("/offline-catalogue")));
    }

    // It can quote what the folder says.
    void theReadersWordsAreShownPlainly()
    {
        Session s;
        ChildAnswer a;
        a.ended = true;
        a.exit = 1;
        a.err = QStringLiteral("lcn-pkg: no package \u202Eevil\u2066 name\u200F\n\x1b[31mred").toUtf8();
        s.readerSays[QStringLiteral("catalog-from")] = a;
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), QStringLiteral(": no package evil name [31mred"));
    }

    void aStoreOnAnotherDisk()
    {
        const QString other = QStringLiteral("/dev/shm");
        if (!QFileInfo(other).isWritable() || QStorageInfo(other).rootPath() == QStorageInfo(QDir::tempPath()).rootPath()) QSKIP("there is no other disk");
        QTemporaryDir disk(other + QStringLiteral("/basecamp-store-XXXXXX"));
        Session s;
        for (const QString& f : s.stored()) QVERIFY(QFile::copy(s.store + QLatin1Char('/') + f, disk.filePath(f)));
        s.store = QDir(disk.path()).canonicalPath();
        s.pinTo(s.pin());
        added(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        QVERIFY(s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.0.0")).toHex())));
        for (const QString& f : s.stored()) QCOMPARE(QString::fromLatin1(digest(read(s.store + QLatin1Char('/') + f)).toHex()), f);
    }

    // logosd says ok before the Package Manager has read the list.
    void coreRefusesTheListAfterThePin()
    {
        Session s;
        added(s, s.folder(QStringLiteral("a"), {QStringLiteral("chat_ui 1.0.0")}));
        const auto pin = s.pin();
        const QStringList stored = s.stored();
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("b"), {QStringLiteral("chat_ui 1.1.0"), QStringLiteral("wallet_ui 1.0.0")}));
        QVERIFY(checked.offer.has_value());
        s.refuseLists = 1;
        const auto outcome = c->add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("no catalog is in use")), qPrintable(outcome.message));
        QVERIFY2(outcome.message.contains(QStringLiteral("Your list of apps is as it was before. The publisher stays trusted")), qPrintable(outcome.message));
        QVERIFY(s.pin() == pin);
        QVERIFY(s.inUse);
        QCOMPARE(s.stored(), stored);
        QCOMPARE(c->state().apps, QStringList{QStringLiteral("chat_ui 1.0.0")});
        // And the same folder can be added later.
        added(s, s.folder(QStringLiteral("b"), {QStringLiteral("chat_ui 1.1.0"), QStringLiteral("wallet_ui 1.0.0")}));
    }

    void logosdRefusesTheList()
    {
        Session s;
        const auto before = s.all().mid(0, 1);
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        s.catalogError = QStringLiteral("conflict: daemon-config.cbor modified on disk since logosd started or last saved it");
        const auto outcome = c->add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("Quit Logos Basecamp, start it again")), qPrintable(outcome.message));
        QCOMPARE(s.all().mid(0, 1), before);
        QCOMPARE(s.stored().size(), 1);
    }

    void theOldListCannotBeBroughtBack()
    {
        Session s;
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        s.refuseLists = 1;
        QFile::remove(s.pm + QStringLiteral("/catalog.kept"));   // else the old one is in use at once
        const auto again = s.catalogue()->check(s.root + QStringLiteral("/cat"));
        QVERIFY2(again.offer.has_value(), qPrintable(again.refusal));
        auto ops = s.ops();
        const auto pinned = ops.reloadCatalog;
        int n = 0;
        ops.reloadCatalog = [&](const CataloguePin& p, QString* err) {
            if (++n == 1) return pinned(p, err);
            *err = QStringLiteral("logosd went away");
            return false;
        };
        logos::lcn::CatalogueLimits limits;
        limits.lookMs = 0;
        logos::lcn::OfflineCatalogue broken(s.dir, s.pm, {}, ops, s.key, limits);
        const auto outcome = broken.add(*again.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("could not be brought back either. Logos Core did not do it: logosd went away.")), qPrintable(outcome.message));
        QVERIFY(s.stored().size() > 1);   // what the pin leads to stays
    }

    // The Package Manager takes the list when the window does not wait for it any more: as the wait ends (0), while the window goes
    // back (1), and the same with a logosd that does not go back (2). Core then has no use for the old list, whose number is lower.
    void aListThatIsTakenLate_data()
    {
        QTest::addColumn<int>("when");
        QTest::newRow("as the wait ends") << 0;
        QTest::newRow("while the window goes back") << 1;
        QTest::newRow("and going back failed") << 2;
    }
    void aListThatIsTakenLate()
    {
        QFETCH(int, when);
        Session s;
        added(s, s.folder(QStringLiteral("a"), {QStringLiteral("chat_ui 1.0.0")}));
        const QString folder = s.folder(QStringLiteral("b"), {QStringLiteral("chat_ui 1.1.0"), QStringLiteral("wallet_ui 1.0.0")});
        const auto checked = s.catalogue()->check(folder);
        QVERIFY2(checked.offer.has_value(), qPrintable(checked.refusal));
        s.refuseLists = 1;   // not yet
        auto ops = s.ops();
        const auto listed = ops.listed;
        const auto pinned = ops.reloadCatalog;
        int pins = 0;
        ops.listed = [&](QString* err) {
            const auto answer = listed(err);
            if (when == 0 && !answer) s.take();
            return answer;
        };
        ops.reloadCatalog = [&](const CataloguePin& pin, QString* err) {
            if (++pins == 2) {
                s.take();
                if (when == 2) {
                    *err = QStringLiteral("logosd is busy");
                    return false;
                }
            }
            return pinned(pin, err);
        };
        logos::lcn::CatalogueLimits limits;
        limits.lookMs = 0;
        logos::lcn::OfflineCatalogue c(s.dir, s.pm, {}, ops, s.key, limits);
        const auto outcome = c.add(*checked.offer);
        QVERIFY2(outcome.ok, qPrintable(outcome.message));
        QCOMPARE(pins, when == 0 ? 1 : when == 1 ? 3 : 2);
        QVERIFY(s.inUse);
        QCOMPARE(QString::fromLatin1(s.pin().object.toHex()), checked.offer->document);
        QCOMPARE(c.state().kind, CatalogueState::Kind::InUse);
        QCOMPARE(c.state().apps, QStringList({QStringLiteral("chat_ui 1.1.0"), QStringLiteral("wallet_ui 1.0.0")}));
        for (const auto& app : checked.offer->apps) QVERIFY(s.stored().contains(app.object));
        QVERIFY(!s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.0.0")).toHex())));
        QVERIFY(s.copyIsGone());
        QVERIFY(s.catalogue()->check(folder).same);
    }

    // And where logosd does not take it back a second time, trying once more helps, which is what the window says.
    void aLateListThatIsNotPinnedAgain()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("a"), {QStringLiteral("chat_ui 1.0.0")});
        const auto checked = s.catalogue()->check(folder);
        s.refuseLists = 1;
        auto ops = s.ops();
        const auto pinned = ops.reloadCatalog;
        int pins = 0;
        ops.reloadCatalog = [&](const CataloguePin& pin, QString* err) {
            if (++pins == 2) s.take();
            if (pins < 3) return pinned(pin, err);
            *err = QStringLiteral("logosd went away");
            return false;
        };
        logos::lcn::CatalogueLimits limits;
        limits.lookMs = 0;
        logos::lcn::OfflineCatalogue c(s.dir, s.pm, {}, ops, s.key, limits);
        const auto outcome = c.add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("logosd went away. Quit Logos Basecamp, start it again, and try once more.")), qPrintable(outcome.message));
        QVERIFY(!s.inUse);
        added(s, folder);
        QVERIFY(s.inUse);
    }

    void anEditOfTheTrustFileWaits()
    {
        Session s;
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        s.trustError = QStringLiteral("trust.cbor on disk is not the one that logosd started with");
        const auto before = s.all();
        const auto outcome = c->add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("Quit Logos Basecamp, start it again")), qPrintable(outcome.message));
        QCOMPARE(s.all(), before);
        QVERIFY(!s.calls.contains(QStringLiteral("list")));
    }

    void theSameFolderTwice()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        added(s, folder);
        const auto before = s.all();
        const auto checked = s.catalogue()->check(folder);
        QVERIFY2(checked.same && !checked.offer, qPrintable(checked.refusal));
        QCOMPARE(s.all(), before);
        QVERIFY(s.copyIsGone());
        // Unless something of it is gone.
        QFile::remove(s.store + QLatin1Char('/') + QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.0.0")).toHex()));
        QVERIFY(s.catalogue()->check(folder).offer.has_value());
    }

    // Whoever took the key out gets it back with a new yes, and never without one.
    void aRemovedKey()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        added(s, folder);
        auto trust = s.trust();
        trust.anchors.clear();
        ++trust.revision;
        s.writeTrust(trust);
        QVERIFY(s.trustedNames().isEmpty());
        const auto c = s.catalogue();
        const auto checked = c->check(folder);
        QVERIFY(checked.offer.has_value());
        QVERIFY(s.trustedNames().isEmpty());
        QVERIFY(c->add(*checked.offer).ok);
        QCOMPARE(s.trustedNames(), QStringList{QStringLiteral("chat_ui")});
    }

    void theNameOfTheKeyBelongsToAnother()
    {
        Session s;
        const auto held = logos::trust::withPublisher(s.trust(), kOurs, keyHex(0x33), {QStringLiteral("chat_ui")});
        QVERIFY(held.has_value());
        s.writeTrust(*held);
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), QStringLiteral("trust anchor remove --kid ") + kOurs);
        QVERIFY(!QFileInfo::exists(s.dir + QStringLiteral("/offline-catalogue")));   // before anything was copied
        QVERIFY(s.calls.isEmpty());
    }

    void theListChangedBeforeTheAnswer()
    {
        Session s;
        const auto c = s.catalogue();
        const auto checked = c->check(s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        const QByteArray other = document(7, {});
        write(s.store + QLatin1Char('/') + QString::fromLatin1(digest(other).toHex()), other);
        s.pinTo({QStringLiteral("local"), digest(other), digest(other)});
        s.take();
        const auto before = s.all();
        const auto outcome = c->add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("changed in the meantime")), qPrintable(outcome.message));
        QCOMPARE(s.all(), before);
    }

    // The copy that was checked is what is added, whatever happens to the folder, and to the copy.
    void theCopyChangedBeforeTheAnswer()
    {
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        const auto c = s.catalogue();
        const auto checked = c->check(folder);
        QVERIFY(QDir(folder).removeRecursively());
        const QString copied = s.dir + QStringLiteral("/offline-catalogue/copy/objects/") + checked.offer->apps[0].object;
        QVERIFY(write(copied, "chat_ui 1.0.0 something else"));
        const auto before = s.all();
        const auto outcome = c->add(*checked.offer);
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("was changed. Nothing was changed.")), qPrintable(outcome.message));
        QCOMPARE(s.all(), before);
    }

    void aFullDisk()
    {
#if defined(Q_OS_WIN)
        QSKIP("no limit on a file's size here");
#else
        Session s;
        const QString folder = s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")});
        const auto before = s.all();
        const auto c = s.catalogue();
        const auto withNoRoom = [](auto&& work) {
            rlimit old{}, none{};
            QCOMPARE(::getrlimit(RLIMIT_FSIZE, &old), 0);
            none = old;
            none.rlim_cur = 0;
            const auto handler = std::signal(SIGXFSZ, SIG_IGN);
            QCOMPARE(::setrlimit(RLIMIT_FSIZE, &none), 0);
            work();
            QCOMPARE(::setrlimit(RLIMIT_FSIZE, &old), 0);
            std::signal(SIGXFSZ, handler);
        };
        CatalogueCheck checked;
        withNoRoom([&] { checked = c->check(folder); });
        QVERIFY2(checked.refusal.contains(QStringLiteral("cannot be copied into the session")), qPrintable(checked.refusal));
        QCOMPARE(s.all(), before);
        QVERIFY(s.copyIsGone());

        checked = c->check(folder);
        QVERIFY(checked.offer.has_value());
        logos::lcn::CatalogueOutcome outcome;
        withNoRoom([&] { outcome = c->add(*checked.offer); });
        QVERIFY(!outcome.ok);
        QVERIFY2(outcome.message.contains(QStringLiteral("cannot be written")), qPrintable(outcome.message));
        QCOMPARE(s.all(), before);
#endif
    }

    void theWayBack()
    {
        Session s;
        added(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}));
        const auto c = s.catalogue();
        const auto outcome = c->remove();
        QVERIFY2(outcome.ok, qPrintable(outcome.message));
        QVERIFY(s.inUse);
        QCOMPARE(s.kept().number, std::uint64_t{3});
        QVERIFY(s.kept().entries.empty());
        QCOMPARE(c->state().kind, CatalogueState::Kind::Empty);
        QCOMPARE(s.trustedNames(), QStringList{QStringLiteral("chat_ui")});   // it stays, and the page says so
        QVERIFY(!s.stored().contains(QString::fromLatin1(Session::objectOf(QStringLiteral("chat_ui 1.0.0")).toHex())));
        QVERIFY(s.copyIsGone());
        added(s, s.root + QStringLiteral("/cat"));
        QCOMPARE(s.kept().number, std::uint64_t{4});
    }

    void aStoreThatOthersCanWrite()
    {
#if defined(Q_OS_WIN)
        QSKIP("folders have no such bits here");
#else
        Session s;
        QVERIFY(QFile::setPermissions(s.store, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::WriteOther));
        refused(s, s.folder(QStringLiteral("cat"), {QStringLiteral("chat_ui 1.0.0")}), QStringLiteral("others can write"));
#endif
    }

    void theProgramHasABound()
    {
#if defined(Q_OS_WIN)
        QSKIP("sh is needed");
#else
        QTemporaryDir tmp;
        const auto sh = [&tmp](const char* script, int ms, qint64 most) {
            return runBounded(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QString::fromLatin1(script)}, tmp.path(), ms, most);
        };
        const auto good = sh("echo yes; echo no >&2; exit 3", 10'000, 100);
        QVERIFY(good.ended);
        QCOMPARE(good.exit, 3);
        QCOMPARE(good.out, QByteArray("yes\n"));
        QCOMPARE(good.err, QByteArray("no\n"));
        QElapsedTimer time;
        time.start();
        const auto slow = sh("while :; do :; done", 500, 100);   // without a program of its own: the child gets no PATH
        QVERIFY(!slow.ended && slow.failure.contains(QStringLiteral("did not end")));
        const auto loud = sh("while :; do echo more >&2; done", 30'000, 1000);
        QVERIFY(!loud.ended && loud.failure.contains(QStringLiteral("more than 1000 bytes")));
        QVERIFY(time.elapsed() < 20'000);
        const auto dead = sh("kill -9 $$", 10'000, 100);
        QVERIFY(!dead.ended && dead.failure.contains(QStringLiteral("crashed")));
        qputenv("BASECAMP_TEST_SECRET", "x");
        QCOMPARE(sh("echo \"[$BASECAMP_TEST_SECRET]\"", 10'000, 100).out, QByteArray("[]\n"));
        QVERIFY(!runBounded(tmp.filePath(QStringLiteral("none")), {}, tmp.path(), 1000, 100).ended);
        QCOMPARE(logos::lcn::lcnPkgBeside(tmp.path()), QString());   // never one from PATH
#endif
    }

    void theKeyThatBasecampWasBuiltWith()
    {
        const auto key = logos::catalogue::builtInKey();
        const QByteArray file = read(QStringLiteral(BASECAMP_SRC_DIR "/../nix/catalogue/key.pub"));
        QCOMPARE((key.kid + QLatin1Char(' ') + key.publicKey + QLatin1Char('\n')).toUtf8(), file);
        QCOMPARE(key.forTests, file.split(' ').last() == read(QStringLiteral(BASECAMP_SRC_DIR "/../nix/catalogue/test.pub")).split(' ').last());
        const logos::catalogue::Key real{QStringLiteral("k"), keyHex(1), false}, test{QStringLiteral("k"), keyHex(1), true};
        QCOMPARE(logos::catalogue::publisherOf(keyHex(1), real), QStringLiteral("Logos Basecamp"));
        QVERIFY(logos::catalogue::publisherOf(keyHex(1), test).contains(QStringLiteral("for tests")));
        QCOMPARE(logos::catalogue::publisherOf(keyHex(2), real), QString());
    }
};

QTEST_GUILESS_MAIN(OfflineCatalogueTest)
#include "offline_catalogue_test.moc"
