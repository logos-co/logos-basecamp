// srcdeps: lcn/GrantBuilder.cpp

#include "../app/lcn/GrantBuilder.h"

#include <QtTest>

using namespace logos::lcn;
using namespace logos::sdk;

class GrantBuilderTest : public QObject {
    Q_OBJECT
private slots:
    void grantACombinesModuleExecutionAndPermissionsInOneGrant()
    {
        GrantASpec spec;
        spec.consumer = {"rt-1", "basecamp_bridge"};
        spec.target = {"rt-1", "storage_ui_backend"};
        spec.runtime_instance_id = "rt-1";
        spec.module_name = "storage_ui_backend";
        spec.instance_id = "storage_ui_backend";
        spec.modes = {"local-transport"};
        spec.placements = {"sandbox"};
        spec.package_name = "storage_ui";
        spec.package_version = "1.0.0";
        spec.permissions = {
            GrantBuilder::makeNetPermission("net-outbound", {"tcp"}, "public", {443}),
            GrantBuilder::makeFsPermission("fs-read", {"/data/public"}),
        };

        const cbor::Value req = GrantBuilder::buildGrantA(spec);
        QVERIFY(req.is(cbor::Kind::Map));
        const auto* scopes = req.find("scopes");
        QVERIFY(scopes != nullptr && scopes->is(cbor::Kind::Array));
        // [G207]: 1 module-execution scope + 2 permission scopes in ONE grant, strictly canonical!
        QCOMPARE(scopes->items().size(), std::size_t(3));
        QVERIFY(GrantBuilder::isCanonicalSet(scopes->items()));

        // Verify [BC-C5] placement and package@version binding inside module-execution scope
        bool foundExec = false;
        for (const auto& s : scopes->items()) {
            const auto* kind = s.find("kind");
            if (kind && kind->is(cbor::Kind::Text) && kind->text_view() == "module-execution") {
                foundExec = true;
                QVERIFY(s.find("placements") != nullptr);
                QVERIFY(s.find("package") != nullptr);
            }
        }
        QVERIFY(foundExec);
    }

    void grantCDiscoverOmitsProvidersPerI148()
    {
        DependencyGrantSpec spec;
        spec.consumer = {"rt-1", "basecamp_bridge"};
        spec.target = {"rt-1", "delivery_demo_backend"};
        spec.contract_root.fill(0x33);
        spec.providers.push_back(ProviderAddress{"rt-1", "delivery_module", "prov-1"});

        const cbor::Value req = GrantBuilder::buildGrantC(spec);
        const auto* scopes = req.find("scopes");
        QVERIFY(scopes != nullptr && scopes->is(cbor::Kind::Array));
        QCOMPARE(scopes->items().size(), std::size_t(2));
        QVERIFY(GrantBuilder::isCanonicalSet(scopes->items()));

        bool sawDiscoverWithoutProviders = false;
        bool sawActionScopeWithProviders = false;
        for (const auto& s : scopes->items()) {
            const auto* actions = s.find("actions");
            QVERIFY(actions != nullptr && actions->is(cbor::Kind::Array));
            bool hasDiscover = false;
            for (const auto& a : actions->items()) {
                if (a.is(cbor::Kind::Text) && a.text_view() == "discover")
                    hasDiscover = true;
            }
            if (hasDiscover) {
                QCOMPARE(actions->items().size(), std::size_t(1));
                QVERIFY2(s.find("providers") == nullptr,
                         "[I148] discover scope MUST NOT include providers");
                sawDiscoverWithoutProviders = true;
            } else {
                QVERIFY(s.find("providers") != nullptr);
                sawActionScopeWithProviders = true;
            }
        }
        QVERIFY(sawDiscoverWithoutProviders);
        QVERIFY(sawActionScopeWithProviders);
    }

    void uninstallTeardownFollowsNormativeOrder()
    {
        const auto steps = GrantBuilder::planUninstallTeardown(
            "storage_ui_backend", "storage_ui_backend", "storage_ui", "1.0.0",
            {"grant-1", "grant-2"});
        QCOMPARE(steps.size(), std::size_t(7));
        QCOMPARE(steps[0].kind, UninstallTeardownStep::Kind::StopModule);
        QCOMPARE(steps[1].kind, UninstallTeardownStep::Kind::RetireModule);
        QCOMPARE(steps[2].kind, UninstallTeardownStep::Kind::RevokeGrant);
        QCOMPARE(steps[3].kind, UninstallTeardownStep::Kind::RevokeGrant);
        QCOMPARE(steps[4].kind, UninstallTeardownStep::Kind::RevokeAutoGrants);
        QCOMPARE(steps[5].kind, UninstallTeardownStep::Kind::ClearPackagePin);
        QCOMPARE(steps[6].kind, UninstallTeardownStep::Kind::RemovePackage);
    }
};

QTEST_GUILESS_MAIN(GrantBuilderTest)
#include "grant_builder_test.moc"
