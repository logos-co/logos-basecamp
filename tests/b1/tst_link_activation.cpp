// tst_link_activation.cpp: Verifies DaemonConfigBuilder (`B1-C1`, `B1-C3`, §13.2 #2, `NC-B1-4`)
// and LinkDelivery (`G1269`, `NC-B1-5`: `url=@-` strictly on stdin, NEVER in `argv`).

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#endif

#include "DaemonConfigBuilder.h"
#include "LinkDelivery.h"
#include "../app/lcn/DaemonCtlClient.h"

#include <logos/sdk/cbor.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

std::array<std::uint8_t, 32> fakeRoot(std::uint8_t tag) {
    std::array<std::uint8_t, 32> r{};
    for (std::size_t i = 0; i < 32; ++i) r[i] = static_cast<std::uint8_t>(tag + i);
    return r;
}

bool arrayHasText(const Value& arr, const std::string& needle) {
    if (!arr.is(Kind::Array)) return false;
    for (const auto& item : arr.items()) {
        if (item.is(Kind::Text) && item.text_view() == needle) return true;
    }
    return false;
}

bool bytesEq(const Value& v, const std::array<std::uint8_t, 32>& r) {
    if (!v.is(Kind::Bytes) || v.data().size() != 32) return false;
    return std::equal(r.begin(), r.end(), v.data().begin());
}

void testDaemonConfigPolicy() {
    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "11111111-2222-4333-8444-555555555555";
    spec.runDir = "/tmp/test-session/run";
    spec.moduleHostPath = "/usr/bin/logos-module-host";
    spec.qtHostPath = "/usr/bin/lcn-qt-host";
    spec.qtViewHostPath = "/usr/bin/lcn-qt-view-host";
    spec.isLinux = true;
    spec.forwardLdLibraryPathToQtHost = true;

    spec.shell.libPath = "/usr/lib/logos-core/libbasecamp_shell.so";
    spec.shell.blake3Hash = fakeRoot(0x10);
    spec.shell.primaryRoot = fakeRoot(0x20);
    spec.shell.consentRoot = fakeRoot(0x30);
    spec.shell.linkRoot = fakeRoot(0x40);
    spec.shell.openLinkRoot = fakeRoot(0x50);
    spec.shell.waitWindowRoot = fakeRoot(0x60);
    spec.shell.configDeclaration = {0xa0};

    spec.shellConfig.ctlSocket = "/tmp/test-session/run/logosctl.sock";
    spec.shellConfig.cliSocket = "/tmp/test-session/run/lcn_call.sock";
    spec.shellConfig.userDir = "/tmp/test-user";
    spec.shellConfig.sessionDir = "/tmp/test-session";
    spec.shellConfig.pmStateDir = "/tmp/test-session/state/modules/pm";
    spec.shellConfig.nodeMode = "managed";

    logos::launcher::PackageManagerSpec pm;
    pm.catalogDigest = fakeRoot(0x70);
    pm.extraReaders = {"package_manager_ui_backend", "app_manager_ui_backend"};
    pm.extraStorageBindings = {{"https", "https_fetch"}};
    spec.packageManager = pm;

    logos::launcher::IntentsPolicySpec ip;
    ip.contractRoot = fakeRoot(0x80);
    ip.presenterMethods = {fakeRoot(0x81)};
    ip.shellRequesterMethods = {fakeRoot(0x82)};
    ip.backendRequesterMethods = {fakeRoot(0x83)};
    ip.invokeIntentMethodRoot = fakeRoot(0x84);
    ip.invokeIntentCallers = {"package_manager_ui_backend", "blockchain_ui_backend"};
    spec.intentsPolicy = ip;

    const auto cborBytes = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    auto dec = logos::sdk::cbor::decode(cborBytes);
    assert(dec && dec->is(Kind::Map));

    // 1. `ui_views` MUST be omitted (`B1-C3`).
    assert(dec->find("ui_views") == nullptr);

    // 2. `permissions.profile` MUST be v3 (`logos-core-nim.display`).
    const Value* perms = dec->find("permissions");
    assert(perms && perms->is(Kind::Map));
    const Value* prof = perms->find("profile");
    assert(prof && prof->is(Kind::Text) && prof->text_view() == "logos-core-nim.permission-profile.v3");

    // 3. `runtime.host_programs`: `qt-host` forwards `LD_LIBRARY_PATH`, `qt-view-host` env is EMPTY!
    const Value* rt = dec->find("runtime");
    assert(rt && rt->is(Kind::Map));
    const Value* hps = rt->find("host_programs");
    assert(hps && hps->is(Kind::Array) && hps->items().size() == 2);
    bool sawQtHost = false;
    bool sawQtViewHost = false;
    for (const auto& hp : hps->items()) {
        assert(hp.is(Kind::Map));
        const Value* name = hp.find("name");
        const Value* env = hp.find("env");
        assert(name && name->is(Kind::Text));
        if (name->text_view() == "qt-host") {
            sawQtHost = true;
            assert(env && env->is(Kind::Array));
            assert(arrayHasText(*env, "LD_LIBRARY_PATH"));
            assert(arrayHasText(*env, "QT_FORCE_STDERR_LOGGING"));
            // [B1A-R5] Never forward plugin-hijack / view-widening vars.
            assert(!arrayHasText(*env, "QT_QPA_PLATFORMTHEME"));
            assert(!arrayHasText(*env, "QT_PLUGIN_PATH"));
            assert(!arrayHasText(*env, "LCN_QT_QML_DIR"));
            assert(!arrayHasText(*env, "LCN_QT_PLUGINS_DIR"));
        } else if (name->text_view() == "qt-view-host") {
            sawQtViewHost = true;
            // `logosd` rejects explicit empty `"env": []`; omitting `"env"` means zero forwarded vars.
            assert(env == nullptr);
        }
    }
    assert(sawQtHost && sawQtViewHost);

    // 4. `B1-C1`: module `"basecamp_shell"`, non-reserved instance `"shell"`, assigned to `"qt-host"`.
    const Value* hpa = dec->find("host_program_assignments");
    assert(hpa && hpa->is(Kind::Array) && hpa->items().size() == 1);
    const Value& a0 = hpa->items()[0];
    assert(a0.find("module")->text_view() == "basecamp_shell");
    assert(a0.find("instance")->text_view() == "shell");
    assert(a0.find("program")->text_view() == "qt-host");

    const Value* mods = dec->find("modules");
    assert(mods && mods->is(Kind::Array));
    bool sawShellMod = false;
    for (const auto& m : mods->items()) {
        if (m.find("module")->text_view() == "basecamp_shell") {
            sawShellMod = true;
            assert(m.find("instance")->text_view() == "shell");
            // Check provisioned_configuration carries pm_state_dir (`B1-C6`).
            const Value* prov = m.find("provisioned_configuration");
            assert(prov && prov->is(Kind::Bytes));
            auto cfgDec = logos::sdk::cbor::decode(prov->data());
            assert(cfgDec && cfgDec->is(Kind::Map));
            assert(cfgDec->find("pm_state_dir")->text_view() == "/tmp/test-session/state/modules/pm");
        }
    }
    assert(sawShellMod);

    // 5. `B1-C3`: explicit `package_manager.readers` includes `lcn_call`, `shell`, and built-ins.
    const Value* pmVal = dec->find("package_manager");
    assert(pmVal && pmVal->is(Kind::Map));
    const Value* readers = pmVal->find("readers");
    assert(readers && readers->is(Kind::Array));
    assert(arrayHasText(*readers, "lcn_call"));
    assert(arrayHasText(*readers, "shell"));
    assert(arrayHasText(*readers, "package_manager_ui_backend"));
    assert(arrayHasText(*readers, "app_manager_ui_backend"));
    // [B1A-R11] Extra storage binding (`https -> https_fetch`) present alongside `local`.
    const Value* storage = pmVal->find("storage");
    assert(storage && storage->is(Kind::Array));
    bool sawLocalStorage = false;
    bool sawHttpsStorage = false;
    for (const auto& s : storage->items()) {
        if (s.find("binding")->text_view() == "local" && s.find("instance")->text_view() == "local_store")
            sawLocalStorage = true;
        if (s.find("binding")->text_view() == "https" && s.find("instance")->text_view() == "https_fetch")
            sawHttpsStorage = true;
    }
    assert(sawLocalStorage && sawHttpsStorage);

    // 6. `NC-B1-4` + `B1-C3`: inspect CA rules!
    const Value* policy = dec->find("policy");
    assert(policy && policy->is(Kind::Map));
    const Value* rules = policy->find("rules");
    assert(rules && rules->is(Kind::Array));

    bool cliHasLinkCall = false;
    bool cliHasConsentCallOrRoute = false;
    bool cliHasConsentDeny = false;
    bool cliHasIssueConsentPinnedToShell = false;
    bool localRouteLifecycleAllow = false;
    bool shellHasRcMethodsUnconstrainedEvents = false;
    bool shellHasRcEvents = false;
    bool shellHasRcAndExec = false;
    bool pmBackendHasInvokeIntent = false;
    bool anyConsentRetainCommitment = false;

    for (const auto& r : rules->items()) {
        assert(r.is(Kind::Map));
        const Value* kind = r.find("kind");
        const Value* subj = r.find("subject");
        if (!kind || !subj) continue;
        const Value* insts = subj->find("instances");
        const Value* scopes = r.find("scopes");
        const Value* commitment = r.find("commitment");
        if (!scopes) continue;

        if (kind->text_view() == "deny" && insts && arrayHasText(*insts, "lcn_call")) {
            for (const auto& sc : scopes->items()) {
                if (sc.find("kind")->text_view() == "provider-access") {
                    const Value* contract = sc.find("contract");
                    if (contract && contract->is(Kind::Map) &&
                        bytesEq(*contract->find("schema_root"), spec.shell.consentRoot)) {
                        cliHasConsentDeny = true;
                    }
                }
            }
            continue;
        }
        if (kind->text_view() == "issue" && insts && arrayHasText(*insts, "lcn_call")) {
            for (const auto& sc : scopes->items()) {
                if (sc.find("kind")->text_view() == "provider-access") {
                    const Value* contract = sc.find("contract");
                    const Value* provs = sc.find("providers");
                    const Value* actions = sc.find("actions");
                    if (contract && contract->is(Kind::Map) &&
                        bytesEq(*contract->find("schema_root"), spec.shell.consentRoot) &&
                        actions && arrayHasText(*actions, "call")) {
                        assert(provs && provs->is(Kind::Map));
                        const Value* pInsts = provs->find("instances");
                        assert(pInsts && pInsts->items().size() == 1 && arrayHasText(*pInsts, "shell"));
                        assert(commitment == nullptr);
                        cliHasIssueConsentPinnedToShell = true;
                    }
                }
            }
            continue;
        }
        if (kind->text_view() != "allow") continue;
        if (!insts) {
            // [B1A-R9] Local route-lifecycle allow rule (`subject: {}`): ONLY close/establish/renew_route.
            for (const auto& sc : scopes->items()) {
                if (sc.find("kind")->text_view() == "runtime-control") {
                    const Value* ms = sc.find("methods");
                    assert(ms && ms->is(Kind::Array));
                    assert(arrayHasText(*ms, "establish_route"));
                    assert(arrayHasText(*ms, "renew_route"));
                    assert(arrayHasText(*ms, "close_route"));
                    assert(!arrayHasText(*ms, "describe_provider"));
                    assert(!arrayHasText(*ms, "list_modules"));
                    localRouteLifecycleAllow = true;
                }
            }
            continue;
        }

        const bool isCli = arrayHasText(*insts, "lcn_call");
        const bool isShell = arrayHasText(*insts, "shell");
        const bool isPmBackend = arrayHasText(*insts, "package_manager_ui_backend");

        for (const auto& sc : scopes->items()) {
            const std::string_view sk = sc.find("kind")->text_view();
            if (sk == "provider-access") {
                const Value* contract = sc.find("contract");
                const Value* actions = sc.find("actions");
                if (contract && contract->is(Kind::Map)) {
                    const Value* sroot = contract->find("schema_root");
                    if (sroot && bytesEq(*sroot, spec.shell.consentRoot)) {
                        if (commitment != nullptr) {
                            anyConsentRetainCommitment = true;
                        }
                        if (isCli && (arrayHasText(*actions, "call") ||
                                      arrayHasText(*actions, "establish-route") ||
                                      arrayHasText(*actions, "renew-route"))) {
                            cliHasConsentCallOrRoute = true;
                        }
                    }
                    if (isCli && sroot && bytesEq(*sroot, spec.shell.linkRoot) &&
                        arrayHasText(*actions, "call")) {
                        cliHasLinkCall = true;
                    }
                    if (isPmBackend && sroot && bytesEq(*sroot, ip.contractRoot)) {
                        const Value* acc = sc.find("access");
                        if (acc && acc->find("methods")) {
                            for (const auto& m : acc->find("methods")->items()) {
                                if (bytesEq(m, *ip.invokeIntentMethodRoot)) {
                                    pmBackendHasInvokeIntent = true;
                                }
                            }
                        }
                    }
                }
            } else if (isShell && sk == "runtime-control") {
                const Value* evs = sc.find("events");
                const Value* meths = sc.find("methods");
                if (evs && evs->is(Kind::Array)) {
                    // [B1A-R3] Canonical bare RcEvent names including inventory_changed.
                    assert(arrayHasText(*evs, "inventory_changed"));
                    assert(arrayHasText(*evs, "module_state_changed"));
                    assert(arrayHasText(*evs, "execution_state_changed"));
                    shellHasRcEvents = true;
                } else if (meths && meths->is(Kind::Array)) {
                    // Method scope must omit `events` so `listCovers(none, none)` admits `list_modules`.
                    assert(arrayHasText(*meths, "list_modules"));
                    assert(arrayHasText(*meths, "start_module"));
                    assert(arrayHasText(*meths, "stop_module"));
                    shellHasRcMethodsUnconstrainedEvents = true;
                }
            } else if (isShell && sk == "module-execution") {
                shellHasRcAndExec = true;
            }
        }
    }

    assert(cliHasLinkCall);
    assert(!cliHasConsentCallOrRoute);
    assert(cliHasConsentDeny);
    assert(cliHasIssueConsentPinnedToShell);
    assert(localRouteLifecycleAllow);
    assert(shellHasRcMethodsUnconstrainedEvents);
    assert(shellHasRcEvents);
    assert(shellHasRcAndExec);
    assert(pmBackendHasInvokeIntent);
    assert(!anyConsentRetainCommitment);

    std::cout << "[PASS] testDaemonConfigPolicy\n";
}

