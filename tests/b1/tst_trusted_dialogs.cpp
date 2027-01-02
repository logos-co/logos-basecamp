// tst_trusted_dialogs.cpp: Verifies all Widgets decision dialogs (`app/dialogs/`, `G1263`, `O15`),
// Form A Wayland keyboard focus revocation via `FormACompositor` + `lcn_trusted_qt_host_v1` (`NC-B1-7`),
// and removal of all 7 QML decision dialogs from `OverlayDialogs.qml`.

#include "dialogs/ConsentPromptDialog.h"
#include "dialogs/TrustedApprovalDialog.h"
#include "dialogs/TrustedCatalogueDialog.h"
#include "dialogs/TrustedDialogUtil.h"
#include "dialogs/TrustedInstallDialog.h"
#include "dialogs/TrustedIntentChooserDialog.h"
#include "dialogs/TrustedNoticeDialog.h"
#include "notice/NoticeWindow.h"
#include "dialogs/TrustedUninstallDialog.h"
#include "dialogs/WindowRestartDialog.h"
#if defined(__linux__)
#include "views/FormAViewManager.h"
#endif

#include <QApplication>
#include <QCheckBox>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QWidget>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#if defined(__linux__)
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cassert>
#include <cerrno>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

namespace {

// Minimal in-process single-image `lcn_trusted_qt_host_v1_t` fixture wiring
// `trust_dialog` -> `register_trusted_dialog_observer` (mirroring `lcn-qt-host`!).
struct FakeHostCtx {
    lcn_trusted_dialog_observer_fn observer = nullptr;
    void* observerUser = nullptr;
    int openCount = 0;

    void notify(bool open) {
        if (observer) observer(observerUser, open ? 1 : 0);
    }
};

void* hostTrustDialog(void* ctxVoid, void* dlgVoid) {
    auto* ctx = static_cast<FakeHostCtx*>(ctxVoid);
    auto* dlg = static_cast<QDialog*>(dlgVoid);
    if (!ctx || !dlg) return nullptr;
    QObject::connect(dlg, &QDialog::finished, dlg, [ctx](int) {
        if (ctx->openCount > 0) --ctx->openCount;
        if (ctx->openCount == 0) ctx->notify(false);
    });
    // Track show/open via event filter so `open()` immediately notifies observers.
    struct ShowFilter : QObject {
        FakeHostCtx* ctx;
        bool active = false;
        ShowFilter(FakeHostCtx* c, QObject* p) : QObject(p), ctx(c) {}
        bool eventFilter(QObject*, QEvent* ev) override {
            if (ev->type() == QEvent::Show && !active) {
                active = true;
                ++ctx->openCount;
                ctx->notify(true);
            } else if ((ev->type() == QEvent::Hide || ev->type() == QEvent::Close) && active) {
                active = false;
                if (ctx->openCount > 0) --ctx->openCount;
                if (ctx->openCount == 0) ctx->notify(false);
            }
            return false;
        }
    };
    dlg->installEventFilter(new ShowFilter(ctx, dlg));
    return dlg;
}

int hostRegisterObserver(void* ctxVoid, lcn_trusted_dialog_observer_fn fn, void* user) {
    auto* ctx = static_cast<FakeHostCtx*>(ctxVoid);
    if (!ctx) return -1;
    ctx->observer = fn;
    ctx->observerUser = user;
    return 0;
}

void assertCommonDialogInvariants(QDialog* dlg) {
    assert(dlg != nullptr);
    assert(dlg->windowModality() == Qt::WindowModal);
    assert(!dlg->testAttribute(Qt::WA_DeleteOnClose));
    // Every QLabel inside a trusted dialog MUST use Qt::PlainText (no HTML injection!).
    const auto labels = dlg->findChildren<QLabel*>();
    assert(!labels.isEmpty());
    for (QLabel* lbl : labels) {
        assert(lbl->textFormat() == Qt::PlainText);
    }
}

void testAllTrustedDialogsAndFocusRevocation() {
    FakeHostCtx ctx;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &ctx;
    table.trust_dialog = &hostTrustDialog;
    table.register_trusted_dialog_observer = &hostRegisterObserver;

    QWidget parentWin;
    parentWin.resize(800, 600);
    parentWin.show();
    QApplication::processEvents();

#if defined(__linux__)
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());
    logos::views::FormAViewManager formA(&table, &parentWin, tmpDir.path() + "/saves.cbor");
    QString err;
    assert(formA.start(&err));
    assert(!formA.isTrustedDialogOpen());
#endif

    auto verifyOpenAndClose = [&](QDialog* dlg) {
        assertCommonDialogInvariants(dlg);
        dlg->open();
        QApplication::processEvents();
#if defined(__linux__)
        // CRITICAL (`NC-B1-7`): opening ANY trusted dialog MUST flip FormACompositor's
        // trusted-dialog flag to true (revoking Wayland keyboard focus from embedded views)!
        assert(formA.isTrustedDialogOpen());
#endif
        dlg->reject();
        QApplication::processEvents();
#if defined(__linux__)
        assert(!formA.isTrustedDialogOpen());
#endif
    };

