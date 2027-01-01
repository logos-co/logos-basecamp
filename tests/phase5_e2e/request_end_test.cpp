// A request to install or to uninstall that ends while its sheet is open: its app took it back, it ran out, or intents_module
// started again. The sheet goes with it, and a Yes that comes too late is answered in words. MainUIBackend, IntentsModuleHost,
// PackageCoordinator and the sheets are the window's own; intents_module is played.
#include "../support/PlayedLcnCall.h"

#include "MainUIBackend.h"
#include "PackageCoordinator.h"
#include "ShellIntents.h"
#include "ShellSections.h"
#include "UIPluginManager.h"
#include "UIPluginPresenter.h"
#include "dialogs/SheetGate.h"
#include "dialogs/TrustedDialogUtil.h"
#include "dialogs/TrustedDialogsController.h"
#include "dialogs/TrustedInstallDialog.h"
#include "dialogs/TrustedIntentChooserDialog.h"
#include "dialogs/TrustedNoticeDialog.h"
#include "dialogs/TrustedUninstallDialog.h"
#include "interfaces/ICoreRuntime.h"
#include "intents/IntentsModuleHost.h"
#include "intents/PresenterAnswer.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"
#include "views/DialogFolder.h"
#include "views/FilePick.h"
#include "views/ShellViewHost.h"

#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaMethod>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

#include <memory>

namespace {

using logos::dialogs::TrustedInstallDialog;
using logos::dialogs::TrustedNoticeDialog;
using logos::dialogs::TrustedUninstallDialog;

// A node on which only intents_module runs.
class PlayedCore final : public ICoreRuntime {
public:
    void start() override {}
    QStringList knownModules() const override { return {QStringLiteral("intents_module")}; }
    QStringList loadedModules() const override { return knownModules(); }
    bool loadModule(const QString&, LoadPolicy) override { return true; }
    bool unloadModule(const QString&, bool) override { return true; }
    void refreshModules() override {}
    QVariantList allStats() const override { return {}; }
};

// Its requests that are open, and what the shell answered.
class PlayedIntents {
public:
    QJsonArray open;
    QList<QStringList> answers;   // the handle, and the answer

    void restart() { m_secret.clear(); open = {}; }
    void end(const QString& handle)
    {
        QJsonArray left;
        for (const QJsonValue& v : std::as_const(open))
            if (v.toObject().value(QStringLiteral("handle")).toString() != handle) left.append(v);
        open = left;
    }
    void ask(const QString& handle, const QString& kind, const QString& package,
             const QString& requester = QStringLiteral("package_manager_ui"))
    {
        open.append(QJsonObject{
            {QStringLiteral("handle"), handle},
            {QStringLiteral("kind"), QStringLiteral("confirm-") + kind},
            {QStringLiteral("intent"), QStringLiteral("basecamp.confirm_") + kind},
            {QStringLiteral("requester"), requester},
            {QStringLiteral("candidate_providers"), QJsonArray()},
            {QStringLiteral("package_name"), package},
            {QStringLiteral("version"), QStringLiteral("1.2.0")}});
    }

    // An app's "Open", or a link.
    void launch(const QString& handle, const QString& app)
    {
        open.append(QJsonObject{
            {QStringLiteral("handle"), handle},
            {QStringLiteral("kind"), QStringLiteral("general")},
            {QStringLiteral("intent"), ShellIntents::kAppLaunchIntent},
            {QStringLiteral("requester"), QStringLiteral("app_manager_ui")},
            {QStringLiteral("candidate_providers"), QJsonArray{QStringLiteral("basecamp_shell")}},
            {QStringLiteral("params"), QJsonObject{{ShellIntents::kAppLaunchParam, app}}}});
    }

    IntentsModuleHost::Call call()
    {
        return [this](const QString& method, const QVariantList& args, IntentsModuleHost::Reply reply) {
            QJsonObject r{{QStringLiteral("ok"), true}};
            if (method == QLatin1String("claim")) {
                r[QStringLiteral("ok")] = m_secret.isEmpty();
                if (m_secret.isEmpty()) m_secret = QStringLiteral("s%1").arg(++m_claims);
                r[QStringLiteral("secret")] = m_secret;
                r[QStringLiteral("presenter_id")] = QStringLiteral("basecamp_shell");
            } else if (args.value(0).toString() != m_secret) {
                r[QStringLiteral("ok")] = false;
            } else if (method == QLatin1String("next_work")) {
                r[QStringLiteral("items")] = open;
            } else if (method == QLatin1String("answer")) {
                answers.append({args.value(1).toString(), args.value(2).toString()});
            }
            reply(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)));
        };
    }

private:
    QString m_secret;
    int m_claims = 0;
};

template <typename Sheet>
QList<Sheet*> shown()
{
    QList<Sheet*> sheets;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* sheet = qobject_cast<Sheet*>(w); sheet && sheet->isVisible()) sheets.append(sheet);
    return sheets;
}

// The two sheets, each with its package.
QList<QDialog*> sheets()
{
    QList<QDialog*> all;
    for (auto* s : shown<TrustedInstallDialog>()) all.append(s);
    for (auto* s : shown<TrustedUninstallDialog>()) all.append(s);
    return all;
}
QString packageOf(const QDialog* sheet)
{
    if (const auto* s = qobject_cast<const TrustedInstallDialog*>(sheet)) return s->packageName();
    return qobject_cast<const TrustedUninstallDialog*>(sheet)->spec().targets.value(0);
}
QPushButton* yes(QDialog* sheet)
{
    if (const auto* s = qobject_cast<TrustedInstallDialog*>(sheet)) return s->confirmButton();
    return qobject_cast<TrustedUninstallDialog*>(sheet)->confirmButton();
}
QString words(const TrustedNoticeDialog* notice)
{
    QStringList all{notice->windowTitle()};
    for (const auto* label : notice->findChildren<QLabel*>()) all.append(label->text());
    return all.join(QLatin1Char('\n'));
}

const QString kInstall = QStringLiteral("install"), kUninstall = QStringLiteral("uninstall");

}  // namespace