void testLinkDeliveryStdinOnly() {
    logos::launcher::ProcessCommand captured;
    int calls = 0;
    auto spy = [&](const logos::launcher::ProcessCommand& cmd) -> logos::launcher::ProcessResult {
        ++calls;
        captured = cmd;
        return logos::launcher::ProcessResult{0, "{\"accepted\":true}", ""};
    };

    const std::string rootHex(64, 'a');
    const std::string secretUrl = "basecamp://intent/wallet.pay?p=eyJ0b2tlbiI6InNlY3JldC1wYXlsb2FkLTEyMyJ9";
    std::string err;
    const bool ok = logos::launcher::deliverOpenLink(
        "/usr/bin/logosctl", "/tmp/sess", {rootHex}, secretUrl, &err, spy);
    assert(ok);
    assert(calls == 1);

    // Must target instance `"shell"` and pass `url=@-` (`B1-C1`, `NC-B1-5`).
    assert(std::find(captured.args.begin(), captured.args.end(), "basecamp_shell") != captured.args.end());
    assert(std::find(captured.args.begin(), captured.args.end(), "--instance") != captured.args.end());
    assert(std::find(captured.args.begin(), captured.args.end(), "shell") != captured.args.end());
    assert(std::find(captured.args.begin(), captured.args.end(), "url=@-") != captured.args.end());

    // CRITICAL (`NC-B1-5`): the URL MUST NEVER appear in any `argv` entry!
    for (const auto& a : captured.args) {
        assert(a.find("basecamp://") == std::string::npos);
        assert(a.find("secret-payload") == std::string::npos);
        assert(a.find("eyJ0b2tlbiI") == std::string::npos);
    }
    // And the exact URL MUST be passed on stdin!
    assert(captured.stdinBytes == secretUrl);

    // Control characters / empty URL must be rejected before invoking runner.
    assert(!logos::launcher::deliverOpenLink("/usr/bin/logosctl", "/tmp/sess", {rootHex}, "", &err, spy));
    assert(!logos::launcher::deliverOpenLink("/usr/bin/logosctl", "/tmp/sess", {rootHex},
                                             "basecamp://app/foo\nbar", &err, spy));
    assert(calls == 1);

    // After an update of Basecamp the shell is another instance: both calls go to that one.
    const auto instanceOf = [&captured] {
        const auto at = std::find(captured.args.begin(), captured.args.end(), "--instance");
        return at == captured.args.end() || at + 1 == captured.args.end() ? std::string() : *(at + 1);
    };
    assert(instanceOf() == "shell");
    const logos::launcher::ShellAddress renewed{rootHex, "shell_g2"};
    assert(logos::launcher::deliverOpenLink("/usr/bin/logosctl", "/tmp/sess", renewed, secretUrl, &err, spy));
    assert(instanceOf() == "shell_g2");
    captured = {};
    assert(logos::launcher::waitShellWindow("/usr/bin/logosctl", "/tmp/sess", renewed, 5u, &err, spy));
    assert(instanceOf() == "shell_g2");

    // A shell on its way out answers, and has no window.
    logos::launcher::ProcessResult answer{0, "", ""};
    const auto answers = [&](const logos::launcher::ProcessCommand& c) { captured = c; return answer; };
    answer.stdOut = "{\"ready\": false}\n";
    assert(!logos::launcher::waitShellWindow("/usr/bin/logosctl", "/tmp/sess", renewed, 5u, &err, answers));
    assert(err == logos::launcher::kNoWindow);
    answer.stdOut = "{\"ready\": true}\n";
    assert(logos::launcher::waitShellWindow("/usr/bin/logosctl", "/tmp/sess", renewed, 5u, &err, answers));
    // What the session refuses is in logosctl's answer.
    answer = {1, "{\"status\":\"error\",\"message\":\"basecamp_shell has no contract 11\"}\n", ""};
    assert(!logos::launcher::waitShellWindow("/usr/bin/logosctl", "/tmp/sess", renewed, 5u, &err, answers));
    assert(err.find("basecamp_shell has no contract 11") != std::string::npos);
    answer = {0, "", ""};

    // The running shell is told of another version: at most 64 bytes, and no half of a character.
    answer.stdOut = "{\"shown\": true}\n";
    assert(logos::launcher::tellOtherVersion("/usr/bin/logosctl", "/tmp/sess", renewed, "0.8.0", answers));
    assert(captured.args.back() == "version=0.8.0" && instanceOf() == "shell_g2");
    assert(logos::launcher::tellOtherVersion("/usr/bin/logosctl", "/tmp/sess", renewed, std::string(63u, 'a') + "\u00e9", answers));
    assert(captured.args.back() == "version=" + std::string(63u, 'a'));
    answer.stdOut = "{\"shown\": false}\n";
    assert(!logos::launcher::tellOtherVersion("/usr/bin/logosctl", "/tmp/sess", renewed, "0.8.0", answers));
    answer = {1, "", "basecamp_shell has no method other_version_started"};
    assert(!logos::launcher::tellOtherVersion("/usr/bin/logosctl", "/tmp/sess", renewed, "0.8.0", answers));

    answer = {0, "{\"shown\": true}\n", ""};
    assert(logos::launcher::tellRenewed("/usr/bin/logosctl", "/tmp/sess", renewed, "0.8.0", 4u, 1u, answers));
    const std::vector<std::string> last(captured.args.end() - 4, captured.args.end());
    assert((last == std::vector<std::string>{"session_renewed", "version=0.8.0", "parts=4", "left_out=1"}));

    std::cout << "[PASS] testLinkDeliveryStdinOnly\n";
}

