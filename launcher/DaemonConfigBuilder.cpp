#include "DaemonConfigBuilder.h"

#include <algorithm>
#include <set>

namespace logos::launcher {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

constexpr const char* kCommitmentModel = "logos.commitment-model.2026-10";
constexpr const char* kHashProfile = "logos.hash-profile.2026-08.choice-index";
constexpr const char* kHashSuite = "logos.hash-suite.blake3-256";

Value makeSchemaCommitment(const std::array<std::uint8_t, 32>& root) {
    return Value::map({
        Entry{Value::text("commitment_model"), Value::text(kCommitmentModel)},
        Entry{Value::text("hash_profile"), Value::text(kHashProfile)},
        Entry{Value::text("hash_suite"), Value::text(kHashSuite)},
        Entry{Value::text("schema_root"), Value::bytes(std::vector<std::uint8_t>(root.begin(), root.end()))},
    });
}

Value makeArtifactMap(const std::string& id,
                      const std::string& path,
                      const std::array<std::uint8_t, 32>& hash) {
    return Value::map({
        Entry{Value::text("hash"), Value::bytes(std::vector<std::uint8_t>(hash.begin(), hash.end()))},
        Entry{Value::text("hash_suite"), Value::text(kHashSuite)},
        Entry{Value::text("id"), Value::text(id)},
        Entry{Value::text("local_path"), Value::text(path)},
    });
}

Value textSet(const std::vector<std::string>& items) {
    std::vector<Value> vals;
    vals.reserve(items.size());
    for (const auto& s : items) {
        vals.push_back(Value::text(s));
    }
    return Value::array(DaemonConfigBuilder::sortCanonicalSet(std::move(vals)));
}

Value rootSet(const std::vector<std::array<std::uint8_t, 32>>& roots) {
    std::vector<Value> vals;
    vals.reserve(roots.size());
    for (const auto& r : roots) {
        vals.push_back(Value::bytes(std::vector<std::uint8_t>(r.begin(), r.end())));
    }
    return Value::array(DaemonConfigBuilder::sortCanonicalSet(std::move(vals)));
}

Value instanceSubject(const std::string& instance) {
    return Value::map({
        Entry{Value::text("instances"), Value::array({Value::text(instance)})},
    });
}

Value makeProviderDiscoverScope(const std::array<std::uint8_t, 32>& contractRoot) {
    // [I148] `discover` scope MUST NOT include `providers`!
    return Value::map({
        Entry{Value::text("actions"), Value::array({Value::text("discover")})},
        Entry{Value::text("contract"), makeSchemaCommitment(contractRoot)},
        Entry{Value::text("kind"), Value::text("provider-access")},
    });
}

}  // namespace

void useNames(DaemonConfigSpec& spec, logos::builtin::InstanceNames names) {
    const auto now = [&names](std::string& name) { name = names.present(name); };
    const auto allNow = [&now](std::vector<std::string>& list) {
        for (std::string& name : list) now(name);
        std::sort(list.begin(), list.end());
    };
    now(spec.shell.instance);
    for (CompanionModuleSpec& m : spec.extraModules) {
        now(m.instance);
        if (m.stateAssignment) now(*m.stateAssignment);
    }
    for (BuiltInQ5ViewSpec& v : spec.builtInQ5Views) {
        now(v.viewInstance);
        now(v.backendInstance);
    }
    if (spec.packageManager) {
        now(spec.packageManager->storageInstance);
        for (auto& [binding, instance] : spec.packageManager->extraStorageBindings) now(instance);
        allNow(spec.packageManager->extraReaders);
    }
    if (spec.intentsPolicy) {
        now(spec.intentsPolicy->instance);
        allNow(spec.intentsPolicy->invokeIntentCallers);
    }
    if (spec.pmReadPolicy) allNow(spec.pmReadPolicy->readers);
    if (spec.storageFetchReadPolicy) {
        allNow(spec.storageFetchReadPolicy->providers);
        allNow(spec.storageFetchReadPolicy->readers);
    }
    // The shell is told only of those that are not what they were first.
    std::vector<logos::builtin::InstanceNames::Named> changed = names.all();
    std::erase_if(changed, [](const auto& n) { return n.present == n.first && n.former.empty(); });
    spec.shellConfig.builtInInstances = logos::builtin::InstanceNames(std::move(changed));
    spec.names = std::move(names);
}

std::vector<Value> DaemonConfigBuilder::sortCanonicalSet(std::vector<Value> items) {
    struct EncItem {
        std::vector<std::uint8_t> bytes;
        Value value;
    };
    std::vector<EncItem> enc;
    enc.reserve(items.size());
    for (auto& v : items) {
        auto b = logos::sdk::cbor::encode(v);
        enc.push_back(EncItem{std::move(b), std::move(v)});
    }
    std::sort(enc.begin(), enc.end(), [](const EncItem& a, const EncItem& b) {
        return a.bytes < b.bytes;
    });
    std::vector<Value> out;
    out.reserve(enc.size());
    for (std::size_t i = 0; i < enc.size(); ++i) {
        if (i > 0 && enc[i].bytes == enc[i - 1].bytes) continue;
        out.push_back(std::move(enc[i].value));
    }
    return out;
}

