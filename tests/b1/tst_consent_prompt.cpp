// tst_consent_prompt.cpp: Comprehensive unit suite for `SecretInputWidget`, `ConsentPromptDialog`,
// and `ConsentPromptService` (`CONSENT-PROMPT.md` §2, `B1-C2`, `G1264`, `NC-B1-6`).

#include "dialogs/ConsentPromptDialog.h"
#include "dialogs/SecretInputWidget.h"
#include "dialogs/SheetGate.h"
#include "dialogs/TrustedDialogUtil.h"
#include "lcn/ConsentPromptService.h"
#include "ShellIntents.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPushButton>
#include <QWidget>

#include <cassert>
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace {

std::mutex gLogMu;
std::vector<std::string> gCapturedLogs;

void testLogHandler(QtMsgType, const QMessageLogContext&, const QString& msg) {
    std::lock_guard<std::mutex> lock(gLogMu);
    gCapturedLogs.push_back(msg.toStdString());
}

void* fakeTrustDialog(void*, void* dlgVoid) {
    auto* dlg = static_cast<QDialog*>(dlgVoid);
    if (!dlg) return nullptr;
    dlg->setProperty("_testTrusted", true);
    return reinterpret_cast<void*>(0x1);
}

lcn_trusted_qt_host_v1_t makeHostTable() {
    lcn_trusted_qt_host_v1_t t{};
    t.version = LCN_TRUSTED_QT_HOST_VERSION;
    t.size = sizeof(lcn_trusted_qt_host_v1_t);
    t.trust_dialog = &fakeTrustDialog;
    return t;
}

void typeText(QWidget* target, const QString& s) {
    for (QChar ch : s) {
        QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(ch));
        QApplication::sendEvent(target, &press);
    }
}

void testSecretInputWidget() {
    logos::dialogs::SecretInputWidget w;
    // B1-C2: must set `lcnSecretField` property & sensitive input method hints!
    assert(w.property(logos::dialogs::kSecretFieldProperty).toBool());
    assert(w.inputMethodHints().testFlag(Qt::ImhHiddenText));
    assert(w.inputMethodHints().testFlag(Qt::ImhSensitiveData));
    assert(w.inputMethodHints().testFlag(Qt::ImhNoPredictiveText));

    typeText(&w, QStringLiteral("s3cr3t!"));
    assert(w.byteLength() == 7);
    assert(!w.isEmpty());

    // Undo (Ctrl+Z) and Redo (Ctrl+Y) MUST NOT resurrect or alter buffer (`B1-C2`).
    QKeyEvent backspace(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
    QApplication::sendEvent(&w, &backspace);
    assert(w.byteLength() == 6);

    QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
    QApplication::sendEvent(&w, &undo);
    assert(w.byteLength() == 6);

    QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QApplication::sendEvent(&w, &copy);

    auto taken = w.takeSecret();
    assert(std::string(taken.begin(), taken.end()) == "s3cr3t");
    // Buffer MUST be wiped immediately on takeSecretUtf8()!
    assert(w.isEmpty());
    assert(w.byteLength() == 0);

    // Undo after wipe MUST NOT bring back any bytes!
    QApplication::sendEvent(&w, &undo);
    assert(w.isEmpty());
    assert(w.byteLength() == 0);

    std::cout << "[PASS] testSecretInputWidget\n";
}

void testMessageValidator() {
    assert(!logos::lcn::validateConsentPromptMessage("Unlock your wallet").has_value());
    assert(!logos::lcn::validateConsentPromptMessage("Line 1\nLine 2\nLine 3\nLine 4\nLine 5\nLine 6\nLine 7\nLine 8").has_value());

    // >8 lines refused
    assert(logos::lcn::validateConsentPromptMessage("1\n2\n3\n4\n5\n6\n7\n8\n9").has_value());
    // Empty refused
    assert(logos::lcn::validateConsentPromptMessage("").has_value());
    // >512 bytes refused
    assert(logos::lcn::validateConsentPromptMessage(std::string(513, 'x')).has_value());
    // C0 control char refused
    assert(logos::lcn::validateConsentPromptMessage(std::string("abc\x1b" "def")).has_value());
    // BiDi RLO (U+202E = E2 80 AE) refused (`NC-B1-6b`)
    assert(logos::lcn::validateConsentPromptMessage("Hello \xE2\x80\xAE" "world").has_value());
    // BiDi isolate (U+2066 = E2 81 A6) refused
    assert(logos::lcn::validateConsentPromptMessage("Hello \xE2\x81\xA6" "world").has_value());
    // Invalid UTF-8 refused
    assert(logos::lcn::validateConsentPromptMessage("\xFF\xFE").has_value());

    std::cout << "[PASS] testMessageValidator\n";
}

void testLocalityAndRemoteRefusal() {
    QWidget parent;
    auto hostTable = makeHostTable();
    parent.show();
    logos::dialogs::SheetGate sheets(&parent);
    logos::lcn::ConsentPromptService svc(sheets, &parent, &hostTable);
    svc.setLocalRuntimeId("rt-local-1");
    svc.setCallerAppResolver([](const logos::lcn::ConsentCallerIdentity& c) {
        return logos::lcn::ConsentCallerApp{QString::fromStdString(c.instanceId), QStringLiteral("Wallet")};
    });

    logos::lcn::ConsentPromptRequest req;
    req.purpose = "unlock";
    req.message = "Enter passphrase";

    // 1. Remote mode refuses ALL prompts with `not-local` (`NC-B1-6a`).
    svc.setRemoteMode(true);
    bool got = false;
    logos::lcn::ConsentPromptOutcome out;
    logos::lcn::ConsentCallerIdentity localCaller{"rt-local-1", "wallet_backend", "wallet_backend", false};
    svc.submitPrompt(localCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "not-local");

    // 2. Non-local runtime ID refused even when remoteMode == false.
    svc.setRemoteMode(false);
    got = false;
    logos::lcn::ConsentCallerIdentity remoteCaller{"rt-remote-9", "wallet_backend", "wallet_backend", false};
    svc.submitPrompt(remoteCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "not-local");

    // 3. System service caller (`lcn_call` etc.) refused with `not-local`.
    got = false;
    logos::lcn::ConsentCallerIdentity sysCaller{"rt-local-1", "lcn_call", "lcn_call", true, false};
    svc.submitPrompt(sysCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "not-local");

    // 3b. [513c8faa] Open Admission caller (`CallerKind::Admission`) refused with `not-local`
    //     even if runtimeId matches localRuntimeId and an instanceId were populated.
    got = false;
    logos::lcn::ConsentCallerIdentity admissionCaller{"rt-local-1", "wallet_backend", "wallet_backend", false, true};
    svc.submitPrompt(admissionCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "not-local");

    // 4. [B1A-R4] Empty caller.runtimeId refused with `not-local`.
    got = false;
    logos::lcn::ConsentCallerIdentity emptyRtCaller{"", "wallet_backend", "wallet_backend", false};
    svc.submitPrompt(emptyRtCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "not-local");

    // 5. [B1A-R4] Unresolved localRuntimeId fails closed with `unavailable` (never fails open!).
    svc.setLocalRuntimeId("");
    got = false;
    svc.submitPrompt(localCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "unavailable");
    got = false;
    svc.submitPrompt(emptyRtCaller, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        got = true;
        out = std::move(o);
    });
    assert(got && !out.hasSecret && out.failureCode == "unavailable");
    svc.setLocalRuntimeId("rt-local-1");

    std::cout << "[PASS] testLocalityAndRemoteRefusal\n";
}