void testBuiltInQ5AppsAndS22Policy() {
    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "rt-b2-test";
    spec.runDir = "/tmp/b2-run";
    spec.moduleHostPath = "/opt/basecamp/libexec/logos-core/logos-module-host";
    spec.qtHostPath = "/opt/basecamp/bin/lcn-qt-host";
    spec.qtViewHostPath = "/opt/basecamp/bin/lcn-qt-view-host";
    spec.isLinux = true;
    spec.shell.libPath = "/opt/basecamp/lib/logos-core/libbasecamp_shell.so";
    spec.shell.blake3Hash.fill(0x11);
    spec.shell.primaryRoot.fill(0x22);
    spec.shell.consentRoot.fill(0x33);
    spec.shell.linkRoot.fill(0x44);
    spec.shell.openLinkRoot.fill(0x55);
    spec.shell.waitWindowRoot.fill(0x66);
    spec.shell.configDeclaration = {0xA0};
    spec.shellConfig.ctlSocket = "/tmp/b2-run/logosctl.sock";
    spec.shellConfig.cliSocket = "/tmp/b2-run/lcn_call.sock";
    spec.shellConfig.userDir = "/tmp/b2-user";
    spec.shellConfig.sessionDir = "/tmp/b2-sess";
    spec.shellConfig.pmStateDir = "/tmp/b2-sess/state/modules/pm";

    logos::launcher::CompanionModuleSpec pmBack;
    pmBack.instance = "package_manager_ui_backend";
    pmBack.module = "package_manager_ui_backend";
    pmBack.libPath = "/opt/basecamp/lib/logos-core/libpackage_manager_ui_backend.so";
    pmBack.blake3Hash.fill(0x71);
    pmBack.pmReader = true;
    spec.extraModules.push_back(pmBack);

    logos::launcher::BuiltInQ5ViewSpec pmView;
    pmView.appId = "package_manager_ui";
    pmView.backendInstance = "package_manager_ui_backend";
    pmView.viewModule = "package_manager_ui_view";
    pmView.viewInstance = "package_manager_ui_view";
    pmView.stubPath = "/opt/basecamp/share/logos-basecamp/builtins/package_manager_ui/libpackage_manager_ui_view.view.so";
    pmView.stubHash.fill(0x72);
    pmView.resourceDir = "/opt/basecamp/share/logos-basecamp/builtins/package_manager_ui/package_manager_ui_view";
    pmView.qtViewConfigDecl = {0xA0};
    pmView.backendContractRoot.fill(0x73);
    spec.builtInQ5Views.push_back(pmView);

    logos::launcher::PmReadPolicySpec pmPol;
    pmPol.contractRoot.fill(0x81);
    std::array<std::uint8_t, 32> mList{};
    mList.fill(0x82);
    std::array<std::uint8_t, 32> evChanged{};
    evChanged.fill(0x83);
    pmPol.readMethods = {mList};
    pmPol.readEvents = {evChanged};
    pmPol.readers = {"package_manager_ui_backend"};
    spec.pmReadPolicy = pmPol;

    logos::launcher::StorageFetchReadPolicySpec sfPol;
    sfPol.contractRoot.fill(0x91);
    std::array<std::uint8_t, 32> mRead{};
    mRead.fill(0x92);
    sfPol.readMethods = {mRead};
    sfPol.providers = {"local_store", "https_fetch"};
    sfPol.readers = {"package_manager_ui_backend"};
    spec.storageFetchReadPolicy = sfPol;

    logos::launcher::IntentsPolicySpec ip;
    ip.instance = "intents";
    ip.contractRoot.fill(0xA1);
    std::array<std::uint8_t, 32> mPresent{};
    mPresent.fill(0xA2);
    std::array<std::uint8_t, 32> evReq{};
    evReq.fill(0xA3);
    std::array<std::uint8_t, 32> evRes{};
    evRes.fill(0xA4);
    ip.presenterMethods = {mPresent};
    ip.presenterEvents = {evReq, evRes};
    spec.intentsPolicy = ip;

    logos::launcher::PackageManagerSpec pmSpec;
    pmSpec.catalogDigest.fill(0x99);
    spec.packageManager = pmSpec;

    const auto cborBytes = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    auto dec = logos::sdk::cbor::decode(cborBytes);
    assert(dec.has_value() && dec->is(Kind::Map));

    // Must emit host_channels (`surface` -> `basecamp_shell`, omitted target_instance),
    // resource_folders, permissions.initial (`logos-core-nim.display`), and `package_manager.readers`.
    const Value* hc = dec->find("host_channels");
    assert(hc && hc->is(Kind::Array) && hc->items().size() == 1);
    assert(hc->items()[0].find("name")->text_view() == "surface");
    assert(hc->items()[0].find("target_module")->text_view() == "basecamp_shell");
    assert(hc->items()[0].find("target_instance") == nullptr);
    assert(hc->items()[0].find("require_display")->as_bool() == true);

    const Value* rf = dec->find("resource_folders");
    assert(rf && rf->is(Kind::Array) && rf->items().size() == 1);
    assert(rf->items()[0].find("module")->text_view() == "package_manager_ui_view");

    const Value* perms = dec->find("permissions");
    const Value* initPerms = perms->find("initial");
    assert(initPerms && initPerms->is(Kind::Array) && initPerms->items().size() == 1);
    assert(initPerms->items()[0].find("module")->text_view() == "package_manager_ui_view");

    const Value* readers = dec->find("package_manager")->find("readers");
    assert(arrayHasText(*readers, "package_manager_ui_backend"));

    // Verify CA policy: view -> backend, backend -> PM read-only & storage_fetch read-only,
    // backend -> own `publish-event` (`VR-C1`, omitting `providers`/`routes`),
    // intents -> scoped `publish-event` on `ip.presenterEvents` (`VR-C1`, omitting `providers`/`routes`),
    // and `"shell"` holds ZERO provider-access grants to delivery_demo or rln!
    bool viewHasBackendAccess = false;
    bool pmBackHasPmRead = false;
    bool pmBackHasSfRead = false;
    bool pmBackHasPublishEvent = false;
    bool intentsHasScopedPublishEvent = false;
    const Value* rules = dec->find("policy")->find("rules");
    for (const auto& rule : rules->items()) {
        if (rule.find("kind")->text_view() != "allow") continue;
        const Value* subj = rule.find("subject");
        const Value* insts = subj ? subj->find("instances") : nullptr;
        const bool isView = insts && arrayHasText(*insts, "package_manager_ui_view");
        const bool isPmBack = insts && arrayHasText(*insts, "package_manager_ui_backend");
        const bool isIntents = insts && arrayHasText(*insts, "intents");
        for (const auto& sc : rule.find("scopes")->items()) {
            if (sc.find("kind")->text_view() != "provider-access") continue;
            const Value* sr = sc.find("contract")->find("schema_root");
            if (isView && sr && bytesEq(*sr, pmView.backendContractRoot) &&
                arrayHasText(*sc.find("actions"), "call")) {
                viewHasBackendAccess = true;
            }
            if (isPmBack && sr && bytesEq(*sr, pmPol.contractRoot) &&
                arrayHasText(*sc.find("actions"), "call")) {
                pmBackHasPmRead = true;
            }
            if (isPmBack && sr && bytesEq(*sr, sfPol.contractRoot) &&
                arrayHasText(*sc.find("actions"), "call")) {
                pmBackHasSfRead = true;
            }
            if (isPmBack && sr && bytesEq(*sr, pmView.backendContractRoot) &&
                arrayHasText(*sc.find("actions"), "publish-event")) {
                assert(sc.find("providers") == nullptr);
                assert(sc.find("routes") == nullptr);
                pmBackHasPublishEvent = true;
            }
            if (isIntents && sr && bytesEq(*sr, ip.contractRoot) &&
                arrayHasText(*sc.find("actions"), "publish-event")) {
                assert(sc.find("providers") == nullptr);
                assert(sc.find("routes") == nullptr);
                const Value* acc = sc.find("access");
                const Value* pubEvs = acc ? acc->find("publish_events") : nullptr;
                assert(pubEvs && pubEvs->is(Kind::Array) && pubEvs->items().size() == 2);
                intentsHasScopedPublishEvent = true;
            }
        }
    }
    assert(viewHasBackendAccess);
    assert(pmBackHasPmRead);
    assert(pmBackHasSfRead);
    assert(pmBackHasPublishEvent);
    assert(intentsHasScopedPublishEvent);
    std::cout << "[PASS] testBuiltInQ5AppsAndS22Policy\n";
}

// The shell registers uses for exactly the backends that the launcher found (G1459).
void testBuiltInBackendsReachTheShell() {
    logos::launcher::ShellConfigSpec cfg;
    cfg.nodeMode = "managed";
    const auto none = logos::sdk::cbor::decode(logos::launcher::DaemonConfigBuilder::encodeShellConfig(cfg));
    assert(none && !none->find("built_in_backends"));

    cfg.builtInBackends = {"package_manager_ui_backend", "app_manager_ui_backend"};
    const auto both = logos::sdk::cbor::decode(logos::launcher::DaemonConfigBuilder::encodeShellConfig(cfg));
    assert(both);
    const Value* backends = both->find("built_in_backends");
    assert(backends && backends->is(Kind::Array) && backends->items().size() == 2);
    assert(backends->items()[0].text_view() == "package_manager_ui_backend");
    assert(backends->items()[1].text_view() == "app_manager_ui_backend");
}

