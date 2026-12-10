#include <QtTest/QtTest>

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

// The App Manager's catalog read (#571). A bare invokeRemoteMethodAsync
// handed a timeout over as an empty catalog and cleared every repository;
// replies to older reads could replace newer ones; and a cold catalog takes
// longer than the default 20 s deadline. And the reads of Logos's names that
// the install gate judges by.
class CatalogFetchTest : public QObject {
    Q_OBJECT

    // A PackageCoordinator function's body, without comments.
    static QString bodyOf(const QString& function, const QString& returnType = QStringLiteral("void"))
    {
        const QString app = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + QStringLiteral("/../app");
        QFile file(app + QStringLiteral("/PackageCoordinator.cpp"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QRegularExpression(QStringLiteral(R"(/\*.*?\*/)"),
                                       QRegularExpression::DotMatchesEverythingOption));
        text.remove(QRegularExpression(QStringLiteral(R"(//[^\n]*)")));
        const int from = text.indexOf(returnType + QStringLiteral(" PackageCoordinator::") + function + QLatin1Char('('));
        if (from < 0) return QString();
        const int to = text.indexOf(QStringLiteral("\n}\n"), from);
        return text.mid(from, to < 0 ? -1 : to - from);
    }

    static QString tryFetchCatalog() { return bodyOf(QStringLiteral("tryFetchCatalog")); }

private slots:
    void the_catalog_is_read_with_its_error_and_a_deadline_of_its_own()
    {
        const QString body = tryFetchCatalog();
        QVERIFY(!body.isEmpty());
        QVERIFY(body.contains(QStringLiteral("getCatalogAsyncResult(")));
        QVERIFY(!body.contains(QStringLiteral("invokeRemoteMethod")));
        QVERIFY(body.contains(QStringLiteral("Timeout(kCatalogIpcDeadlineMs)")));

        const QRegularExpression deadline(QStringLiteral(
            R"re(kCatalogIpcDeadlineMs\s*=\s*(\d+)\s*\*\s*60\s*\*\s*1000)re"));
        const QRegularExpressionMatch m = deadline.match(body);
        QVERIFY(m.hasMatch());
        // #571 measured one to two minutes for a cold catalog.
        QVERIFY(m.captured(1).toInt() >= 2);
    }

    // Logos's names are read after the catalog, before what waits for it
    // runs: an older reply is dropped on either side of that read.
    void an_older_reply_is_dropped_and_a_failed_one_loads_nothing()
    {
        const QString body = tryFetchCatalog();
        QCOMPARE(body.count(QStringLiteral("generation != self->m_catalogGeneration")), 2);
        QVERIFY(body.contains(QStringLiteral("readLogosNames(")));
        QVERIFY(body.contains(QStringLiteral("loaded = r.ok()")));
        QVERIFY(body.contains(QStringLiteral("catalogFetchFinished(loaded)")));
        QVERIFY(!body.contains(QStringLiteral("catalogFetchFinished()")));
    }

    // Each plan is judged by the names read for it: the read after the last
    // catalogue load may have failed, leaving none held.
    void a_plan_is_judged_by_the_names_read_for_it()
    {
        const QString body = bodyOf(QStringLiteral("assessPlanTrust"));
        QVERIFY(!body.isEmpty());
        const int loaded = body.indexOf(QStringLiteral("whenCatalogLoaded("));
        const int read = body.indexOf(QStringLiteral("readLogosNames("));
        const int judged = body.indexOf(QStringLiteral("judgePlan("));
        QVERIFY(loaded >= 0);
        QVERIFY(read > loaded);
        QVERIFY(judged > read);
        QCOMPARE(body.count(QStringLiteral("officialNames()")), 1);
        QVERIFY(body.indexOf(QStringLiteral("officialNames()")) > judged);
    }

    // The install words go by Logos's own index: the names are judged with the
    // repository list's default, and a catalog read with no list read yet
    // reads it, before the names.
    void the_names_are_judged_with_logoss_own_index()
    {
        const QString official =
            bodyOf(QStringLiteral("officialNames"), QStringLiteral("logos::trust::OfficialNames"));
        QVERIFY(!official.isEmpty());
        QVERIFY(official.contains(
            QStringLiteral("OfficialNames(m_logosNames, logos::trust::logosIndexOf(m_repositories))")));
        const QString body = tryFetchCatalog();
        const int list = body.indexOf(QStringLiteral("if (self->m_repositories.isEmpty()) self->refreshRepositories();"));
        QVERIFY(list >= 0);
        QVERIFY(list < body.indexOf(QStringLiteral("readLogosNames(")));
    }

    // With package_downloader not loaded, nothing waits for a start and a
    // read that can't answer.
    void names_are_read_only_from_a_loaded_downloader()
    {
        const QString body = bodyOf(QStringLiteral("readLogosNames"));
        QVERIFY(!body.isEmpty());
        const int loaded = body.indexOf(QStringLiteral("!downloaderClient()"));
        QVERIFY(loaded >= 0);
        QVERIFY(loaded < body.indexOf(QStringLiteral("withDownloaderStarted(")));
    }
};

QTEST_GUILESS_MAIN(CatalogFetchTest)
#include "catalog_fetch_test.moc"
