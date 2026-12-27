// tst_view_verifier.cpp: Pre-write installer verification tests (`B1-C6`, `G1267`, `NC-B1-2`, `NC-B1-3`).
//
// Exercises `ViewPackageVerifier` against a REAL `lcn-view-kit stage`d Q5 view package directory
// (`BASECAMP_TEST_Q5_STAGE_DIR` + `BASECAMP_TEST_QT_VIEW_DECL_CBOR`) staged as a PM record
// (`install/index.cbor`, `install/r/<rid>/record.cbor`, `manifest.cbor`, `a/...`), plus `StoreOrder`
// zero-protected-writes verification when verification fails!

#include "lcn/StoreOrder.h"
#include "lcn/ViewPackageVerifier.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/sdk/cbor.hpp>

#include <QJsonArray>

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

std::vector<std::uint8_t> readBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    assert(in.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>());
}

void writeBytes(const fs::path& p, const std::vector<std::uint8_t>& b) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    assert(out.good());
    if (!b.empty()) {
        out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
    assert(out.good());
}

// Copies a real `lcn-view-kit stage` output directory into a PM-layout `pm_state_dir`:
//   <pmState>/install/index.cbor
//   <pmState>/install/r/rec01/record.cbor
//   <pmState>/install/r/rec01/manifest.cbor
//   <pmState>/install/r/rec01/a/<artifacts...>
struct StagedPmFixture {
    fs::path root;
    fs::path pmStateDir;
    fs::path recordDir;
    fs::path artifactsDir;
    std::string packageName;
    std::string packageVersion;
    std::string viewModule;
    std::string stubRelPath;
    std::array<std::uint8_t, 32> manifestRoot{};
};

StagedPmFixture buildPmFixtureFromStage(const fs::path& stageDir, const std::string& tag) {
    StagedPmFixture f;
    f.root = fs::temp_directory_path() / ("b1_vv_" + tag + "_" + std::to_string(::getpid()));
    fs::remove_all(f.root);
    f.pmStateDir = f.root / "pm";
    const std::string rid = "0123456789abcdef0123456789abcdef";
    f.recordDir = f.pmStateDir / "install" / "r" / rid;
    f.artifactsDir = f.recordDir / "a";
    fs::create_directories(f.artifactsDir);

    const fs::path manifestSrc = stageDir / "manifest.cbor";
    assert(fs::exists(manifestSrc));
    const auto manifestBytes = readBytes(manifestSrc);
    auto dec = logos::sdk::cbor::decode(manifestBytes);
    assert(dec && dec->is(Kind::Map));

    f.packageName = std::string(dec->find("package")->text_view());
    f.packageVersion = std::string(dec->find("version")->text_view());
    const Value* variants = dec->find("variants");
    assert(variants && variants->is(Kind::Array) && !variants->items().empty());
    const Value& v0 = variants->items()[0];
    const std::string varId(v0.find("id")->text_view());
    const fs::path varSrc = stageDir / "variants" / varId;
    assert(fs::is_directory(varSrc));

    // Copy all artifacts from `variants/<varId>/` to `r/rec01/a/` with writable perms
    // (source files may live in read-only `/nix/store`).
    for (const auto& entry : fs::recursive_directory_iterator(varSrc)) {
        const fs::path rel = fs::relative(entry.path(), varSrc);
        const fs::path dst = f.artifactsDir / rel;
        if (entry.is_directory()) {
            fs::create_directories(dst);
            fs::permissions(dst, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec,
                            fs::perm_options::replace);
        } else if (entry.is_regular_file()) {
            writeBytes(dst, readBytes(entry.path()));
        }
    }
    writeBytes(f.recordDir / "manifest.cbor", manifestBytes);

    // Find view module name & stub artifact path from manifest.
    for (const auto& art : v0.find("artifacts")->items()) {
        if (art.find("kind")->text_view() == "module-binary") {
            f.stubRelPath = std::string(art.find("path")->text_view());
        }
    }
    for (const auto& mod : dec->find("modules")->items()) {
        f.viewModule = std::string(mod.find("module")->text_view());
    }

    // Compute exact BLAKE3-256 of manifest.cbor as manifest_commitment.value_root.
    f.manifestRoot = logos::installer::hash::blake3_256(
        std::span<const std::uint8_t>(manifestBytes.data(), manifestBytes.size()));

    Value record = Value::map({
        Entry{Value::text("artifacts"), *v0.find("artifacts")},
        Entry{Value::text("identity"),
              Value::map({
                  Entry{Value::text("package"), Value::text(f.packageName)},
                  Entry{Value::text("version"), Value::text(f.packageVersion)},
              })},
        Entry{Value::text("manifest_commitment"),
              Value::map({
                  Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
                  Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
                  Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
                  Entry{Value::text("value_root"),
                        Value::bytes(std::vector<std::uint8_t>(f.manifestRoot.begin(), f.manifestRoot.end()))},
              })},
        Entry{Value::text("variant"), Value::text(varId)},
    });
    writeBytes(f.recordDir / "record.cbor", logos::sdk::cbor::encode(record));

    Value index = Value::map({
        Entry{Value::text("records"),
              Value::array({Value::map({
                  Entry{Value::text("identity"),
                        Value::map({
                            Entry{Value::text("package"), Value::text(f.packageName)},
                            Entry{Value::text("version"), Value::text(f.packageVersion)},
                        })},
                  Entry{Value::text("rid"), Value::text(rid)},
              })})},
    });
    writeBytes(f.pmStateDir / "install" / "index.cbor", logos::sdk::cbor::encode(index));
    return f;
}