// Who may do what with `intents_module` (G985, G1459).
void testIntentsModulePolicy() {
    const std::array<std::uint8_t, 32> contract = fakeRoot(0x80);
    const std::array<std::uint8_t, 32> registerHandler = fakeRoot(0x81);
    const std::array<std::uint8_t, 32> shellRequest = fakeRoot(0x82);
    const std::array<std::uint8_t, 32> confirm = fakeRoot(0x83);
    const std::array<std::uint8_t, 32> invoke = fakeRoot(0x84);

    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "rt-intents-test";
    spec.shell.configDeclaration = {0xA0};
    const auto rulesOf = [](const Value& doc) -> const std::vector<Value>& {
        return doc.find("policy")->find("rules")->items();
    };
    // The deny of `logosctl`'s three configuration methods, by module name.
    const auto configurationDenies = [&](const Value& doc) {
        int found = 0;
        for (const auto& rule : rulesOf(doc)) {
            if (rule.find("kind")->text_view() != "deny") continue;
            const Value* insts = rule.find("subject")->find("instances");
            if (!insts || !arrayHasText(*insts, "logosctl")) continue;
            for (const auto& sc : rule.find("scopes")->items()) {
                const Value* targets = sc.find("targets");
                if (sc.find("kind")->text_view() != "runtime-control" || !targets) continue;
                const Value* modules = targets->find("modules");
                if (!modules || !arrayHasText(*modules, "intents_module")) continue;
                // A subject that names anything but modules matches no Runtime Control request.
                assert(targets->entries().size() == 1);
                const Value* ms = sc.find("methods");
                assert(ms && ms->items().size() == 3);
                assert(arrayHasText(*ms, "update_configuration"));
                assert(arrayHasText(*ms, "apply_configuration"));
                assert(arrayHasText(*ms, "update_permission_settings"));
                ++found;
            }
        }
        return found;
    };

    auto without = logos::sdk::cbor::decode(logos::launcher::DaemonConfigBuilder::buildCbor(spec));
    assert(without.has_value());
    assert(configurationDenies(*without) == 0);

    logos::launcher::IntentsPolicySpec ip;
    ip.contractRoot = contract;
    ip.presenterMethods = {registerHandler};
    ip.shellRequesterMethods = {shellRequest};
    ip.backendRequesterMethods = {confirm};
    ip.invokeIntentMethodRoot = invoke;
    ip.invokeIntentCallers = {"app_manager_ui_backend", "package_manager_ui_backend"};
    spec.intentsPolicy = ip;
    auto with = logos::sdk::cbor::decode(logos::launcher::DaemonConfigBuilder::buildCbor(spec));
    assert(with.has_value());
    assert(configurationDenies(*with) == 1);

    // `register_handler` is the shell's alone: no manager has it, and `lcn_call` can issue it to nobody.
    int shellRules = 0;
    int managerRules = 0;
    int issueRules = 0;
    for (const auto& rule : rulesOf(*with)) {
        const std::string_view kind = rule.find("kind")->text_view();
        const Value* scopes = rule.find("scopes");
        if ((kind != "allow" && kind != "issue") || !scopes) continue;
        const Value* insts = rule.find("subject")->find("instances");
        for (const auto& sc : scopes->items()) {
            const Value* sr = sc.find("contract") ? sc.find("contract")->find("schema_root") : nullptr;
            if (!sr || !bytesEq(*sr, contract) || !arrayHasText(*sc.find("actions"), "call")) continue;
            // A scope with no list of methods would hold them all.
            const Value* methods = sc.find("access") ? sc.find("access")->find("methods") : nullptr;
            assert(methods && insts && insts->items().size() == 1);
            bool registers = false;
            for (const auto& m : methods->items()) registers = registers || bytesEq(m, registerHandler);
            const bool shell = arrayHasText(*insts, "shell");
            assert(registers == shell);
            if (kind == "issue") ++issueRules;
            else if (shell) ++shellRules;
            else ++managerRules;
        }
    }
    assert(shellRules == 1);
    assert(managerRules == 2);
    assert(issueRules == 1);
    std::cout << "[PASS] testIntentsModulePolicy\n";
}

// The names that stand where an instance is meant: every text of `v` that is in `names`, but not as a module's name.
void collectInstanceNames(const Value& v, const std::set<std::string>& names, const std::string& at,
                          std::vector<std::string>& found) {
    if (v.is(Kind::Text)) {
        const std::string text(v.text_view());
        if (names.count(text) != 0u) found.push_back(at + " = " + text);
        return;
    }
    if (v.is(Kind::Array)) {
        for (const auto& item : v.items()) collectInstanceNames(item, names, at, found);
        return;
    }
    if (!v.is(Kind::Map)) return;
    for (const auto& e : v.entries()) {
        const std::string key(e.key.is(Kind::Text) ? e.key.text_view() : std::string_view("?"));
        if (key == "module" || key == "modules" || key == "target_module") continue;
        collectInstanceNames(e.value, names, at + "/" + key, found);
    }
}

// An update of Basecamp gives the changed built-ins new instances. Whatever names one of them must name the new one: a
// place that kept the first name would send a permission, a rule or a start to the instance that was.
void testNamesOfAnUpdatedSession() {
    using logos::builtin::InstanceNames;
    const std::vector<std::string> builtIns = {"shell",       "intents",
                                               "local_store", "https_fetch",
                                               "app_manager_ui_backend", "package_manager_ui_backend",
                                               "package_manager_ui_view"};
    const std::set<std::string> firstNames(builtIns.begin(), builtIns.end());

    std::vector<InstanceNames::Named> all;
    for (const auto& b : builtIns)
        all.push_back({b, b + "_g3", {{b, {{fakeRoot(0x21), "p-" + b}}}, {b + "_g2", {{fakeRoot(0x22), "p-2"}}}}});
    const InstanceNames names(all);
    assert(names.present("intents") == "intents_g3");
    assert(names.first("intents_g3") == "intents");
    assert(names.isFormer("intents") && names.isFormer("intents_g2") && !names.isFormer("intents_g3"));
    // A former instance is not taken for the built-in, and what is no built-in keeps its name.
    assert(names.first("intents_g2") == "intents_g2");
    assert(names.present("some_app") == "some_app" && names.first("some_app") == "some_app" && !names.isFormer("some_app"));

    const auto makeSpec = [](bool formB) {
        logos::launcher::DaemonConfigSpec spec;
        spec.runtimeInstanceId = "rt-names-test";
        spec.isLinux = !formB;
        spec.useFormBGroup = formB;
        spec.shell.configDeclaration = {0xA0};
        spec.shellConfig.builtInBackends = {"app_manager_ui_backend", "package_manager_ui_backend"};
        for (const char* instance : {"local_store", "https_fetch", "app_manager_ui_backend", "package_manager_ui_backend"}) {
            logos::launcher::CompanionModuleSpec m;
            m.instance = instance;
            m.module = instance;
            m.stateAssignment = instance;
            m.autoStart = true;
            m.pmReader = std::string(instance).find("_backend") != std::string::npos;
            spec.extraModules.push_back(m);
        }
        logos::launcher::CompanionModuleSpec intents;
        intents.instance = "intents";
        intents.module = "intents_module";
        intents.stateAssignment = "intents";
        intents.configDeclaration = {0xA0};
        intents.provisioned = [](const InstanceNames& n) {
            return Value::map({logos::sdk::cbor::Entry{Value::text("presenter"), Value::text(n.present("shell"))}});
        };
        spec.extraModules.push_back(intents);

        logos::launcher::BuiltInQ5ViewSpec view;
        view.appId = "package_manager_ui";
        view.backendInstance = "package_manager_ui_backend";
        view.viewModule = "package_manager_ui_view";
        view.viewInstance = "package_manager_ui_view";
        view.qtViewConfigDecl = {0xA0};
        spec.builtInQ5Views.push_back(view);

        logos::launcher::PmReadPolicySpec pmRead;
        pmRead.contractRoot = fakeRoot(0x31);
        pmRead.readMethods = {fakeRoot(0x32)};
        pmRead.readers = {"package_manager_ui_backend"};
        spec.pmReadPolicy = pmRead;
        logos::launcher::StorageFetchReadPolicySpec fetch;
        fetch.contractRoot = fakeRoot(0x33);
        fetch.readMethods = {fakeRoot(0x34)};
        fetch.providers = {"local_store", "https_fetch"};
        fetch.readers = {"package_manager_ui_backend"};
        spec.storageFetchReadPolicy = fetch;
        logos::launcher::IntentsPolicySpec ip;
        ip.contractRoot = fakeRoot(0x35);
        ip.presenterMethods = {fakeRoot(0x36)};
        ip.shellRequesterMethods = {fakeRoot(0x37)};
        ip.backendRequesterMethods = {fakeRoot(0x38)};
        ip.invokeIntentMethodRoot = fakeRoot(0x39);
        ip.invokeIntentCallers = {"app_manager_ui_backend", "package_manager_ui_backend"};
        spec.intentsPolicy = ip;
        logos::launcher::PackageManagerSpec pm;
        pm.storageName = "local";
        pm.storageInstance = "local_store";
        pm.extraStorageBindings = {{"https", "https_fetch"}};
        pm.extraReaders = {"package_manager_ui_backend"};
        spec.packageManager = pm;
        return spec;
    };

    for (const bool formB : {false, true}) {
        // No update: the same bytes as ever, so that a session that is not renewed is not changed either.
        auto same = makeSpec(formB);
        logos::launcher::useNames(same, InstanceNames());
        const auto before = logos::launcher::DaemonConfigBuilder::buildCbor(makeSpec(formB));
        assert(logos::launcher::DaemonConfigBuilder::buildCbor(same) == before);

        std::vector<std::string> found;
        collectInstanceNames(*logos::sdk::cbor::decode(before), firstNames, "", found);
        assert(found.size() > 20u);   // it sees the names

        auto spec = makeSpec(formB);
        logos::launcher::useNames(spec, names);
        const auto doc = logos::sdk::cbor::decode(logos::launcher::DaemonConfigBuilder::buildCbor(spec));
        assert(doc.has_value());
        found.clear();
        collectInstanceNames(*doc, firstNames, "", found);
        for (const auto& f : found) std::cerr << "still the first name: " << f << "\n";
        assert(found.empty());

        // What the modules are provisioned with names the present instances too, and the shell gets the whole list.
        const auto provisioned = [&](const std::string& instance) {
            for (const auto& m : doc->find("modules")->items()) {
                if (m.find("instance")->text_view() != instance) continue;
                const auto value = logos::sdk::cbor::decode(m.find("provisioned_configuration")->data());
                assert(value.has_value());
                return *value;
            }
            assert(false);
            return Value();
        };
        assert(provisioned("intents_g3").find("presenter")->text_view() == "shell_g3");
        const Value shell = provisioned("shell_g3");
        assert(arrayHasText(*shell.find("built_in_backends"), "package_manager_ui_backend"));
        const Value* listed = shell.find("built_in_instances");
        assert(listed && listed->items().size() == builtIns.size());
        const Value& one = listed->items()[1];
        assert(one.find("first")->text_view() == "intents" && one.find("present")->text_view() == "intents_g3");
        const auto& former = one.find("former")->items();
        assert(former.size() == 2 && former[0].find("instance")->text_view() == "intents");
        assert(former[1].find("instance")->text_view() == "intents_g2");
        const Value& record = former[0].find("providers")->items()[0];
        assert(record.find("provider")->text_view() == "p-intents");
        assert(bytesEq(*record.find("contract"), fakeRoot(0x21)));
    }
    std::cout << "[PASS] testNamesOfAnUpdatedSession\n";
}