    // 1. TrustedInstallDialog
    {
        logos::dialogs::InstallDialogSpec d;
        d.packageName = QStringLiteral("wallet_app");
        d.version = QStringLiteral("1.2.3");
        d.requesterName = QStringLiteral("<b>Untrusted HTML</b>");
        d.publisherDescription = QStringLiteral("<a href='evil'>Click</a>");
        d.requestedPermissions = {QStringLiteral("net-outbound"), QStringLiteral("display")};
        logos::dialogs::TrustedInstallDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // 2. TrustedUninstallDialog
    {
        logos::dialogs::UninstallDialogSpec d;
        d.targets = {QStringLiteral("wallet_app")};
        d.stoppedModules = {QStringLiteral("swap_app")};
        logos::dialogs::TrustedUninstallDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // 3. TrustedIntentChooserDialog
    {
        logos::dialogs::IntentChooserSpec d;
        d.dispatchId = QStringLiteral("disp-1");
        d.intentName = QStringLiteral("wallet.pay");
        d.requesterName = QStringLiteral("external link");
        d.fromExternalLink = true;
        d.choices = {{QStringLiteral("wallet_ui"), QStringLiteral("Wallet UI"), false}};
        logos::dialogs::TrustedIntentChooserDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // 4. TrustedApprovalDialog
    {
        logos::dialogs::ApprovalDialogSpec d;
        d.consumerInstance = QStringLiteral("wallet_ui");
        d.targetProvider = QStringLiteral("net-outbound");
        d.scopeSummary = QStringLiteral("Allows outbound TCP on port 443");
        d.untrustedReason = QStringLiteral("<b>Need internet</b>");
        logos::dialogs::TrustedApprovalDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // 5. TrustedNoticeDialog
    {
        logos::dialogs::TrustedNoticeDialog dlg(
            QStringLiteral("Install Failed"),
            QStringLiteral("Package verification failed"),
            QStringLiteral("Stub digest mismatch"),
            {QStringLiteral("b1_probe_view")},
            &parentWin,
            &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // [G1479] TrustedCatalogueDialog
    {
        logos::dialogs::CatalogueDialogSpec d;
        d.publisher = QStringLiteral("Logos Basecamp");
        d.apps = {{QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), {}}};
        logos::dialogs::TrustedCatalogueDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

    // 6. ConsentPromptDialog
    {
        logos::dialogs::ConsentPromptViewModel d;
        d.authenticatedCallerBadge = QStringLiteral("wallet_backend (package wallet@1.0.0)");
        d.purpose = logos::dialogs::ConsentPurpose::Create;
        d.untrustedMessage = QStringLiteral("Create a new vault passphrase");
        d.minBytes = 6;
        d.maxBytes = 128;
        logos::dialogs::ConsentPromptDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        verifyOpenAndClose(&dlg);
    }

#if defined(__linux__)
    formA.shutdown();
#endif
    std::cout << "[PASS] testAllTrustedDialogsAndFocusRevocation\n";
}

#if defined(__linux__)
// Core opens a view's channel once, as soon as the shell is ready, and that can be before its window is there [G1517].
void testAViewThatIsThereBeforeTheWindow() {
    struct Host {
        lcn_host_channel_fn fn = nullptr;
        void* user = nullptr;
    } host;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &host;
    table.register_channel_handler = [](void* ctx, lcn_host_channel_fn fn, void* user) {
        *static_cast<Host*>(ctx) = {fn, user};
        return 0;
    };
    // A view's end of the channel: it has said "hello" at once, as views do.
    const auto comes = [&host](const char* view) {
        int ends[2];
        assert(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, ends) == 0);
        const char hello[] = "\x00\x00\x00\x17\xa2\x64kind\x65hello\x68versions\x81\x02";
        assert(::write(ends[1], hello, sizeof(hello) - 1) == static_cast<ssize_t>(sizeof(hello) - 1));
        host.fn(host.user, "surface", view, view, ends[0]);
        return ends[1];
    };
    const auto isClosed = [](int fd) {
        char some[256];
        ssize_t n = 0;
        while ((n = ::recv(fd, some, sizeof(some), 0)) > 0) {}
        return n == 0 || errno == ECONNRESET;   // the second: with its "hello" still unread
    };
    QTemporaryDir folder;
    std::vector<int> views;
    {
        logos::views::FormAViewManager formA(&table, nullptr, folder.path() + "/saves.cbor");
        QStringList connected;
        QObject::connect(&formA, &logos::views::FormAViewManager::viewConnected, [&](const QString& view) { connected << view; });
        assert(formA.listen() && host.fn != nullptr);
        views = {comes("one_view"), comes("other_view")};
        QApplication::processEvents();
        assert(connected.isEmpty() && !isClosed(views[0]) && !isClosed(views[1]));
        assert(formA.start());
        views.push_back(comes("later_view"));
        for (QDeadlineTimer wait(5000); connected.size() < 3 && !wait.hasExpired();) QApplication::processEvents(QEventLoop::AllEvents, 20);
        connected.sort();
        assert(connected == QStringList({"later_view", "one_view", "other_view"}));
        assert(!isClosed(views[0]));
    }
    assert(host.fn == nullptr && isClosed(views[0]));
    {   // The shell ends before its window was there.
        logos::views::FormAViewManager formA(&table, nullptr, folder.path() + "/saves.cbor");
        assert(formA.listen());
        views.push_back(comes("one_view"));
    }
    assert(host.fn == nullptr && isClosed(views.back()));
    {   // One of them may not be shown.
        logos::views::FormAViewManager formA(&table, nullptr, folder.path() + "/saves.cbor");
        QStringList connected, leftOut;
        QObject::connect(&formA, &logos::views::FormAViewManager::viewConnected, [&](const QString& view) { connected << view; });
        QObject::connect(&formA, &logos::views::FormAViewManager::viewLeftOut, [&](const QString& view) { leftOut << view; });
        assert(formA.listen());
        views.push_back(comes("one_view"));
        views.push_back(comes("other_view"));
        assert(formA.start(nullptr, [](const QString& view) { return view == "other_view"; }));
        assert(isClosed(views[views.size() - 2]));
        views.push_back(comes("two_view"));   // the window was faster than core: it comes by itself all the same
        assert(isClosed(views.back()));
        formA.isAskedFor("one_view", "one_view");
        views.push_back(comes("one_view"));   // the person opens it, and then it is a view like any other
        for (QDeadlineTimer wait(5000); connected.size() < 2 && !wait.hasExpired();) QApplication::processEvents(QEventLoop::AllEvents, 20);
        connected.sort();
        assert(connected == QStringList({"one_view", "other_view"}) && leftOut == QStringList({"one_view", "two_view"}));
        assert(!isClosed(views.back()));
        views.push_back(comes("two_view"));
        assert(isClosed(views.back()));   // one that is asked for lets no other in
    }
    {   // The host has read its handler, and calls it only when the shell has ended: it does not wait for such a call.
        auto formA = std::make_unique<logos::views::FormAViewManager>(&table, nullptr, folder.path() + "/saves.cbor");
        assert(formA->listen() && formA->start());
        const Host before = host;
        formA->shutdown();
        host = before;
        views.push_back(comes("one_view"));
        assert(isClosed(views.back()));   // a view whose channel is kept waits for a picture without end
        formA.reset();
        host = before;
        views.push_back(comes("one_view"));
        assert(isClosed(views.back()));
    }
    for (const int fd : views) ::close(fd);
    std::cout << "[PASS] testAViewThatIsThereBeforeTheWindow\n";
}
#endif

void testOverlayDialogsQmlHasZeroDecisionDialogs() {
    const QString repoRoot = QString::fromUtf8(qgetenv("BASECAMP_SOURCE_DIR"));
    assert(!repoRoot.isEmpty());
    QFile f(repoRoot + QStringLiteral("/src/Basecamp/Shell/OverlayDialogs.qml"));
    assert(f.open(QIODevice::ReadOnly));
    const QString src = QString::fromUtf8(f.readAll());

    // All 7 QML decision dialogs MUST be absent from OverlayDialogs.qml!
    const QStringList forbidden = {
        QStringLiteral("installGateDialog"),
        QStringLiteral("upgradeCascadeDialog"),
        QStringLiteral("uninstallDialog"),
        QStringLiteral("unloadCascadeDialog"),
        QStringLiteral("intentChooserDialog"),
        QStringLiteral("intentInstallDialog"),
        QStringLiteral("missingDepsDialog"),
        QStringLiteral("installErrorDialog"),
        QStringLiteral("loadFailedDialog"),
    };
    for (const QString& id : forbidden) {
        assert(!src.contains(id));
    }
    assert(src.contains(QStringLiteral("linkFailedToast")));
    assert(src.contains(QStringLiteral("launcherToast")));
    assert(src.contains(QStringLiteral("sidebarTip")));
    std::cout << "[PASS] testOverlayDialogsQmlHasZeroDecisionDialogs\n";
}

void testWindowsO11UnsandboxedNotice() {
    FakeHostCtx ctx;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &ctx;
    table.trust_dialog = &hostTrustDialog;
    table.register_trusted_dialog_observer = &hostRegisterObserver;

    QWidget parentWin;
    parentWin.resize(800, 600);
    parentWin.show();
    QApplication::processEvents();

    // 1. O11 enabled (`unsandboxedBackendNotice = true`): prominent authenticated warning box,
    //    strictly outside publisher untrusted description, OS-enforced perms separated out of
    //    enforced `"Requested permissions:"`, Cancel remains default button!
    {
        logos::dialogs::InstallDialogSpec d;
        d.packageName = QStringLiteral("storage_app");
        d.version = QStringLiteral("0.2.0");
        d.requesterName = QStringLiteral("package_manager_ui");
        d.publisherDescription = QStringLiteral("Storage app publisher text");
        d.unsandboxedBackendNotice = true;
        d.requestedPermissions = {
            QStringLiteral("logos-core-nim.fs-read"),
            QStringLiteral("net-outbound"),
            QStringLiteral("process-spawn"),
            QStringLiteral("consent_prompt"),
            QStringLiteral("intents"),
            QStringLiteral("logos-core-nim.host-ambient"),
        };

        logos::dialogs::TrustedInstallDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        assertCommonDialogInvariants(&dlg);

        // Authenticated O11 warning box exists and is NOT a child of the untrusted publisher box!
        auto* warnBox = dlg.findChild<QFrame*>(QStringLiteral("trustedInstallWindowsUnsandboxedWarning"));
        assert(warnBox != nullptr);
        auto* pubBox = dlg.findChild<QWidget*>(QStringLiteral("trustedInstallPublisherDesc"));
        assert(pubBox != nullptr);
        assert(!pubBox->isAncestorOf(warnBox));

        auto* warnBody = dlg.findChild<QLabel*>(QStringLiteral("trustedInstallWindowsUnsandboxedBody"));
        assert(warnBody != nullptr);
        assert(warnBody->textFormat() == Qt::PlainText);
        // The words whole: each part names something that an app's program can do there.
        assert(warnBody->text() == QStringLiteral(
            "On Linux and macOS, Logos Basecamp limits what an app's program can reach. On Windows it cannot do that yet. "
            "If you install or update this app, its program can do everything you can do on this computer: read and change "
            "your files, use the network, and control other programs. That includes Logos Basecamp, its approvals and the "
            "passwords you type into it. Install it only if you trust its publisher completely."));
        auto* warnTitle = dlg.findChild<QLabel*>(QStringLiteral("trustedInstallWindowsUnsandboxedTitle"));
        assert(warnTitle != nullptr);
        assert(warnTitle->text() == QStringLiteral("Logos Basecamp cannot limit this app on Windows"));

        // Enforced list MUST NOT contain OS-enforced permissions (`fs-read`, `net-outbound`, `process-spawn`)!
        auto* enforcedList = dlg.findChild<QListWidget*>(QStringLiteral("trustedInstallPermissions"));
        assert(enforcedList != nullptr);
        QStringList enforcedItems;
        for (int i = 0; i < enforcedList->count(); ++i) {
            enforcedItems << enforcedList->item(i)->text();
        }
        assert(enforcedItems.contains(QStringLiteral("consent_prompt")));
        assert(enforcedItems.contains(QStringLiteral("intents")));
        assert(enforcedItems.contains(QStringLiteral("logos-core-nim.host-ambient")));
        assert(!enforcedItems.contains(QStringLiteral("logos-core-nim.fs-read")));
        assert(!enforcedItems.contains(QStringLiteral("net-outbound")));
        assert(!enforcedItems.contains(QStringLiteral("process-spawn")));

        // Unenforced OS permissions MUST appear in the separate explicitly-labeled list!
        auto* unenforcedList = dlg.findChild<QListWidget*>(QStringLiteral("trustedInstallUnenforcedPermissions"));
        assert(unenforcedList != nullptr);
        QStringList unenforcedItems;
        for (int i = 0; i < unenforcedList->count(); ++i) {
            unenforcedItems << unenforcedList->item(i)->text();
        }
        assert(unenforcedItems.contains(QStringLiteral("logos-core-nim.fs-read")));
        assert(unenforcedItems.contains(QStringLiteral("net-outbound")));
        assert(unenforcedItems.contains(QStringLiteral("process-spawn")));

        auto* unenforcedHeading = dlg.findChild<QLabel*>(QStringLiteral("trustedInstallUnenforcedPermissionsHeading"));
        assert(unenforcedHeading != nullptr);
        assert(unenforcedHeading->text() ==
               QStringLiteral("The app asks for these permissions. On Windows, Logos Basecamp cannot enforce them:"));

        // Cancel MUST remain the default button.
        assert(dlg.cancelButton() != nullptr && dlg.cancelButton()->isDefault());
        assert(dlg.confirmButton() != nullptr && !dlg.confirmButton()->isDefault());
    }

    // 2. O11 disabled (`unsandboxedBackendNotice = false`): no Windows notice rendered, permissions stay together.
    {
        logos::dialogs::InstallDialogSpec d;
        d.packageName = QStringLiteral("linux_app");
        d.version = QStringLiteral("0.2.0");
        d.unsandboxedBackendNotice = false;
        d.requestedPermissions = {QStringLiteral("fs-read"), QStringLiteral("consent_prompt")};
        logos::dialogs::TrustedInstallDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        assert(dlg.findChild<QFrame*>(QStringLiteral("trustedInstallWindowsUnsandboxedWarning")) == nullptr);
        assert(dlg.findChild<QListWidget*>(QStringLiteral("trustedInstallUnenforcedPermissions")) == nullptr);
        auto* permList = dlg.findChild<QListWidget*>(QStringLiteral("trustedInstallPermissions"));
        assert(permList != nullptr && permList->count() == 2);
        assert(dlg.findChild<QFrame*>(QStringLiteral("trustedInstallSharedWindowWarning")) == nullptr);
    }

    // [G1507] An app whose install stopped in between is installed already: the warnings do not speak of installing it.
    {
        logos::dialogs::InstallDialogSpec d;
        d.finishesSetup = true;
        d.packageName = QStringLiteral("half_app");
        d.version = QStringLiteral("0.2.0");
        d.unsandboxedBackendNotice = true;
        d.sharedWindowWhere = QStringLiteral("On Windows");
        logos::dialogs::TrustedInstallDialog dlg(d, &parentWin, &table);
        for (const char* name : {"trustedInstallWindowsUnsandboxedBody", "trustedInstallSharedWindowBody"}) {
            const auto* body = dlg.findChild<QLabel*>(QLatin1String(name));
            assert(body && body->text().contains(QStringLiteral("If you set this app up, its ")));
            assert(body->text().endsWith(QStringLiteral(" Set it up only if you trust its publisher completely.")));
            assert(!body->text().contains(QStringLiteral("nstall it")) && !body->text().contains(QLatin1Char('%')));
        }
    }

    // 3. [G1476] Where only the app's screen shares the window's program: nothing asks again before it opens, so the sheet
    //    says all that the screen can do. For an install and an update, and outside the publisher's words.
    for (const bool upgrade : {false, true}) {
        logos::dialogs::InstallDialogSpec d;
        d.isUpgrade = upgrade;
        d.packageName = QStringLiteral("mac_app");
        d.version = QStringLiteral("0.2.0");
        d.publisherDescription = QStringLiteral("Publisher text");
        d.sharedWindowWhere = QStringLiteral("On macOS");
        d.requestedPermissions = {QStringLiteral("fs-read"), QStringLiteral("consent_prompt")};
        logos::dialogs::TrustedInstallDialog dlg(d, &parentWin, &table);
        assert(dlg.isTrusted());
        assertCommonDialogInvariants(&dlg);
        auto* box = dlg.findChild<QFrame*>(QStringLiteral("trustedInstallSharedWindowWarning"));
        auto* publisher = dlg.findChild<QWidget*>(QStringLiteral("trustedInstallPublisherDesc"));
        assert(box && publisher && !publisher->isAncestorOf(box));
        auto* title = dlg.findChild<QLabel*>(QStringLiteral("trustedInstallSharedWindowTitle"));
        auto* body = dlg.findChild<QLabel*>(QStringLiteral("trustedInstallSharedWindowBody"));
        assert(title && title->text() == QStringLiteral("This app's screen runs inside Logos Basecamp"));
        assert(body && body->textFormat() == Qt::PlainText);
        assert(body->text() == QStringLiteral(
            "On macOS an app's screen is part of Logos Basecamp's own program, and Basecamp cannot limit it. If you install this app, "
            "its screen can do everything you can do on this computer: read and change your files, use the network and control other "
            "programs. That includes Logos Basecamp itself: approving requests, installing apps and reading the passwords you type into "
            "it. Install it only if you trust its publisher completely."));
        // The app's own program is held back there, so its permissions stay in one list, and Windows' words are not said.
        assert(dlg.findChild<QFrame*>(QStringLiteral("trustedInstallWindowsUnsandboxedWarning")) == nullptr);
        auto* permissions = dlg.findChild<QListWidget*>(QStringLiteral("trustedInstallPermissions"));
        assert(permissions && permissions->count() == 2);
        assert(dlg.cancelButton()->isDefault());

        // All of it can be read, also when the publisher's verdict comes to a sheet that is open.
        const auto whole = [&]() { return body->height() >= body->heightForWidth(body->width()); };
        dlg.show();
        QApplication::processEvents();
        assert(whole());
        dlg.updateTrustSummary({{QStringLiteral("summary"), QStringLiteral("A line about the publisher. ").repeated(12)}});
        for (int i = 0; i < 5; ++i) QApplication::processEvents();
        assert(whole() && box->height() > body->height());

        // An answered sheet is deleted from the event loop, as TrustedDialogsController does it. CMakeLists.txt has freed memory
        // overwritten, so that a use of it ends this program here too.
        QPointer<logos::dialogs::TrustedInstallDialog> answered = new logos::dialogs::TrustedInstallDialog(d, &parentWin, &table);
        QObject::connect(answered, &QDialog::finished, answered, &QObject::deleteLater);
        answered->open();
        QApplication::processEvents();
        answered->cancelButton()->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        assert(!answered);
    }

    std::cout << "[PASS] testWindowsO11UnsandboxedNotice\n";
}

// [G1479] The sheet for the publisher of an offline catalogue: who, which key, every name, and that it is from now on.
void testCatalogueSheet() {
    FakeHostCtx ctx;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &ctx;
    table.trust_dialog = &hostTrustDialog;
    table.register_trusted_dialog_observer = &hostRegisterObserver;
    QWidget parentWin;
    parentWin.show();

    using App = logos::dialogs::CatalogueDialogSpec::App;
    logos::dialogs::CatalogueDialogSpec d;
    d.publisher = QStringLiteral("Logos Basecamp");
    d.keyName = QStringLiteral("logos-basecamp-1");
    d.fingerprint = QStringLiteral("7F3A 91C2 0B4D E8A6");
    for (int i = 0; i < 40; ++i) d.apps.append(App{QStringLiteral("app_%1_ui").arg(i), QStringLiteral("1.0.%1").arg(i), {}});
    d.apps[1].before = QStringLiteral("0.9.0");
    d.leaving = {QStringLiteral("mail_ui")};

    const auto textsOf = [](const QDialog& dlg) {
        QString all;
        for (const QLabel* l : dlg.findChildren<QLabel*>()) all += l->text() + QLatin1Char('\n');
        return all;
    };
    {
        logos::dialogs::TrustedCatalogueDialog dlg(d, &parentWin, &table);
        assertCommonDialogInvariants(&dlg);
        const QString texts = textsOf(dlg);
        for (const char* part : {"Publisher: Logos Basecamp (logos-basecamp-1)", "7F3A 91C2 0B4D E8A6", "From now on", "mail_ui", "asks you again"})
            assert(texts.contains(QString::fromLatin1(part)));
        assert(!texts.contains(QStringLiteral("first"), Qt::CaseInsensitive));   // a key that was taken out leaves no trace
        assert(!dlg.findChild<QFrame*>(QStringLiteral("trustedCatalogueForTestsWarning")));
        auto* apps = dlg.findChild<QListWidget*>(QStringLiteral("trustedCatalogueApps"));
        assert(apps && apps->count() == 40);   // every one, and no "and more"
        assert(apps->item(0)->text() == QStringLiteral("app_0_ui 1.0.0"));
        assert(apps->item(1)->text() == QStringLiteral("app_1_ui 1.0.1 (the list has 0.9.0 now)"));
        assert(dlg.cancelButton()->isDefault() && !dlg.addButton()->isDefault() && !dlg.addButton()->autoDefault());

        int yes = 0, no = 0;
        QObject::connect(&dlg, &logos::dialogs::TrustedCatalogueDialog::confirmed, [&yes] { ++yes; });
        QObject::connect(&dlg, &logos::dialogs::TrustedCatalogueDialog::cancelled, [&no] { ++no; });
        dlg.open();
        QApplication::processEvents();
        // Every line of it can be read.
        for (const QLabel* l : dlg.findChildren<QLabel*>()) assert(l->height() >= l->heightForWidth(l->width()));
        dlg.addButton()->click();
        dlg.reject();
        assert(yes == 1 && no == 0);
    }
    {
        logos::dialogs::TrustedCatalogueDialog dlg(d, &parentWin, &table);
        int no = 0;
        QObject::connect(&dlg, &logos::dialogs::TrustedCatalogueDialog::cancelled, [&no] { ++no; });
        dlg.open();
        dlg.cancelButton()->click();
        dlg.reject();
        assert(no == 1);
    }
    // A key that everybody has is said to be one, and a dialog that is not guarded confirms nothing.
    d.forTests = true;
    logos::dialogs::TrustedCatalogueDialog forTests(d, &parentWin, &table);
    assert(forTests.findChild<QFrame*>(QStringLiteral("trustedCatalogueForTestsWarning")));
    assert(textsOf(forTests).contains(QStringLiteral("a key that everybody has")));
    table.trust_dialog = [](void*, void*) -> void* { return nullptr; };
    logos::dialogs::TrustedCatalogueDialog unguarded(d, &parentWin, &table);
    assert(!unguarded.isTrusted() && !unguarded.addButton()->isEnabled());

    // The install sheet names the publisher in words beside the key's fingerprint, and only when it is told to.
    table.trust_dialog = &hostTrustDialog;
    logos::dialogs::InstallDialogSpec i;
    i.packageName = QStringLiteral("chat_ui");
    i.verifiedSignerFingerprint = d.fingerprint;
    const logos::dialogs::TrustedInstallDialog other(i, &parentWin, &table);
    assert(!other.findChild<QLabel*>(QStringLiteral("trustedInstallPublisher")));
    i.verifiedPublisher = QStringLiteral("Logos Basecamp");
    const logos::dialogs::TrustedInstallDialog own(i, &parentWin, &table);
    assert(own.findChild<QLabel*>(QStringLiteral("trustedInstallPublisher"))->text() == QStringLiteral("Publisher: Logos Basecamp"));
    assert(own.findChild<QLabel*>(QStringLiteral("trustedInstallSigner"))->text().contains(d.fingerprint));
    std::cout << "[PASS] testCatalogueSheet\n";
}

// ── A sheet's first moment: a press on a button that says yes does not count yet, and Cancel does ──

std::unique_ptr<QMouseEvent> mouse(QEvent::Type type, const QWidget* on) {
    const QPointF at = on->rect().center();
    return std::make_unique<QMouseEvent>(type, at, on->mapToGlobal(at), Qt::LeftButton,
                                         type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
}

void click(QWidget* on, bool twice = false) {
    std::vector<QEvent::Type> events{QEvent::MouseButtonPress, QEvent::MouseButtonRelease};
    if (twice) events.insert(events.end(), {QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease});
    for (const QEvent::Type type : events) QApplication::sendEvent(on, mouse(type, on).get());
}

// The same as a window system queues it: Qt finds the widget itself and gives it the focus, as it does for a person.
void clickInTheWindow(const QWidget* on) {
    const QWidget* window = on->window();
    const QPointF at = on->mapTo(window, QPointF(on->rect().center()));
    for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
        QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::AsynchronousDelivery>(
            window->windowHandle(), at, window->mapToGlobal(at), type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
            Qt::LeftButton, type);
}

void key(QWidget* on, int code) {
    for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, code, Qt::NoModifier, code == Qt::Key_Space ? QStringLiteral(" ") : QString());
        QApplication::sendEvent(on, &event);
    }
}

void settle() {
    for (int i = 0; i < 10; ++i) QApplication::processEvents();
}

// While it lives, the moment that begins is a minute long: however slow the machine is, a press is too early.
struct LongMoment {
    const int before = QApplication::doubleClickInterval();
    LongMoment() { QApplication::setDoubleClickInterval(60'000); }
    ~LongMoment() { QApplication::setDoubleClickInterval(before); }
};

void waitForTheMoment(const QDialog& sheet) {
    const QDeadlineTimer limit(30'000);
    while (!logos::dialogs::takesYes(&sheet)) {
        assert(!limit.hasExpired());
        QApplication::processEvents(QEventLoop::AllEvents, 50);
    }
}

void testASheetsFirstMoment() {
    using namespace logos::dialogs;
    FakeHostCtx ctx;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &ctx;
    table.trust_dialog = &hostTrustDialog;
    table.register_trusted_dialog_observer = &hostRegisterObserver;
    QWidget parent;
    parent.resize(800, 600);
    parent.show();

    // How long: the system's double click, and never less than half a second.
    const int system = QApplication::doubleClickInterval();
    QApplication::setDoubleClickInterval(900);
    assert(yesWaitMs() == 900);
    QApplication::setDoubleClickInterval(200);
    assert(yesWaitMs() == 500);
    QApplication::setDoubleClickInterval(system);

    InstallDialogSpec install;
    install.packageName = QStringLiteral("chat_ui");
    IntentChooserSpec choose;
    choose.dispatchId = QStringLiteral("c1");
    choose.intentName = QStringLiteral("wallet.send");
    choose.choices = {{QStringLiteral("wallet_ui"), {}, false}, {QStringLiteral("other_wallet_ui"), {}, false}};
    IntentChooserSpec offer = choose;
    offer.installOfferMode = true;
    UninstallDialogSpec uninstall;
    uninstall.targets = {QStringLiteral("chat_ui")};
    CatalogueDialogSpec catalogue;
    catalogue.apps = {{QStringLiteral("chat_ui"), QStringLiteral("1.0.0"), {}}};
    ApprovalDialogSpec approval;
    approval.consumerInstance = QStringLiteral("chat_ui");

    // Every sheet whose Yes is on when it comes up. The question for a secret has its OK off until something was typed.
    const std::vector<std::function<QDialog*()>> sheets = {
        [&]() { return new TrustedInstallDialog(install, &parent, &table); },
        [&]() { return new TrustedIntentChooserDialog(choose, &parent, &table); },
        [&]() { return new TrustedIntentChooserDialog(offer, &parent, &table); },
        [&]() { return new TrustedUninstallDialog(uninstall, &parent, &table); },
        [&]() { return new TrustedCatalogueDialog(catalogue, &parent, &table); },
        [&]() { return new TrustedApprovalDialog(approval, &parent, &table); },
        [&]() { return new WindowRestartDialog(QStringLiteral("chat_ui"), &parent, &table); },
    };
    for (const auto& make : sheets) {
        const auto yesAndCancel = [](const QDialog& sheet) {
            QPushButton *yes = nullptr, *cancel = nullptr;   // every sheet makes its Cancel first
            for (QPushButton* b : sheet.findChildren<QPushButton*>())
                if (!b->isHidden()) (cancel ? yes : cancel) = b;
            assert(yes && cancel && yes->isEnabled());
            return std::pair(yes, cancel);
        };
        {
            const std::unique_ptr<QDialog> sheet(make());
            const auto [yes, cancel] = yesAndCancel(*sheet);
            {
                const LongMoment moment;
                sheet->open();
                settle();
                assert(sheet->isVisible() && !takesYes(sheet.get()));
                // The focus stays where it was. On the Yes, Space would be a yes as soon as the moment is over.
                const QWidget* const focus = sheet->focusWidget();
                assert(focus && focus != yes);
                clickInTheWindow(yes);
                settle();
                assert(sheet->isVisible() && sheet->focusWidget() == focus);
                click(yes);
                click(yes, /*twice=*/true);
                key(yes, Qt::Key_Space);
                key(yes, Qt::Key_Return);
                settle();
                assert(sheet->isVisible() && !takesYes(sheet.get()));
                assert(yes->isEnabled());   // it is refused, not switched off: Tab finds the button where it always is
            }
            click(yes);   // too early as well, and the moment begins again with it: a minute would be over the limit
            waitForTheMoment(*sheet);
            assert(sheet->isVisible());
            click(yes);
            assert(!sheet->isVisible() && sheet->result() == QDialog::Accepted);
        }
        // Return is no yes: it presses the default button with click(), which counts at once, so that must be the Cancel.
        for (const int how : {0, static_cast<int>(Qt::Key_Escape), static_cast<int>(Qt::Key_Return)}) {
            const std::unique_ptr<QDialog> sheet(make());
            const auto [yes, cancel] = yesAndCancel(*sheet);
            const LongMoment moment;
            sheet->open();
            settle();
            assert(!takesYes(sheet.get()));
            if (how == 0) click(cancel);
            else key(how == Qt::Key_Escape ? yes : sheet->focusWidget() ? sheet->focusWidget() : sheet.get(), how);
            assert(!sheet->isVisible() && sheet->result() == QDialog::Rejected);
        }
    }

    // The question for a secret has its OK off until something was typed, so it is not in the list above. Its Cancel counts at once too.
    for (const bool byKey : {false, true}) {
        const LongMoment moment;
        ConsentPromptDialog sheet(ConsentPromptViewModel{}, &parent, &table);
        sheet.open();
        QKeyEvent letter(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
        QApplication::sendEvent(sheet.primaryInput(), &letter);
        settle();
        assert(sheet.okButton()->isEnabled() && !takesYes(&sheet));
        click(sheet.okButton());
        assert(sheet.isVisible());
        byKey ? key(sheet.cancelButton(), Qt::Key_Escape) : click(sheet.cancelButton());
        assert(!sheet.isVisible() && sheet.result() == QDialog::Rejected);
    }

    // The sheet to install has its own rule for its buttons, by the verdict on the publisher, which comes while it is open.
    {
        TrustedInstallDialog sheet(install, &parent, &table);
        auto* trustAndInstall = sheet.findChild<QPushButton*>(QStringLiteral("trustedInstallTrustAndConfirm"));
        assert(trustAndInstall && trustAndInstall->text() == QStringLiteral("Trust && Install"));   // shown with one "&"
        QList<bool> yes;
        QObject::connect(&sheet, &TrustedInstallDialog::confirmed, [&yes](const QString&, bool trust) { yes << trust; });
        const auto say = [&sheet](std::initializer_list<const char*> what) {
            QVariantMap trust{{QStringLiteral("summary"), QStringLiteral("A line about the publisher.")}};
            for (const char* w : what) trust.insert(QLatin1String(w), true);
            sheet.updateTrustSummary(trust);
        };
        say({"pending"});
        sheet.open();
        waitForTheMoment(sheet);
        assert(!sheet.confirmButton()->isEnabled());   // the end of the moment switches nothing on
        click(sheet.confirmButton());
        say({"blocked"});
        waitForTheMoment(sheet);
        assert(!sheet.confirmButton()->isEnabled());
        click(sheet.confirmButton());
        {
            // "Trust & Install" comes, in the place where "Install" was.
            const LongMoment moment;
            say({"needsPrompt", "canTrust"});
            settle();
            assert(trustAndInstall->isVisible() && !takesYes(&sheet));
            click(trustAndInstall);
            click(sheet.confirmButton());
        }
        assert(yes.isEmpty() && sheet.isVisible());
        click(sheet.confirmButton());
        waitForTheMoment(sheet);
        click(trustAndInstall);
        assert(yes == QList<bool>{true} && !sheet.isVisible());
    }

    // It begins with the first picture on the screen: a sheet can wait behind another one.
    {
        TrustedUninstallDialog sheet(uninstall, &parent, &table);
        sheet.setUpdatesEnabled(false);
        sheet.open();
        for (int i = 0; i < 8; ++i) {
            QThread::msleep(static_cast<unsigned long>(yesWaitMs() / 6));
            settle();
        }
        assert(sheet.isVisible() && !takesYes(&sheet));
        sheet.setUpdatesEnabled(true);
        waitForTheMoment(sheet);
        sheet.close();
    }

    // Again when what was in front of it is gone, a later sheet or another window: the second click on that one lands on this one.
    for (const bool sheetInFront : {true, false}) {
        TrustedUninstallDialog sheet(uninstall, &parent, &table);
        sheet.open();
        waitForTheMoment(sheet);
        const LongMoment moment;
        if (sheetInFront) {
            TrustedNoticeDialog notice(QStringLiteral("Title"), QStringLiteral("Heading"), QStringLiteral("text"), {}, &parent, &table);
            notice.open();
            settle();
            assert(takesYes(&sheet));   // it is behind that one, which takes every click
            notice.close();
        } else {
            QWidget other;
            other.show();
            other.activateWindow();
            settle();
            assert(!sheet.isActiveWindow() && takesYes(&sheet));
            other.close();
            sheet.activateWindow();
        }
        settle();
        assert(!takesYes(&sheet));
        click(sheet.confirmButton());
        assert(sheet.isVisible());
        sheet.close();
    }

    // The chooser's list: its Yes takes the row that is marked, so a stray click must not mark another one, nor what was typed.
    {
        TrustedIntentChooserDialog sheet(choose, &parent, &table);
        auto* list = sheet.findChild<QListWidget*>(QStringLiteral("trustedIntentProviderList"));
        QString chosen;
        QObject::connect(&sheet, &TrustedIntentChooserDialog::providerChosen,
                         [&chosen](const QString&, const QString& app) { chosen = app; });
        const auto onTheSecondRow = [list](std::initializer_list<QEvent::Type> events) {
            const QPointF at = list->visualItemRect(list->item(1)).center();
            for (const QEvent::Type type : events) {
                QMouseEvent event(type, at, list->viewport()->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(list->viewport(), &event);
            }
        };
        {
            const LongMoment moment;
            sheet.open();
            settle();
            onTheSecondRow({QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease});
            onTheSecondRow({QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease});
            key(list, Qt::Key_Down);
            QKeyEvent letter(QEvent::KeyPress, Qt::Key_O, Qt::NoModifier, QStringLiteral("o"));   // a list goes to the row that begins so
            QApplication::sendEvent(list, &letter);
            assert(sheet.isVisible() && list->currentRow() == 0);
        }
        click(sheet.findChild<QPushButton*>(QStringLiteral("trustedIntentChoose")));   // too early; begins a moment of the usual length
        waitForTheMoment(sheet);
        int clicked = 0;
        QObject::connect(list, &QListWidget::itemClicked, [&clicked] { ++clicked; });
        onTheSecondRow({QEvent::MouseButtonPress, QEvent::MouseButtonRelease});
        assert(list->currentRow() == 1 && clicked == 1);
        {
            // In a later first moment the list says nothing of a click either, though it remembers the row of its last press.
            const LongMoment moment;
            QEvent inFrontAgain(QEvent::WindowActivate);
            QApplication::sendEvent(&sheet, &inFrontAgain);
            assert(!takesYes(&sheet));
            onTheSecondRow({QEvent::MouseButtonPress, QEvent::MouseButtonRelease});
            assert(clicked == 1);
        }
        click(sheet.findChild<QPushButton*>(QStringLiteral("trustedIntentChoose")));
        waitForTheMoment(sheet);
        click(sheet.findChild<QPushButton*>(QStringLiteral("trustedIntentChoose")));
        assert(chosen == QStringLiteral("other_wallet_ui") && !sheet.isVisible());
    }

    // A button that is made while the sheet is open waits too.
    {
        const LongMoment moment;
        TrustedUninstallDialog sheet(uninstall, &parent, &table);
        sheet.open();
        settle();
        QPushButton later(&sheet);
        bool said = false;
        QObject::connect(&later, &QPushButton::clicked, [&said] { said = true; });
        later.show();
        click(&later);
        assert(!said);
        later.click();   // that names the button
        assert(said);
        sheet.close();
    }

    // A press that waited while the program stood still is as early as it was made. The window system's queue has it, and the end of the
    // moment can come first. A press of after the moment, in the same way, counts.
    for (const bool early : {true, false}) {
        TrustedUninstallDialog sheet(uninstall, &parent, &table);
        sheet.open();
        early ? settle() : waitForTheMoment(sheet);
        clickInTheWindow(sheet.confirmButton());
        QThread::msleep(static_cast<unsigned long>(yesWaitMs() + 150));
        settle();
        if (early) waitForTheMoment(sheet);
        assert(sheet.isVisible() == early && (early || sheet.result() == QDialog::Accepted));
        sheet.close();
    }
    std::cout << "[PASS] testASheetsFirstMoment\n";
}

}  // namespace

// The launcher's window: what comes from files and other programs is shown as it is, and not without end.
// [G1508] What the app stored before: nothing, one tick that is set, a list, or why it cannot be used. The choice is read at the Yes.
void testWhatTheAppStoredBefore() {
    using logos::dialogs::TrustedInstallDialog;
    FakeHostCtx ctx;
    lcn_trusted_qt_host_v1_t table{};
    table.version = LCN_TRUSTED_QT_HOST_VERSION;
    table.size = sizeof(lcn_trusted_qt_host_v1_t);
    table.host_ctx = &ctx;
    table.trust_dialog = &hostTrustDialog;
    table.register_trusted_dialog_observer = &hostRegisterObserver;
    QWidget parentWin;
    parentWin.show();

    const auto state = [](const char* instance, const char* version) {
        logos::lcn::KeptState s;
        s.instance = QLatin1String(instance);
        s.version = QLatin1String(version);
        s.bytes = 14200000;
        s.retiredAt = 1796299200;
        return s;
    };
    const auto sheet = [&](const logos::lcn::KeptOffer& kept) {
        logos::dialogs::InstallDialogSpec d;
        d.packageName = QStringLiteral("half_app");
        d.version = QStringLiteral("4.0.0");
        d.kept = kept;
        return std::make_unique<TrustedInstallDialog>(d, &parentWin, &table);
    };
    const auto text = [](const TrustedInstallDialog& dlg, const char* name) {
        const auto* label = dlg.findChild<QLabel*>(QLatin1String(name));
        return label ? label->text() : QString();
    };
    // What the sheet says at its Yes.
    const auto yes = [](TrustedInstallDialog& dlg) {
        QString chosen = QStringLiteral("(no yes)");
        QObject::connect(&dlg, &TrustedInstallDialog::confirmed, [&] { chosen = dlg.chosenState(); });
        dlg.confirmButton()->click();
        return chosen;
    };

    {   // nothing to say, nothing said
        const auto dlg = sheet({});
        assert(!dlg->findChild<QCheckBox*>() && !dlg->findChild<QListWidget*>() && text(*dlg, "trustedInstallKeptAbout").isEmpty());
        assert(yes(*dlg).isEmpty());
    }
    for (const bool isUsed : {true, false}) {   // one
        const auto dlg = sheet({.choices = {state("m-1", "3.1.0")}});
        assertCommonDialogInvariants(dlg.get());
        dlg->open();
        for (int i = 0; i < 5; ++i) QApplication::processEvents();
        auto* tick = dlg->findChild<QCheckBox*>(QStringLiteral("trustedInstallUseKept"));
        assert(tick && tick->isChecked() && tick->text() == QStringLiteral("Use what this app stored before"));
        assert(dlg->focusWidget() == dlg->cancelButton() && dlg->cancelButton()->isDefault());   // Space is no change of it, and Return no Yes
        const QString about = text(*dlg, "trustedInstallKeptAbout");
        assert(about.startsWith(QStringLiteral("From version 3.1.0, removed on ")) && about.contains(QStringLiteral("2026"))
               && about.contains(QStringLiteral("14")) && about.endsWith(QStringLiteral("offered again the next time you install it.")));
        assert(tick->accessibleDescription() == about);
        auto* line = dlg->findChild<QLabel*>(QStringLiteral("trustedInstallKeptAbout"));
        assert(line->height() >= line->heightForWidth(line->width()));
        if (!isUsed) tick->click();
        assert(yes(*dlg) == (isUsed ? QStringLiteral("m-1") : QString()));
    }
    for (const int row : {0, 1, 2}) {   // several: the last retired one is marked, and starting empty is the last row
        const auto dlg = sheet({.choices = {state("m-2", "3.1.0"), state("m-1", "3.0.0")}});
        auto* list = dlg->findChild<QListWidget*>(QStringLiteral("trustedInstallKeptStates"));
        assert(list && list->count() == 3 && list->currentRow() == 0 && !dlg->findChild<QCheckBox*>());
        assert(list->item(0)->text().startsWith(QStringLiteral("Version 3.1.0, removed on ")) && list->item(2)->text() == QStringLiteral("Start empty"));
        dlg->open();
        waitForTheMoment(*dlg);
        assert(dlg->focusWidget() == dlg->cancelButton());
        const QPoint at = list->visualItemRect(list->item(row)).center();
        for (const auto keys : {Qt::NoModifier, Qt::ControlModifier})   // the second one does not take the mark away
            for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, at, list->viewport()->mapToGlobal(at), Qt::LeftButton,
                                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, keys);
                QApplication::sendEvent(list->viewport(), &event);
            }
        assert(list->item(row)->isSelected() && list->selectedItems().size() == 1);
        const QPoint below(5, list->viewport()->height() - 2);   // no row there, and the mark stays
        assert(!list->itemAt(below));
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, below, list->viewport()->mapToGlobal(below), Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(list->viewport(), &event);
        }
        assert(list->item(row)->isSelected() && list->selectedItems().size() == 1);
        assert(yes(*dlg) == (row == 2 ? QString() : row == 1 ? QStringLiteral("m-1") : QStringLiteral("m-2")));
    }
    {   // none of them can be used
        const auto dlg = sheet({.refusal = logos::lcn::KeptRefusal{QStringLiteral("other-publisher"), {}}});
        assert(text(*dlg, "trustedInstallKeptRefused") == QStringLiteral(
            "What half_app stored before cannot be used by this install: it was installed from another publisher key. "
            "The app starts empty; what it stored is kept."));
        assert(!dlg->findChild<QCheckBox*>() && yes(*dlg).isEmpty());
    }
    {   // logosd did not say
        const auto dlg = sheet({.isUnknown = true});
        const QString said = text(*dlg, "trustedInstallKeptUnknown");
        assert(said.startsWith(QStringLiteral("Logos Basecamp could not find out whether half_app stored something")));
        assert(said.endsWith(QStringLiteral("anything it stored before is kept.")));   // it may have stored nothing
        assert(yes(*dlg).isEmpty());
    }
    std::cout << "[PASS] testWhatTheAppStoredBefore\n";
}

void testLauncherNotice() {
    QDialog window;
    const QString long_text = QStringLiteral("<b>/a/path</b>\n") + QString(5000, QLatin1Char('x'));
    logos::notice::fill(window, QStringLiteral("<i>Title</i>"), long_text);
    const auto labels = window.findChildren<QLabel*>();
    assert(labels.size() == 2);
    for (const QLabel* label : labels) assert(label->textFormat() == Qt::PlainText);
    assert(labels[0]->text() == QStringLiteral("<i>Title</i>"));
    assert(labels[1]->text() == long_text.left(logos::notice::kMaxText) + QChar(0x2026));
    const auto buttons = window.findChildren<QPushButton*>();
    assert(buttons.size() == 1);
    buttons[0]->click();
    assert(window.result() == QDialog::Accepted);

    // Of a start that is not through: with "Quit", and Return is "OK" there too.
    for (const bool quits : {false, true}) {
        QDialog starting;
        logos::notice::fill(starting, QStringLiteral("Title"), QStringLiteral("text"), true);
        QPushButton *ok = nullptr, *quit = nullptr;
        for (QPushButton* b : starting.findChildren<QPushButton*>()) (b->text() == QStringLiteral("OK") ? ok : quit) = b;
        assert(ok && quit && quit->text() == QStringLiteral("Quit") && ok->isDefault() && !quit->autoDefault());
        starting.show();
        if (quits) {
            quit->click();
        } else {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(&starting, &key);
        }
        assert(starting.isHidden() && starting.result() == (quits ? logos::notice::kQuit : static_cast<int>(QDialog::Accepted)));
    }
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    testLauncherNotice();
    testAllTrustedDialogsAndFocusRevocation();
#if defined(__linux__)
    testAViewThatIsThereBeforeTheWindow();
#endif
    testWindowsO11UnsandboxedNotice();
    testCatalogueSheet();
    testASheetsFirstMoment();
    testWhatTheAppStoredBefore();
    if (!qEnvironmentVariableIsEmpty("BASECAMP_SOURCE_DIR")) {
        testOverlayDialogsQmlHasZeroDecisionDialogs();
    } else {
        std::cout << "[LEFT OUT] no question that decides is in the page's QML: there are no sources beside this program\n";
    }
    std::cout << "tst_trusted_dialogs: ALL PASSED\n";
    return 0;
}