logos::lcn::ViewPackageVerifyOptions loadOpts(const std::string& declPath) {
    logos::lcn::ViewPackageVerifyOptions opts;
    std::string err;
    const bool ok = logos::lcn::ViewPackageVerifier::loadQtViewConfigRootsFromDeclCbor(
        declPath, opts.qtViewConfigSchemaRoot, opts.qtViewConfigSubtreeRoot, &err);
    assert(ok);
    return opts;
}

}  // namespace

int main() {
    const char* stageEnv = std::getenv("BASECAMP_TEST_Q5_STAGE_DIR");
    const char* declEnv = std::getenv("BASECAMP_TEST_QT_VIEW_DECL_CBOR");
    assert(stageEnv && *stageEnv);
    assert(declEnv && *declEnv);

    const fs::path stageDir(stageEnv);
    const auto opts = loadOpts(declEnv);

    // 1. Happy path: unmodified Q5 package passes pre-write verification!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "happy");
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        if (!res.ok) {
            std::cerr << "FAIL happy path: " << res.error << "\n";
        }
        assert(res.ok);
        assert(res.viewModules.size() == 1);
        assert(res.viewModules[0].moduleName == fx.viewModule);
        assert(res.viewModules[0].stubFormat == 1u);
        fs::remove_all(fx.root);
        std::cout << "[PASS] happy Q5 view package verified\n";
    }

    // 2. B1-C6: mismatched `manifest_commitment` fails BEFORE reading `a/`!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "commit_mismatch");
        auto badRoot = fx.manifestRoot;
        badRoot[0] ^= 0xffu;
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, badRoot, opts);
        assert(!res.ok);
        assert(res.error.find("manifest_commitment") != std::string::npos);
        fs::remove_all(fx.root);
        std::cout << "[PASS] B1-C6 manifest commitment mismatch refused\n";
    }

    // 3. NC-B1-2: flip 1 byte in on-disk stub binary -> refused!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "tampered_stub");
        const fs::path stubPath = fx.artifactsDir / fx.stubRelPath;
        auto bytes = readBytes(stubPath);
        assert(!bytes.empty());
        bytes[bytes.size() / 2] ^= 0x01u;
        writeBytes(stubPath, bytes);

        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        assert(!res.ok);
        assert(res.error.find("stub") != std::string::npos);
        fs::remove_all(fx.root);
        std::cout << "[PASS] NC-B1-2 tampered stub refused\n";
    }

    // 4. Unknown stub_format (2) -> refused with upgrade message!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "stub_fmt2");
        const fs::path vcPath = fx.artifactsDir / fx.viewModule / "view.cbor";
        auto dec = logos::sdk::cbor::decode(readBytes(vcPath));
        assert(dec && dec->is(Kind::Map));
        std::vector<Entry> entries;
        for (const auto& e : dec->entries()) {
            if (e.key.is(Kind::Text) && e.key.text_view() == "stub_format") {
                entries.push_back(Entry{Value::text("stub_format"), Value::uint(2u)});
            } else {
                entries.push_back(e);
            }
        }
        writeBytes(vcPath, logos::sdk::cbor::encode(Value::map(std::move(entries))));
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        assert(!res.ok);
        assert(res.error.find("newer version of Logos Basecamp") != std::string::npos);
        fs::remove_all(fx.root);
        std::cout << "[PASS] unknown stub_format=2 refused with upgrade hint\n";
    }

    // 5. NC-B1-3a: `.qmlc` precompiled file inside view resource folder -> refused!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "qmlc_planted");
        writeBytes(fx.artifactsDir / fx.viewModule / "evil.qmlc", {0x00, 0x01, 0x02});
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        assert(!res.ok);
        fs::remove_all(fx.root);
        std::cout << "[PASS] NC-B1-3a planted .qmlc refused\n";
    }

    // 6. NC-B1-3b: non-ASCII `qmldir` (`plugin\u00a0evil`) -> refused!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "qmldir_nonascii");
        const std::string badQmldir = "plugin\xC2\xA0" "evil\n";
        writeBytes(fx.artifactsDir / fx.viewModule / "qmldir",
                   std::vector<std::uint8_t>(badQmldir.begin(), badQmldir.end()));
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        assert(!res.ok);
        fs::remove_all(fx.root);
        std::cout << "[PASS] NC-B1-3b non-ASCII qmldir refused\n";
    }

    // 7. NC-B1-3c: symlink inside view resource folder -> refused!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "symlink_planted");
        const fs::path link = fx.artifactsDir / fx.viewModule / "escape.qml";