void testFormBMacOSDaemonConfigAndD2HostGroup() {
    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "rt-b1b-macos-test";
    spec.runDir = "/tmp/b1b-run";
    spec.moduleHostPath = "/Applications/LogosBasecamp.app/Contents/libexec/logos-core/logos-module-host";
    spec.qtHostPath = "/Applications/LogosBasecamp.app/Contents/MacOS/lcn-qt-host";
    spec.qtViewHostPath = "";  // No qt-view-host on macOS Form B!
    spec.isLinux = false;
    spec.useFormBGroup = true;
    spec.disclaimResponsibility = true;
    spec.forwardLdLibraryPathToQtHost = false;
    spec.shell.libPath = "/Applications/LogosBasecamp.app/Contents/lib/logos-core/libbasecamp_shell.dylib";
    spec.shell.blake3Hash.fill(0x11);
    spec.shell.primaryRoot.fill(0x22);
    spec.shell.consentRoot.fill(0x33);
    spec.shell.linkRoot.fill(0x44);
    spec.shell.openLinkRoot.fill(0x55);
    spec.shell.waitWindowRoot.fill(0x66);
    spec.shell.configDeclaration = {0xA0};
    spec.shellConfig.ctlSocket = "/tmp/b1b-run/logosctl.sock";
    spec.shellConfig.cliSocket = "/tmp/b1b-run/lcn_call.sock";
    spec.shellConfig.userDir = "/tmp/b1b-user";
    spec.shellConfig.sessionDir = "/tmp/b1b-sess";
    spec.shellConfig.pmStateDir = "/tmp/b1b-sess/state/modules/pm";

    logos::launcher::BuiltInQ5ViewSpec pmView;
    pmView.appId = "package_manager_ui";
    pmView.backendInstance = "package_manager_ui_backend";
    pmView.viewModule = "package_manager_ui_view";
    pmView.viewInstance = "package_manager_ui_view";
    pmView.stubPath = "/Applications/LogosBasecamp.app/Contents/share/logos-basecamp/builtins/package_manager_ui/libpackage_manager_ui_view.view.dylib";
    pmView.stubHash.fill(0x5A);
    pmView.resourceDir = "/Applications/LogosBasecamp.app/Contents/share/logos-basecamp/builtins/package_manager_ui/package_manager_ui_view";
    pmView.qtViewConfigDecl = {0xA0};
    pmView.backendContractRoot.fill(0x6B);
    spec.builtInQ5Views.push_back(pmView);

    logos::launcher::PackageManagerSpec pmSpec;
    pmSpec.catalogDigest.fill(0x99);
    pmSpec.allowRuntimePins = true;
    spec.packageManager = pmSpec;

    const auto cborBytes = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    auto dec = logos::sdk::cbor::decode(cborBytes);
    assert(dec.has_value() && dec->is(Kind::Map));

    // 1. ZERO `host_channels` and ZERO `qt-view-host` on macOS Form B!
    assert(dec->find("host_channels") == nullptr);
    const Value* hp = dec->find("runtime")->find("host_programs");
    assert(hp && hp->is(Kind::Array) && hp->items().size() == 1);
    assert(hp->items()[0].find("name")->text_view() == "qt-host");
    assert(hp->items()[0].find("disclaim_responsibility")->as_bool() == true);
    assert(!arrayHasText(*hp->items()[0].find("env"), "LD_LIBRARY_PATH"));
    assert(arrayHasText(*hp->items()[0].find("env"), "QT_FORCE_STDERR_LOGGING"));

    // 2. `host_groups` emits group `"ui"` with `bootstrap_member: "shell"`, `allow_solo_fallback: false`,
    //    `allow_runtime_admission: true`, `controls: [host-ambient]`, `recovery.mode: "bootstrap-only"`,
    //    and `members` containing BOTH `basecamp_shell` AND built-in Q5 views!
    const Value* hgs = dec->find("host_groups");
    assert(hgs && hgs->is(Kind::Array) && hgs->items().size() == 1);
    const Value& uiGrp = hgs->items()[0];
    assert(uiGrp.find("name")->text_view() == "ui");
    assert(uiGrp.find("placement")->text_view() == "process");
    assert(uiGrp.find("program")->text_view() == "qt-host");
    assert(uiGrp.find("bootstrap_member")->text_view() == "shell");
    assert(uiGrp.find("allow_solo_fallback")->as_bool() == false);
    assert(uiGrp.find("allow_runtime_admission")->as_bool() == true);
    assert(uiGrp.find("recovery")->find("mode")->text_view() == "bootstrap-only");
    const Value* ctrls = uiGrp.find("controls");
    assert(ctrls && ctrls->is(Kind::Array) && ctrls->items().size() == 1);
    assert(ctrls->items()[0].find("permission")->text_view() == "logos-core-nim.host-ambient");
    const Value* members = uiGrp.find("members");
    assert(members && members->is(Kind::Array) && members->items().size() == 2);
    assert(members->items()[0].find("module")->text_view() == "basecamp_shell");
    assert(bytesEq(*members->items()[0].find("bootstrap_digest"), spec.shell.blake3Hash));
    assert(members->items()[1].find("module")->text_view() == "package_manager_ui_view");
    assert(bytesEq(*members->items()[1].find("bootstrap_digest"), pmView.stubHash));

    // 3. Built-in Q5 views on Form B emit `resource_folders`, `host_program_assignments` -> `qt-host`,
    //    and `permissions.initial` -> `logos-core-nim.host-ambient` under `permission-profile.v2`.
    const Value* rf = dec->find("resource_folders");
    assert(rf && rf->is(Kind::Array) && rf->items().size() == 1);
    assert(rf->items()[0].find("module")->text_view() == "package_manager_ui_view");

    const Value* perms = dec->find("permissions");
    assert(perms->find("profile")->text_view() == "logos-core-nim.permission-profile.v2");
    const Value* initPerms = perms->find("initial");
    assert(initPerms && initPerms->is(Kind::Array) && initPerms->items().size() == 1);
    assert(initPerms->items()[0].find("permissions")->items()[0].find("permission")->text_view() ==
           "logos-core-nim.host-ambient");

    // 4. `"shell"` CA `module-execution` rule includes `host_groups: ["ui"]` (`D2-C1`) and
    //    omits Linux-only `logos-core-nim.display` under `v2`.
    bool shellHasUiGroupScope = false;
    bool shellHasDisplayPerm = false;
    for (const auto& rule : dec->find("policy")->find("rules")->items()) {
        if (rule.find("kind")->text_view() != "allow") continue;
        const Value* subj = rule.find("subject");
        const Value* insts = subj ? subj->find("instances") : nullptr;
        if (!insts || !arrayHasText(*insts, "shell")) continue;
        for (const auto& sc : rule.find("scopes")->items()) {
            if (sc.find("kind")->text_view() == "module-execution") {
                if (const Value* hg = sc.find("host_groups"); hg && arrayHasText(*hg, "ui")) {
                    shellHasUiGroupScope = true;
                }
            }
            if (sc.find("kind")->text_view() == "permission" &&
                sc.find("permission")->text_view() == "logos-core-nim.display") {
                shellHasDisplayPerm = true;
            }
        }
    }
    assert(shellHasUiGroupScope);
    assert(!shellHasDisplayPerm);

    std::cout << "[PASS] testFormBMacOSDaemonConfigAndD2HostGroup\n";
}