std::vector<std::uint8_t> DaemonConfigBuilder::encodeShellConfig(const ShellConfigSpec& cfg) {
    std::vector<Entry> entries;
    if (!cfg.builtInBackends.empty()) {
        std::vector<Value> backends;
        for (const auto& backend : cfg.builtInBackends) backends.push_back(Value::text(backend));
        entries.push_back(Entry{Value::text("built_in_backends"), Value::array(std::move(backends))});
    }
    if (!cfg.builtInInstances.all().empty()) {
        std::vector<Value> named;
        for (const auto& n : cfg.builtInInstances.all()) {
            std::vector<Value> former;
            for (const auto& f : n.former) {
                std::vector<Value> providers;
                for (const auto& p : f.providers) {
                    providers.push_back(Value::map({
                        Entry{Value::text("contract"),
                              Value::bytes(std::vector<std::uint8_t>(p.contract.begin(), p.contract.end()))},
                        Entry{Value::text("provider"), Value::text(p.id)},
                    }));
                }
                former.push_back(Value::map({
                    Entry{Value::text("instance"), Value::text(f.instance)},
                    Entry{Value::text("providers"), Value::array(std::move(providers))},
                }));
            }
            std::vector<Entry> one = {
                Entry{Value::text("first"), Value::text(n.first)},
                Entry{Value::text("former"), Value::array(std::move(former))},
            };
            if (!n.present.empty()) one.push_back(Entry{Value::text("present"), Value::text(n.present)});
            named.push_back(Value::map(std::move(one)));
        }
        entries.push_back(Entry{Value::text("built_in_instances"), Value::array(std::move(named))});
    }
    entries.push_back(Entry{Value::text("cli_socket"), Value::text(cfg.cliSocket)});
    entries.push_back(Entry{Value::text("ctl_socket"), Value::text(cfg.ctlSocket)});
    if (cfg.developmentTrust.has_value()) {
        entries.push_back(Entry{Value::text("development_trust"), Value::boolean(*cfg.developmentTrust)});
    }
    if (cfg.intentsAttention.has_value()) {
        entries.push_back(Entry{Value::text("intents_attention"), Value::text(*cfg.intentsAttention)});
    }
    entries.push_back(Entry{Value::text("node_mode"), Value::text(cfg.nodeMode)});
    entries.push_back(Entry{Value::text("pm_state_dir"), Value::text(cfg.pmStateDir)});
    if (cfg.remoteEndpoint.has_value()) {
        entries.push_back(Entry{Value::text("remote_endpoint"), Value::text(*cfg.remoteEndpoint)});
    }
    if (cfg.remoteNodeName.has_value()) {
        entries.push_back(Entry{Value::text("remote_node_name"), Value::text(*cfg.remoteNodeName)});
    }
    if (cfg.remoteRuntimeId.has_value()) {
        entries.push_back(Entry{Value::text("remote_runtime_id"), Value::text(*cfg.remoteRuntimeId)});
    }
    entries.push_back(Entry{Value::text("session_dir"), Value::text(cfg.sessionDir)});
    entries.push_back(Entry{Value::text("user_dir"), Value::text(cfg.userDir)});
    if (cfg.windowHeight.has_value()) {
        entries.push_back(Entry{Value::text("window_height"), Value::uint(*cfg.windowHeight)});
    }
    if (cfg.windowWidth.has_value()) {
        entries.push_back(Entry{Value::text("window_width"), Value::uint(*cfg.windowWidth)});
    }
    return logos::sdk::cbor::encode(Value::map(std::move(entries)));
}

Value DaemonConfigBuilder::consentGuard(const std::string& shell, const std::array<std::uint8_t, 32>& consentRoot) {
    std::vector<Value> denied;
    for (const char* inst : {"authority", "lcn_call", "logosctl", "orchestrator", "package_manager"}) denied.push_back(Value::text(inst));
    denied.push_back(Value::text(shell));
    return Value::map({
        Entry{Value::text("code"), Value::text("consumer-denied")},
        Entry{Value::text("kind"), Value::text("deny")},
        Entry{Value::text("scopes"),
              Value::array(sortCanonicalSet({Value::map({
                  Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                  Entry{Value::text("contract"), makeSchemaCommitment(consentRoot)},
                  Entry{Value::text("kind"), Value::text("provider-access")},
              })}))},
        Entry{Value::text("subject"), Value::map({Entry{Value::text("instances"), Value::array(sortCanonicalSet(std::move(denied)))}})},
    });
}

