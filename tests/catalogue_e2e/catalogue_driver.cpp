// The settings' "Offline catalogue" on a session that runs [G1479]: MainUIBackend, its controller and the sheet, as the window has
// them, with somebody who presses the buttons. It stands beside lcn-pkg, as the window's program does.
//
//   catalogue_driver SESSION state             what the page says, and what the Package Manager offers
//   catalogue_driver SESSION add FOLDER        the button, the system's dialog, the sheet, "Trust and add"
//   catalogue_driver SESSION cancel FOLDER     the same with "Cancel"
//   catalogue_driver SESSION remove            "Remove the catalogue"
//   catalogue_driver SESSION damaged FOLDER    adds it, and damages the new list in the store between logosd's yes and the Package
//                                              Manager's reading of it
//
// Each prints lines `state: KIND APPS`, `offered: APPS`, `sheet: NAME VERSION`, `said: TEXT`, `refused: TEXT`.

#include "MainUIBackend.h"
#include "dialogs/TrustedCatalogueDialog.h"
#include "dialogs/TrustedDialogsController.h"
#include "lcn/CatalogueOps.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/OfflineCatalogue.h"
#include "lcn/WorkerThreads.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QThread>

#include <functional>
#include <iostream>

namespace {

void say(const char* what, const QString& text) { std::cout << what << ": " << text.toStdString() << std::endl; }

[[noreturn]] void fail(const QString& why) {
    std::cerr << "FAIL: " << why.toStdString() << std::endl;
    std::_Exit(1);
}

void until(const char* what, const std::function<bool()>& done, int seconds = 180) {
    QElapsedTimer time;
    time.start();
    while (!done()) {
        if (time.elapsed() > seconds * 1000) fail(QStringLiteral("no %1 within %2 s").arg(QLatin1String(what)).arg(seconds));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(10);
    }
}

template <typename T>
T* shown(const char* name = nullptr) {
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* t = qobject_cast<T*>(w); t && t->isVisible() && (!name || t->objectName() == QLatin1String(name))) return t;
    return nullptr;
}

QString step(const MainUIBackend& window) { return window.offlineCatalogue().value(QStringLiteral("step")).toString(); }

void state(MainUIBackend& window, const logos::lcn::LcnCoreRuntime& node) {
    window.refreshOfflineCatalogue();
    until("state", [] { return logos::lcn::workers::running() == 0; });
    QCoreApplication::processEvents();
    const QVariantMap s = window.offlineCatalogue();
    say("state", s.value(QStringLiteral("kind")).toString() + QLatin1Char(' ') + s.value(QStringLiteral("apps")).toStringList().join(QLatin1Char(',')));
    QString why;
    const auto offered = logos::lcn::catalogueOps(node, {}).listed(&why);
    say("offered", offered ? offered->join(QLatin1Char(',')) : QStringLiteral("nothing, ") + why);
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    if (argc < 3) return 2;
    const QString session = QString::fromLocal8Bit(argv[1]), command = QString::fromLocal8Bit(argv[2]);
    const QString folder = argc > 3 ? QDir(QString::fromLocal8Bit(argv[3])).absolutePath() : QString();

    logos::lcn::NodeConnectionConfig config;
    config.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
    config.sessionDir = session;
    logos::lcn::LcnCoreRuntime node(config);
    node.start();
    if (!node.isConnected()) fail(QStringLiteral("not connected: ") + node.lastError());

    if (command == QLatin1String("damaged")) {
        const QString lcnPkg = logos::lcn::lcnPkgBeside(QCoreApplication::applicationDirPath());
        auto ops = logos::lcn::catalogueOps(node, lcnPkg);
        logos::lcn::OfflineCatalogue probe(session, node.pmStateDir(), {}, ops);
        const auto checked = probe.check(folder);
        if (!checked.offer) fail(checked.refusal);
        int pins = 0;
        const auto pin = ops.reloadCatalog;
        ops.reloadCatalog = [&](const logos::lcn::CataloguePin& p, QString* err) {
            if (++pins == 1) {
                QDirIterator found(session, {QString::fromLatin1(p.object.toHex())}, QDir::Files, QDirIterator::Subdirectories);
                QFile list(found.hasNext() ? found.next() : QString());
                if (!list.open(QIODevice::ReadWrite) || !list.seek(40) || list.write("damaged!") != 8) fail(QStringLiteral("no list to damage"));
            }
            const bool ok = pin(p, err);
            say("pin", ok ? QStringLiteral("logosd says ok") : QStringLiteral("refused"));
            return ok;
        };
        logos::lcn::OfflineCatalogue catalogue(session, node.pmStateDir(), {}, ops);
        const auto outcome = catalogue.add(*checked.offer);
        say(outcome.ok ? "said" : "refused", outcome.message);
        return 0;
    }

    LogosBasecamp::HostProfile profile;
    profile.useUserModules = false;
    profile.intentsModule = false;
    MainUIBackend window(&node, profile);
    QWidget parent;
    parent.show();
    lcn_trusted_qt_host_v1_t host{};
    host.version = LCN_TRUSTED_QT_HOST_VERSION;
    host.size = sizeof host;
    host.trust_dialog = [](void*, void* dialog) { return dialog; };
    logos::dialogs::TrustedDialogsController dialogs(&window, &parent, &host);
    QString refused;
    QObject::connect(&window, &MainUIBackend::startupNoticeRequested, &parent, [&refused](const QString&, const QString&, const QString& text) { refused = text; });

    if (command == QLatin1String("add") || command == QLatin1String("cancel")) {
        window.chooseOfflineCatalogue();
        until("dialog", [] { return shown<QFileDialog>("offlineCatalogue.folderDialog") != nullptr; }, 20);
        auto* chooser = shown<QFileDialog>("offlineCatalogue.folderDialog");
        chooser->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(folder);
        if (!QMetaObject::invokeMethod(chooser, "accept")) fail(QStringLiteral("the dialog takes no folder"));
        until("start", [&] { return !step(window).isEmpty() || !refused.isEmpty(); }, 20);
        until("sheet or answer", [&] { return shown<logos::dialogs::TrustedCatalogueDialog>() || step(window).isEmpty(); });
        if (auto* sheet = shown<logos::dialogs::TrustedCatalogueDialog>()) {
            const auto* apps = sheet->findChild<QListWidget*>(QStringLiteral("trustedCatalogueApps"));
            for (int i = 0; i < apps->count(); ++i) say("sheet", apps->item(i)->text());
            say("warning", sheet->findChild<QWidget*>(QStringLiteral("trustedCatalogueForTestsWarning")) ? QStringLiteral("for tests") : QStringLiteral("none"));
            // The window stays with this session until it is through.
            const QVariantMap other = window.connectExternalLocal(session + QStringLiteral("-other"));
            say("another session", other.value(QStringLiteral("ok")).toBool() ? QStringLiteral("connected") : other.value(QStringLiteral("error")).toString());
            (command == QLatin1String("add") ? sheet->addButton() : sheet->cancelButton())->click();
            until("end", [&] { return step(window).isEmpty(); });
        }
    } else if (command == QLatin1String("remove")) {
        window.removeOfflineCatalogue();
        until("end", [&] { return step(window).isEmpty(); });
    } else if (command != QLatin1String("state")) {
        return 2;
    }
    until("notice", [] { return logos::lcn::workers::running() == 0; });
    QCoreApplication::processEvents();
    if (!refused.isEmpty()) say("refused", refused);
    const QString said = window.offlineCatalogue().value(QStringLiteral("said")).toString();
    if (!said.isEmpty()) say("said", said);
    state(window, node);
    dialogs.closeAll();
    return 0;
}