void testD2CtlWireRoundTrips() {
    using logos::lcn::DaemonCtlClient;

    // 1. admit-group-member command & result
    logos::lcn::AdmitGroupMemberRequest admitReq;
    admitReq.group = "ui";
    admitReq.module = "storage_ui_view";
    admitReq.signer.fill(0xAB);
    admitReq.instance = "storage_ui_view_1";
    admitReq.expected_manifest_root = std::array<std::uint8_t, 32>{};
    admitReq.expected_manifest_root->fill(0xCD);
    const Value admitCmd = DaemonCtlClient::buildAdmitGroupMemberCommand(admitReq);
    assert(admitCmd.find("op")->text_view() == "admit-group-member");
    assert(admitCmd.find("group")->text_view() == "ui");
    assert(admitCmd.find("module")->text_view() == "storage_ui_view");
    assert(admitCmd.find("signer")->data().size() == 48);
    assert(admitCmd.find("expected_manifest_root")->data().size() == 32);

    const auto admitResBytes = logos::sdk::cbor::encode(Value::map({
        logos::sdk::cbor::Entry{Value::text("already_admitted"), Value::boolean(false)},
        logos::sdk::cbor::Entry{Value::text("group"), Value::text("ui")},
        logos::sdk::cbor::Entry{Value::text("module"), Value::text("storage_ui_view")},
        logos::sdk::cbor::Entry{Value::text("restart_required"), Value::boolean(true)},
        logos::sdk::cbor::Entry{Value::text("runtime_group_revision"), Value::uint(3u)},
        logos::sdk::cbor::Entry{Value::text("signer"), Value::bytes(std::vector<std::uint8_t>(48, 0xAB))},
        logos::sdk::cbor::Entry{Value::text("store_revision"), Value::uint(2u)},
    }));
    const auto admitRes = DaemonCtlClient::decodeAdmitGroupMemberResult(admitResBytes);
    assert(admitRes && admitRes->group == "ui" && admitRes->module == "storage_ui_view");
    assert(!admitRes->already_admitted && admitRes->restart_required);
    assert(admitRes->store_revision == 2u && admitRes->runtime_group_revision == 3u);
    assert(admitRes->signer[0] == 0xAB && admitRes->signer[47] == 0xAB);

    // 2. remove-group-member command & result
    logos::lcn::RemoveGroupMemberRequest remReq;
    remReq.group = "ui";
    remReq.module = "storage_ui_view";
    remReq.stop_removed = true;
    const Value remCmd = DaemonCtlClient::buildRemoveGroupMemberCommand(remReq);
    assert(remCmd.find("op")->text_view() == "remove-group-member");
    assert(remCmd.find("stop_removed")->as_bool() == true);

    const auto remResBytes = logos::sdk::cbor::encode(Value::map({
        logos::sdk::cbor::Entry{Value::text("group"), Value::text("ui")},
        logos::sdk::cbor::Entry{Value::text("module"), Value::text("storage_ui_view")},
        logos::sdk::cbor::Entry{Value::text("removed"), Value::boolean(true)},
        logos::sdk::cbor::Entry{Value::text("runtime_group_revision"), Value::uint(4u)},
        logos::sdk::cbor::Entry{Value::text("stopped_instances"), Value::array({Value::text("storage_ui_view_1")})},
        logos::sdk::cbor::Entry{Value::text("store_revision"), Value::uint(3u)},
    }));
    const auto remRes = DaemonCtlClient::decodeRemoveGroupMemberResult(remResBytes);
    assert(remRes && remRes->removed && remRes->stopped_instances.size() == 1);
    assert(remRes->stopped_instances[0] == "storage_ui_view_1");

    // 3. stop-group command & result
    logos::lcn::StopGroupRequest stopReq;
    stopReq.group = "ui";
    stopReq.force = false;
    stopReq.deadline_ms = 10000u;
    const Value stopCmd = DaemonCtlClient::buildStopGroupCommand(stopReq);
    assert(stopCmd.find("op")->text_view() == "stop-group");
    assert(stopCmd.find("group")->text_view() == "ui");
    assert(stopCmd.find("deadline_ms")->arg() == 10000u);
    // Asked for alone: a logosd that does not know the word refuses the request.
    assert(!stopCmd.find("start_again"));
    stopReq.start_again = true;
    const auto againBytes = logos::sdk::cbor::encode(DaemonCtlClient::buildStopGroupCommand(stopReq));
    const auto againCmd = logos::sdk::cbor::decode(againBytes);
    assert(againCmd && againCmd->find("start_again")->as_bool() && againCmd->entries().size() == 5u);

    const auto stopResBytes = logos::sdk::cbor::encode(Value::map({
        logos::sdk::cbor::Entry{Value::text("forced"), Value::boolean(false)},
        logos::sdk::cbor::Entry{Value::text("group"), Value::text("ui")},
        logos::sdk::cbor::Entry{Value::text("host_ended"), Value::boolean(true)},
        logos::sdk::cbor::Entry{Value::text("stopped"), Value::array({Value::text("storage_ui_view_1"), Value::text("shell")})},
    }));
    const auto stopRes = DaemonCtlClient::decodeStopGroupResult(stopResBytes);
    assert(stopRes && stopRes->host_ended && !stopRes->forced && stopRes->stopped.size() == 2);
    assert(stopRes->stopped[1] == "shell");
    assert(!stopRes->started_again && stopRes->not_ready.empty());
    const auto againRes = DaemonCtlClient::decodeStopGroupResult(logos::sdk::cbor::encode(Value::map({
        logos::sdk::cbor::Entry{Value::text("forced"), Value::boolean(false)},
        logos::sdk::cbor::Entry{Value::text("group"), Value::text("ui")},
        logos::sdk::cbor::Entry{Value::text("host_ended"), Value::boolean(true)},
        logos::sdk::cbor::Entry{Value::text("not_ready"), Value::text("logosd is asked to end")},
        logos::sdk::cbor::Entry{Value::text("started_again"), Value::boolean(false)},
        logos::sdk::cbor::Entry{Value::text("stopped"), Value::array({})},
    })));
    assert(againRes && againRes->started_again == false && againRes->not_ready == "logosd is asked to end");

    // 4. host-groups command & result + clear-group-quarantine
    const Value hgCmd = DaemonCtlClient::buildHostGroupsCommand("ui");
    assert(hgCmd.find("op")->text_view() == "host-groups");
    assert(hgCmd.find("group")->text_view() == "ui");

    const auto hgResBytes = logos::sdk::cbor::encode(Value::map({
        logos::sdk::cbor::Entry{Value::text("groups"), Value::array({Value::map({
            logos::sdk::cbor::Entry{Value::text("allow_runtime_admission"), Value::boolean(true)},
            logos::sdk::cbor::Entry{Value::text("allow_solo_fallback"), Value::boolean(false)},
            logos::sdk::cbor::Entry{Value::text("bootstrap_member"), Value::text("shell")},
            logos::sdk::cbor::Entry{Value::text("definition_revision"), Value::uint(1u)},
            logos::sdk::cbor::Entry{Value::text("exhausted"), Value::boolean(false)},
            logos::sdk::cbor::Entry{Value::text("host_alive"), Value::boolean(true)},
            logos::sdk::cbor::Entry{Value::text("host_generation"), Value::uint(1u)},
            logos::sdk::cbor::Entry{Value::text("host_pid"), Value::uint(4242u)},
            logos::sdk::cbor::Entry{Value::text("live_members"), Value::array({})},
            logos::sdk::cbor::Entry{Value::text("name"), Value::text("ui")},
            logos::sdk::cbor::Entry{Value::text("offline_members"), Value::uint(3u)},
            logos::sdk::cbor::Entry{Value::text("program"), Value::text("qt-host")},
            logos::sdk::cbor::Entry{Value::text("quarantined"), Value::array({})},
            logos::sdk::cbor::Entry{Value::text("recovery_mode"), Value::text("bootstrap-only")},
            logos::sdk::cbor::Entry{Value::text("runtime_admissions"), Value::array({Value::map({
                logos::sdk::cbor::Entry{Value::text("module"), Value::text("storage_ui_view")},
                logos::sdk::cbor::Entry{Value::text("package"), Value::text("logos-storage-ui")},
                logos::sdk::cbor::Entry{Value::text("signer"), Value::bytes(std::vector<std::uint8_t>(48, 0xAB))},
                logos::sdk::cbor::Entry{Value::text("version"), Value::text("1.0.0")},
            })})},
        })})},
        logos::sdk::cbor::Entry{Value::text("store_revision"), Value::uint(5u)},
    }));
    const auto hgRes = DaemonCtlClient::decodeHostGroupsResult(hgResBytes);
    assert(hgRes && hgRes->store_revision == 5u && hgRes->groups.size() == 1);
    assert(hgRes->groups[0].name == "ui" && hgRes->groups[0].host_alive);
    assert(hgRes->groups[0].host_pid.value_or(0u) == 4242u);
    assert(hgRes->groups[0].runtime_admissions.size() == 1);
    assert(hgRes->groups[0].runtime_admissions[0].module == "storage_ui_view");
    std::array<std::uint8_t, 48> admittedSigner, anotherSigner;
    admittedSigner.fill(0xAB);
    anotherSigner.fill(0xAC);
    assert(hgRes->groups[0].admits("storage_ui_view", admittedSigner));
    assert(!hgRes->groups[0].admits("storage_ui_view", anotherSigner));  // another version, signed by another key
    assert(!hgRes->groups[0].admits("chat_ui_view", admittedSigner));

    const Value cqCmd = DaemonCtlClient::buildClearGroupQuarantineCommand("ui", "bad_view");
    assert(cqCmd.find("op")->text_view() == "clear-group-quarantine");
    assert(cqCmd.find("instance")->text_view() == "bad_view");

    std::cout << "[PASS] testD2CtlWireRoundTrips\n";
}

void testRelaunchUiGroupFlow() {
    // [B1B-R4] Verify `--relaunch-ui-group` polls `host-groups("ui")` until `!host_alive`,
    // then starts `"shell"`, calls `wait_window`, and delivers `basecamp://app/<pkg>` strictly on stdin!
    const std::string linkRoot(64, 'a');
    logos::launcher::RelaunchUiGroupSpec spec;
    spec.logosctlPath = "/opt/basecamp/bin/logosctl";
    spec.sessionDir = "/tmp/b1b-relaunch-sess";
    spec.shell.linkRootHex = linkRoot;
    spec.linkUrl = "basecamp://app/logos-storage-ui";
    spec.stopWaitMs = 2000u;
    spec.pollIntervalMs = 5u;
    spec.waitWindowTimeoutMs = 5000u;

    int polls = 0;
    auto probe = [&](bool* queryOk, std::string*) -> bool {
        if (queryOk) *queryOk = true;
        ++polls;
        return polls < 3;  // host_alive = true, true, false
    };

    std::vector<logos::launcher::ProcessCommand> recorded;
    auto runner = [&](const logos::launcher::ProcessCommand& cmd) -> logos::launcher::ProcessResult {
        recorded.push_back(cmd);
        logos::launcher::ProcessResult r;
        r.exitCode = 0;
        r.stdOut = "{\"status\":\"ok\"}";
        return r;
    };

    std::string err;
    assert(logos::launcher::relaunchUiGroup(spec, probe, &err, runner));
    assert(polls == 3);
    assert(recorded.size() == 3);
    // 1. `logosctl --session-dir ... module start basecamp_shell --instance shell`
    assert(recorded[0].program == "/opt/basecamp/bin/logosctl");
    assert(recorded[0].args == (std::vector<std::string>{"--session-dir", "/tmp/b1b-relaunch-sess", "module", "start", "basecamp_shell", "--instance", "shell"}));
    // 2. `wait_window`
    assert(std::find(recorded[1].args.begin(), recorded[1].args.end(), "wait_window") != recorded[1].args.end());
    // 3. `open_link url=@-` with URL strictly in stdin (NEVER in argv!)
    assert(std::find(recorded[2].args.begin(), recorded[2].args.end(), "open_link") != recorded[2].args.end());
    assert(std::find(recorded[2].args.begin(), recorded[2].args.end(), "url=@-") != recorded[2].args.end());
    for (const auto& a : recorded[2].args) {
        assert(a.find("logos-storage-ui") == std::string::npos);
    }
    assert(recorded[2].stdinBytes == "basecamp://app/logos-storage-ui");

    // The shell of a session that an update went over.
    recorded.clear();
    polls = 0;
    spec.shell.instance = "shell_g2";
    assert(logos::launcher::relaunchUiGroup(spec, probe, &err, runner));
    assert(recorded.size() == 3 && recorded[0].args.back() == "shell_g2");
    for (const auto& cmd : recorded) assert(std::find(cmd.args.begin(), cmd.args.end(), "shell") == cmd.args.end());

    // Negative control: if `host_alive` never drops before `stopWaitMs`, relaunch MUST fail closed
    // without starting `"shell"`!
    recorded.clear();
    spec.stopWaitMs = 30u;
    spec.pollIntervalMs = 5u;
    std::string timeoutErr;
    const bool okStuck = logos::launcher::relaunchUiGroup(
        spec,
        [](bool* queryOk, std::string*) -> bool {
            if (queryOk) *queryOk = true;
            return true;
        },
        &timeoutErr, runner);
    assert(!okStuck);
    assert(recorded.empty());
    assert(timeoutErr.find("timed out") != std::string::npos);

    std::cout << "[PASS] testRelaunchUiGroupFlow\n";
}

