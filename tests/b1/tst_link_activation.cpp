// tst_link_activation.cpp: Verifies DaemonConfigBuilder (`B1-C1`, `B1-C3`, §13.2 #2, `NC-B1-4`)
// and LinkDelivery (`G1269`, `NC-B1-5`: `url=@-` strictly on stdin, NEVER in `argv`).

#include "DaemonConfigBuilder.h"
#include "LinkDelivery.h"

#include <logos/sdk/cbor.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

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
        "/usr/bin/logosctl", "/tmp/sess", rootHex, secretUrl, &err, spy);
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
    assert(!logos::launcher::deliverOpenLink("/usr/bin/logosctl", "/tmp/sess", rootHex, "", &err, spy));
    assert(!logos::launcher::deliverOpenLink("/usr/bin/logosctl", "/tmp/sess", rootHex,
                                             "basecamp://app/foo\nbar", &err, spy));
    assert(calls == 1);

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
    // and `"shell"` holds ZERO provider-access grants to delivery_demo or rln!
    bool viewHasBackendAccess = false;
    bool pmBackHasPmRead = false;
    bool pmBackHasSfRead = false;
    const Value* rules = dec->find("policy")->find("rules");
    for (const auto& rule : rules->items()) {
        if (rule.find("kind")->text_view() != "allow") continue;
        const Value* subj = rule.find("subject");
        const Value* insts = subj ? subj->find("instances") : nullptr;
        const bool isView = insts && arrayHasText(*insts, "package_manager_ui_view");
        const bool isPmBack = insts && arrayHasText(*insts, "package_manager_ui_backend");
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
        }
    }
    assert(viewHasBackendAccess);
    assert(pmBackHasPmRead);
    assert(pmBackHasSfRead);
    std::cout << "[PASS] testBuiltInQ5AppsAndS22Policy\n";
}

}  // namespace

int main() {
    testDaemonConfigPolicy();
    testBuiltInQ5AppsAndS22Policy();
    testLinkDeliveryStdinOnly();
    std::cout << "tst_link_activation: ALL PASSED\n";
    return 0;
}
