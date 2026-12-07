// srcdeps: lcn/DaemonCtlClient.cpp lcn/DaemonBridgeClient.cpp lcn/SensitivePrompt.cpp utils/BasecampAppMeta.cpp

#include "../app/lcn/DaemonBridgeClient.h"
#include "../app/lcn/DaemonCtlClient.h"
#include "../app/lcn/SensitivePrompt.h"
#include "../app/utils/BasecampAppMeta.h"

#include <logos/qt/app_route_session.hpp>
#include <logos/sdk/cbor.hpp>

#include <QtTest>

using namespace logos::lcn;
using namespace logos::sdk;

namespace {

class RecordingRouteSession final : public logos::qt::IAppRouteSession {
public:
    bool lastSensitive = false;
    std::string lastMethod;
    std::vector<std::uint8_t> lastParams;

    std::uint64_t submitCall(std::string_view method,
                             std::span<const std::uint8_t> params_cbor,
                             CallCallback on_complete,
                             ScopedEventCallback = {},
                             std::uint64_t = 0,
                             bool sensitive = false) override
    {
        lastMethod.assign(method);
        lastParams.assign(params_cbor.begin(), params_cbor.end());
        lastSensitive = sensitive;
        if (on_complete) {
            logos::qt::CallResult r;
            r.code = 0;
            r.payload_cbor = {0xa0};
            r.sensitive = sensitive;
            on_complete(std::move(r));
        }
        return 1;
    }

    void cancelCall(std::uint64_t) override {}
    std::uint64_t subscribe(std::string_view, EventCallback) override { return 0; }
    void unsubscribe(std::uint64_t) override {}
    void setSessionEndedCallback(SessionEndedCallback) override {}
    void close() override {}
    bool isOpen() const override { return true; }
};

}  // namespace

class DaemonWireTest : public QObject {
    Q_OBJECT
private slots:
    void ctlFrameLengthRoundTrip()
    {
        const std::vector<std::uint8_t> payload = {0xa1, 0x62, 'o', 'p', 0x62, 'r', 'c'};
        const auto framed = encodeFramedMessage(payload);
        QCOMPARE(framed.size(), payload.size() + 4);
        const auto len = decodeFrameLength(std::span<const std::uint8_t>(framed.data(), 4));
        QVERIFY(len.has_value());
        QCOMPARE(*len, std::uint32_t(payload.size()));
    }

    void decodeCtlReplyHandlesOkAndError()
    {
        const cbor::Value okMap = cbor::Value::map({
            cbor::Entry{cbor::Value::text("outcome"), cbor::Value::map({
                cbor::Entry{cbor::Value::text("result"), cbor::Value::bytes({0xa0})},
                cbor::Entry{cbor::Value::text("status"), cbor::Value::text("ok")},
            })},
            cbor::Entry{cbor::Value::text("protocol"), cbor::Value::text(kCtlProtocol)},
        });
        const auto okBytes = cbor::encode(okMap);
        const CtlReply r = decodeCtlReply(okBytes);
        QVERIFY2(r.ok, r.error_message.c_str());
        QVERIFY(!r.is_refused);
        QCOMPARE(r.result_cbor, std::vector<std::uint8_t>({0xa0}));

        const cbor::Value errMap = cbor::Value::map({
            cbor::Entry{cbor::Value::text("outcome"), cbor::Value::map({
                cbor::Entry{cbor::Value::text("message"), cbor::Value::text("denied")},
                cbor::Entry{cbor::Value::text("reason"), cbor::Value::text("unauthorized")},
                cbor::Entry{cbor::Value::text("status"), cbor::Value::text("refused")},
            })},
            cbor::Entry{cbor::Value::text("protocol"), cbor::Value::text(kCtlProtocol)},
        });
        const auto errBytes = cbor::encode(errMap);
        const CtlReply re = decodeCtlReply(errBytes);
        QVERIFY(!re.ok);
        QVERIFY(re.is_refused);
        QCOMPARE(re.error_reason, std::string("unauthorized"));
        QCOMPARE(re.error_message, std::string("denied"));
    }