void testWindowsFormBDaemonConfig() {
    // [WS6-4, G1127, G1129, G1135, G998, O11] Windows Form B `"ui"` group + explicit `"plain"` host!
    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "22222222-3333-4444-8555-666666666666";
    spec.runDir = "C:\\Users\\alice\\AppData\\Local\\lcn-bc\\s\\run";
    spec.moduleHostPath = "C:\\Program Files\\Logos Basecamp\\libexec\\logos-core\\logos-module-host.exe";
    spec.qtHostPath = "C:\\Program Files\\Logos Basecamp\\bin\\lcn-qt-host.exe";
    spec.isLinux = false;
    spec.isWindows = true;
    spec.useFormBGroup = true;
    spec.disclaimResponsibility = true;  // MUST be suppressed on Windows (`config.nim:560` macOS-only!)
    spec.forwardLdLibraryPathToQtHost = true;  // MUST be ignored on Windows!

    spec.shell.libPath = "C:\\Program Files\\Logos Basecamp\\lib\\logos-core\\libbasecamp_shell.dll";
    spec.shell.blake3Hash = fakeRoot(0x21);
    spec.shell.primaryRoot = fakeRoot(0x22);
    spec.shell.consentRoot = fakeRoot(0x23);
    spec.shell.linkRoot = fakeRoot(0x24);
    spec.shell.openLinkRoot = fakeRoot(0x25);
    spec.shell.waitWindowRoot = fakeRoot(0x26);
    spec.shell.configDeclaration = {0xa0};

    spec.shellConfig.ctlSocket = spec.runDir + "\\logosctl.sock";
    spec.shellConfig.cliSocket = spec.runDir + "\\lcn_call.sock";
    spec.shellConfig.userDir = "C:\\Users\\alice\\AppData\\Local\\LogosBasecamp";
    spec.shellConfig.sessionDir = "C:\\Users\\alice\\AppData\\Local\\lcn-bc\\s";
    spec.shellConfig.pmStateDir = spec.shellConfig.sessionDir + "\\state\\modules\\pm";

    logos::launcher::CompanionModuleSpec ls;
    ls.instance = "local_store";
    ls.module = "lcn_local_store";
    ls.libPath = "C:\\Program Files\\Logos Basecamp\\lib\\logos-core\\lcn_local_store.dll";
    ls.blake3Hash = fakeRoot(0x27);
    ls.placement = "process";
    ls.autoStart = true;
    spec.extraModules.push_back(ls);

    logos::launcher::PackageManagerSpec pm;
    pm.catalogDigest = fakeRoot(0x28);
    pm.allowRuntimePins = true;
    spec.packageManager = pm;

    const auto cborBytes = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    auto dec = logos::sdk::cbor::decode(cborBytes);
    assert(dec && dec->is(Kind::Map));

    // 1. NO `ui_views`, NO `host_channels` (`G1129`), `permission-profile.v2` (`G1135`).
    assert(dec->find("ui_views") == nullptr);
    assert(dec->find("host_channels") == nullptr);
    const Value* perms = dec->find("permissions");
    assert(perms && perms->find("profile")->text_view() == "logos-core-nim.permission-profile.v2");

    // 2. `runtime.host_programs` defines `"qt-host"` (NO `disclaim_responsibility`, Windows env, NO `LD_LIBRARY_PATH`)
    //    AND `"plain"` (`logos-module-host.exe`), and NO `"qt-view-host"`.
    const Value* rt = dec->find("runtime");
    assert(rt && rt->find("require_host_assignment")->as_bool() == true);
    const Value* hps = rt->find("host_programs");
    assert(hps && hps->is(Kind::Array) && hps->items().size() == 2);
    bool sawQt = false, sawPlain = false;
    for (const auto& hp : hps->items()) {
        const auto nm = hp.find("name")->text_view();
        assert(hp.find("disclaim_responsibility") == nullptr);
        if (nm == "qt-host") {
            sawQt = true;
            const Value* env = hp.find("env");
            assert(env && arrayHasText(*env, "SYSTEMROOT") && arrayHasText(*env, "LOCALAPPDATA"));
            assert(arrayHasText(*env, "QT_FORCE_STDERR_LOGGING"));
            assert(!arrayHasText(*env, "LD_LIBRARY_PATH"));
            assert(!arrayHasText(*env, "DISPLAY"));
        } else if (nm == "plain") {
            sawPlain = true;
            assert(hp.find("path")->text_view() == spec.moduleHostPath);
        }
    }
    assert(sawQt && sawPlain);

    // 3. `host_groups`: `"ui"` group with `program: "qt-host"`, `placement: "process"`, `allow_solo_fallback: false`,
    //    `bootstrap_member: "shell"`, `bootstrap_digest == shell.blake3Hash`.
    const Value* hgs = dec->find("host_groups");
    assert(hgs && hgs->is(Kind::Array) && hgs->items().size() == 1);
    const Value& ui = hgs->items()[0];
    assert(ui.find("name")->text_view() == "ui");
    assert(ui.find("program")->text_view() == "qt-host");
    assert(ui.find("placement")->text_view() == "process");
    assert(ui.find("bootstrap_member")->text_view() == "shell");
    assert(ui.find("allow_solo_fallback")->as_bool() == false);
    assert(ui.find("allow_runtime_admission")->as_bool() == true);
    const Value* members = ui.find("members");
    assert(members && members->items().size() == 1);
    assert(members->items()[0].find("module")->text_view() == "basecamp_shell");
    assert(bytesEq(*members->items()[0].find("bootstrap_digest"), spec.shell.blake3Hash));

    // 4. `host_program_assignments`: `"shell"` -> `"qt-host"` AND `"local_store"` -> `"plain"` (`G1127`).
    const Value* hpa = dec->find("host_program_assignments");
    assert(hpa && hpa->is(Kind::Array) && hpa->items().size() == 2);
    bool assignedShell = false, assignedStore = false;
    for (const auto& a : hpa->items()) {
        if (a.find("instance")->text_view() == "shell" && a.find("program")->text_view() == "qt-host")
            assignedShell = true;
        if (a.find("instance")->text_view() == "local_store" && a.find("program")->text_view() == "plain")
            assignedStore = true;
    }
    assert(assignedShell && assignedStore);

    // 5. `"shell"` CA `module-execution` scope includes `host_groups: ["ui"]` and omits `logos-core-nim.display`.
    const Value* rules = dec->find("policy")->find("rules");
    bool shellHasUiGroup = false;
    bool shellHasDisplay = false;
    for (const auto& r : rules->items()) {
        const Value* subj = r.find("subject");
        if (!subj) continue;
        const Value* insts = subj->find("instances");
        if (!insts || !arrayHasText(*insts, "shell")) continue;
        const Value* scopes = r.find("scopes");
        if (!scopes) continue;
        for (const auto& sc : scopes->items()) {
            const auto k = sc.find("kind")->text_view();
            if (k == "module-execution") {
                const Value* hg = sc.find("host_groups");
                if (hg && arrayHasText(*hg, "ui")) shellHasUiGroup = true;
            } else if (k == "permission" && sc.find("permission")->text_view() == "logos-core-nim.display") {
                shellHasDisplay = true;
            }
        }
    }
    assert(shellHasUiGroup);
    assert(!shellHasDisplay);

    std::cout << "[PASS] testWindowsFormBDaemonConfig\n";
}