class RequestEndTest : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    PlayedCore m_core;
    std::unique_ptr<PlayedIntents> m_module;
    std::unique_ptr<QWidget> m_parent;
    std::unique_ptr<logos::dialogs::SheetGate> m_gate;
    bool m_icon = true;
    std::unique_ptr<MainUIBackend> m_window;
    std::unique_ptr<logos::dialogs::TrustedDialogsController> m_dialogs;
    QPointer<IntentsModuleHost> m_host;
    lcn_trusted_qt_host_v1_t m_trust{};

    static void eachKind()
    {
        QTest::addColumn<QString>("kind");
        QTest::newRow("install") << kInstall;
        QTest::newRow("uninstall") << kUninstall;
    }
    void look() { m_host->pullWork(); }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("LOGOS_USER_DIR", m_dir.path().toUtf8());
        m_trust.version = LCN_TRUSTED_QT_HOST_VERSION;
        m_trust.size = sizeof m_trust;
        m_trust.trust_dialog = [](void*, void* dialog) { return dialog; };
    }

    void init() { open(&m_core); }
    void open(ICoreRuntime* core)
    {
        LogosBasecamp::HostProfile profile;
        profile.useUserModules = false;
        profile.intentsModule = true;
        m_module = std::make_unique<PlayedIntents>();
        m_host = new IntentsModuleHost(m_module->call());
        m_window = std::make_unique<MainUIBackend>(core, profile, m_host);
        m_parent = std::make_unique<QWidget>();
        m_parent->show();
        m_gate = std::make_unique<logos::dialogs::SheetGate>(m_parent.get());
        m_icon = true;
        m_gate->setIconProbe([this]() { return m_icon; });
        m_window->setSheetGate(m_gate.get());
        m_dialogs = std::make_unique<logos::dialogs::TrustedDialogsController>(m_window.get(), *m_gate, m_parent.get(), &m_trust);
        m_host->claim();
        m_host->setInstalled({});
        QTRY_VERIFY(m_host->isReady());
    }

    void cleanup()
    {
        m_window->beginShutdown();
        m_dialogs.reset();
        m_window.reset();
        m_gate.reset();
        m_parent.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void theSheetGoesWithItsRequest_data() { eachKind(); }
    void theSheetGoesWithItsRequest()
    {
        QFETCH(QString, kind);
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        m_module->ask(QStringLiteral("h2"), kind, QStringLiteral("notes_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QCOMPARE(packageOf(sheets().first()), QStringLiteral("chat_ui"));

        // The one behind it comes up in its place.
        m_module->end(QStringLiteral("h1"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QTRY_COMPARE(packageOf(sheets().first()), QStringLiteral("notes_ui"));

        m_module->end(QStringLiteral("h2"));
        look();
        QTRY_COMPARE(sheets().size(), 0);
        // Nobody pressed anything: nothing is answered, and there is nothing to tell.
        QVERIFY(m_module->answers.isEmpty());
        QVERIFY(shown<TrustedNoticeDialog>().isEmpty());
    }

    // The second one's sheet is there as soon as the first one's is gone, under the mouse of somebody who was about to press.
    void aClickThatWasMeantForTheSheetBeforeIsNoYes_data() { eachKind(); }
    void aClickThatWasMeantForTheSheetBeforeIsNoYes()
    {
        QFETCH(QString, kind);
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        m_module->ask(QStringLiteral("h2"), kind, QStringLiteral("notes_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QTRY_VERIFY(logos::dialogs::takesYes(sheets().first()));

        const int before = QApplication::doubleClickInterval();
        QApplication::setDoubleClickInterval(60'000);   // too early, however slow this machine is
        const auto back = qScopeGuard([before] { QApplication::setDoubleClickInterval(before); });
        m_module->end(QStringLiteral("h1"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QTRY_COMPARE(packageOf(sheets().first()), QStringLiteral("notes_ui"));
        QTest::mouseClick(yes(sheets().first()), Qt::LeftButton);
        QCOMPARE(sheets().size(), 1);
        QTest::mouseDClick(yes(sheets().first()), Qt::LeftButton);
        QCOMPARE(sheets().size(), 1);
        QVERIFY(m_module->answers.isEmpty());

        QApplication::setDoubleClickInterval(before);
        QTest::mouseClick(yes(sheets().first()), Qt::LeftButton);   // too early too; from here it is the usual time
        QTRY_VERIFY_WITH_TIMEOUT(logos::dialogs::takesYes(sheets().first()), 30'000);
        QTest::mouseClick(yes(sheets().first()), Qt::LeftButton);
        QTRY_COMPARE(m_module->answers.size(), 1);
        QCOMPARE(m_module->answers.first().first(), QStringLiteral("h2"));
    }

    void theSheetGoesWhenTheModuleStartsAgain_data() { eachKind(); }
    void theSheetGoesWhenTheModuleStartsAgain()
    {
        QFETCH(QString, kind);
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        const QPointer<QDialog> sheet = sheets().first();
        m_module->restart();
        m_host->restarted();   // as the new route says it
        QTRY_COMPARE(sheets().size(), 0);
        QTRY_VERIFY(!sheet);   // and is no longer counted as open, which would keep an app from coming back to the front
        QVERIFY(m_module->answers.isEmpty());
    }

    // The sheet to stop other modules may have come after it.
    void anUninstallsSheetGoesWithItsRequestBehindAnotherOne()
    {
        m_module->ask(QStringLiteral("h1"), kUninstall, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        emit m_window->unloadCascadeConfirmationRequested(QStringLiteral("wallet_module"), {QStringLiteral("wallet_ui")});
        QTRY_COMPARE(sheets().size(), 2);
        m_module->end(QStringLiteral("h1"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QCOMPARE(packageOf(sheets().first()), QStringLiteral("wallet_module"));
        QVERIFY(m_module->answers.isEmpty());
    }

    void theChooserGoesWithItsRequest()
    {
        emit m_window->intentChooserRequested(QStringLiteral("c1"), QStringLiteral("wallet.send"), QStringLiteral("notes_ui"),
                                              {QVariantMap{{QStringLiteral("moduleName"), QStringLiteral("wallet_ui")}}});
        QCOMPARE(shown<logos::dialogs::TrustedIntentChooserDialog>().size(), 1);
        const QPointer<QDialog> chooser = shown<logos::dialogs::TrustedIntentChooserDialog>().first();
        emit m_window->intentChooserDismissed(QStringLiteral("c1"));
        QVERIFY(!chooser->isVisible());
        QTRY_VERIFY(!chooser);
    }

    // The next chooser comes once the one before it is closed, and not only the first of all.
    void eachChooserHasItsTurn()
    {
        const QVariantList apps{QVariantMap{{QStringLiteral("moduleName"), QStringLiteral("wallet_ui")}}};
        for (const char* id : {"c1", "c2", "c3"})
            emit m_host->chooserRequested(QString::fromLatin1(id), QStringLiteral("wallet.send"), QStringLiteral("notes_ui"), apps);
        for (const char* id : {"c1", "c2", "c3"}) {
            QTRY_COMPARE(shown<logos::dialogs::TrustedIntentChooserDialog>().size(), 1);
            auto* chooser = shown<logos::dialogs::TrustedIntentChooserDialog>().first();
            QCOMPARE(chooser->dispatchId(), QString::fromLatin1(id));
            chooser->close();   // by its own X
        }
        QTRY_COMPARE(shown<logos::dialogs::TrustedIntentChooserDialog>().size(), 0);
    }

    // The X hides the window [G1483]: no sheet comes up alone. One of each app waits, and is there once the window is back.
    void whatIsAskedWhileTheWindowIsHiddenWaits_data() { eachKind(); }
    void whatIsAskedWhileTheWindowIsHiddenWaits()
    {
        QFETCH(QString, kind);
        QSignalSpy tells(m_gate.get(), &logos::dialogs::SheetGate::tell);
        m_parent->hide();
        m_gate->windowHidden();
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        m_module->ask(QStringLiteral("h2"), kind, QStringLiteral("notes_ui"));                                   // the same app's
        m_module->ask(QStringLiteral("h3"), kind, QStringLiteral("mail_ui"), QStringLiteral("app_manager_ui"));   // another's
        look();
        QTRY_COMPARE(m_module->answers.size(), 1);
        QCOMPARE(m_module->answers.first().first(), QStringLiteral("h2"));
        QVERIFY2(m_module->answers.first().last().contains(QLatin1String("busy")), qUtf8Printable(m_module->answers.first().last()));
        QTest::qWait(50);
        QCOMPARE(sheets().size(), 0);
        QCOMPARE(tells.count(), 1);

        m_parent->show();
        m_gate->windowShown();
        for (const char* package : {"chat_ui", "mail_ui"}) {
            QTRY_COMPARE(sheets().size(), 1);
            QTRY_COMPARE(packageOf(sheets().first()), QString::fromLatin1(package));
            sheets().first()->reject();
        }
        QTRY_COMPARE(m_module->answers.size(), 3);
    }

    // Taken back while it waits, and never seen: nothing is left of it.
    void aRequestThatEndsWhileTheWindowIsHiddenIsGone()
    {
        m_parent->hide();
        m_gate->windowHidden();
        m_module->ask(QStringLiteral("h1"), kInstall, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(m_gate->waiting(), 1);
        m_module->end(QStringLiteral("h1"));
        look();
        QTRY_COMPARE(m_gate->waiting(), 0);
        m_parent->show();
        m_gate->windowShown();
        QTest::qWait(50);
        QCOMPARE(sheets().size(), 0);
        QVERIFY(m_module->answers.isEmpty());
    }

    // With no icon nobody could be told: the app hears it, at once, or when the panel goes while its question waits.
    void withoutAnIconTheAppIsToldToOpenTheWindow_data() { eachKind(); }
    void withoutAnIconTheAppIsToldToOpenTheWindow()
    {
        QFETCH(QString, kind);
        m_parent->hide();
        m_gate->windowHidden();
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(m_gate->waiting(), 1);
        m_icon = false;
        m_gate->look();
        QTRY_COMPARE(m_module->answers.size(), 1);
        m_module->end(QStringLiteral("h1"));
        m_module->ask(QStringLiteral("h2"), kind, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(m_module->answers.size(), 2);
        for (int i = 0; i < 2; ++i) {
            QCOMPARE(m_module->answers.at(i).first(), i == 0 ? QStringLiteral("h1") : QStringLiteral("h2"));
            const QVariantMap answer = logos::intents::respondIntentParams(
                m_module->answers.at(i).first(), QJsonDocument::fromJson(m_module->answers.at(i).last().toUtf8()).object());
            QCOMPARE(answer.value(QStringLiteral("approved")).toBool(), false);
            QCOMPARE(answer.value(QStringLiteral("error_code")).toString(), QStringLiteral("unavailable"));
            QCOMPARE(answer.value(QStringLiteral("error_message")).toString(),
                     QStringLiteral("Logos Basecamp's window is closed. Open it and try again."));
        }
        QCOMPARE(sheets().size(), 0);
    }

    // A person who comes back finds each notice once.
    void equalNoticesAreOne()
    {
        m_parent->hide();
        m_gate->windowHidden();
        for (int i = 0; i < 3; ++i) emit m_window->startupNoticeRequested(QStringLiteral("App Not Responding"), QStringLiteral("chat"), QStringLiteral("It hangs."));
        for (int i = 0; i < 30; ++i) emit m_window->startupNoticeRequested(QStringLiteral("App %1").arg(i), QStringLiteral("chat"), QStringLiteral("It hangs."));
        QCOMPARE(m_gate->waiting(), logos::dialogs::SheetGate::kMostWaiting);
        QCOMPARE(shown<TrustedNoticeDialog>().size(), 0);
    }

    // The app took it back a moment before, and the shell has not looked since.
    void aYesToARequestThatJustEndedIsAnsweredInWords()
    {
        m_module->ask(QStringLiteral("h1"), kUninstall, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        m_module->end(QStringLiteral("h1"));
        yes(sheets().first())->click();
        QTRY_COMPARE(shown<TrustedNoticeDialog>().size(), 1);
        const QString said = words(shown<TrustedNoticeDialog>().first());
        QVERIFY2(said.contains(QLatin1String("Not uninstalled")) && said.contains(QLatin1String("chat_ui was not uninstalled")),
                 qUtf8Printable(said));
        QTRY_COMPARE(sheets().size(), 0);
        QVERIFY(m_module->answers.isEmpty());
    }

    // The same when the shell knows already that it is over.
    void aYesWithNoRequestIsAnsweredInWords_data()
    {
        QTest::addColumn<QStringList>("packages");
        QTest::addColumn<bool>("install");
        QTest::newRow("install") << QStringList{QStringLiteral("chat_ui")} << true;
        QTest::newRow("uninstall") << QStringList{QStringLiteral("chat_ui")} << false;
        QTest::newRow("uninstall of several") << QStringList{QStringLiteral("chat_ui"), QStringLiteral("notes_ui")} << false;
    }
    void aYesWithNoRequestIsAnsweredInWords()
    {
        QFETCH(QStringList, packages);
        QFETCH(bool, install);
        if (install) m_window->confirmInstallGate(QStringLiteral("h1"), packages.first());
        else if (packages.size() == 1) m_window->confirmUninstallCascade(QStringLiteral("h1"), packages.first());
        else m_window->confirmUninstallMultiCascade(QStringLiteral("h1"), packages);
        QTRY_COMPARE(shown<TrustedNoticeDialog>().size(), 1);
        const QString said = words(shown<TrustedNoticeDialog>().first());
        QVERIFY2(said.contains(packages.join(QLatin1String(", ")) + (install ? QLatin1String(" was not installed")
                                                                             : QLatin1String(" was not uninstalled"))),
                 qUtf8Printable(said));
        QVERIFY(m_module->answers.isEmpty());
    }

    // The app asked for the same once more. A yes to the first request is no yes to the second.
    void aYesIsForItsOwnRequestOnly_data() { aYesWithNoRequestIsAnsweredInWords_data(); }
    void aYesIsForItsOwnRequestOnly()
    {
        QFETCH(QStringList, packages);
        QFETCH(bool, install);
        PackageCoordinator packagesOf(nullptr, nullptr, nullptr, {});
        QSignalSpy told(&packagesOf, &PackageCoordinator::changeNotice);
        QSignalSpy ended(&packagesOf, &PackageCoordinator::confirmationWithdrawn);
        const auto sayYes = [&](const QString& requestId) {
            if (install) packagesOf.confirmInstallGate(requestId, packages.first());
            else if (packages.size() == 1) packagesOf.confirmUninstallCascade(requestId, packages.first());
            else packagesOf.confirmUninstallMultiCascade(requestId, packages);
        };
        packagesOf.beginPackageConfirmation(
            QStringLiteral("h2"), install ? QStringLiteral("basecamp.confirm_install") : QStringLiteral("basecamp.confirm_uninstall"),
            install ? QVariantMap{{QStringLiteral("name"), packages.first()}} : QVariantMap{{QStringLiteral("names"), packages}},
            QStringLiteral("package_manager_ui"));
        sayYes(QStringLiteral("h1"));
        QCOMPARE(told.size(), 1);
        QVERIFY2(told.first().last().toString().contains(packages.join(QLatin1String(", "))), qUtf8Printable(told.first().last().toString()));
        sayYes(QString());
        QCOMPARE(told.size(), 2);

        packagesOf.shellIntentEnded(QStringLiteral("h2"));   // it was still open
        QCOMPARE(ended.size(), 1);
    }

    // The control: one that is still open is carried out and answered, and nobody is told that it ended.
    void aYesInTimeIsAnswered_data() { eachKind(); }
    void aYesInTimeIsAnswered()
    {
        QFETCH(QString, kind);
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        yes(sheets().first())->click();
        QTRY_COMPARE(m_module->answers.size(), 1);
        QCOMPARE(m_module->answers.first().first(), QStringLiteral("h1"));
        QVERIFY2(m_module->answers.first().last().contains(QLatin1String("\"approved\":true")), qUtf8Printable(m_module->answers.first().last()));
        QTRY_COMPARE(sheets().size(), 0);
        QVERIFY(shown<TrustedNoticeDialog>().isEmpty());
    }

    // The steps of an install or an uninstall that are still to come would go to the other node.
    void theNodeStaysWhileAnAppIsInstalledOrRemoved_data() { eachKind(); }
    void theNodeStaysWhileAnAppIsInstalledOrRemoved()
    {
        QFETCH(QString, kind);
        const auto refusals = [&]() {
            QStringList all;
            for (const QVariantMap& answer : {m_window->connectManagedLocal(), m_window->connectExternalLocal(m_dir.path()),
                                              m_window->connectRemoteFacades(QStringLiteral("h:1"), QStringLiteral("n"), QStringLiteral("r"))})
                all.append(answer.value(QStringLiteral("error")).toString());
            return all.filter(QStringLiteral("is changing its list of apps")).size();
        };
        QCOMPARE(refusals(), 0);
        m_module->ask(QStringLiteral("h1"), kind, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        QCOMPARE(refusals(), 3);
        sheets().first()->reject();
        QTRY_COMPARE(m_module->answers.size(), 1);
        QCOMPARE(refusals(), 0);
    }

    // Once its request is answered, a person is brought back to the app that asked, if they are still at the app that answered: the one
    // in the workspace's front tab, whatever was asked for since and never got a tab.
    void theWayBackGoesByTheAppInTheFrontTab()
    {
        int section = ShellSection::Workspace;
        const UIPluginPresenter presenter(m_window->uiPluginManager(), [&section] { return section; });
        const QString provider = QStringLiteral("wallet_ui"), absent = QStringLiteral("absent_app");
        m_window->setWorkspaceApp(provider);
        QVERIFY(presenter.isAppFrontmost(provider));
        m_window->onAppLauncherClicked(absent);
        QCOMPARE(m_window->currentVisibleApp(), absent);
        QVERIFY(presenter.isAppFrontmost(provider));
        QVERIFY(!presenter.isAppFrontmost(absent));

        section = ShellSection::PackageManager;
        QVERIFY(presenter.isAppFrontmost(QStringLiteral("package_manager_ui")));
        QVERIFY(!presenter.isAppFrontmost(provider));
        section = ShellSection::Settings;
        QVERIFY(!presenter.isAppFrontmost(provider));
        section = ShellSection::Workspace;
        m_window->setWorkspaceApp({});   // the welcome page
        QVERIFY(!presenter.isAppFrontmost({}));
    }

    // The shell's own pages hold the window's object in their QML. What decides who may ask for a file or a secret is not theirs to say.
    void noPageSaysWhichAppIsInFront()
    {
        for (const QMetaObject* object : {&MainUIBackend::staticMetaObject, &UIPluginManager::staticMetaObject}) {
            QVERIFY(object->indexOfMethod("onAppLauncherClicked(QString)") >= 0);   // as what they may call is found
            for (int i = 0; i < object->methodCount(); ++i) {
                const QByteArray name = object->method(i).name();
                QVERIFY2(name != "setWorkspaceApp" && name != "setCurrentVisibleApp", object->className());
            }
        }
    }

    // The shell's two file dialogs, when a name is typed that is not there: it is said without an event loop, so the window can go meanwhile.
    void aFileThatIsNotThereIsSaidWithoutALoop_data()
    {
        QTest::addColumn<bool>("folder");
        QTest::newRow("a theme file") << false;
        QTest::newRow("the catalogue's folder") << true;
    }
    void aFileThatIsNotThereIsSaidWithoutALoop()
    {
        QFETCH(bool, folder);
        auto window = std::make_unique<QWidget>();
        window->show();
        window->activateWindow();
        QTRY_COMPARE(QApplication::activeWindow(), window.get());
        folder ? m_window->chooseOfflineCatalogue() : m_window->chooseThemeFile();
        const QPointer<QFileDialog> dialog = shown<QFileDialog>().value(0);
        QVERIFY(dialog && dialog->parentWidget() == window.get());
        dialog->findChild<QLineEdit*>()->setText(QStringLiteral("nothing-of-this-name"));

        const int level = QThread::currentThread()->loopLevel();
        int during = -1;
        QTimer::singleShot(0, dialog, [&during, level] {
            during = QThread::currentThread()->loopLevel();
            if (during == level) return;
            for (auto* box : shown<QMessageBox>()) box->reject();   // else it would wait for good
        });
        QMetaObject::invokeMethod(dialog, "accept");
        QTRY_VERIFY(during >= 0);
        QCOMPARE(during, level);
        const QPointer<QMessageBox> box = shown<QMessageBox>().value(0);
        QVERIFY(box && box->text().contains(QStringLiteral("nothing-of-this-name")));
        QVERIFY(dialog->isVisible());   // to choose again
        window.reset();
        QVERIFY(!dialog && !box);
    }

    // Each of them opens among the person's files, whatever the program's working folder is, and the next one where they last chose something.
    void aFileDialogOpensAmongThePersonsFiles_data()
    {
        QTest::addColumn<QString>("which");
        for (const char* which : {"a theme file", "the catalogue's folder", "an app opens a file", "an app saves a file", "an app picks a file"})
            QTest::newRow(which) << QString::fromLatin1(which);
    }
    void aFileDialogOpensAmongThePersonsFiles()
    {
        QFETCH(QString, which);
        QTemporaryDir home, work, elsewhere;
        const QString former = QDir::currentPath();
        const QByteArray formerHome = qgetenv("HOME");
        qputenv("HOME", home.path().toUtf8());
        qputenv("CFFIXED_USER_HOME", home.path().toUtf8());   // what macOS goes by
        QDir::setCurrent(work.path());
        logos::views::lastDialogFolder().clear();
        const auto back = qScopeGuard([&] {
            QDir::setCurrent(former);
            qputenv("HOME", formerHome);
            qunsetenv("CFFIXED_USER_HOME");
            logos::views::lastDialogFolder().clear();
        });
        const auto dialogs = logos::views::ShellFileDialogs::platform();
        const auto opens = [&](const QString& dialog) {
            if (dialog == QLatin1String("a theme file")) m_window->chooseThemeFile();
            else if (dialog == QLatin1String("the catalogue's folder")) m_window->chooseOfflineCatalogue();
            else if (dialog == QLatin1String("an app opens a file")) dialogs.pick(nullptr, {}, [](const QString&) {});
            else if (dialog == QLatin1String("an app saves a file")) dialogs.save(nullptr, {}, [](const QString&) {});
            else logos::views::pickFileForView({}, {}, {}, this, [](const QVariantMap&, const QString&) {});
        };
        // Where it opens. Then this path is typed, or it is cancelled. One of them has an event loop of its own, so a timer does that.
        // Not with selectFile(): that does nothing once the name's field has the keyboard.
        const auto folderOf = [&](const QString& dialog, const QString& chosen = {}) {
            QString folder;
            QTimer look, late;
            connect(&look, &QTimer::timeout, this, [&] {
                auto* d = shown<QFileDialog>().value(0);
                if (!d) return;
                look.stop();
                folder = d->directory().canonicalPath();
                if (!chosen.isEmpty()) d->findChild<QLineEdit*>()->setText(chosen);
                QMetaObject::invokeMethod(d, chosen.isEmpty() ? "reject" : "accept");
            });
            connect(&late, &QTimer::timeout, this, [&] {   // else the next one would be taken for this one
                for (auto* d : shown<QFileDialog>()) d->reject();
                folder = QStringLiteral("no dialog came, or it did not close");
            });
            look.start(10);
            late.start(20000);
            opens(dialog);
            (void)QTest::qWaitFor([&] { return !folder.isEmpty() && shown<QFileDialog>().isEmpty(); }, 30000);
            return folder;
        };
        const auto at = [](const QString& path) { return QFileInfo(path).canonicalFilePath(); };

        QCOMPARE(folderOf(which), at(home.path()));   // there is nothing better in it
        const QString own = which.contains(QStringLiteral("saves")) ? QStringLiteral("Documents") : QStringLiteral("Downloads");
        for (const QString& folder : {QStringLiteral("Documents"), QStringLiteral("Downloads")}) QVERIFY(QDir(home.path()).mkdir(folder));
        QCOMPARE(folderOf(which), at(home.filePath(own)));

        const bool isFolder = which.contains(QStringLiteral("folder"));
        const QString chosen = elsewhere.filePath(QStringLiteral("one"));
        QVERIFY(isFolder ? QDir().mkdir(chosen) : which.contains(QStringLiteral("saves")) || QFile(chosen).open(QIODevice::WriteOnly));
        QCOMPARE(folderOf(which, chosen), at(home.filePath(own)));
        QCOMPARE(folderOf(QStringLiteral("an app saves a file")), at(elsewhere.path()));
        QVERIFY(elsewhere.remove());
        QCOMPARE(folderOf(which), at(home.filePath(own)));   // that one is gone
    }

    // They choose what is there. Qt's "Delete" would ask in an event loop too.
    void itsFileDialogsChangeNothing_data() { aFileThatIsNotThereIsSaidWithoutALoop_data(); }
    void itsFileDialogsChangeNothing()
    {
        QFETCH(bool, folder);
        QTemporaryDir place;
        QVERIFY(QDir(place.path()).mkdir(QStringLiteral("one")));
        folder ? m_window->chooseOfflineCatalogue() : m_window->chooseThemeFile();
        const std::unique_ptr<QFileDialog> dialog(shown<QFileDialog>().value(0));
        QVERIFY(dialog);
        dialog->setDirectory(place.path());
        dialog->setViewMode(QFileDialog::Detail);
        QVERIFY(!dialog->findChild<QToolButton*>(QStringLiteral("newFolderButton"))->isEnabled());
        auto* files = dialog->findChild<QTreeView*>(QStringLiteral("treeView"));
        QTRY_COMPARE(files->model()->rowCount(files->rootIndex()), 1);
        files->setCurrentIndex(files->model()->index(0, 0, files->rootIndex()));
        emit files->customContextMenuRequested(files->visualRect(files->currentIndex()).center());
        const auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        QStringList on;
        for (const QAction* action : menu->actions())
            if (action->isEnabled() && !action->isSeparator() && !action->isCheckable()) on << action->text();
        QCOMPARE(on, QStringList());
    }

    // The Runtime gives a removed instance's data to no other one. That is said before the yes, and not when modules are only stopped.
    void aSheetForRemovingSaysWhatANewInstallDoesNotGet_data()
    {
        QTest::addColumn<QStringList>("packages");
        QTest::addColumn<QString>("says");
        QTest::newRow("one") << QStringList{QStringLiteral("chat_ui")}
            << QStringLiteral("What this app has kept stays on this computer, but a new install does not get it.");
        QTest::newRow("several") << QStringList{QStringLiteral("chat_ui"), QStringLiteral("notes_ui")}
            << QStringLiteral("What these apps have kept stays on this computer, but new installs do not get it.");
        QTest::newRow("modules are stopped") << QStringList() << QString();
    }
    void aSheetForRemovingSaysWhatANewInstallDoesNotGet()
    {
        QFETCH(QStringList, packages);
        QFETCH(QString, says);
        if (packages.isEmpty())
            emit m_window->unloadCascadeConfirmationRequested(QStringLiteral("wallet_module"), {QStringLiteral("wallet_ui")});
        else
            emit m_window->uninstallPlanRequested({{QStringLiteral("batch"), packages}, {QStringLiteral("multi"), packages.size() > 1}});
        QTRY_COMPARE(sheets().size(), 1);
        const auto* notice = sheets().first()->findChild<QLabel*>(QStringLiteral("trustedUninstallRetainedNotice"));
        QCOMPARE(notice ? notice->text() : QString(), says);
        QVERIFY(!notice || notice->isVisible());
    }

    // What cannot be removed is not asked: the sheet says why, and has no Yes. Who asked hears what they hear after a no (HC-8).
    void aSheetForWhatCannotBeRemovedCanOnlyBeClosed()
    {
        auto* packages = m_window->findChild<PackageCoordinator*>();
        QVERIFY(packages);
        // Here no node says what needs it, so the plan gets it on its way to the sheet.
        disconnect(packages, &PackageCoordinator::uninstallPlanRequested, m_window.get(), &MainUIBackend::uninstallPlanRequested);
        connect(packages, &PackageCoordinator::uninstallPlanRequested, m_window.get(), [this](QVariantMap plan) {
            plan.insert(QStringLiteral("notPossible"), QStringLiteral("chat_ui is needed by notes_ui."));
            emit m_window->uninstallPlanRequested(plan);
        });
        m_module->ask(QStringLiteral("h1"), kUninstall, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        auto* sheet = qobject_cast<TrustedUninstallDialog*>(sheets().first());
        QVERIFY(sheet);
        QCOMPARE(sheet->findChild<QLabel*>(QStringLiteral("trustedUninstallHeading"))->text(), QStringLiteral("Uninstalling chat_ui is not possible"));
        QCOMPARE(sheet->findChild<QLabel*>(QStringLiteral("trustedUninstallNotPossible"))->text(), QStringLiteral("chat_ui is needed by notes_ui."));
        QVERIFY(!sheet->findChild<QLabel*>(QStringLiteral("trustedUninstallRetainedNotice")));
        QVERIFY(!yes(sheet)->isVisible() && !yes(sheet)->isEnabled());
        QCOMPARE(sheet->cancelButton()->text(), QStringLiteral("Close"));
        sheet->cancelButton()->click();
        QTRY_COMPARE(m_module->answers.size(), 1);
        QVERIFY2(m_module->answers.first().at(1).contains(QStringLiteral("cancelled")), qUtf8Printable(m_module->answers.first().at(1)));
        QVERIFY(shown<TrustedNoticeDialog>().isEmpty());
    }

    // Where logosd gives back what a removed app stored, the sheet says that, and the next install asks for it [G1508]. logosd and the
    // Package Manager are played.
    void whatAnAppStoredIsOfferedBack_data()
    {
        QTest::addColumn<bool>("keepsStates");
        QTest::addColumn<bool>("refusesTheMove");
        QTest::newRow("logosd gives it back") << true << false;
        QTest::newRow("it does not, or is not allowed to") << false << false;
        QTest::newRow("it offers it, and refuses the move") << true << true;
    }
    void whatAnAppStoredIsOfferedBack()
    {
        QFETCH(bool, keepsStates);
        QFETCH(bool, refusesTheMove);
        using played::Value;
        using played::field;
        cleanup();
        QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/ks-XXXXXX"));
        played::makeSession(dir.path(), /*packageManager=*/true, /*views=*/refusesTheMove);
        played::Logosd logosd(dir.path() + QStringLiteral("/run/logosctl.sock"));
        logosd.setModules({"intents_module"});
        if (refusesTheMove) {
            const Value no = Value::map({field("answer", Value::text("not-allowed")), field("refusal", Value::map({field("code", Value::text("other-publisher"))}))});
            logosd.refuses("basecamp_view", 4u);   // such a node has a view for the shell, and the window would wait for it
            logosd.nextMove(Value::map({field("result", Value::bytes(logos::sdk::cbor::encode(no))), field("status", Value::text("ok"))}));
        }
        if (keepsStates) {
            const auto state = [](const char* instance, const char* module) {
                return Value::map({field("instance", Value::text(instance)), field("size_bytes", Value::uint(14200000u)),
                                   field("facts", Value::map({field("module", Value::text(module)), field("version", Value::text("1.1.0")),
                                                              field("retired_seq", Value::uint(7u)), field("retired_at", Value::uint(1796299200u))}))});
            };
            logosd.keepsStates({state("m-old", "chat_ui_backend"), state("m-view", "chat_ui_view")});
        }
        played::LcnCall packages(dir.path() + QStringLiteral("/run/lcn_call.sock"));
        packages.works = true;
        const auto module = [](const char* name, const QJsonObject& configuration) {
            return QJsonObject{{QStringLiteral("module"), QLatin1String(name)}, {QStringLiteral("configuration"), configuration}};
        };
        const QJsonObject offered{
            {QStringLiteral("signer"), QJsonObject{{QStringLiteral("profile"), QStringLiteral("p")}, {QStringLiteral("public_key"), QString(96, QLatin1Char('a'))}}},
            {QStringLiteral("manifest_commitment"),
             QJsonObject{{QStringLiteral("commitment_model"), QStringLiteral("m")}, {QStringLiteral("hash_profile"), QStringLiteral("h")},
                         {QStringLiteral("hash_suite"), QStringLiteral("s")}, {QStringLiteral("value_root"), QString(64, QLatin1Char('1'))}}},
            {QStringLiteral("manifest"),
             QJsonObject{{QStringLiteral("modules"), QJsonArray{module("chat_ui_backend", {}),
                                                                module("chat_ui_view", {{QStringLiteral("root"), QStringLiteral("qt_view.config")}})}}}}};
        packages.setInstalled("[]", QJsonDocument(offered).toJson(QJsonDocument::Compact));
        if (refusesTheMove) {
            QJsonObject record{{QStringLiteral("identity"), QJsonObject{{QStringLiteral("package"), QStringLiteral("chat_ui")}, {QStringLiteral("version"), QStringLiteral("1.2.0")}}},
                               {QStringLiteral("modules"), QJsonArray{module("chat_ui_backend", {})}}};
            for (const QString& same : {QStringLiteral("signer"), QStringLiteral("manifest_commitment")}) record[same] = offered[same];
            packages.installs(QJsonDocument(record).toJson(QJsonDocument::Compact));
        }
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = dir.path();
        logos::lcn::LcnCoreRuntime core(std::move(c));
        core.start();
        QVERIFY(core.hasAnswered());
        const auto closed = qScopeGuard([&] {
            cleanup();
            (void)logos::lcn::workers::waitAll(60000);
            open(&m_core);   // for the test's own cleanup()
        });
        open(&core);
        if (QTest::currentTestFailed()) return;

        emit m_window->uninstallPlanRequested({{QStringLiteral("batch"), QStringList{QStringLiteral("chat_ui")}}});
        QTRY_COMPARE(sheets().size(), 1);
        QCOMPARE(sheets().first()->findChild<QLabel*>(QStringLiteral("trustedUninstallRetainedNotice"))->text(),
                 keepsStates ? QStringLiteral("What this app has stored stays on this computer. If you install it again, Logos Basecamp offers it back.")
                             : QStringLiteral("What this app has kept stays on this computer, but a new install does not get it."));
        sheets().first()->reject();
        QTRY_COMPARE(sheets().size(), 0);

        m_module->ask(QStringLiteral("h1"), kInstall, QStringLiteral("chat_ui"));
        look();
        QTRY_COMPARE_WITH_TIMEOUT(sheets().size(), 1, 20000);
        const auto* sheet = qobject_cast<TrustedInstallDialog*>(sheets().first());
        QVERIFY(sheet);
        const auto* tick = sheet->findChild<QCheckBox*>(QStringLiteral("trustedInstallUseKept"));
        QCOMPARE(tick && tick->isChecked() && tick->isVisible(), keepsStates);
        QCOMPARE(sheet->chosenState(), keepsStates ? QStringLiteral("m-old") : QString());   // the program's, not its view's
        // A logosd that does not know the question is not asked it.
        QCOMPARE(logosd.asked("kept-states"), keepsStates ? 1 : 0);

        // What the sheet has at the Yes is what the install goes on with.
        if (keepsStates)
            QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral("^StoreOrderRunner: chat_ui is set up with what m-old stored$")));
        yes(sheets().first())->click();
        QTRY_COMPARE_WITH_TIMEOUT(m_module->answers.size(), 1, 20000);
        QVERIFY2(!m_module->answers.first().at(1).contains(QStringLiteral("stored")), qUtf8Printable(m_module->answers.first().at(1)));
        QCOMPARE(logosd.asked("upgrade-instance"), refusesTheMove ? 1 : 0);   // in the others nothing is installed, so nothing moves
        if (!refusesTheMove) return;
        QVERIFY2(m_module->answers.first().at(1).contains(QStringLiteral("chat_ui 1.2.0 was not set up.")), qUtf8Printable(m_module->answers.first().at(1)));
        QCOMPARE(packages.removals(), std::vector<std::string>{"chat_ui 1.2.0"});
        QTRY_COMPARE(shown<TrustedNoticeDialog>().size(), 1);
        const QString said = words(shown<TrustedNoticeDialog>().first());
        QVERIFY2(said.contains(QStringLiteral("Couldn't Set Up App"))
                     && said.contains(QStringLiteral("What chat_ui stored before cannot be used by this install: it was installed from another publisher key.")), qUtf8Printable(said));
    }

    // An app whose install stopped in between is asked for once more when it is opened, and set up as it is installed [G1507]. The catalogue
    // does not have it any more. logosd and the Package Manager are played.
    void anAppWhoseInstallStoppedIsFinishedWhenItIsOpened()
    {
        using played::Value;
        using played::field;
        cleanup();
        QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/hi-XXXXXX"));
        played::makeSession(dir.path(), /*packageManager=*/true, /*views=*/false);
        played::Logosd logosd(dir.path() + QStringLiteral("/run/logosctl.sock"));
        logosd.setModules({"intents_module"});
        played::LcnCall packages(dir.path() + QStringLiteral("/run/lcn_call.sock"));
        packages.works = true;
        const QString folder = dir.filePath(QStringLiteral("a/chat_ui_view"));
        QVERIFY(QDir().mkpath(folder));
        const auto put = [&folder](const char* name, const QByteArray& bytes) {
            QFile f(folder + QLatin1Char('/') + QLatin1String(name));
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        const auto meta = logos::sdk::cbor::encode(Value::map({field("entry", Value::text("Main.qml")), field("title", Value::text("Chat")),
                                                               field("format", Value::uint(1u)), field("stub_format", Value::uint(1u))}));
        QVERIFY(put("Main.qml", "import QtQuick\nItem {}\n") &&
                put("view.cbor", QByteArray(reinterpret_cast<const char*>(meta.data()), qsizetype(meta.size()))));
        const auto module = [](const char* name) { return QJsonObject{{QStringLiteral("module"), QLatin1String(name)}}; };
        const QJsonObject record{
            {QStringLiteral("identity"), QJsonObject{{QStringLiteral("package"), QStringLiteral("chat_ui")}, {QStringLiteral("version"), QStringLiteral("1.2.0")}}},
            {QStringLiteral("signer"), QJsonObject{{QStringLiteral("profile"), QStringLiteral("p")}, {QStringLiteral("public_key"), QString(96, QLatin1Char('a'))}}},
            {QStringLiteral("manifest_commitment"),
             QJsonObject{{QStringLiteral("commitment_model"), QStringLiteral("m")}, {QStringLiteral("hash_profile"), QStringLiteral("h")},
                         {QStringLiteral("hash_suite"), QStringLiteral("s")}, {QStringLiteral("value_root"), QString(64, QLatin1Char('1'))}}},
            {QStringLiteral("modules"), QJsonArray{module("chat_ui_backend"), module("chat_ui_view")}},
            {QStringLiteral("artifacts"), QJsonArray{QJsonObject{{QStringLiteral("local_path"), folder + QStringLiteral("/view.cbor")}}}}};
        packages.setInstalled(QJsonDocument(QJsonArray{record}).toJson(QJsonDocument::Compact), {});
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = dir.path();
        logos::lcn::LcnCoreRuntime core(std::move(c));
        core.start();
        QVERIFY(core.hasAnswered());
        const auto closed = qScopeGuard([&] {
            cleanup();
            (void)logos::lcn::workers::waitAll(60000);
            open(&m_core);   // for the test's own cleanup()
        });
        open(&core);
        if (QTest::currentTestFailed()) return;
        auto* plugins = m_window->findChild<UIPluginManager*>();
        QVERIFY(plugins);
        const auto opened = [plugins] { return plugins->currentVisibleApp() == QLatin1String("chat_ui"); };

        // Who asked hears the same as for each app, whatever the person does.
        int asked = 0;
        const auto launched = [&](const char* app = "chat_ui") {
            const QString handle = QStringLiteral("l%1").arg(++asked);
            plugins->setWorkspaceApp(QStringLiteral("another_app"));
            m_module->launch(handle, QLatin1String(app));
            look();
            QElapsedTimer waited;
            waited.start();
            QTRY_VERIFY_WITH_TIMEOUT(m_module->answers.size() == asked && m_module->answers.last().first() == handle, 20000);
            QVERIFY2(waited.elapsed() >= 350, qPrintable(QString::number(waited.elapsed())));
            QVERIFY2(m_module->answers.last().at(1).contains(QStringLiteral("\"ok\":true")), qUtf8Printable(m_module->answers.last().at(1)));
            m_module->end(handle);
        };
        launched("no_such_app");
        QTRY_COMPARE_WITH_TIMEOUT(shown<TrustedNoticeDialog>().size(), 1, 20000);   // after the lists were read; the person hears that it is not there
        QVERIFY(sheets().isEmpty());
        shown<TrustedNoticeDialog>().first()->reject();
        QTRY_VERIFY(shown<TrustedNoticeDialog>().isEmpty());

        // The order would leave what is there as it is, so nobody is asked for a yes that changes nothing: its backend came with another
        // package, or logosd keeps states, and then it is not known whether an instance has taken one over (G1508).
        for (const bool keepsStates : {false, true}) {
            logosd.addInstance("m-left", "chat_ui_backend", keepsStates ? "chat_ui" : "another", "1.2.0");
            if (keepsStates) logosd.keepsStates({});
            launched();
            QTRY_COMPARE_WITH_TIMEOUT(shown<TrustedNoticeDialog>().size(), 1, 20000);
            const QString wayOut = words(shown<TrustedNoticeDialog>().first());
            QVERIFY2(wayOut.contains(QStringLiteral("chat_ui is not fully set up yet. What its install left cannot be used any more. Uninstall "
                                                    "it, then install it again.")), qUtf8Printable(wayOut));
            QVERIFY(sheets().isEmpty());
            shown<TrustedNoticeDialog>().first()->reject();
            QTRY_VERIFY(shown<TrustedNoticeDialog>().isEmpty());
            logosd.takeInstance("m-left");
            logosd.keepsNoStates();
        }

        QTest::ignoreMessage(QtInfoMsg, "basecamp: app_manager_ui asked for chat_ui whose install stopped in between");
        launched();
        QTRY_COMPARE_WITH_TIMEOUT(sheets().size(), 1, 20000);
        auto* sheet = qobject_cast<TrustedInstallDialog*>(sheets().first());
        QVERIFY(sheet && !opened());
        const auto text = [&sheet](const char* name) {
            const auto* label = sheet->findChild<QLabel*>(QLatin1String(name));
            return label && label->isVisible() ? label->text() : QString();
        };
        QCOMPARE(text("trustedInstallHeading"), QStringLiteral("Finish setting up package \"chat_ui\" (v1.2.0)?"));
        QVERIFY(text("trustedInstallStopped").startsWith(QStringLiteral("This app is installed, but its setup stopped")));
        QVERIFY(!text("trustedInstallSigner").isEmpty());   // as at each install
        QCOMPARE(text("trustedInstallRequester"), QString());
        QCOMPARE(yes(sheet)->text(), QStringLiteral("Set Up"));
        launched();   // once more, by somebody who is in a hurry
        QTest::qWait(500);
        QCOMPARE(sheets().size(), 1);
        QVERIFY(!opened() && shown<TrustedNoticeDialog>().isEmpty());

        // A no is the person's own, and not the last word.
        sheet->cancelButton()->click();
        QTRY_COMPARE(sheets().size(), 0);
        QTest::qWait(200);
        QVERIFY(shown<TrustedNoticeDialog>().isEmpty());
        launched();
        QTRY_COMPARE_WITH_TIMEOUT(sheets().size(), 1, 20000);

        // After a yes the order runs, over what is installed. Here it cannot end well, and the person hears it, once.
        yes(sheets().first())->click();
        QTRY_COMPARE_WITH_TIMEOUT(shown<TrustedNoticeDialog>().size(), 1, 20000);
        const QString said = words(shown<TrustedNoticeDialog>().first());
        QVERIFY2(said.contains(QStringLiteral("Couldn't Set Up App")) && said.contains(QStringLiteral("chat_ui 1.2.0")), qUtf8Printable(said));
        shown<TrustedNoticeDialog>().first()->reject();
        QTest::qWait(300);
        QVERIFY(sheets().isEmpty() && shown<TrustedNoticeDialog>().isEmpty());
        QVERIFY(packages.removals().empty());   // it was there before
        QCOMPARE(m_module->answers.size(), asked);

        // Under another question an install may be on its way, and this app is then not one that stopped.
        m_module->ask(QStringLiteral("h1"), kUninstall, QStringLiteral("notes_ui"));
        look();
        QTRY_COMPARE(sheets().size(), 1);
        launched();
        QTRY_VERIFY_WITH_TIMEOUT(opened(), 20000);
        QCOMPARE(packageOf(sheets().value(0)), QStringLiteral("notes_ui"));
        QCOMPARE(sheets().size(), 1);
        m_module->end(QStringLiteral("h1"));
        look();
        QTRY_COMPARE(sheets().size(), 0);

        // The Runtime's list cannot be read: it is not known that the view was not made.
        logosd.noAnswerTo("list_modules", /*isDone=*/false, 1000);
        launched();
        QTRY_VERIFY_WITH_TIMEOUT(opened(), 20000);
        QVERIFY(sheets().isEmpty());
        logosd.noAnswerTo("list_modules", /*isDone=*/false, 0);

        // Somebody has set it up meanwhile.
        logosd.addInstance("m-1", "chat_ui_view");
        launched();
        QTRY_VERIFY_WITH_TIMEOUT(opened(), 20000);
        QVERIFY(sheets().isEmpty());
        launched();   // an app that the shell knows now
        QVERIFY(opened() && sheets().isEmpty());
    }

    // Each plan of an uninstall has its request's id, that for several packages too, which only an app in the shell asks for.
    void aPlanNamesItsRequest_data()
    {
        QTest::addColumn<QStringList>("packages");
        QTest::newRow("one") << QStringList{QStringLiteral("chat_ui")};
        QTest::newRow("several") << QStringList{QStringLiteral("chat_ui"), QStringLiteral("notes_ui")};
    }
    void aPlanNamesItsRequest()
    {
        QFETCH(QStringList, packages);
        PackageCoordinator packagesOf(nullptr, nullptr, nullptr, {});
        QSignalSpy plan(&packagesOf, &PackageCoordinator::uninstallPlanRequested);
        QSignalSpy ended(&packagesOf, &PackageCoordinator::confirmationWithdrawn);
        packagesOf.beginPackageConfirmation(QStringLiteral("h1"), QStringLiteral("basecamp.confirm_uninstall"),
                                            {{QStringLiteral("names"), packages}}, QStringLiteral("package_manager_ui"));
        QCOMPARE(plan.size(), 1);
        packagesOf.shellIntentEnded(QStringLiteral("h1"));
        QCOMPARE(ended.size(), 1);
        QCOMPARE(plan.first().first().toMap().value(QStringLiteral("requestId")), ended.first().first());
    }
};

QTEST_MAIN(RequestEndTest)
#include "request_end_test.moc"