Value DaemonConfigBuilder::build(const DaemonConfigSpec& spec) {
    // [B1-B, WS6-4, G1266] Form B shared host group `"ui"` is active on macOS and Windows
    // (or whenever explicitly requested via `useFormBGroup` in tests).
    const bool isLinuxEffective = spec.isLinux && !spec.isWindows;
    const bool formB = spec.useFormBGroup || !isLinuxEffective;

    // 1. runtime section
    std::vector<Entry> rtEntries;
    rtEntries.push_back(Entry{Value::text("runtime_instance_id"), Value::text(spec.runtimeInstanceId)});
    if (!spec.moduleHostPath.empty()) {
        rtEntries.push_back(Entry{Value::text("module_host"), Value::text(spec.moduleHostPath)});
    }
    if (spec.isWindows) {
        rtEntries.push_back(Entry{
            Value::text("module_host_env"),
            Value::array({
                Value::text("SYSTEMROOT"),
                Value::text("WINDIR"),
                Value::text("TEMP"),
                Value::text("TMP"),
                Value::text("SSL_CERT_FILE"),
                Value::text("SSL_CERT_DIR"),
            }),
        });
    } else {
        rtEntries.push_back(Entry{
            Value::text("module_host_env"),
            Value::array({Value::text("SSL_CERT_FILE"), Value::text("SSL_CERT_DIR")}),
        });
    }

    // Named host programs (`G1121`, `G1127`, `G1260`, `G1266`, `O11`, `B1` §13.2 #2):
    //   - `qt-host`: runs `basecamp_shell` (and Form B `"ui"` group on macOS/Windows;
    //     `disclaim_responsibility: true` is macOS-only `[G1101]`); forwards GUI/Qt env.
    //   - `qt-view-host`: Linux Form A only; runs sandboxed Q5 views with empty `env`!
    //   - `plain`: Windows explicit plain-host program (`logos-module-host.exe`, `[G1127, O11]`)
    //     for unsandboxed `placement: "process"` backends.
    std::vector<Value> hostPrograms;
    if (!spec.qtHostPath.empty()) {
        std::vector<std::string> qtHostEnv;
        if (spec.isWindows) {
            qtHostEnv = {
                "SYSTEMROOT",
                "WINDIR",
                "TEMP",
                "TMP",
                "LOCALAPPDATA",
                "APPDATA",
                "USERPROFILE",
                "QT_QPA_PLATFORM",
                "QT_SCALE_FACTOR",
                "QT_AUTO_SCREEN_SCALE_FACTOR",
                "QT_SCREEN_SCALE_FACTORS",
                "QT_FORCE_STDERR_LOGGING",   // where Qt writes, no more
                "SSL_CERT_FILE",
                "SSL_CERT_DIR",
                "HOME",
            };
        } else {
            qtHostEnv = {
                "DISPLAY",
                "XDG_RUNTIME_DIR",
                "XDG_SESSION_TYPE",
                "QT_QPA_PLATFORM",
                "QT_SCALE_FACTOR",
                "QT_AUTO_SCREEN_SCALE_FACTOR",
                "QT_SCREEN_SCALE_FACTORS",
                "QT_FORCE_STDERR_LOGGING",   // where Qt writes, no more
                "XAUTHORITY",
                "XKB_CONFIG_ROOT",   // the keyboard files
                "XLOCALEDIR",   // X's tables for dead keys. Never XLOCALELIBDIR beside it: X loads code from there
                "LC_CTYPE",   // the person's language, which says which of the tables
                "DBUS_SESSION_BUS_ADDRESS",
                "SSL_CERT_FILE",
                "SSL_CERT_DIR",
                "HOME",
            };
            // [LFB-C3] Omit WAYLAND_DISPLAY in Linux Form B (zero-Wayland XCB bundle) so Qt never
            // probes a missing libqwayland plugin on Wayland desktops; keep it on Form A.
            if (!(isLinuxEffective && formB)) {
                qtHostEnv.push_back("WAYLAND_DISPLAY");
            }
            if (isLinuxEffective && spec.forwardLdLibraryPathToQtHost) {
                qtHostEnv.push_back("LD_LIBRARY_PATH");
            }
        }
        std::vector<Value> envVals;
        envVals.reserve(qtHostEnv.size());
        for (const auto& k : qtHostEnv) envVals.push_back(Value::text(k));
        std::vector<Entry> qtHostEntries;
        if (spec.disclaimResponsibility && !isLinuxEffective && !spec.isWindows) {
            qtHostEntries.push_back(Entry{Value::text("disclaim_responsibility"), Value::boolean(true)});
        }
        qtHostEntries.push_back(Entry{Value::text("env"), Value::array(std::move(envVals))});
        qtHostEntries.push_back(Entry{Value::text("name"), Value::text(kQtHostProgram)});
        qtHostEntries.push_back(Entry{Value::text("path"), Value::text(spec.qtHostPath)});
        hostPrograms.push_back(Value::map(std::move(qtHostEntries)));
    }
    if (spec.isWindows && !spec.moduleHostPath.empty()) {
        hostPrograms.push_back(Value::map({
            Entry{Value::text("env"),
                  Value::array({
                      Value::text("SYSTEMROOT"),
                      Value::text("WINDIR"),
                      Value::text("TEMP"),
                      Value::text("TMP"),
                      Value::text("SSL_CERT_FILE"),
                      Value::text("SSL_CERT_DIR"),
                  })},
            Entry{Value::text("name"), Value::text(kPlainHostProgram)},
            Entry{Value::text("path"), Value::text(spec.moduleHostPath)},
        }));
    }
    if (!formB && !spec.qtViewHostPath.empty()) {
        // CRITICAL (`B1` §13.2 #2): `qt-view-host` MUST NOT forward any env vars (NEVER
        // `LD_LIBRARY_PATH`!). `logosd` rejects an explicit empty `"env": []`, so omitting `"env"`
        // leaves the view host's forwarded env set empty.
        hostPrograms.push_back(Value::map({
            Entry{Value::text("name"), Value::text(kQtViewHostProgram)},
            Entry{Value::text("path"), Value::text(spec.qtViewHostPath)},
        }));
    }
    if (!hostPrograms.empty()) {
        rtEntries.push_back(Entry{Value::text("host_programs"), Value::array(std::move(hostPrograms))});
        rtEntries.push_back(Entry{Value::text("require_host_assignment"), Value::boolean(true)});
    }

    // 2. host_program_assignments, host_channels, resource_folders, host_groups, and permissions.initial
    //    (`B1-C1`: module "basecamp_shell", instance "shell" -> "qt-host";
    //     `B2 Wave 3`: Form A built-in Q5 views -> "qt-view-host" + `"surface"` channel + `display`;
    //     `B1-B`: Form B built-in Q5 views -> "qt-host" + `"ui"` host group + `host-ambient`).
    std::vector<Value> hostAssignments;
    std::vector<Value> hostChannels;
    std::vector<Value> resourceFolders;
    std::vector<Value> initialPermissions;
    std::vector<Value> hostGroups;
    std::vector<Value> uiGroupMembers;
    if (!spec.qtHostPath.empty()) {
        hostAssignments.push_back(Value::map({
            Entry{Value::text("instance"), Value::text(spec.shell.instance)},
            Entry{Value::text("module"), Value::text(kShellModule)},
            Entry{Value::text("program"), Value::text(kQtHostProgram)},
        }));
    }
    if (formB) {
        uiGroupMembers.push_back(Value::map({
            Entry{Value::text("bootstrap_digest"),
                  Value::bytes(std::vector<std::uint8_t>(spec.shell.blake3Hash.begin(),
                                                         spec.shell.blake3Hash.end()))},
            Entry{Value::text("module"), Value::text(kShellModule)},
        }));
    }

    // 3. modules & orchestration.start
    std::vector<Value> modules;
    std::vector<Value> startInstances;

    // 3a. `basecamp_shell` running as instance `"shell"` (`B1-C1`).
    {
        std::vector<Entry> shellMod;
        shellMod.push_back(Entry{Value::text("configuration"), Value::bytes(spec.shell.configDeclaration)});
        shellMod.push_back(Entry{
            Value::text("implementation"),
            Value::map({
                Entry{Value::text("artifact"),
                      makeArtifactMap(kShellModule, spec.shell.libPath, spec.shell.blake3Hash)},
                Entry{Value::text("placement"), Value::text("process")},
                Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
            }),
        });
        std::vector<Value> impls;
        impls.push_back(makeSchemaCommitment(spec.shell.consentRoot));
        impls.push_back(makeSchemaCommitment(spec.shell.linkRoot));
        shellMod.push_back(Entry{Value::text("implements"), Value::array(std::move(impls))});
        shellMod.push_back(Entry{Value::text("instance"), Value::text(spec.shell.instance)});
        shellMod.push_back(Entry{Value::text("module"), Value::text(kShellModule)});
        shellMod.push_back(Entry{Value::text("primary_contract"), makeSchemaCommitment(spec.shell.primaryRoot)});
        shellMod.push_back(Entry{
            Value::text("provisioned_configuration"),
            Value::bytes(encodeShellConfig(spec.shellConfig)),
        });
        modules.push_back(Value::map(std::move(shellMod)));
        startInstances.push_back(Value::text(spec.shell.instance));
    }

    // 3b. Companion / extra modules (`local_store`, `https_fetch`, `intents`, built-in backends, etc.).
    std::set<std::string> pmReaderSet;
    pmReaderSet.insert(kCliInstance);
    pmReaderSet.insert(spec.shell.instance);

    std::vector<std::string> consentCallers;

    for (const auto& cm : spec.extraModules) {
        std::vector<Entry> modEntries;
        if (!cm.configDeclaration.empty()) {
            modEntries.push_back(Entry{Value::text("configuration"), Value::bytes(cm.configDeclaration)});
        }
        modEntries.push_back(Entry{
            Value::text("implementation"),
            Value::map({
                Entry{Value::text("artifact"), makeArtifactMap(cm.module, cm.libPath, cm.blake3Hash)},
                Entry{Value::text("placement"), Value::text(cm.placement)},
                Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
            }),
        });
        if (!cm.implements.empty()) {
            std::vector<Value> impls;
            impls.reserve(cm.implements.size());
            for (const auto& r : cm.implements) impls.push_back(makeSchemaCommitment(r));
            modEntries.push_back(Entry{Value::text("implements"), Value::array(std::move(impls))});
        }
        modEntries.push_back(Entry{Value::text("instance"), Value::text(cm.instance)});
        modEntries.push_back(Entry{Value::text("module"), Value::text(cm.module)});
        if (cm.primaryContract.has_value()) {
            modEntries.push_back(Entry{Value::text("primary_contract"),
                                       makeSchemaCommitment(*cm.primaryContract)});
        }
        if (cm.provisioned) {
            modEntries.push_back(Entry{Value::text("provisioned_configuration"),
                                       Value::bytes(logos::sdk::cbor::encode(cm.provisioned(spec.names)))});
        }
        if (cm.stateAssignment.has_value()) {
            modEntries.push_back(Entry{Value::text("state_assignment"), Value::text(*cm.stateAssignment)});
        }
        modules.push_back(Value::map(std::move(modEntries)));
        if (spec.isWindows && !spec.moduleHostPath.empty() && cm.placement == "process") {
            hostAssignments.push_back(Value::map({
                Entry{Value::text("instance"), Value::text(cm.instance)},
                Entry{Value::text("module"), Value::text(cm.module)},
                Entry{Value::text("program"), Value::text(kPlainHostProgram)},
            }));
        }
        if (cm.autoStart) {
            startInstances.push_back(Value::text(cm.instance));
        }
        if (cm.pmReader) {
            pmReaderSet.insert(cm.instance);
        }
        if (cm.allowConsentPrompt) {
            consentCallers.push_back(cm.instance);
        }
    }

    // 3c. [B2 Wave 3, B2-C4, B1-B] Built-in Q5 view modules (`package_manager_ui_view`,
    //     `app_manager_ui_view`):
    //     - Form A (Linux): sandboxed `qt-view-host`, C2 `"surface"` channel targeting module
    //       `"basecamp_shell"` (omitted `target_instance`), `resource_folders`, `qt_view.config`
    //       provisioned `resource_folder`, and `logos-core-nim.display` permission.
    //     - Form B (macOS / shared group `"ui"`): `process` placement in `qt-host` inside group
    //       `"ui"` (`bootstrap_digest: stubHash`), `resource_folders`, `qt_view.config` provisioned
    //       `resource_folder`, and `logos-core-nim.host-ambient` permission (no `host_channels`).
    for (const auto& bv : spec.builtInQ5Views) {
        std::vector<Entry> vEntries;
        if (!bv.qtViewConfigDecl.empty()) {
            vEntries.push_back(Entry{Value::text("configuration"), Value::bytes(bv.qtViewConfigDecl)});
        }
        vEntries.push_back(Entry{
            Value::text("implementation"),
            Value::map({
                Entry{Value::text("artifact"), makeArtifactMap(bv.viewModule, bv.stubPath, bv.stubHash)},
                Entry{Value::text("placement"), Value::text(formB ? "process" : "sandbox")},
                Entry{Value::text("strategy"), Value::text("hosted_dynamic")},
            }),
        });
        vEntries.push_back(Entry{Value::text("instance"), Value::text(bv.viewInstance)});
        vEntries.push_back(Entry{Value::text("module"), Value::text(bv.viewModule)});
        if (!bv.qtViewConfigDecl.empty()) {
            const auto provCfg = logos::sdk::cbor::encode(Value::map({
                Entry{Value::text("resource_folder"), Value::text(bv.resourceDir)},
            }));
            vEntries.push_back(Entry{Value::text("provisioned_configuration"), Value::bytes(provCfg)});
        }
        modules.push_back(Value::map(std::move(vEntries)));

        resourceFolders.push_back(Value::map({
            Entry{Value::text("instance"), Value::text(bv.viewInstance)},
            Entry{Value::text("module"), Value::text(bv.viewModule)},
            Entry{Value::text("path"), Value::text(bv.resourceDir)},
        }));

        if (!formB) {
            if (!spec.qtViewHostPath.empty()) {
                hostAssignments.push_back(Value::map({
                    Entry{Value::text("instance"), Value::text(bv.viewInstance)},
                    Entry{Value::text("module"), Value::text(bv.viewModule)},
                    Entry{Value::text("program"), Value::text(kQtViewHostProgram)},
                }));
            }
            hostChannels.push_back(Value::map({
                Entry{Value::text("instance"), Value::text(bv.viewInstance)},
                Entry{Value::text("module"), Value::text(bv.viewModule)},
                Entry{Value::text("name"), Value::text("surface")},
                Entry{Value::text("require_display"), Value::boolean(true)},
                Entry{Value::text("target_module"), Value::text(kShellModule)},
            }));
            initialPermissions.push_back(Value::map({
                Entry{Value::text("instance"), Value::text(bv.viewInstance)},
                Entry{Value::text("module"), Value::text(bv.viewModule)},
                Entry{Value::text("permissions"),
                      Value::array({Value::map({
                          Entry{Value::text("constraints"), Value::bytes({0xA0u})},
                          Entry{Value::text("permission"), Value::text("logos-core-nim.display")},
                      })})},
            }));
        } else {
            if (!spec.qtHostPath.empty()) {
                hostAssignments.push_back(Value::map({
                    Entry{Value::text("instance"), Value::text(bv.viewInstance)},
                    Entry{Value::text("module"), Value::text(bv.viewModule)},
                    Entry{Value::text("program"), Value::text(kQtHostProgram)},
                }));
            }
            uiGroupMembers.push_back(Value::map({
                Entry{Value::text("bootstrap_digest"),
                      Value::bytes(std::vector<std::uint8_t>(bv.stubHash.begin(), bv.stubHash.end()))},
                Entry{Value::text("module"), Value::text(bv.viewModule)},
            }));
            initialPermissions.push_back(Value::map({
                Entry{Value::text("instance"), Value::text(bv.viewInstance)},
                Entry{Value::text("module"), Value::text(bv.viewModule)},
                Entry{Value::text("permissions"),
                      Value::array({Value::map({
                          Entry{Value::text("constraints"), Value::bytes({0xA0u})},
                          Entry{Value::text("permission"), Value::text("logos-core-nim.host-ambient")},
                      })})},
            }));
        }
    }

    // [B1-B, D2, G1240, G1266] Emit Form B shared host group `"ui"` when active.
    if (formB) {
        const bool allowRuntimeAdmission =
            spec.packageManager.has_value() && spec.packageManager->allowRuntimePins;
        std::vector<Entry> grpEntries;
        if (allowRuntimeAdmission) {
            grpEntries.push_back(Entry{Value::text("allow_runtime_admission"), Value::boolean(true)});
        }
        grpEntries.push_back(Entry{Value::text("allow_solo_fallback"), Value::boolean(false)});
        grpEntries.push_back(Entry{Value::text("bootstrap_member"), Value::text(spec.shell.instance)});
        grpEntries.push_back(Entry{
            Value::text("controls"),
            Value::array({Value::map({
                Entry{Value::text("constraints"), Value::bytes({0xA0u})},
                Entry{Value::text("permission"), Value::text("logos-core-nim.host-ambient")},
            })}),
        });
        grpEntries.push_back(Entry{Value::text("members"), Value::array(std::move(uiGroupMembers))});
        grpEntries.push_back(Entry{Value::text("name"), Value::text(kUiHostGroup)});
        grpEntries.push_back(Entry{Value::text("placement"), Value::text("process")});
        if (!spec.qtHostPath.empty()) {
            grpEntries.push_back(Entry{Value::text("program"), Value::text(kQtHostProgram)});
        }
        grpEntries.push_back(Entry{
            Value::text("recovery"),
            Value::map({
                Entry{Value::text("mode"), Value::text("bootstrap-only")},
            }),
        });
        hostGroups.push_back(Value::map(std::move(grpEntries)));
    }

    // 4. Capability Authority policy (`B1-C1`, `B1-C3`, `[G377]` canonical set ordering).
    // NOTE: NO rule sets `commitment: { request: "retain-root" }` or `response: "retain-root"` on
    // `consent_prompt` (`B1-C3`)!
    std::vector<Value> rules;

    // 4a. [O3] `logosctl` may call `update_permission_settings`.
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("allow")},
        Entry{Value::text("scopes"),
              Value::array(sortCanonicalSet({Value::map({
                  Entry{Value::text("kind"), Value::text("runtime-control")},
                  Entry{Value::text("methods"), textSet({"update_permission_settings"})},
              })}))},
        Entry{Value::text("subject"), instanceSubject("logosctl")},
    }));

    // 4a'. [G985, G1459] `intents_module`'s configuration names who presents and who may ask for the
    // confirmations. No online command changes it: `logosd` lets `logosctl` configure any module, and
    // its own rule against this (S21) comes only with `ui_views.intents`, which is not set here.
    // A deny on Runtime Control names modules: one that names the instance matches no request.
    if (spec.intentsPolicy.has_value()) {
        rules.push_back(Value::map({
            Entry{Value::text("code"), Value::text("target-denied")},
            Entry{Value::text("kind"), Value::text("deny")},
            Entry{Value::text("scopes"),
                  Value::array(sortCanonicalSet({Value::map({
                      Entry{Value::text("kind"), Value::text("runtime-control")},
                      Entry{Value::text("methods"),
                            textSet({"apply_configuration", "update_configuration", "update_permission_settings"})},
                      Entry{Value::text("targets"),
                            Value::map({Entry{Value::text("modules"),
                                              Value::array({Value::text(spec.intentsPolicy->module)})}})},
                  })}))},
            Entry{Value::text("subject"), instanceSubject("logosctl")},
        }));
    }

    // 4b. `lcn_call`: inspect + revoke(issued) + narrow offline `issue` (`B1A-R9`, `GPA-C2`) +
    //     ONLY `basecamp_shell_link` (`open_link`, `wait_window`, `other_version_started`, `session_renewed`).
    //     NEVER `call`/`establish-route`/`renew-route` on `consent_prompt` (`B1-C3`, `G1263`)!
    const Value cliSubj = instanceSubject(kCliInstance);
    const Value shellSubj = instanceSubject(spec.shell.instance);
    rules.push_back(Value::map({
        Entry{Value::text("grants"), Value::map({})},
        Entry{Value::text("kind"), Value::text("inspect")},
        Entry{Value::text("subject"), cliSubj},
    }));
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("revoke")},
        Entry{Value::text("subject"), cliSubj},
        Entry{Value::text("targets"), Value::text("issued")},
    }));
    // Explicit deny-wins guard (`GPA-C2`): system instances, `lcn_call`, and `"shell"` itself
    // can NEVER hold `call`/`establish-route`/`renew-route` on `consent_prompt`, even if a grant
    // were mistakenly targeted at them.
    rules.push_back(consentGuard(spec.shell.instance, spec.shell.consentRoot));
    // Narrow offline `kind: "issue"` rule for `lcn_call` (`S15`, `B1A-R9`, `GPA-C2`):
    // authorizes `StoreOrder` to issue only:
    //   1. Runtime Control route-consumer methods (`establish_route`, `renew_route`, `close_route`,
    //      `describe_provider` — never `list_modules`, `start_module`, `stop_module`, `retire_module`),
    //   2. `consent_prompt` pinned strictly to `providers: { instances: ["shell"] }` (NO commitment
    //      retention), and
    //   3. `intents_module` non-confirmation requester methods (`invoke_intent`, `get_intent_result`,
    //      `cancel_intent`) pinned strictly to `providers: { instances: [intents] }` when configured.
    // Arbitrary installed package-to-package backend grants go through `D1`'s owner-only
    // `grant-provider-access` op on `logosctl.sock` (`Option A2`).
    {
        std::vector<Value> issueScopes;
        issueScopes.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("runtime-control")},
            Entry{Value::text("methods"),
                  textSet({"close_route", "describe_provider", "establish_route", "renew_route"})},
        }));
        issueScopes.push_back(makeProviderDiscoverScope(spec.shell.consentRoot));
        issueScopes.push_back(Value::map({
            Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
            Entry{Value::text("contract"), makeSchemaCommitment(spec.shell.consentRoot)},
            Entry{Value::text("kind"), Value::text("provider-access")},
            Entry{Value::text("providers"), shellSubj},
        }));
        if (spec.intentsPolicy.has_value()) {
            const auto& ip = *spec.intentsPolicy;
            std::vector<std::array<std::uint8_t, 32>> appIntentMethods = ip.shellRequesterMethods;
            if (ip.invokeIntentMethodRoot.has_value()) {
                appIntentMethods.push_back(*ip.invokeIntentMethodRoot);
            }
            if (!appIntentMethods.empty()) {
                issueScopes.push_back(makeProviderDiscoverScope(ip.contractRoot));
                issueScopes.push_back(Value::map({
                    Entry{Value::text("access"),
                          Value::map({Entry{Value::text("methods"), rootSet(appIntentMethods)}})},
                    Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                    Entry{Value::text("contract"), makeSchemaCommitment(ip.contractRoot)},
                    Entry{Value::text("kind"), Value::text("provider-access")},
                    Entry{Value::text("providers"), instanceSubject(ip.instance)},
                }));
            }
        }
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("issue")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(issueScopes)))},
            Entry{Value::text("subject"), cliSubj},
            Entry{Value::text("targets"), Value::map({})},
        }));
    }
    // Route-lifecycle Runtime Control methods for local modules (`B1A-R9`, matching `logosd` S16):
    // `establish_route` / `renew_route` / `close_route` open NOTHING by themselves — every target
    // still requires an explicit `provider-access` grant (`Option A2` `grant-provider-access` or
    // offline rule). `describe_provider` stays strictly per-provider (never granted globally here),
    // and system modules remain constrained by `logosd` deny-wins rules (`S7`, `S9`, etc.).
    rules.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("allow")},
        Entry{Value::text("scopes"),
              Value::array(sortCanonicalSet({Value::map({
                  Entry{Value::text("kind"), Value::text("runtime-control")},
                  Entry{Value::text("methods"),
                        textSet({"close_route", "establish_route", "renew_route"})},
              })}))},
        Entry{Value::text("subject"), Value::map({})},
    }));
    {
        // Note: `discover` on `basecamp_shell`'s served contracts allows `lcn_call`'s
        // `describe_provider` (`SPEC CA l.249-256`) while route/call access is strictly
        // limited to the methods of `basecamp_shell_link` on `"shell"`.
        std::vector<Value> cliLinkScopes;
        cliLinkScopes.push_back(makeProviderDiscoverScope(spec.shell.primaryRoot));
        cliLinkScopes.push_back(makeProviderDiscoverScope(spec.shell.consentRoot));
        cliLinkScopes.push_back(makeProviderDiscoverScope(spec.shell.linkRoot));
        cliLinkScopes.push_back(Value::map({
            Entry{Value::text("access"),
                  Value::map({
                      Entry{Value::text("methods"),
                            rootSet({spec.shell.openLinkRoot, spec.shell.waitWindowRoot, spec.shell.otherVersionRoot,
                                     spec.shell.renewedRoot})},
                  })},
            Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
            Entry{Value::text("contract"), makeSchemaCommitment(spec.shell.linkRoot)},
            Entry{Value::text("kind"), Value::text("provider-access")},
            Entry{Value::text("providers"), instanceSubject(spec.shell.instance)},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(cliLinkScopes)))},
            Entry{Value::text("subject"), cliSubj},
        }));
    }

    // 4c. `"shell"` explicit CA rules (`B1-C1`, `B1-C3`, matching `logosd` `compose.nim` S3/S6):
    //     - Method scope MUST omit `events` so `listCovers(broad.events=none, narrow.events=none)`
    //       admits every `list_modules` / `start_module` / `stop_module` `methodScope` (`scopes.nim:621`).
    //     - Separate `module-execution` + `permission` allow rule (`[G207]`).
    {
        std::vector<Value> shellRcScopes;
        shellRcScopes.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("runtime-control")},
            Entry{Value::text("methods"),
                  textSet({"close_route",
                           "describe_provider",
                           "establish_route",
                           "get_execution_summary",
                           "get_permission_settings",
                           "get_readiness",
                           "list_modules",
                           "list_routes",
                           "recover_module",
                           "renew_route",
                           "start_module",
                           "stop_module"})},
        }));
        shellRcScopes.push_back(Value::map({
            Entry{Value::text("events"),
                  textSet({"execution_state_changed",
                           "inventory_changed",
                           "module_state_changed",
                           "permission_settings_changed",
                           "route_state_changed"})},
            Entry{Value::text("kind"), Value::text("runtime-control")},
            Entry{Value::text("methods"), Value::array({})},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(shellRcScopes)))},
            Entry{Value::text("subject"), shellSubj},
        }));
        // Combined module-execution + permission scopes in ONE rule (`[G207]`).
        // Omit `modes`/`placements` (as in `logosd` S3) so `"shell"` can start/stop both
        // `local-transport` (`sandbox`/`process`) and `direct` package modules.
        // Under Form B (`[AMEND CA §3, §3.3; G1242; D2-C1]`), also include the grouped
        // `host_groups: ["ui"]` execution scope so `"shell"` can start/stop views in group `"ui"`.
        std::vector<Value> shellExecScopes;
        shellExecScopes.push_back(Value::map({
            Entry{Value::text("actions"), textSet({"start", "stop"})},
            Entry{Value::text("kind"), Value::text("module-execution")},
            Entry{Value::text("targets"), Value::map({})},
        }));
        if (formB) {
            shellExecScopes.push_back(Value::map({
                Entry{Value::text("actions"), textSet({"start", "stop"})},
                Entry{Value::text("host_groups"), textSet({kUiHostGroup})},
                Entry{Value::text("kind"), Value::text("module-execution")},
                Entry{Value::text("modes"), textSet({"local-transport"})},
                Entry{Value::text("placements"), textSet({"process"})},
                Entry{Value::text("targets"), Value::map({})},
            }));
        }
        shellExecScopes.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("permission")},
            Entry{Value::text("permission"), Value::text("logos-core-nim.host-ambient")},
        }));
        if (isLinuxEffective) {
            shellExecScopes.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("permission")},
                Entry{Value::text("permission"), Value::text("logos-core-nim.display")},
            }));
        }
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(shellExecScopes)))},
            Entry{Value::text("subject"), shellSubj},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("grants"), Value::map({})},
            Entry{Value::text("kind"), Value::text("inspect")},
            Entry{Value::text("subject"), shellSubj},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("revoke")},
            Entry{Value::text("subject"), shellSubj},
            Entry{Value::text("targets"), Value::text("issued")},
        }));
    }

    // 4d. Optional explicit `consent_prompt` caller rules for configured companion backends
    //     (NEVER `lcn_call`, and NEVER setting `commitment`!).
    for (const auto& callerInst : consentCallers) {
        if (callerInst == kCliInstance || callerInst == spec.shell.instance) continue;
        std::vector<Value> cScopes;
        cScopes.push_back(makeProviderDiscoverScope(spec.shell.consentRoot));
        cScopes.push_back(Value::map({
            Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
            Entry{Value::text("contract"), makeSchemaCommitment(spec.shell.consentRoot)},
            Entry{Value::text("kind"), Value::text("provider-access")},
            Entry{Value::text("providers"), shellSubj},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(cScopes)))},
            Entry{Value::text("subject"), instanceSubject(callerInst)},
        }));
    }

    // 4e. Optional explicit `intents_module` rules (`B1-C3`: `"shell"` presenter+requester,
    //     and built-in/user backends including `method_root_invoke_intent`!).
    if (spec.intentsPolicy.has_value()) {
        const auto& ip = *spec.intentsPolicy;
        const Value intentsProv = instanceSubject(ip.instance);

        // `"shell"` presenter + requester methods + presenter events
        {
            std::vector<std::array<std::uint8_t, 32>> shellMethods = ip.presenterMethods;
            shellMethods.insert(shellMethods.end(),
                                ip.shellRequesterMethods.begin(),
                                ip.shellRequesterMethods.end());
            std::vector<Value> scopes;
            scopes.push_back(makeProviderDiscoverScope(ip.contractRoot));
            scopes.push_back(Value::map({
                Entry{Value::text("access"), Value::map({Entry{Value::text("methods"), rootSet(shellMethods)}})},
                Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                Entry{Value::text("contract"), makeSchemaCommitment(ip.contractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"), intentsProv},
            }));
            if (!ip.presenterEvents.empty()) {
                scopes.push_back(Value::map({
                    Entry{Value::text("access"),
                          Value::map({Entry{Value::text("subscribe_events"), rootSet(ip.presenterEvents)}})},
                    Entry{Value::text("actions"), textSet({"subscribe-event"})},
                    Entry{Value::text("contract"), makeSchemaCommitment(ip.contractRoot)},
                    Entry{Value::text("kind"), Value::text("provider-access")},
                    Entry{Value::text("providers"), intentsProv},
                }));
            }
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(scopes)))},
                Entry{Value::text("subject"), shellSubj},
            }));
        }

        // [SPEC CA l.244-247, VR-C1] `intents_module` itself MUST hold `publish-event` on its own
        // contract for `ip.presenterEvents` (`intent_requested_event`, `intent_resolved_event`),
        // matching `logosd` S11 least-privilege scoping (omitting `providers` and `routes`).
        if (!ip.presenterEvents.empty()) {
            std::vector<Value> pubScopes;
            pubScopes.push_back(Value::map({
                Entry{Value::text("access"),
                      Value::map({Entry{Value::text("publish_events"), rootSet(ip.presenterEvents)}})},
                Entry{Value::text("actions"), textSet({"publish-event"})},
                Entry{Value::text("contract"), makeSchemaCommitment(ip.contractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
            }));
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(pubScopes)))},
                Entry{Value::text("subject"), intentsProv},
            }));
        }

        // Backends allowed to invoke intents (`package_manager_ui_backend`, user app backends, etc.).
        for (const auto& caller : ip.invokeIntentCallers) {
            std::vector<std::array<std::uint8_t, 32>> methods = ip.backendRequesterMethods;
            if (ip.invokeIntentMethodRoot.has_value()) {
                methods.push_back(*ip.invokeIntentMethodRoot);
            }
            if (methods.empty()) continue;
            std::vector<Value> scopes;
            scopes.push_back(makeProviderDiscoverScope(ip.contractRoot));
            scopes.push_back(Value::map({
                Entry{Value::text("access"), Value::map({Entry{Value::text("methods"), rootSet(methods)}})},
                Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                Entry{Value::text("contract"), makeSchemaCommitment(ip.contractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"), intentsProv},
            }));
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(scopes)))},
                Entry{Value::text("subject"), instanceSubject(caller)},
            }));
        }
    }

    // 4f. [B2 Wave 3] Built-in Q5 view -> paired backend CA rules (`discover`, route/call/subscribe,
    //     and `runtime-control` `describe_provider` scoped strictly to the paired backend).
    for (const auto& bv : spec.builtInQ5Views) {
        const Value backSubj = instanceSubject(bv.backendInstance);
        std::vector<Value> vScopes;
        vScopes.push_back(makeProviderDiscoverScope(bv.backendContractRoot));
        vScopes.push_back(Value::map({
            Entry{Value::text("actions"),
                  textSet({"call", "establish-route", "renew-route", "subscribe-event"})},
            Entry{Value::text("contract"), makeSchemaCommitment(bv.backendContractRoot)},
            Entry{Value::text("kind"), Value::text("provider-access")},
            Entry{Value::text("providers"), backSubj},
        }));
        vScopes.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("runtime-control")},
            Entry{Value::text("methods"), textSet({"describe_provider"})},
            Entry{Value::text("targets"), backSubj},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(vScopes)))},
            Entry{Value::text("subject"), instanceSubject(bv.viewInstance)},
        }));
        // [SPEC CA l.244-247, VR-C1] Static built-in Q5 backend MUST hold `publish-event` on its
        // own primary contract (matching `logosd` `packagepins.nim:524-532` and S13; strictly
        // omitting `providers` and `routes`) so reactive `view_state_changed_event` / list-model
        // delta events are delivered to its paired view instead of being refused `NOT_AUTHORISED`.
        std::vector<Value> pubScopes;
        pubScopes.push_back(Value::map({
            Entry{Value::text("actions"), textSet({"publish-event"})},
            Entry{Value::text("contract"), makeSchemaCommitment(bv.backendContractRoot)},
            Entry{Value::text("kind"), Value::text("provider-access")},
        }));
        rules.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("allow")},
            Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(pubScopes)))},
            Entry{Value::text("subject"), backSubj},
        }));
    }

    // 4g. [B2-C4] Read-only S22-equivalent `logos_package_manager` rules for built-in reader
    //     backends (`package_manager_ui_backend`, `app_manager_ui_backend`) — NEVER write/install/remove!
    if (spec.pmReadPolicy.has_value() && !spec.pmReadPolicy->readMethods.empty()) {
        const auto& pmPol = *spec.pmReadPolicy;
        const Value pmProv = instanceSubject(pmPol.instance);
        for (const auto& reader : pmPol.readers) {
            if (reader.empty()) continue;
            std::vector<Value> pScopes;
            pScopes.push_back(makeProviderDiscoverScope(pmPol.contractRoot));
            pScopes.push_back(Value::map({
                Entry{Value::text("access"),
                      Value::map({Entry{Value::text("methods"), rootSet(pmPol.readMethods)}})},
                Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                Entry{Value::text("contract"), makeSchemaCommitment(pmPol.contractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"), pmProv},
            }));
            if (!pmPol.readEvents.empty()) {
                pScopes.push_back(Value::map({
                    Entry{Value::text("access"),
                          Value::map({Entry{Value::text("subscribe_events"), rootSet(pmPol.readEvents)}})},
                    Entry{Value::text("actions"), textSet({"subscribe-event"})},
                    Entry{Value::text("contract"), makeSchemaCommitment(pmPol.contractRoot)},
                    Entry{Value::text("kind"), Value::text("provider-access")},
                    Entry{Value::text("providers"), pmProv},
                }));
            }
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(pScopes)))},
                Entry{Value::text("subject"), instanceSubject(reader)},
            }));
        }
    }

    // 4h. [B2-C4] Read-only S22-equivalent `lcn.storage_fetch` (`stat_object`, `read_object`) rules
    //     for built-in reader backends (`package_manager_ui_backend`, `app_manager_ui_backend`).
    if (spec.storageFetchReadPolicy.has_value() && !spec.storageFetchReadPolicy->readMethods.empty() &&
        !spec.storageFetchReadPolicy->providers.empty()) {
        const auto& sfPol = *spec.storageFetchReadPolicy;
        const Value sfProv = Value::map({
            Entry{Value::text("instances"), textSet(sfPol.providers)},
        });
        for (const auto& reader : sfPol.readers) {
            if (reader.empty()) continue;
            std::vector<Value> sfScopes;
            sfScopes.push_back(makeProviderDiscoverScope(sfPol.contractRoot));
            sfScopes.push_back(Value::map({
                Entry{Value::text("access"),
                      Value::map({Entry{Value::text("methods"), rootSet(sfPol.readMethods)}})},
                Entry{Value::text("actions"), textSet({"call", "establish-route", "renew-route"})},
                Entry{Value::text("contract"), makeSchemaCommitment(sfPol.contractRoot)},
                Entry{Value::text("kind"), Value::text("provider-access")},
                Entry{Value::text("providers"), sfProv},
            }));
            rules.push_back(Value::map({
                Entry{Value::text("kind"), Value::text("allow")},
                Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(sfScopes)))},
                Entry{Value::text("subject"), instanceSubject(reader)},
            }));
        }
    }

    Value policy = Value::map({
        Entry{Value::text("kind"), Value::text("capability-authority")},
        Entry{Value::text("rules"), Value::array(sortCanonicalSet(std::move(rules)))},
        Entry{Value::text("source"), Value::text("logos-basecamp")},
    });

    // 5. permissions section: `permission-profile.v3` on Linux (`logos-core-nim.display`),
    //    `permission-profile.v2` on macOS Form B (`b1-shell-module-plan.md` §7.1).
    std::vector<Entry> permEntries;
    if (!initialPermissions.empty()) {
        permEntries.push_back(Entry{Value::text("initial"), Value::array(std::move(initialPermissions))});
    }
    permEntries.push_back(Entry{
        Value::text("profile"),
        Value::text(isLinuxEffective ? "logos-core-nim.permission-profile.v3"
                                     : "logos-core-nim.permission-profile.v2"),
    });
    Value permissions = Value::map(std::move(permEntries));

    // 6. ctl & optional cli sections
    Value ctl = Value::map({
        Entry{Value::text("socket_dir"), Value::text(spec.runDir)},
    });

    // 7. Top-level map (`dc.ui_views` DELIBERATELY OMITTED per `B1-C3`!)
    std::vector<Entry> top;
    if (spec.cliLibPath.has_value() && spec.cliLibHash.has_value()) {
        top.push_back(Entry{
            Value::text("cli"),
            Value::map({
                Entry{Value::text("artifact"),
                      makeArtifactMap(kCliInstance, *spec.cliLibPath, *spec.cliLibHash)},
                Entry{Value::text("socket_dir"), Value::text(spec.runDir)},
            }),
        });
    } else {
        top.push_back(Entry{
            Value::text("cli"),
            Value::map({
                Entry{Value::text("socket_dir"), Value::text(spec.runDir)},
            }),
        });
    }
    top.push_back(Entry{Value::text("ctl"), std::move(ctl)});
    top.push_back(Entry{Value::text("format"), Value::text("logos-core-nim.daemon-config.v1")});
    if (!hostChannels.empty()) {
        top.push_back(Entry{Value::text("host_channels"), Value::array(std::move(hostChannels))});
    }
    if (!hostGroups.empty()) {
        top.push_back(Entry{Value::text("host_groups"), Value::array(std::move(hostGroups))});
    }
    if (!hostAssignments.empty()) {
        top.push_back(Entry{Value::text("host_program_assignments"),
                            Value::array(std::move(hostAssignments))});
    }
    top.push_back(Entry{Value::text("modules"), Value::array(std::move(modules))});
    if (!startInstances.empty()) {
        top.push_back(Entry{
            Value::text("orchestration"),
            Value::map({Entry{Value::text("start"), Value::array(std::move(startInstances))}}),
        });
    }

    if (spec.packageManager.has_value()) {
        const auto& pm = *spec.packageManager;
        for (const auto& r : pm.extraReaders) {
            if (!r.empty()) pmReaderSet.insert(r);
        }
        std::vector<Value> readerVals;
        for (const auto& r : pmReaderSet) readerVals.push_back(Value::text(r));

        std::vector<Entry> pmEntries;
        pmEntries.push_back(Entry{Value::text("allow_runtime_pins"), Value::boolean(pm.allowRuntimePins)});
        if (!pm.libPath.empty() && pm.libHash.has_value()) {
            pmEntries.push_back(Entry{
                Value::text("artifact"),
                makeArtifactMap("logos_package_manager", pm.libPath, *pm.libHash),
            });
        }
        pmEntries.push_back(Entry{
            Value::text("catalog"),
            Value::map({
                Entry{Value::text("digest"),
                      Value::bytes(std::vector<std::uint8_t>(pm.catalogDigest.begin(),
                                                             pm.catalogDigest.end()))},
                Entry{Value::text("object"),
                      Value::bytes(std::vector<std::uint8_t>(pm.catalogDigest.begin(),
                                                             pm.catalogDigest.end()))},
                Entry{Value::text("storage"), Value::text(pm.storageName)},
            }),
        });
        // Explicit `package_manager.readers` (`B1-C3`: `"lcn_call"`, `"shell"`, built-in backends).
        pmEntries.push_back(Entry{Value::text("readers"), Value::array(std::move(readerVals))});
        pmEntries.push_back(Entry{Value::text("state"), Value::text(pm.state)});
        std::vector<Value> storageEntries;
        std::set<std::string> seenBindings;
        auto addStorage = [&](const std::string& binding, const std::string& instance) {
            if (binding.empty() || instance.empty()) return;
            if (!seenBindings.insert(binding).second) return;
            storageEntries.push_back(Value::map({
                Entry{Value::text("binding"), Value::text(binding)},
                Entry{Value::text("instance"), Value::text(instance)},
            }));
        };
        addStorage(pm.storageName, pm.storageInstance);
        for (const auto& [binding, instance] : pm.extraStorageBindings) {
            addStorage(binding, instance);
        }
        pmEntries.push_back(Entry{Value::text("storage"), Value::array(std::move(storageEntries))});
        top.push_back(Entry{Value::text("package_manager"), Value::map(std::move(pmEntries))});
    }

    top.push_back(Entry{Value::text("permissions"), std::move(permissions)});
    top.push_back(Entry{Value::text("policy"), std::move(policy)});
    if (!resourceFolders.empty()) {
        top.push_back(Entry{Value::text("resource_folders"), Value::array(std::move(resourceFolders))});
    }
    top.push_back(Entry{Value::text("runtime"), Value::map(std::move(rtEntries))});

    return Value::map(std::move(top));
}

std::vector<std::uint8_t> DaemonConfigBuilder::buildCbor(const DaemonConfigSpec& spec) {
    return logos::sdk::cbor::encode(build(spec));
}

std::vector<std::uint8_t> DaemonConfigBuilder::buildInitialTrustCbor(bool development) {
    Value doc = Value::map({
        Entry{Value::text("catalog"), Value::map({})},
        Entry{Value::text("development"), Value::boolean(development)},
        Entry{Value::text("format"), Value::text("logos-core-nim.trust.v2")},
        Entry{Value::text("provenance"), Value::map({})},
        Entry{Value::text("revision"), Value::uint(1u)},
        Entry{Value::text("signing"),
              Value::map({
                  Entry{Value::text("anchors"), Value::array({})},
                  Entry{Value::text("profile"),
                        Value::text("logos.package-signing.cose-sign1-slh-dsa-sha2-192s")},
              })},
    });
    return logos::sdk::cbor::encode(doc);
}

}  // namespace logos::launcher
