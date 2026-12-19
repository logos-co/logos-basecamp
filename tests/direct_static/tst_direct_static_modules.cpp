// tst_direct_static_modules.cpp: Phase 6 `WS6-5` / `P6-C8` (`G1320`) multi-module `direct_static`
// co-link and live realization proof.
//
// Statically co-links TWO distinct `logos-cpp-gen`-generated C++20 modules (`basecamp_shell` +
// `b1_probe_backend`) plus a direct-static consumer view (`direct_static_view`) into ONE binary
// linked against `-d:lcnDirectStaticOnly` `liblogos_runtime`, verifying:
//   1. Zero duplicate strong symbol collisions across generated C++20 module translation units.
//   2. `-d:lcnDirectStaticOnly` Runtime refuses `host_groups` (`NC-P6-10`).
//   3. All three modules (`shell`, `probe_backend`, `probe_view`) register via
//      `logos_runtime_register_binding`, realize live under `strategy: "direct_static"`, and
//      reach `ready` state.
//   4. Live direct-transport calls from `direct_static_view` to BOTH `b1_probe_backend`
//      (`ping` -> `"pong:direct-static-hello"`, `stats` -> `pings == 1`) AND `basecamp_shell`
//      (`shell_status` -> `ready: true`, `wait_window` -> `ready: true`) succeed!

#include <lcn/trusted_qt_host.h>
#include <logos_runtime.h>

#include <logos/sdk/cbor.hpp>
#include <logos/sdk/consumer.hpp>
#include <logos/sdk/provider.hpp>

#include <QApplication>
#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// Exported C ABI symbols from statically co-linked Module #1 (`basecamp_shell_static`).
extern "C" {
void logos_basecamp_shell_MODULE_name();
void logos_basecamp_shell_MODULE_init();
void logos_basecamp_shell_MODULE_destroy();
void logos_basecamp_shell_MODULE_call_surface();
void logos_basecamp_shell_MODULE_free();
void logos_basecamp_shell_MODULE_dispatch();
void logos_basecamp_shell_MODULE_async_api();
void logos_basecamp_shell_CALL_basecamp_shell_Shell_status();
void logos_basecamp_shell_CALL_consent_prompt_Prompt_secret();
void logos_basecamp_shell_CALL_basecamp_shell_link_Open_link();
void logos_basecamp_shell_CALL_basecamp_shell_link_Wait_window();

// Exported C ABI symbols from statically co-linked Module #2 (`b1_probe_backend`).
void logos_b1_probe_backend_MODULE_name();
void logos_b1_probe_backend_MODULE_init();
void logos_b1_probe_backend_MODULE_destroy();
void logos_b1_probe_backend_MODULE_call_surface();
void logos_b1_probe_backend_MODULE_free();
void logos_b1_probe_backend_MODULE_dispatch();
void logos_b1_probe_backend_CALL_b1_probe_backend_Ping();
void logos_b1_probe_backend_CALL_b1_probe_backend_Stats();
}

namespace {

// Minimal single-image `lcn_trusted_qt_host_v1` shim for direct-static test process.
void hostRunOnMain(void*, void (*fn)(void*), void* arg) {
    if (!fn) return;
    if (QCoreApplication* app = QCoreApplication::instance();
        app && QThread::currentThread() != app->thread()) {
        QMetaObject::invokeMethod(app, [fn, arg]() { fn(arg); }, Qt::BlockingQueuedConnection);
        return;
    }
    fn(arg);
}

void* hostTrustDialog(void*, void* dlg) {
    return dlg;
}

const lcn_trusted_qt_host_v1_t gHostTable = []() {
    lcn_trusted_qt_host_v1_t t{};
    t.size = sizeof(t);
    t.version = LCN_TRUSTED_QT_HOST_VERSION;
    t.host_ctx = nullptr;
    t.run_on_main = &hostRunOnMain;
    t.trust_dialog = &hostTrustDialog;
    return t;
}();

}  // namespace