    void bridgeServerFrameDecodeRoundTrip()
    {
        const cbor::Value msg = cbor::Value::map({
            cbor::Entry{cbor::Value::text("code"), cbor::Value::uint(0)},
            cbor::Entry{cbor::Value::text("ev"), cbor::Value::text("call_complete")},
            cbor::Entry{cbor::Value::text("payload_cbor"), cbor::Value::bytes({0xa0})},
            cbor::Entry{cbor::Value::text("req_id"), cbor::Value::uint(7)},
            cbor::Entry{cbor::Value::text("sensitive"), cbor::Value::boolean(true)},
        });
        const auto encoded = encodeBridgeClientFrame(msg);
        QVERIFY(!encoded.empty());
        std::string serr;
        const auto decoded = decodeBridgeServerFrame(encoded, &serr);
        QVERIFY2(decoded.has_value(), serr.c_str());
        QCOMPARE(decoded->ev, std::string("call_complete"));
        QCOMPARE(decoded->req_id, std::uint64_t(7));
        QCOMPARE(decoded->code, std::uint8_t(0));
        QVERIFY(decoded->sensitive);
        QCOMPARE(decoded->payload_cbor, std::vector<std::uint8_t>({0xa0}));
    }

    void sensitivePromptSubmitsWithSensitiveFlagAndWipesSecret()
    {
        auto session = std::make_shared<RecordingRouteSession>();
        SensitivePrompt::Request req;
        req.fieldName = QStringLiteral("passphrase");
        req.targetMethod = QStringLiteral("unlock_keystore");
        req.extraFields.insert(QStringLiteral("account"), QStringLiteral("default"));

        QByteArray secret("super-secret-passphrase-42");
        bool callbackOk = false;
        const bool sent = SensitivePrompt::submitSecretAndWipe(
            session, req, secret,
            [&](bool ok, const QString&) { callbackOk = ok; });

        QVERIFY(sent);
        QVERIFY(callbackOk);
        QVERIFY(secret.isEmpty());
        QVERIFY(session->lastSensitive);
        QCOMPARE(session->lastMethod, std::string("unlock_keystore"));
        const auto decoded = cbor::decode(session->lastParams);
        QVERIFY(decoded.has_value());
        QVERIFY(decoded->is(cbor::Kind::Map));
        QVERIFY(decoded->find("passphrase") != nullptr);
    }

    void basecampAppMetaParsesCanonicalCbor()
    {
        const cbor::Value metaMap = cbor::Value::map({
            cbor::Entry{cbor::Value::text("backend_module"), cbor::Value::text("storage_ui_backend")},
            cbor::Entry{cbor::Value::text("category"), cbor::Value::text("storage")},
            cbor::Entry{cbor::Value::text("description"), cbor::Value::text("Storage manager")},
            cbor::Entry{cbor::Value::text("display_name"), cbor::Value::text("Storage")},
            cbor::Entry{cbor::Value::text("icon"), cbor::Value::text("ui/icon.png")},
            cbor::Entry{cbor::Value::text("main_qml"), cbor::Value::text("ui/Main.qml")},
            cbor::Entry{cbor::Value::text("schema"), cbor::Value::text("lcn.basecamp_app_meta.v1")},
        });
        const auto encoded = cbor::encode(metaMap);
        QString err;
        const auto parsed = BasecampAppMeta::parseCbor(encoded, &err);
        QVERIFY2(parsed.has_value(), qUtf8Printable(err));
        QCOMPARE(parsed->displayName, QStringLiteral("Storage"));
        QCOMPARE(parsed->backendModule, QStringLiteral("storage_ui_backend"));
        QCOMPARE(parsed->mainQml, QStringLiteral("ui/Main.qml"));
    }
};

QTEST_GUILESS_MAIN(DaemonWireTest)
#include "daemon_wire_test.moc"