void testLinuxFormBDaemonConfig() {
    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = "rt-linux-form-b-test";
    spec.runDir = "/tmp/lfb-run";
    spec.moduleHostPath = "/opt/logos/libexec/logos-core/logos-module-host";
    spec.qtHostPath = "/opt/logos/bin/lcn-qt-host";
    spec.qtViewHostPath = "";  // No qt-view-host in Linux Form B!
    spec.isLinux = true;
    spec.isWindows = false;
    spec.useFormBGroup = true;
    spec.disclaimResponsibility = false;
    spec.forwardLdLibraryPathToQtHost = true;
    spec.shell.libPath = "/opt/logos/lib/logos-core/libbasecamp_shell.so";
    spec.shell.blake3Hash.fill(0x12);
    spec.shell.primaryRoot.fill(0x23);
    spec.shell.consentRoot.fill(0x34);
    spec.shell.linkRoot.fill(0x45);
    spec.shell.openLinkRoot.fill(0x56);
    spec.shell.waitWindowRoot.fill(0x67);
    spec.shell.configDeclaration = {0xA0};
    spec.shellConfig.ctlSocket = "/tmp/lfb-run/logosctl.sock";
    spec.shellConfig.cliSocket = "/tmp/lfb-run/lcn_call.sock";
    spec.shellConfig.userDir = "/tmp/lfb-user";
    spec.shellConfig.sessionDir = "/tmp/lfb-sess";
    spec.shellConfig.pmStateDir = "/tmp/lfb-sess/state/modules/pm";

    logos::launcher::BuiltInQ5ViewSpec pmView;
    pmView.appId = "package_manager_ui";
    pmView.backendInstance = "package_manager_ui_backend";
    pmView.viewModule = "package_manager_ui_view";
    pmView.viewInstance = "package_manager_ui_view";
    pmView.stubPath = "/opt/logos/share/logos-basecamp/builtins/package_manager_ui/libpackage_manager_ui_view.view.so";
    pmView.stubHash.fill(0x5B);
    pmView.resourceDir = "/opt/logos/share/logos-basecamp/builtins/package_manager_ui/package_manager_ui_view";
    pmView.qtViewConfigDecl = {0xA0};
    pmView.backendContractRoot.fill(0x6C);
    spec.builtInQ5Views.push_back(pmView);

    logos::launcher::PackageManagerSpec pmSpec;
    pmSpec.catalogDigest.fill(0x88);
    pmSpec.allowRuntimePins = true;
    spec.packageManager = pmSpec;

    const auto cborBytes = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    auto dec = logos::sdk::cbor::decode(cborBytes);
    assert(dec.has_value() && dec->is(Kind::Map));

    // 1. ZERO `host_channels` and ZERO `qt-view-host` on Linux Form B!
    assert(dec->find("host_channels") == nullptr);
    const Value* hp = dec->find("runtime")->find("host_programs");
    assert(hp && hp->is(Kind::Array) && hp->items().size() == 1);
    assert(hp->items()[0].find("name")->text_view() == "qt-host");
    // [G1101] disclaim_responsibility is macOS-only!
    assert(hp->items()[0].find("disclaim_responsibility") == nullptr);
    // [LFB-C3] Linux Form B forwards DISPLAY + LD_LIBRARY_PATH, and OMITS WAYLAND_DISPLAY!
    const Value* env = hp->items()[0].find("env");
    assert(env && arrayHasText(*env, "DISPLAY"));
    assert(arrayHasText(*env, "LD_LIBRARY_PATH"));
    assert(!arrayHasText(*env, "WAYLAND_DISPLAY"));
    assert(arrayHasText(*env, "QT_FORCE_STDERR_LOGGING"));

    // 2. Shared host group `"ui"` matches macOS Form B (`process`, `qt-host`, `allow_solo_fallback: false`).
    const Value* hg = dec->find("host_groups");
    assert(hg && hg->is(Kind::Array) && hg->items().size() == 1);
    const Value& uiGrp = hg->items()[0];
    assert(uiGrp.find("name")->text_view() == "ui");
    assert(uiGrp.find("placement")->text_view() == "process");
    assert(uiGrp.find("program")->text_view() == "qt-host");
    assert(uiGrp.find("bootstrap_member")->text_view() == "shell");
    assert(uiGrp.find("allow_solo_fallback")->as_bool() == false);
    assert(uiGrp.find("allow_runtime_admission")->as_bool() == true);

    std::cout << "[PASS] testLinuxFormBDaemonConfig\n";
}

#if !defined(_WIN32)
// A request that was sent and got no answer may still be carried out. One that nobody took is not.
void testAnAnswerThatDoesNotCome() {
    const std::string path = (std::filesystem::temp_directory_path() / ("lcn-na-" + std::to_string(::getpid()) + ".sock")).string();
    (void)::unlink(path.c_str());
    const logos::lcn::DaemonCtlClient client(path);
    logos::lcn::StopGroupRequest req;
    req.group = "ui";
    std::string why;
    bool noAnswer = true;
    assert(!client.stopGroup(req, &why, 2000, &noAnswer) && !noAnswer && !why.empty());

    const int srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(srv >= 0 && path.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    assert(::bind(srv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 && ::chmod(path.c_str(), 0600) == 0 && ::listen(srv, 1) == 0);
    std::thread ends([srv] {
        const int peer = ::accept(srv, nullptr, nullptr);
        std::array<char, 4> first{};
        (void)::recv(peer, first.data(), first.size(), MSG_WAITALL);
        ::close(peer);
    });
    assert(!client.stopGroup(req, &why, 5000, &noAnswer) && noAnswer);
    ends.join();
    ::close(srv);
    (void)::unlink(path.c_str());
    std::cout << "[PASS] testAnAnswerThatDoesNotCome\n";
}
#endif

#if defined(_WIN32)
void testWindowsPeerSidAuthAndStdinPipe(const char* selfExe) {
    // [P6-C6] 1. Real Windows AF_UNIX socket + SIO_AF_UNIX_GETPEERPID + EqualSid verification:
    //            same-user peer MUST pass; mismatched SID (Everyone S-1-1-0) MUST be refused!
    WSADATA wsa{};
    assert(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    wchar_t tmpBuf[MAX_PATH]{};
    const DWORD tmpLen = ::GetTempPathW(MAX_PATH, tmpBuf);
    assert(tmpLen > 0 && tmpLen < MAX_PATH);
    std::filesystem::path sockPath = std::filesystem::path(tmpBuf) /
        ("lcn-p6c6-" + std::to_string(::GetCurrentProcessId()) + ".sock");
    std::error_code ec;
    std::filesystem::remove(sockPath, ec);

    SOCKET srv = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(srv != INVALID_SOCKET);
    SOCKADDR_UN addr{};
    addr.sun_family = AF_UNIX;
    const std::string sockUtf8 = sockPath.string();
    assert(sockUtf8.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, sockUtf8.data(), sockUtf8.size() + 1);
    assert(::bind(srv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(::listen(srv, 4) == 0);

    std::thread acceptThread([srv]() {
        SOCKET peer = ::accept(srv, nullptr, nullptr);
        if (peer != INVALID_SOCKET) {
            // Keep accepted socket open until client closes it so liveness & SID check run cleanly.
            char b = 0;
            (void)::recv(peer, &b, 1, 0);
            ::closesocket(peer);
        }
    });

    std::string connErr;
    const logos::lcn::OwnerSocketHandle cli = logos::lcn::connectOwnerSocketHandle(sockUtf8, 5000, &connErr);
    if (cli == logos::lcn::kInvalidOwnerSocket) {
        std::cerr << "connectOwnerSocketHandle failed: " << connErr << "\n";
    }
    assert(cli != logos::lcn::kInvalidOwnerSocket);

    // Same-user SID verification must pass.
    std::string sidOkErr;
    assert(logos::lcn::verifyWindowsPeerOwnerSid(cli, &sidOkErr));

    // Mismatched SID (`S-1-1-0` Everyone / World SID != current user SID) MUST be strictly refused!
    SID_IDENTIFIER_AUTHORITY worldAuth = SECURITY_WORLD_SID_AUTHORITY;
    PSID worldSid = nullptr;
    assert(::AllocateAndInitializeSid(&worldAuth, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &worldSid));
    std::string mismatchErr;
    const bool mismatchedAccepted = logos::lcn::verifyWindowsPeerOwnerSid(cli, &mismatchErr, worldSid);
    ::FreeSid(worldSid);
    assert(!mismatchedAccepted);
    assert(mismatchErr.find("peer SID does not match") != std::string::npos);

    logos::lcn::closeOwnerSocket(cli);
    acceptThread.join();
    ::closesocket(srv);
    std::filesystem::remove(sockPath, ec);

    // [P6-C6] 2. Real Windows CreateProcessW + CreatePipe stdin delivery (`url=@-`, NEVER argv!):
    //            Invoke ourselves with `--check-stdin-no-argv` and verify stdin arrives verbatim
    //            while our real Win32 command line contains ZERO secret token!
    const std::string secretUrl = "basecamp://app/wallet?token=win-p6c6-secret-9876";
    logos::launcher::ProcessCommand cmd;
    cmd.program = selfExe;
    cmd.args = {"--check-stdin-no-argv", "url=@-"};
    cmd.stdinBytes = secretUrl;
    const logos::launcher::ProcessResult pr = logos::launcher::runPosixProcess(cmd);
    if (pr.exitCode != 0) {
        std::cerr << "runPosixProcess(--check-stdin-no-argv) failed: exit=" << pr.exitCode
                  << " err=" << pr.stdErr << "\n";
    }
    assert(pr.exitCode == 0);
    assert(pr.stdOut == secretUrl);

    std::cout << "[PASS] testWindowsPeerSidAuthAndStdinPipe\n";
}
#endif

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    if (argc >= 2 && std::string(argv[1]) == "--check-stdin-no-argv") {
        // Verify Win32 command line does NOT carry the secret URL!
        const wchar_t* rawCmd = ::GetCommandLineW();
        if (rawCmd && std::wstring(rawCmd).find(L"win-p6c6-secret") != std::wstring::npos) {
            std::cerr << "SECRET LEAKED IN WIN32 COMMAND LINE\n";
            return 99;
        }
        std::string in((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        std::cout << in;
        return 0;
    }
#endif
    (void)argc;
    (void)argv;
    testDaemonConfigPolicy();
    testBuiltInQ5AppsAndS22Policy();
    testIntentsModulePolicy();
    testBuiltInBackendsReachTheShell();
    testNamesOfAnUpdatedSession();
    testFormBMacOSDaemonConfigAndD2HostGroup();
    testWindowsFormBDaemonConfig();
    testLinuxFormBDaemonConfig();
    testD2CtlWireRoundTrips();
    testRelaunchUiGroupFlow();
    testLinkDeliveryStdinOnly();
#if defined(_WIN32)
    testWindowsPeerSidAuthAndStdinPipe(argv[0]);
#else
    testAnAnswerThatDoesNotCome();
#endif
    std::cout << "tst_link_activation: ALL PASSED\n";
    return 0;
}
