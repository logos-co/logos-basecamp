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
            GrantBuilder::makeNetPermission("net-outbound", {"tcp"}, "any", {443}),
            GrantBuilder::makeFsPermission("fs-read", {"/data/public"}),
        };

        const cbor::Value req = GrantBuilder::buildGrantA(spec);
        QVERIFY(req.is(cbor::Kind::Map));
        // [P2-C1]: `consumer` and `target` must use `runtime_instance_id` / `module_instance_id`.
        const auto* consumer = req.find("consumer");
        QVERIFY(consumer != nullptr && consumer->is(cbor::Kind::Map));
        QVERIFY(consumer->find("runtime_instance_id") != nullptr);
        QVERIFY(consumer->find("module_instance_id") != nullptr);
        QVERIFY(consumer->find("runtime") == nullptr);
        QVERIFY(consumer->find("instance") == nullptr);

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
        spec.providers.push_back(ProviderAddress{"rt-1", "prov-1"});

        const cbor::Value req = GrantBuilder::buildGrantC(spec);
        const auto* scopes = req.find("scopes");
        QVERIFY(scopes != nullptr && scopes->is(cbor::Kind::Array));
        QCOMPARE(scopes->items().size(), std::size_t(2));
        QVERIFY(GrantBuilder::isCanonicalSet(scopes->items()));

        bool sawDiscoverWithoutProviders = false;
        bool sawActionScopeWithProviders = false;
        for (const auto& s : scopes->items()) {
            // [P2-C1]: schema_commitment must carry all 4 canonical fields.
            const auto* contract = s.find("contract");
            QVERIFY(contract != nullptr && contract->is(cbor::Kind::Map));
            QVERIFY(contract->find("commitment_model") != nullptr);
            QVERIFY(contract->find("hash_profile") != nullptr);
            QVERIFY(contract->find("hash_suite") != nullptr);
            QVERIFY(contract->find("schema_root") != nullptr);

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
                const auto* provs = s.find("providers");
                QVERIFY(provs != nullptr && provs->is(cbor::Kind::Array) && !provs->items().empty());
                // [P2-C1]: closed module_provider_address (provider + optional runtime_instance_id, NO instance)
                const auto& p0 = provs->items().front();
                QVERIFY(p0.find("provider") != nullptr);
                QVERIFY(p0.find("runtime_instance_id") != nullptr);
                QVERIFY(p0.find("instance") == nullptr);
                sawActionScopeWithProviders = true;
            }
        }
        QVERIFY(sawDiscoverWithoutProviders);
        QVERIFY(sawActionScopeWithProviders);
    }

    void permissionSettingsRequestsEncodeTargetAddressAndValidateNetScope()
    {
        const ModuleInstanceAddress target{"rt-1", "storage_ui_backend"};
        const cbor::Value getReq = GrantBuilder::buildGetPermissionSettingsRequest(target);
        const auto* t1 = getReq.find("target");
        QVERIFY(t1 != nullptr && t1->is(cbor::Kind::Map));
        QCOMPARE(QString::fromStdString(std::string(t1->find("runtime_instance_id")->text_view())),
                 QStringLiteral("rt-1"));
        QCOMPARE(QString::fromStdString(std::string(t1->find("module_instance_id")->text_view())),
                 QStringLiteral("storage_ui_backend"));

        const cbor::Value updReq = GrantBuilder::buildUpdatePermissionSettingsRequest(
            target, 7, {GrantBuilder::makeNetPermission("net-outbound", {"tcp"}, "invalid-scope", {443})});
        QVERIFY(updReq.find("instance") == nullptr);
        QVERIFY(updReq.find("target") != nullptr);
        QCOMPARE(updReq.find("expected_revision")->arg(), std::uint64_t(7));

        // Invalid scope must be omitted from constraints CBOR.
        const auto* perms = updReq.find("permissions");
        QVERIFY(perms != nullptr && perms->items().size() == 1);
        const auto* cBytes = perms->items().front().find("constraints");
        QVERIFY(cBytes != nullptr && cBytes->is(cbor::Kind::Bytes));
        auto decC = cbor::decode(cBytes->data());
        QVERIFY(decC.has_value() && decC->is(cbor::Kind::Map));
        QVERIFY(decC->find("scope") == nullptr);
    }

    void uninstallRevokesOnlyWhatLcnCallIssued()
    {
        const std::vector<GrantSummary> grants{
            {"g-cli", "active", "module", "lcn_call"},
            {"g-cli-revoked", "revoked", "module", "lcn_call"},
            {"g-auto", "active", "protected-policy", ""},  // logosd's, revoked by revoke-auto-grants
            {"g-other", "active", "module", "some_module"},  // lcn_call may not revoke it
            {"", "active", "module", "lcn_call"},
        };
        const auto ids = GrantBuilder::grantsIssuedByCli(grants, "lcn_call");
        QCOMPARE(ids.size(), std::size_t(1));
        QCOMPARE(ids.front(), std::string("g-cli"));
    }

    void uninstallTeardownFollowsNormativeOrder()
    {
        const auto steps = GrantBuilder::planUninstallTeardown(
            "storage_ui_backend", "storage_ui_backend", "storage_ui", "1.0.0",
            {"grant-1", "grant-2"});
        QCOMPARE(steps.size(), std::size_t(7));
        // Fable's order: the backend stops before anything moves; then [G975] logosd's, its
        // view-pair removal riding on revoke-auto-grants.
        QCOMPARE(steps[0].kind, UninstallTeardownStep::Kind::StopModule);
        QCOMPARE(steps[0].target, std::string("storage_ui_backend"));
        QCOMPARE(steps[1].kind, UninstallTeardownStep::Kind::RevokeAutoGrants);
        QCOMPARE(steps[1].extra, std::string("storage_ui"));
        QCOMPARE(steps[2].kind, UninstallTeardownStep::Kind::ClearPackagePin);
        QCOMPARE(steps[3].kind, UninstallTeardownStep::Kind::RetireModule);
        QCOMPARE(steps[4].kind, UninstallTeardownStep::Kind::RevokeGrant);
        QCOMPARE(steps[5].kind, UninstallTeardownStep::Kind::RevokeGrant);
        QCOMPARE(steps[6].kind, UninstallTeardownStep::Kind::RemovePackage);
    }
};

QTEST_GUILESS_MAIN(GrantBuilderTest)
#include "grant_builder_test.moc"
