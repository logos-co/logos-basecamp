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

    // PackageCoordinator.cpp, or one of its functions' bodies, without comments.
    static QString everything()
    {
        const QString app = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + QStringLiteral("/../app");
        QFile file(app + QStringLiteral("/PackageCoordinator.cpp"));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QRegularExpression(QStringLiteral(R"(/\*.*?\*/)"),
                                       QRegularExpression::DotMatchesEverythingOption));
        text.remove(QRegularExpression(QStringLiteral(R"(//[^\n]*)")));
        return text;
    }

    static QString bodyOf(const QString& function, const QString& returnType = QStringLiteral("void"))
    {
        const QString text = everything();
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
        // What a plan is judged by, in order: the catalogue, then the names.
        const QString ready = bodyOf(QStringLiteral("whenReadyToJudge"));
        const int loaded = ready.indexOf(QStringLiteral("whenCatalogLoaded("));
        const int read = ready.indexOf(QStringLiteral("readLogosNames(then)"));
        QVERIFY(loaded >= 0);
        QVERIFY(read > loaded);
        // Everything that judges a plan waits for them, then asks the one
        // judge: the install dialog, the link dialog, and the gate that
        // answers for it.
        for (const char* function : {"assessPlanTrust", "judgeLinkApps", "confirmAsApproved"}) {
            const QString body = bodyOf(QLatin1String(function));
            QVERIFY2(!body.isEmpty(), function);
            const int waited = body.indexOf(QStringLiteral("whenReadyToJudge("));
            QVERIFY2(waited >= 0, function);
            QCOMPARE(body.count(QStringLiteral("judgeRows(")), 1);
            QVERIFY2(body.indexOf(QStringLiteral("judgeRows(")) > waited, function);
            QVERIFY2(!body.contains(QStringLiteral("officialNames()")), function);
        }
        // It reads the names held when it judges, and no one else judges.
        const QString judge = bodyOf(QStringLiteral("judgeRows"), QStringLiteral("PackageCoordinator::Judged"));
        QVERIFY(!judge.isEmpty());
        QCOMPARE(judge.count(QStringLiteral("officialNames()")), 1);
        QVERIFY(judge.indexOf(QStringLiteral("officialNames()")) > judge.indexOf(QStringLiteral("judgePlan(")));
        QCOMPARE(everything().count(QStringLiteral("judgePlan(")), 1);
    }

    // An install a link's dialog approved is checked first, for as long as the
    // catalogue takes: App Manager may answer the batch meanwhile, and the
    // dialog then says that it didn't install. The last thing before it
    // installs is whether that same click still approves.
    void an_approval_is_looked_at_again_before_it_installs()
    {
        const QString body = bodyOf(QStringLiteral("confirmAsApproved"));
        const int taken = body.indexOf(QStringLiteral("m_linkApprovals.take("));
        const int waited = body.indexOf(QStringLiteral("whenReadyToJudge("));
        const int stands = body.indexOf(QStringLiteral("m_linkApprovals.stands(repositoryUrl, taken.click,"));
        const int goes = body.indexOf(QStringLiteral("confirmInstallGate(name)"));
        QVERIFY(taken >= 0);
        QVERIFY(waited > taken);
        QVERIFY(stands > waited);
        QVERIFY(goes > stands);
        QVERIFY(body.mid(stands, goes - stands).contains(QStringLiteral("askInstead(")));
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

    // Logos's names that arrive after a verdict was judged void it: the dialog
    // on screen is judged again, its confirm goes by no verdict judged by
    // fewer names, and an approval held for later asks again. Names only
    // grow, so their count says whether any arrived.
    void a_verdict_judged_by_fewer_names_is_judged_again()
    {
        const QString begin = bodyOf(QStringLiteral("beginTrust"), QStringLiteral("int"));
        QVERIFY(begin.contains(QStringLiteral("m_gateTrust.namesJudgedBy = -1;")));
        QVERIFY(begin.contains(QStringLiteral("m_gateTrust.judgeAgain = {};")));
        QVERIFY(bodyOf(QStringLiteral("publishTrust"))
                    .contains(QStringLiteral("m_gateTrust.namesJudgedBy = m_logosNames.size();")));
        // Each judgement can run again: set once beginTrust() has cleared it.
        for (const auto& [function, rerun] :
             {std::pair{"assessPlanTrust", "self->assessPlanTrust(name, resolved);"},
              std::pair{"assessLocalFileTrust", "self->assessLocalFileTrust(name, version, path);"}}) {
            const QString body = bodyOf(QLatin1String(function));
            const int begun = body.indexOf(QStringLiteral("beginTrust(name)"));
            const int set = body.indexOf(QStringLiteral("m_gateTrust.judgeAgain = "));
            QVERIFY(begun >= 0);
            QVERIFY(set > begun);
            QVERIFY(body.indexOf(QLatin1String(rerun)) > set);
        }

        // Names that grow judge the dialog on screen again, once it's judged.
        QVERIFY(bodyOf(QStringLiteral("readLogosNames")).contains(QStringLiteral("if (grew) self->judgeGateAgain();")));
        const QString again = bodyOf(QStringLiteral("judgeGateAgain"));
        // A copy: running it replaces the one stored.
        QVERIFY(again.contains(QStringLiteral("const auto again = m_gateTrust.judgeAgain;")));
        QVERIFY(again.contains(QStringLiteral("gateDispatchId(m_gateTrust.name) != m_gateTrust.about")));
        QVERIFY(again.contains(QStringLiteral("m_gateTrust.trust.value(QStringLiteral(\"pending\")).toBool()")));
        QVERIFY(again.contains(QStringLiteral("m_gateTrust.namesJudgedBy == m_logosNames.size()")));
        QVERIFY(again.contains(QStringLiteral("again();")));

        // Its confirm goes by no verdict judged by fewer.
        const QString admit = bodyOf(QStringLiteral("admitTrust"));
        const int stale = admit.indexOf(QStringLiteral("verdict.namesJudgedBy != m_logosNames.size()"));
        QVERIFY(stale >= 0);
        QVERIFY(stale < admit.indexOf(QStringLiteral("m_publisherKeyring->trust(")));

        // An approval for later keeps them, and goes ahead only on them.
        QVERIFY(bodyOf(QStringLiteral("approveForLater"), QStringLiteral("QString"))
                    .contains(QStringLiteral("ticket.namesJudgedBy = namesJudgedBy;")));
        const QString go = bodyOf(QStringLiteral("goAhead"));
        const int read = go.indexOf(QStringLiteral("self->readLogosNames("));
        const int check = go.indexOf(QStringLiteral("!self->namesAsJudged(held.namesJudgedBy)"));
        QVERIFY(read >= 0);
        QVERIFY(check > read);
        // Uninstalls take no names, and go before the read.
        for (const char* uninstall : {"self->confirmUninstallMultiCascade(batch)",
                                      "self->runUninstallCascade(batch.value(0), {})"}) {
            const int at = go.indexOf(QLatin1String(uninstall));
            QVERIFY(at >= 0);
            QVERIFY(at < read);
        }
        // A request withdrawn while the names are read doesn't go ahead.
        const int stillHeld = go.indexOf(QStringLiteral("self->m_pendingInstallRequestId != dispatchId"), read);
        QVERIFY(stillHeld > read);
        QVERIFY(stillHeld < check);
        QVERIFY(check < go.indexOf(QStringLiteral("runUninstallCascade(name, held.answer, held.namesJudgedBy)")));
        // And again right before it's authorised, a turn of the event loop later.
        const int last = go.indexOf(QStringLiteral("!self->namesAsJudged(judgedBy)"));
        QVERIFY(last > check);
        QVERIFY(last < go.indexOf(QStringLiteral("finishIntent(dispatchId, true")));
    }

    // An install or update is authorised only on the names its verdict was
    // judged by: after trusting its publisher, which takes a while, and right
    // before it's authorised, a turn of the event loop after the click.
    void an_install_is_authorised_only_on_the_names_its_verdict_was_judged_by()
    {
        const QString admit = bodyOf(QStringLiteral("admitTrust"));
        QVERIFY(admit.contains(QStringLiteral("logos::trust::afterStepIfItStands(")));
        QVERIFY(admit.contains(
            QStringLiteral("self->m_gateTrust.epoch == epoch && self->namesAsJudged(judgedBy)")));
        QVERIFY(!admit.contains(QStringLiteral("m_publisherKeyring->trust(publisher, std::move(then))")));
        QVERIFY(admit.contains(QStringLiteral("kNamesChanged, std::move(then));")));

        const QString install = bodyOf(QStringLiteral("confirmInstallGate"));
        const int judged = install.indexOf(QStringLiteral("const qsizetype judgedBy = m_gateTrust.namesJudgedBy;"));
        QVERIFY(judged >= 0);
        QVERIFY(judged < install.indexOf(QStringLiteral("admitTrust(")));
        QVERIFY(install.contains(QStringLiteral("self->approveForLater(name, answer, judgedBy)")));
        const int last = install.indexOf(QStringLiteral("!self->namesAsJudged(judgedBy)"));
        QVERIFY(last >= 0);
        QVERIFY(last < install.indexOf(QStringLiteral("self->stopForUpdate(")));
        QVERIFY(last < install.indexOf(QStringLiteral("self->finishIntent(requestId, true, QString(), answer")));

        const QString upgrade = bodyOf(QStringLiteral("confirmUninstallCascade"));
        const int upgradeJudged = upgrade.indexOf(QStringLiteral("const qsizetype judgedBy = m_gateTrust.namesJudgedBy;"));
        QVERIFY(upgradeJudged >= 0);
        QVERIFY(upgradeJudged < upgrade.indexOf(QStringLiteral("admitTrust(")));
        QVERIFY(upgrade.contains(QStringLiteral("self->approveForLater(moduleName, answer, judgedBy)")));
        QVERIFY(upgrade.contains(QStringLiteral("self->runUninstallCascade(moduleName, answer, judgedBy)")));
        const QString cascade = bodyOf(QStringLiteral("runUninstallCascade"));
        const int upgradeLast = cascade.indexOf(QStringLiteral("isUpgrade && !namesAsJudged(namesJudgedBy)"));
        QVERIFY(upgradeLast >= 0);
        QVERIFY(upgradeLast < cascade.indexOf(QStringLiteral("stopForUpdate(")));
        QVERIFY(upgradeLast < cascade.indexOf(QStringLiteral("finishIntent(requestId, true")));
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