void testForegroundRuleQueueCooldownAndZeroSensitiveLogs() {
    {
        std::lock_guard<std::mutex> lock(gLogMu);
        gCapturedLogs.clear();
    }
    qInstallMessageHandler(&testLogHandler);

    QWidget parent;
    auto hostTable = makeHostTable();
    std::int64_t fakeNowMs = 100000;

    parent.show();
    logos::dialogs::SheetGate sheets(&parent);
    logos::lcn::ConsentPromptService svc(sheets, &parent, &hostTable);
    svc.setClock([&]() { return fakeNowMs; });
    svc.setLocalRuntimeId("rt-1");
    svc.setCallerAppResolver([](const logos::lcn::ConsentCallerIdentity& c) {
        return logos::lcn::ConsentCallerApp{QString::fromStdString(c.instanceId),
                                            QString::fromStdString("App " + c.instanceId)};
    });

    // Foreground is currently `"other_app"`.
    svc.setForegroundState(QStringLiteral("other_app"), true);

    logos::lcn::ConsentCallerIdentity wallet{"rt-1", "wallet", "wallet_backend", false};
    logos::lcn::ConsentPromptRequest req;
    req.purpose = "unlock";
    req.message = "Unlock wallet key";
    req.minBytes = 4;
    req.maxBytes = 64;

    bool walletDone = false;
    logos::lcn::ConsentPromptOutcome walletOut;
    const auto id1 = svc.submitPrompt(wallet, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        walletDone = true;
        walletOut = std::move(o);
    });
    assert(id1 != 0);
    // Rule S2 (`NC-B1-6c`): background app MUST NOT pop dialog!
    assert(svc.activeDialog() == nullptr);
    assert(svc.pendingCount() == 1);
    assert(svc.waitingAppIds().contains(QStringLiteral("wallet")));

    // Per-caller queue bound = 1: second concurrent prompt from same caller -> `busy` immediately!
    bool busyDone = false;
    logos::lcn::ConsentPromptOutcome busyOut;
    const auto idDup = svc.submitPrompt(wallet, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        busyDone = true;
        busyOut = std::move(o);
    });
    assert(idDup == 0 && busyDone && !busyOut.hasSecret && busyOut.failureCode == "busy");

    // Global queue cap = 16: fill slots 2..16 with distinct callers, then 17th MUST return `busy`.
    std::vector<std::uint64_t> fillerIds;
    int fillerCompleted = 0;
    for (int i = 2; i <= 16; ++i) {
        logos::lcn::ConsentCallerIdentity c{"rt-1", "app_" + std::to_string(i), "mod", false};
        const auto fid = svc.submitPrompt(c, req, [&](logos::lcn::ConsentPromptOutcome&&) {
            ++fillerCompleted;
        });
        assert(fid != 0);
        fillerIds.push_back(fid);
    }
    assert(svc.pendingCount() == 16);

    bool capDone = false;
    logos::lcn::ConsentPromptOutcome capOut;
    logos::lcn::ConsentCallerIdentity c17{"rt-1", "app_17", "mod", false};
    assert(svc.submitPrompt(c17, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        capDone = true;
        capOut = std::move(o);
    }) == 0);
    assert(capDone && capOut.failureCode == "busy");

    // Cancel all filler prompts cleanly.
    for (auto fid : fillerIds) svc.cancelPrompt(fid);
    assert(fillerCompleted == 15);
    assert(svc.pendingCount() == 1);

    // Switch foreground to `"wallet"` -> dialog MUST open now!
    svc.setForegroundState(QStringLiteral("wallet"), true);
    QApplication::processEvents();
    auto* dlg = svc.activeDialog();
    assert(dlg != nullptr);
    assert(dlg->isTrusted());
    assert(dlg->windowModality() == Qt::WindowModal);
    assert(!dlg->testAttribute(Qt::WA_DeleteOnClose));

    // Enter a distinctive secret and click OK!
    const std::string secretSentinel = "SuperSecretPassphrase98765!";
    typeText(dlg->primaryInput(), QString::fromStdString(secretSentinel));
    dlg->okButton()->click();
    QApplication::processEvents();

    assert(walletDone && walletOut.hasSecret);
    assert(std::string(walletOut.secret.begin(), walletOut.secret.end()) == secretSentinel);
    walletOut.wipe();

    // Test 3-decline -> 30s cooldown!
    for (int attempt = 0; attempt < 3; ++attempt) {
        bool dDone = false;
        logos::lcn::ConsentPromptOutcome dOut;
        const auto did = svc.submitPrompt(wallet, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
            dDone = true;
            dOut = std::move(o);
        });
        assert(did != 0);
        assert(svc.activeDialog() != nullptr);
        svc.activeDialog()->cancelButton()->click();
        QApplication::processEvents();
        assert(dDone && !dOut.hasSecret && dOut.failureCode == "declined");
    }

    // 4th call inside 30s window -> immediate `declined` with NO dialog!
    bool cdDone = false;
    logos::lcn::ConsentPromptOutcome cdOut;
    assert(svc.submitPrompt(wallet, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        cdDone = true;
        cdOut = std::move(o);
    }) == 0);
    assert(cdDone && !cdOut.hasSecret && cdOut.failureCode == "declined");
    assert(svc.activeDialog() == nullptr);

    // Advance clock 31s -> cooldown expired, prompt opens again, then shutdownDrain clears it!
    fakeNowMs += 31000;
    bool drainDone = false;
    logos::lcn::ConsentPromptOutcome drainOut;
    const auto drainId = svc.submitPrompt(wallet, req, [&](logos::lcn::ConsentPromptOutcome&& o) {
        drainDone = true;
        drainOut = std::move(o);
    });
    assert(drainId != 0 && svc.activeDialog() != nullptr);
    svc.shutdownDrain();
    QApplication::processEvents();
    assert(drainDone && !drainOut.hasSecret && drainOut.failureCode == "unavailable");

    // `NC-B1-6d`: verify ZERO secret bytes AND ZERO failure codes/details leaked into Qt logs!
    qInstallMessageHandler(nullptr);
    {
        std::lock_guard<std::mutex> lock(gLogMu);
        for (const auto& line : gCapturedLogs) {
            assert(line.find(secretSentinel) == std::string::npos);
            assert(line.find("not-local") == std::string::npos);
            assert(line.find("declined") == std::string::npos);
        }
    }

    std::cout << "[PASS] testForegroundRuleQueueCooldownAndZeroSensitiveLogs\n";
}

void testNoSensitivePromptIntentInB1Shell() {
    // [G1285, B2 Wave 3] B1 `basecamp_shell` MUST NOT expose `basecamp.sensitive.prompt`.
    assert(!ShellIntents::kHostConsentIntents.contains(QStringLiteral("basecamp.sensitive.prompt")));
    assert(ShellIntents::kHostConsentIntents.contains(QStringLiteral("basecamp.files.pick")));
    std::cout << "[PASS] testNoSensitivePromptIntentInB1Shell\n";
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    testNoSensitivePromptIntentInB1Shell();
    testSecretInputWidget();
    testMessageValidator();
    testLocalityAndRemoteRefusal();
    testForegroundRuleQueueCooldownAndZeroSensitiveLogs();
    std::cout << "tst_consent_prompt: ALL PASSED\n";
    return 0;
}
