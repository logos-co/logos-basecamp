// srcdeps: utils/CatalogNames.cpp
// libdeps: basecamp_installer_trust
//
// Unit tests for what of Logos's names is Basecamp's (app/utils/CatalogNames.*):
// whether this build holds them, and telling the processes it starts. What the
// names are, and what a package under one is judged, is
// basecamp-installer-common's (tst_logos_names); where they come from,
// package_downloader's; what a name does to an install, install_trust_test's.

#include "../app/utils/CatalogNames.h"

#include <QtTest/QtTest>
#include <QVariantMap>

using namespace logos::trust;

class CatalogNamesTest : public QObject {
    Q_OBJECT

private slots:
    // A build its developer made holds the names only when asked to, and
    // nothing turns the rule off (these tests build as a dev build).
    void onlyTheRuleCanBeTurnedOn()
    {
        qunsetenv("LOGOS_RESERVE_CATALOG_NAMES");
        QVERIFY(!reservesCatalogNames());
        qputenv("LOGOS_RESERVE_CATALOG_NAMES", "1");
        QVERIFY(reservesCatalogNames());
        qputenv("LOGOS_RESERVE_CATALOG_NAMES", "0");
        QVERIFY(!reservesCatalogNames());
        qunsetenv("LOGOS_RESERVE_CATALOG_NAMES");
    }

    // The installer apps' backends hold the names only when the Basecamp that
    // started them does (main.cpp): none passes through from whatever
    // started Basecamp.
    void theProcessesItStartsHoldThemOnlyWhenItDoes()
    {
        qputenv(kLogosNamesVariable, "1");
        setHostReservesLogosNames(false);
        QVERIFY(!hostReservesLogosNames());
        QVERIFY(qgetenv(kLogosNamesVariable).isNull());
        setHostReservesLogosNames(true);
        QVERIFY(hostReservesLogosNames());
        setHostReservesLogosNames(false);
    }

    // Logos's own index is the repository package_downloader's list marks as
    // its default, its URL as given; none without one.
    void logossIndexIsTheDefaultRepository()
    {
        const QString index = QStringLiteral(
            "https://raw.githubusercontent.com/logos-co/logos-modules-release/refs/heads/main/logos-repo.json");
        const QVariantMap acme{{QStringLiteral("url"), QStringLiteral("https://acme.example/repo.json")}};
        QCOMPARE(logosIndexOf({acme, QVariantMap{{QStringLiteral("url"), index}, {QStringLiteral("isDefault"), true}}}),
                 index);
        QCOMPARE(logosIndexOf({acme, QVariantMap{{QStringLiteral("url"), index}}}), QString());
        QCOMPARE(logosIndexOf({}), QString());
    }
};

QTEST_GUILESS_MAIN(CatalogNamesTest)
#include "catalog_names_test.moc"