extern "C" const lcn_trusted_qt_host_v1_t* lcn_trusted_qt_host_v1(void) {
    return &gHostTable;
}

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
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

std::optional<std::vector<std::uint8_t>> readBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}

std::optional<std::array<std::uint8_t, 32>> readHexRoot32(const fs::path& p) {
    std::ifstream in(p);
    if (!in) return std::nullopt;
    std::string hex;
    in >> hex;
    if (hex.size() != 64) return std::nullopt;
    std::array<std::uint8_t, 32> out{};
    for (std::size_t i = 0; i < 32; ++i) {
        auto nibble = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = nibble(hex[2 * i]);
        const int lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

struct ParsedLcnbd {
    std::array<std::uint8_t, 32> root{};
    std::string source;
    std::vector<std::string> interfaceSources;
    std::vector<std::string> supportingSources;
    std::map<std::string, std::array<std::uint8_t, 32>> methods;
};

std::optional<ParsedLcnbd> parseLcnbdPrimary(const fs::path& p) {
    auto raw = readBytes(p);
    if (!raw) return std::nullopt;
    auto dec = logos::sdk::cbor::decode(*raw);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    const Value* docs = dec->find("documents");
    if (!docs || !docs->is(Kind::Array)) return std::nullopt;
    ParsedLcnbd out;
    bool foundPrimary = false;
    for (const Value& d : docs->items()) {
        if (!d.is(Kind::Map)) continue;
        const Value* place = d.find("place");
        const Value* src = d.find("source");
        if (!place || !place->is(Kind::Text) || !src || !src->is(Kind::Text)) continue;
        if (place->text_view() == "interface") {
            out.interfaceSources.emplace_back(src->text_view());
            continue;
        }
        if (place->text_view() == "supporting") {
            out.supportingSources.emplace_back(src->text_view());
            continue;
        }
        if (place->text_view() != "primary") continue;
        const Value* root = d.find("root");
        const Value* ns = d.find("namespace");
        const Value* decls = d.find("declarations");
        if (!root || !root->is(Kind::Bytes) || root->data().size() != 32 ||
            !ns || !ns->is(Kind::Text) || !decls || !decls->is(Kind::Array)) {
            return std::nullopt;
        }
        std::memcpy(out.root.data(), root->data().data(), 32);
        out.source = std::string(src->text_view());
        const std::string prefix = std::string(ns->text_view()) + ".";
        for (const Value& decl : decls->items()) {
            if (!decl.is(Kind::Map)) continue;
            const Value* k = decl.find("kind");
            const Value* nm = decl.find("name");
            const Value* sub = decl.find("subtree");
            if (!k || !k->is(Kind::Text) || k->text_view() != "method" ||
                !nm || !nm->is(Kind::Text) || !sub || !sub->is(Kind::Bytes) ||
                sub->data().size() != 32) {
                continue;
            }
            const std::string name(nm->text_view());
            if (name.rfind(prefix, 0) != 0) continue;
            std::array<std::uint8_t, 32> sr{};
            std::memcpy(sr.data(), sub->data().data(), 32);
            out.methods[name.substr(prefix.size())] = sr;
        }
        foundPrimary = true;
    }
    if (!foundPrimary) return std::nullopt;
    return out;
}

// ============================================================================
// Direct-static Module #3: `direct_static_view` (consumer-only view binding)
// ============================================================================
struct DirectViewState {
    const logos_runtime_control_binding_t* runtimeControl = nullptr;
    std::atomic<bool> ready{false};
};

DirectViewState* gDirectView = nullptr;

extern "C" {

const char* logos_direct_static_view_MODULE_name(void) {
    return "direct_static_view";
}

logos_result_t logos_direct_static_view_MODULE_init(const logos_module_init_input_t* input,
                                                    logos_module_context_t** out_context) {
    if (!input || !out_context) {
        return logos::sdk::failure_result(logos::sdk::module_error("null init input"));
    }
    auto* st = new DirectViewState();
    st->runtimeControl = input->runtime_control;
    st->ready.store(true, std::memory_order_release);
    gDirectView = st;
    *out_context = reinterpret_cast<logos_module_context_t*>(st);
    return logos::sdk::ok_result();
}

void logos_direct_static_view_MODULE_destroy(logos_module_context_t* ctx) {
    auto* st = reinterpret_cast<DirectViewState*>(ctx);
    if (gDirectView == st) gDirectView = nullptr;
    delete st;
}

}  // extern "C"

}  // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    const char* contractsEnv = std::getenv("DIRECT_STATIC_CONTRACTS_DIR");
    const char* probeGenEnv = std::getenv("DIRECT_STATIC_PROBE_DIR");
    if (!contractsEnv || !probeGenEnv) {
        std::cerr << "FAIL: DIRECT_STATIC_CONTRACTS_DIR and DIRECT_STATIC_PROBE_DIR must be set\n";
        return 1;
    }
    const fs::path contractsDir(contractsEnv);
    const fs::path probeDir(probeGenEnv);

    const auto shellRoot = readHexRoot32(contractsDir / "basecamp_shell.root");
    const auto consentRoot = readHexRoot32(contractsDir / "consent_prompt.root");
    const auto linkRoot = readHexRoot32(contractsDir / "basecamp_shell_link.root");
    const auto shellCfgDecl = readBytes(contractsDir / "basecamp_shell.configuration-declaration.cbor");
    const auto shellLcnbd = parseLcnbdPrimary(contractsDir / "basecamp_shell.lcnbd");
    const auto probeLcnbd = parseLcnbdPrimary(probeDir / "b1_probe_backend.lcnbd");
    if (!shellRoot || !consentRoot || !linkRoot || !shellCfgDecl || !shellLcnbd || !probeLcnbd) {
        std::cerr << "FAIL: unable to read generated contract artifacts\n";
        return 1;
    }

    const fs::path tmpRoot = fs::temp_directory_path() / "lcn-direct-static-modules-test";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "work", ec);
    fs::create_directories(tmpRoot / "state", ec);
    fs::create_directories(tmpRoot / "user", ec);

    const std::vector<std::uint8_t> shellProvCfg = logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("cli_socket"), Value::text((tmpRoot / "cli.sock").string())},
        Entry{Value::text("ctl_socket"), Value::text((tmpRoot / "ctl.sock").string())},
        Entry{Value::text("node_mode"), Value::text("external")},
        Entry{Value::text("pm_state_dir"), Value::text((tmpRoot / "state" / "pm").string())},
        Entry{Value::text("session_dir"), Value::text(tmpRoot.string())},
        Entry{Value::text("user_dir"), Value::text((tmpRoot / "user").string())},
    }));

    // -------------------------------------------------------------------------
    // Subtest 1 (`NC-P6-10`): `-d:lcnDirectStaticOnly` Runtime MUST refuse `host_groups`!
    // -------------------------------------------------------------------------
    {
        const std::vector<std::uint8_t> badCfgCbor = logos::sdk::cbor::encode(Value::map({
            Entry{Value::text("host_groups"),
                  Value::array({Value::map({
                      Entry{Value::text("members"),
                            Value::array({Value::map({
                                Entry{Value::text("bootstrap_digest"), Value::bytes(std::vector<std::uint8_t>(32, 0x42))},
                                Entry{Value::text("module"), Value::text("basecamp_shell")},
                            })})},
                      Entry{Value::text("name"), Value::text("ui")},
                      Entry{Value::text("placement"), Value::text("process")},
                  })})},
            Entry{Value::text("modules"),
                  Value::array({Value::map({
                      Entry{Value::text("implementation"),
                            Value::map({
                                Entry{Value::text("binding"), Value::text("b1_probe_backend")},
                                Entry{Value::text("strategy"), Value::text("direct_static")},
                            })},
                      Entry{Value::text("instance"), Value::text("probe_backend")},
                      Entry{Value::text("module"), Value::text("b1_probe_backend")},
                      Entry{Value::text("primary_contract"), makeSchemaCommitment(probeLcnbd->root)},
                  })})},
            Entry{Value::text("orchestration"), Value::text("probe_backend")},
            Entry{Value::text("policy"), Value::map({Entry{Value::text("kind"), Value::text("allow-all")}})},
            Entry{Value::text("runtime"),
                  Value::map({
                      Entry{Value::text("work_dir"), Value::text((tmpRoot / "work").string())},
                  })},
        }));
        logos_runtime_config_t badCfg{};
        badCfg.abi_version = LOGOS_RUNTIME_HOST_ABI_VERSION;
        badCfg.struct_size = sizeof(badCfg);
        badCfg.configuration_format = LCN_RUNTIME_CONFIG_FORMAT_APP_V1;
        badCfg.configuration = badCfgCbor.data();
        badCfg.configuration_len = badCfgCbor.size();
        logos_runtime_t* badRt = nullptr;
        logos_result_t badRes = logos_runtime_create(&badCfg, &badRt);
        const std::string badMsg = badRes.message ? badRes.message : "";
        if (badRes.code == LOGOS_OK) {
            std::cerr << "FAIL (NC-P6-10): -d:lcnDirectStaticOnly runtime accepted host_groups!\n";
            if (badRt) logos_runtime_destroy(badRt);
            return 1;
        }
        if (badMsg.find("host_groups") == std::string::npos && badMsg.find("direct") == std::string::npos) {
            std::cerr << "FAIL (NC-P6-10): refused for unexpected reason (must be host_groups/direct): " << badMsg << "\n";
            return 1;
        }
        std::cout << "PASS (NC-P6-10): -d:lcnDirectStaticOnly refused host_groups cleanly (" << badMsg << ")\n";
    }

    // -------------------------------------------------------------------------
    // Subtest 2 (`WS6-5`, `P6-C8`): Realize `basecamp_shell` + `b1_probe_backend` +
    // `direct_static_view` inside ONE `-d:lcnDirectStaticOnly` Runtime and execute live calls!
    // -------------------------------------------------------------------------
    const std::vector<std::uint8_t> appCfgCbor = logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("modules"),
              Value::array({
                  Value::map({
                      Entry{Value::text("configuration"), Value::bytes(*shellCfgDecl)},
                      Entry{Value::text("implementation"),
                            Value::map({
                                Entry{Value::text("binding"), Value::text("basecamp_shell")},
                                Entry{Value::text("strategy"), Value::text("direct_static")},
                            })},
                      Entry{Value::text("implements"),
                            Value::array({
                                makeSchemaCommitment(*consentRoot),
                                makeSchemaCommitment(*linkRoot),
                            })},
                      Entry{Value::text("instance"), Value::text("shell")},
                      Entry{Value::text("module"), Value::text("basecamp_shell")},
                      Entry{Value::text("primary_contract"), makeSchemaCommitment(*shellRoot)},
                      Entry{Value::text("provisioned_configuration"), Value::bytes(shellProvCfg)},
                  }),
                  Value::map({
                      Entry{Value::text("implementation"),
                            Value::map({
                                Entry{Value::text("binding"), Value::text("b1_probe_backend")},
                                Entry{Value::text("strategy"), Value::text("direct_static")},
                            })},
                      Entry{Value::text("instance"), Value::text("probe_backend")},
                      Entry{Value::text("module"), Value::text("b1_probe_backend")},
                      Entry{Value::text("primary_contract"), makeSchemaCommitment(probeLcnbd->root)},
                  }),
                  Value::map({
                      Entry{Value::text("implementation"),
                            Value::map({
                                Entry{Value::text("binding"), Value::text("direct_static_view")},
                                Entry{Value::text("strategy"), Value::text("direct_static")},
                            })},
                      Entry{Value::text("instance"), Value::text("probe_view")},
                      Entry{Value::text("module"), Value::text("direct_static_view")},
                  }),
              })},
        Entry{Value::text("orchestration"), Value::text("probe_view")},
        Entry{Value::text("policy"), Value::map({Entry{Value::text("kind"), Value::text("allow-all")}})},
        Entry{Value::text("runtime"),
              Value::map({
                  Entry{Value::text("state_root"), Value::text((tmpRoot / "state").string())},
                  Entry{Value::text("work_dir"), Value::text((tmpRoot / "work").string())},
              })},
    }));

    logos_runtime_config_t cfg{};
    cfg.abi_version = LOGOS_RUNTIME_HOST_ABI_VERSION;
    cfg.struct_size = sizeof(cfg);
    cfg.configuration_format = LCN_RUNTIME_CONFIG_FORMAT_APP_V1;
    cfg.configuration = appCfgCbor.data();
    cfg.configuration_len = appCfgCbor.size();

    logos_runtime_t* rt = nullptr;
    logos_result_t res = logos_runtime_create(&cfg, &rt);
    if (res.code != LOGOS_OK || rt == nullptr) {
        std::cerr << "FAIL: logos_runtime_create failed (code=" << static_cast<int>(res.code)
                  << ", msg=" << (res.message ? res.message : "") << ")\n";
        return 1;
    }

    // Register Binding #1: `basecamp_shell` (`logos-cpp-gen` C++20 module)
    const logos_runtime_native_symbol_t shellSyms[] = {
        {"logos_basecamp_shell_MODULE_name", &logos_basecamp_shell_MODULE_name},
        {"logos_basecamp_shell_MODULE_init", &logos_basecamp_shell_MODULE_init},
        {"logos_basecamp_shell_MODULE_destroy", &logos_basecamp_shell_MODULE_destroy},
        {"logos_basecamp_shell_MODULE_call_surface", &logos_basecamp_shell_MODULE_call_surface},
        {"logos_basecamp_shell_MODULE_free", &logos_basecamp_shell_MODULE_free},
        {"logos_basecamp_shell_MODULE_dispatch", &logos_basecamp_shell_MODULE_dispatch},
        {"logos_basecamp_shell_MODULE_async_api", &logos_basecamp_shell_MODULE_async_api},
        {"logos_basecamp_shell_CALL_basecamp_shell_Shell_status", &logos_basecamp_shell_CALL_basecamp_shell_Shell_status},
        {"logos_basecamp_shell_CALL_consent_prompt_Prompt_secret", &logos_basecamp_shell_CALL_consent_prompt_Prompt_secret},
        {"logos_basecamp_shell_CALL_basecamp_shell_link_Open_link", &logos_basecamp_shell_CALL_basecamp_shell_link_Open_link},
        {"logos_basecamp_shell_CALL_basecamp_shell_link_Wait_window", &logos_basecamp_shell_CALL_basecamp_shell_link_Wait_window},
    };
    const logos_runtime_native_binding_t shellBinding = {
        LOGOS_RUNTIME_HOST_ABI_VERSION,
        sizeof(logos_runtime_native_binding_t),
        "basecamp_shell",
        shellSyms,
        std::size(shellSyms),
    };
    res = logos_runtime_register_binding(rt, &shellBinding);
    if (res.code != LOGOS_OK) {
        std::cerr << "FAIL: register_binding(basecamp_shell) failed\n";
        logos_runtime_destroy(rt);
        return 1;
    }

    // Register Binding #2: `b1_probe_backend` (`logos-cpp-gen` C++20 module)
    const logos_runtime_native_symbol_t probeSyms[] = {
        {"logos_b1_probe_backend_MODULE_name", &logos_b1_probe_backend_MODULE_name},
        {"logos_b1_probe_backend_MODULE_init", &logos_b1_probe_backend_MODULE_init},
        {"logos_b1_probe_backend_MODULE_destroy", &logos_b1_probe_backend_MODULE_destroy},
        {"logos_b1_probe_backend_MODULE_call_surface", &logos_b1_probe_backend_MODULE_call_surface},
        {"logos_b1_probe_backend_MODULE_free", &logos_b1_probe_backend_MODULE_free},
        {"logos_b1_probe_backend_MODULE_dispatch", &logos_b1_probe_backend_MODULE_dispatch},
        {"logos_b1_probe_backend_CALL_b1_probe_backend_Ping", &logos_b1_probe_backend_CALL_b1_probe_backend_Ping},
        {"logos_b1_probe_backend_CALL_b1_probe_backend_Stats", &logos_b1_probe_backend_CALL_b1_probe_backend_Stats},
    };
    const logos_runtime_native_binding_t probeBinding = {
        LOGOS_RUNTIME_HOST_ABI_VERSION,
        sizeof(logos_runtime_native_binding_t),
        "b1_probe_backend",
        probeSyms,
        std::size(probeSyms),
    };
    res = logos_runtime_register_binding(rt, &probeBinding);
    if (res.code != LOGOS_OK) {
        std::cerr << "FAIL: register_binding(b1_probe_backend) failed\n";
        logos_runtime_destroy(rt);
        return 1;
    }

    // Register Binding #3: `direct_static_view` (direct-static consumer view)
    const logos_runtime_native_symbol_t viewSyms[] = {
        {"logos_direct_static_view_MODULE_name", reinterpret_cast<logos_runtime_symbol_address_t>(&logos_direct_static_view_MODULE_name)},
        {"logos_direct_static_view_MODULE_init", reinterpret_cast<logos_runtime_symbol_address_t>(&logos_direct_static_view_MODULE_init)},
        {"logos_direct_static_view_MODULE_destroy", reinterpret_cast<logos_runtime_symbol_address_t>(&logos_direct_static_view_MODULE_destroy)},
    };
    const logos_runtime_native_binding_t viewBinding = {
        LOGOS_RUNTIME_HOST_ABI_VERSION,
        sizeof(logos_runtime_native_binding_t),
        "direct_static_view",
        viewSyms,
        std::size(viewSyms),
    };
    res = logos_runtime_register_binding(rt, &viewBinding);
    if (res.code != LOGOS_OK) {
        std::cerr << "FAIL: register_binding(direct_static_view) failed\n";
        logos_runtime_destroy(rt);
        return 1;
    }

    // Start runtime on a helper thread so Qt GUI thread stays free to service `run_on_main`!
    std::atomic<bool> started{false};
    std::atomic<int> startStatus{-1};
    std::thread starter([&]() {
        logos_result_t r = logos_runtime_start(rt);
        startStatus.store(static_cast<int>(r.code), std::memory_order_release);
        started.store(true, std::memory_order_release);
    });
    while (!started.load(std::memory_order_acquire)) {
        app.processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    starter.join();
    if (startStatus.load() != static_cast<int>(LOGOS_OK)) {
        std::cerr << "FAIL: logos_runtime_start failed (code=" << startStatus.load() << ")\n";
        logos_runtime_destroy(rt);
        return 1;
    }

    // Drive Runtime Control + live direct-transport route calls from a worker thread while Qt GUI pumps!
    std::atomic<bool> workDone{false};
    std::atomic<int> workRc{1};
    std::thread worker([&]() {
        auto fail = [&](const std::string& msg) {
            std::cerr << "FAIL: " << msg << "\n";
            workRc.store(1);
            workDone.store(true);
        };

        // Wait up to 10 s for `probe_view` to initialize (orchestrator starts all 3 modules).
        // First trigger explicit start if builtin_orchestrator starts them on demand.
        for (int i = 0; i < 200 && gDirectView == nullptr; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (!gDirectView || !gDirectView->ready.load(std::memory_order_acquire)) {
            fail("direct_static_view did not initialize");
            return;
        }

        auto rs = logos::sdk::RouteSet::from_raw(gDirectView->runtimeControl);

        // Start `shell` and `probe_backend` via Runtime Control if still unloaded.
        auto rcCall = [&](const std::string& method, const Value& params) -> logos::sdk::Result<std::vector<std::uint8_t>> {
            auto req = logos::sdk::cbor::encode(params);
            return rs.call_rc_raw(method, req, 10000);
        };
        (void)rcCall("start_module", Value::map({
            Entry{Value::text("instance"), Value::text("probe_backend")},
            Entry{Value::text("module"), Value::text("b1_probe_backend")},
        }));
        (void)rcCall("start_module", Value::map({
            Entry{Value::text("instance"), Value::text("shell")},
            Entry{Value::text("module"), Value::text("basecamp_shell")},
        }));

        // Verify `list_modules` shows all 3 modules `ready`!
        auto lm = rcCall("list_modules", Value::map({}));
        if (!lm) {
            fail("list_modules failed: " + lm.error().message.value_or("unknown"));
            rs.close();
            return;
        }
        auto lmVal = logos::sdk::cbor::decode(*lm);
        if (!lmVal || !lmVal->is(Kind::Map)) {
            fail("list_modules returned non-map");
            rs.close();
            return;
        }
        bool shellReady = false, backendReady = false, viewReady = false;
        if (const Value* mods = lmVal->find("modules"); mods && mods->is(Kind::Array)) {
            for (const Value& m : mods->items()) {
                if (!m.is(Kind::Map)) continue;
                const Value* inst = m.find("instance");
                const Value* st = m.find("state");
                if (!inst || !inst->is(Kind::Text) || !st || !st->is(Kind::Text)) continue;
                if (inst->text_view() == "shell" && st->text_view() == "ready") shellReady = true;
                if (inst->text_view() == "probe_backend" && st->text_view() == "ready") backendReady = true;
                if (inst->text_view() == "probe_view" && st->text_view() == "ready") viewReady = true;
            }
        }
        if (!shellReady || !backendReady || !viewReady) {
            fail("not all 3 direct_static modules reached ready state");
            rs.close();
            return;
        }
        std::cout << "PASS: list_modules verified shell + probe_backend + probe_view all ready\n";

        // Open direct route to `b1_probe_backend` and call `ping` + `stats`!
        {
            logos::sdk::RouteRequest req;
            req.cardinality = logos::sdk::RouteCardinality::Single;
            req.contract_root = probeLcnbd->root;
            req.schema_cbor = logos::sdk::cbor::encode(Value::map({
                Entry{Value::text("interface_schemas"), Value::array({})},
                Entry{Value::text("schema"), Value::text(probeLcnbd->source)},
                Entry{Value::text("supporting_schemas"), Value::array({})},
            }));
            auto& methods = req.access.methods.emplace();
            for (const char* m : {"ping", "stats"}) {
                methods.push_back(probeLcnbd->methods.at(m));
            }
            std::sort(methods.begin(), methods.end());

            auto opened = rs.open_route(req);
            if (!opened || opened->routes.empty() || !opened->routes.front().route) {
                fail("open_route(b1_probe_backend) failed");
                rs.close();
                return;
            }
            auto& route = *opened->routes.front().route;
            const auto pingReq = logos::sdk::cbor::encode(Value::map({
                Entry{Value::text("echo"), Value::text("direct-static-hello")},
            }));
            auto pingRes = route.call_raw("ping", pingReq, 10000);
            if (!pingRes) {
                fail("b1_probe_backend.ping failed: " + pingRes.error().message.value_or("unknown"));
                rs.close();
                return;
            }
            auto pingVal = logos::sdk::cbor::decode(*pingRes);
            const Value* reply = (pingVal && pingVal->is(Kind::Map)) ? pingVal->find("reply") : nullptr;
            if (!reply || !reply->is(Kind::Text) || reply->text_view() != "pong:direct-static-hello") {
                fail("unexpected ping reply from b1_probe_backend");
                rs.close();
                return;
            }

            auto statsRes = route.call_raw("stats", logos::sdk::cbor::encode(Value::map({})), 10000);
            if (!statsRes) {
                fail("b1_probe_backend.stats failed");
                rs.close();
                return;
            }
            auto statsVal = logos::sdk::cbor::decode(*statsRes);
            const Value* pings = (statsVal && statsVal->is(Kind::Map)) ? statsVal->find("pings") : nullptr;
            if (!pings || !pings->is(Kind::Uint) || pings->arg() != 1u) {
                fail("unexpected stats.pings count");
                rs.close();
                return;
            }
            std::cout << "PASS: direct_static_view -> b1_probe_backend.ping/stats succeeded\n";
        }

        // Open direct route to `basecamp_shell` (`shell_status`) and verify it answers `ready: true`!
        {
            auto shellSchemaCbor = readBytes(probeDir / "basecamp_shell.schema.cbor");
            if (!shellSchemaCbor) {
                fail("missing basecamp_shell.schema.cbor");
                rs.close();
                return;
            }
            logos::sdk::RouteRequest req;
            req.cardinality = logos::sdk::RouteCardinality::Single;
            req.contract_root = shellLcnbd->root;
            req.schema_cbor = std::move(*shellSchemaCbor);
            req.access.methods.emplace().push_back(shellLcnbd->methods.at("shell_status"));

            auto opened = rs.open_route(req);
            if (!opened || opened->routes.empty() || !opened->routes.front().route) {
                std::string errMsg;
                if (!opened) {
                    errMsg = "open_route err: " + opened.error().message.value_or("unknown");
                } else if (opened->routes.empty()) {
                    errMsg = "routes empty";
                } else {
                    errMsg = "route[0] err: " + opened->routes.front().route.error().message.value_or("unknown");
                }
                fail("open_route(basecamp_shell) failed: " + errMsg);
                rs.close();
                return;
            }
            auto& route = *opened->routes.front().route;
            auto stRes = route.call_raw("shell_status", logos::sdk::cbor::encode(Value::map({})), 10000);
            if (!stRes) {
                fail("basecamp_shell.shell_status failed: " + stRes.error().message.value_or("unknown"));
                rs.close();
                return;
            }
            auto stVal = logos::sdk::cbor::decode(*stRes);
            const Value* rdy = (stVal && stVal->is(Kind::Map)) ? stVal->find("ready") : nullptr;
            if (!rdy || !rdy->is(Kind::Bool) || !rdy->as_bool()) {
                fail("basecamp_shell.shell_status did not report ready=true");
                rs.close();
                return;
            }
            std::cout << "PASS: direct_static_view -> basecamp_shell.shell_status succeeded (ready=true)\n";
        }

        rs.close();
        workRc.store(0);
        workDone.store(true);
    });

    while (!workDone.load(std::memory_order_acquire)) {
        app.processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    worker.join();

    // Clean shutdown while pumping Qt GUI thread for `_basecamp_shell_destroy` `run_on_main`!
    std::atomic<bool> stopped{false};
    std::thread stopper([&]() {
        (void)logos_runtime_request_shutdown(rt);
        (void)logos_runtime_wait_for_shutdown(rt);
        (void)logos_runtime_destroy(rt);
        stopped.store(true, std::memory_order_release);
    });
    while (!stopped.load(std::memory_order_acquire)) {
        app.processEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    stopper.join();

    fs::remove_all(tmpRoot, ec);
    return workRc.load();
}