#if defined(_WIN32)
        // A junction: it needs no right, and the C++ library makes no link on Windows.
        const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + fx.root.wstring() + L"\" >nul";
        assert(::_wsystem(command.c_str()) == 0);
#else
        fs::create_symlink("/etc/hosts", link);
#endif
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, opts);
        assert(!res.ok);
        fs::remove(link);   // first: remove_all could go through a junction
        fs::remove_all(fx.root);
        std::cout << "[PASS] NC-B1-3c planted symlink refused\n";
    }

    // 8. NC-B1-3d: `qt_view.config` with `default_artifact` -> refused (`SPEC CONFIG l.134`)!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "cfg_default");
        auto mDec = logos::sdk::cbor::decode(readBytes(fx.recordDir / "manifest.cbor"));
        assert(mDec && mDec->is(Kind::Map));
        std::vector<Entry> topEntries;
        for (const auto& e : mDec->entries()) {
            if (e.key.is(Kind::Text) && e.key.text_view() == "modules") {
                std::vector<Value> newMods;
                for (const auto& m : e.value.items()) {
                    std::vector<Entry> mEntries;
                    for (const auto& me : m.entries()) {
                        if (me.key.is(Kind::Text) && me.key.text_view() == "configuration") {
                            std::vector<Entry> cEntries = me.value.entries();
                            cEntries.push_back(Entry{Value::text("default_artifact"), Value::text("evil.cbor")});
                            mEntries.push_back(Entry{me.key, Value::map(std::move(cEntries))});
                        } else {
                            mEntries.push_back(me);
                        }
                    }
                    newMods.push_back(Value::map(std::move(mEntries)));
                }
                topEntries.push_back(Entry{e.key, Value::array(std::move(newMods))});
            } else {
                topEntries.push_back(e);
            }
        }
        const auto newManifest = logos::sdk::cbor::encode(Value::map(std::move(topEntries)));
        writeBytes(fx.recordDir / "manifest.cbor", newManifest);
        const auto newRoot = logos::installer::hash::blake3_256(
            std::span<const std::uint8_t>(newManifest.data(), newManifest.size()));
        Value newRec = Value::map({
            Entry{Value::text("artifacts"), *mDec->find("variants")->items()[0].find("artifacts")},
            Entry{Value::text("identity"),
                  Value::map({
                      Entry{Value::text("package"), Value::text(fx.packageName)},
                      Entry{Value::text("version"), Value::text(fx.packageVersion)},
                  })},
            Entry{Value::text("manifest_commitment"),
                  Value::map({
                      Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
                      Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
                      Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
                      Entry{Value::text("value_root"),
                            Value::bytes(std::vector<std::uint8_t>(newRoot.begin(), newRoot.end()))},
                  })},
        });
        writeBytes(fx.recordDir / "record.cbor", logos::sdk::cbor::encode(newRec));

        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, newRoot, opts);
        assert(!res.ok);
        assert(res.error.find("default_artifact") != std::string::npos);
        fs::remove_all(fx.root);
        std::cout << "[PASS] NC-B1-3d qt_view.config default_artifact refused\n";
    }

    // 8b. [B1A-R7] Zero-initialized ViewPackageVerifyOptions MUST fail closed!
    {
        auto fx = buildPmFixtureFromStage(stageDir, "zero_opts");
        logos::lcn::ViewPackageVerifyOptions zeroOpts;
        const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
            fx.pmStateDir.string(), fx.packageName, fx.packageVersion, fx.manifestRoot, zeroOpts);
        assert(!res.ok);
        assert(res.error.find("non-zero") != std::string::npos);
        fs::remove_all(fx.root);
        std::cout << "[PASS] B1A-R7 zero-initialized qt_view.config roots fail closed\n";
    }

    // 8c. [B1A-R7] Missing schema_subtree_root, non-array implements, and non-bool live_reconfiguration MUST fail closed!
    {
        auto rewriteAndVerify = [&](const char* tag, auto mutateMod) {
            auto fx = buildPmFixtureFromStage(stageDir, tag);
            auto mDec = logos::sdk::cbor::decode(readBytes(fx.recordDir / "manifest.cbor"));
            assert(mDec && mDec->is(Kind::Map));
            std::vector<Entry> topEntries;
            for (const auto& e : mDec->entries()) {
                if (e.key.is(Kind::Text) && e.key.text_view() == "modules") {
                    std::vector<Value> newMods;
                    for (const auto& m : e.value.items()) {
                        newMods.push_back(mutateMod(m));
                    }
                    topEntries.push_back(Entry{e.key, Value::array(std::move(newMods))});
                } else {
                    topEntries.push_back(e);
                }
            }
            const auto newManifest = logos::sdk::cbor::encode(Value::map(std::move(topEntries)));
            writeBytes(fx.recordDir / "manifest.cbor", newManifest);
            const auto newRoot = logos::installer::hash::blake3_256(
                std::span<const std::uint8_t>(newManifest.data(), newManifest.size()));
            Value newRec = Value::map({
                Entry{Value::text("artifacts"), *mDec->find("variants")->items()[0].find("artifacts")},
                Entry{Value::text("identity"),
                      Value::map({
                          Entry{Value::text("package"), Value::text(fx.packageName)},
                          Entry{Value::text("version"), Value::text(fx.packageVersion)},
                      })},
                Entry{Value::text("manifest_commitment"),
                      Value::map({
                          Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
                          Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
                          Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
                          Entry{Value::text("value_root"),
                                Value::bytes(std::vector<std::uint8_t>(newRoot.begin(), newRoot.end()))},
                      })},
            });
            writeBytes(fx.recordDir / "record.cbor", logos::sdk::cbor::encode(newRec));
            const auto res = logos::lcn::ViewPackageVerifier::verifyInstalledPackage(
                fx.pmStateDir.string(), fx.packageName, fx.packageVersion, newRoot, opts);
            fs::remove_all(fx.root);
            return res;
        };

        // Wrong 5th key / bad schema_subtree_root when 5-key commitment is provided
        {
            const auto res = rewriteAndVerify("bad_subtree", [](const Value& m) {
                std::vector<Entry> meOut;
                for (const auto& me : m.entries()) {
                    if (me.key.is(Kind::Text) && me.key.text_view() == "configuration") {
                        std::vector<Entry> cfgOut;
                        for (const auto& ce : me.value.entries()) {
                            if (ce.key.is(Kind::Text) && ce.key.text_view() == "schema_commitment") {
                                std::vector<Entry> scOut;
                                for (const auto& se : ce.value.entries()) {
                                    if (se.key.is(Kind::Text) && se.key.text_view() == "schema_subtree_root") continue;
                                    scOut.push_back(se);
                                }
                                scOut.push_back(Entry{Value::text("schema_subtree_root"),
                                                      Value::bytes(std::vector<std::uint8_t>(32u, 0xEEu))});
                                cfgOut.push_back(Entry{ce.key, Value::map(std::move(scOut))});
                            } else {
                                cfgOut.push_back(ce);
                            }
                        }
                        meOut.push_back(Entry{me.key, Value::map(std::move(cfgOut))});
                    } else {
                        meOut.push_back(me);
                    }
                }
                return Value::map(std::move(meOut));
            });
            assert(!res.ok && res.error.find("schema_subtree_root") != std::string::npos);
        }

        // Unknown 5th key in schema_commitment
        {
            const auto res = rewriteAndVerify("unknown_sc_key", [](const Value& m) {
                std::vector<Entry> meOut;
                for (const auto& me : m.entries()) {
                    if (me.key.is(Kind::Text) && me.key.text_view() == "configuration") {
                        std::vector<Entry> cfgOut;
                        for (const auto& ce : me.value.entries()) {
                            if (ce.key.is(Kind::Text) && ce.key.text_view() == "schema_commitment") {
                                std::vector<Entry> scOut;
                                for (const auto& se : ce.value.entries()) {
                                    if (se.key.is(Kind::Text) && se.key.text_view() == "schema_subtree_root") continue;
                                    scOut.push_back(se);
                                }
                                scOut.push_back(Entry{Value::text("extra_evil_key"), Value::uint(1u)});
                                cfgOut.push_back(Entry{ce.key, Value::map(std::move(scOut))});
                            } else {
                                cfgOut.push_back(ce);
                            }
                        }
                        meOut.push_back(Entry{me.key, Value::map(std::move(cfgOut))});
                    } else {
                        meOut.push_back(me);
                    }
                }
                return Value::map(std::move(meOut));
            });
            assert(!res.ok);
        }
        // Non-array implements (scalar text)
        {
            const auto res = rewriteAndVerify("scalar_impl", [](const Value& m) {
                auto meOut = m.entries();
                meOut.push_back(Entry{Value::text("implements"), Value::text("sneaky")});
                return Value::map(std::move(meOut));
            });
            assert(!res.ok && res.error.find("implements") != std::string::npos);
        }
        // Non-bool live_reconfiguration (uint 1)
        {
            const auto res = rewriteAndVerify("nonbool_live", [](const Value& m) {
                std::vector<Entry> meOut;
                for (const auto& me : m.entries()) {
                    if (me.key.is(Kind::Text) && me.key.text_view() == "configuration") {
                        auto cfgOut = me.value.entries();
                        cfgOut.push_back(Entry{Value::text("live_reconfiguration"), Value::uint(1u)});
                        meOut.push_back(Entry{me.key, Value::map(std::move(cfgOut))});
                    } else {
                        meOut.push_back(me);
                    }
                }
                return Value::map(std::move(meOut));
            });
            assert(!res.ok && res.error.find("live_reconfiguration") != std::string::npos);
        }
        std::cout << "[PASS] B1A-R7 strict schema_subtree_root, implements, live_reconfiguration checks\n";
    }

    // 9. StoreOrder integration: failed pre-write verifier MUST perform ZERO protected writes!
    {
        logos::lcn::StoreOps ops;
        int protectedWrites = 0;
        int verifyCalled = 0;
        bool removed = false;
        const QByteArray root32(32, '\x42');
        const QString rootHex = QString::fromLatin1(root32.toHex());
        const QJsonObject fakeRec{
            {QStringLiteral("identity"),
             QJsonObject{
                 {QStringLiteral("package"), QStringLiteral("b1_probe_app")},
                 {QStringLiteral("version"), QStringLiteral("1.0.0")},
             }},
            {QStringLiteral("manifest_commitment"),
             QJsonObject{
                 {QStringLiteral("commitment_model"), QStringLiteral("logos.commitment-model.2026-10")},
                 {QStringLiteral("hash_profile"), QStringLiteral("logos.hash-profile.2026-08.choice-index")},
                 {QStringLiteral("hash_suite"), QStringLiteral("logos.hash-suite.blake3-256")},
                 {QStringLiteral("value_root"), rootHex},
             }},
        };

        ops.installedVersions = [&](const QString&, QString*) { return std::optional<QStringList>(QStringList{}); };
        ops.install = [&](const QString&, const QString&, const std::optional<logos::lcn::PackageSource>&, QString*) {
            return std::optional<QJsonObject>(fakeRec);
        };
        ops.installedRecord = [&](const QString&, const QString&, QString*) {
            return std::optional<QJsonObject>(QJsonObject{});
        };
        ops.verifyViewPackage = [&](const QString&, const QString&, const QByteArray&, QString* err) {
            ++verifyCalled;
            if (err) *err = QStringLiteral("tampered stub");
            return false;
        };
        ops.remove = [&](const QString&, const QString&, QString*) {
            removed = true;
            return true;
        };
        ops.module = [&](const QJsonObject&, QString*) {
            return std::optional<QString>(QStringLiteral("b1_probe_view"));
        };
        ops.hasInstance = [&](const QString&, QString*) { return std::optional<bool>(false); };
        ops.setPin = [&](const QString&, const QString&, const QString&, const QByteArray&, QString*) {
            ++protectedWrites;
            return true;
        };
        ops.configureInstall = [&](const QString&, const QString&, QString*) {
            ++protectedWrites;
            return true;
        };
        ops.create = [&](const QString&, const QString&, QString*) {
            ++protectedWrites;
            return std::optional<QString>(QStringLiteral("inst-1"));
        };

        logos::lcn::InstallPlan plan;
        plan.package = QStringLiteral("b1_probe_app");
        plan.version = QStringLiteral("1.0.0");
        plan.requestKey = QStringLiteral("rk-1");
        plan.approved.model = QStringLiteral("logos.commitment-model.2026-10");
        plan.approved.profile = QStringLiteral("logos.hash-profile.2026-08.choice-index");
        plan.approved.suite = QStringLiteral("logos.hash-suite.blake3-256");
        plan.approved.valueRoot = root32;

        const auto res = logos::lcn::runApprovedInstall(ops, plan);
        assert(!res.ok);
        assert(verifyCalled == 1);
        assert(protectedWrites == 0);
        assert(removed);
        std::cout << "[PASS] StoreOrder zero protected writes on pre-write verify failure\n";
    }

    std::cout << "tst_view_verifier: ALL PASSED\n";
    return 0;
}
