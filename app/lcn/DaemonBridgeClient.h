#pragma once

#include <logos/qt/app_route_session.hpp>
#include <logos/sdk/cbor.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace logos::lcn {

inline constexpr std::string_view kUiBridgeProtocol = "logos-core-nim.ui-bridge.v1";
inline constexpr std::size_t kMaxUiBridgeFrameBytes = 16 * 1024 * 1024;  // 16 MiB (ui_bridge.cddl)

struct OpenSessionSpec {
    std::string app_id;
    std::string target_module;
    std::optional<std::string> target_instance;
    std::optional<std::string> target_provider;
    std::array<std::uint8_t, 32> expected_contract_root{};
    std::optional<std::vector<std::uint8_t>> schema_cbor;
    std::optional<std::vector<std::string>> allowed_methods;
    std::optional<std::vector<std::string>> allowed_events;
};

struct BridgeAdminResult {
    bool ok = false;
    std::uint8_t code = 0;
    std::string message;
    std::vector<std::uint8_t> payload_cbor;
    std::vector<std::uint8_t> detail_cbor;
};

// Decoded server frame arm for pure wire unit testing & multiplexed dispatch.
struct DecodedServerMsg {
    std::string ev;
    std::uint64_t req_id = 0;
    std::uint64_t session_id = 0;
    std::uint64_t sub_id = 0;
    std::uint8_t code = 0;
    std::string event_name;
    std::string message;
    std::vector<std::uint8_t> payload_cbor;
    std::vector<std::uint8_t> detail_cbor;
    bool sensitive = false;
};

// Pure deterministic-CBOR wire helpers (unit-tested without live sockets).
std::vector<std::uint8_t> encodeBridgeClientFrame(const logos::sdk::cbor::Value& msgMap);
std::optional<DecodedServerMsg> decodeBridgeServerFrame(std::span<const std::uint8_t> cborBytes,
                                                        std::string* errorOut = nullptr);

// Multiplexed `logos-core-nim.ui-bridge.v1` client talking to `basecamp.sock`
// (and optional `basecamp-inspector.sock` for shell Module Inspector attribution
// per [BC-C2]).
//
// Security invariants:
// - [BC-C1] Verifies peer UID (SO_PEERCRED / LOCAL_PEERCRED) before sending any byte.
//   Route tickets and raw handles never cross the socket; only uint64 IDs do.
// - [BC-C2] Keeps app-session connections strictly separate from shell admin_op
//   connections, and supports a dedicated inspector socket.
// - [BC-C10] Immediately wipes outbound wire frame buffers and inbound `_sensitive`
//   payload buffers using `logos::sdk::wipe`.
class DaemonBridgeClient : public std::enable_shared_from_this<DaemonBridgeClient> {
public:
    explicit DaemonBridgeClient(std::string socketPath = {},
                                std::string inspectorSocketPath = {});
    ~DaemonBridgeClient();

    DaemonBridgeClient(const DaemonBridgeClient&) = delete;
    DaemonBridgeClient& operator=(const DaemonBridgeClient&) = delete;

    void setSocketPaths(std::string bridgeSocketPath, std::string inspectorSocketPath = {});
    const std::string& socketPath() const noexcept { return bridge_socket_path_; }
    const std::string& inspectorSocketPath() const noexcept { return inspector_socket_path_; }

    bool connectAppChannel(std::string* errorOut = nullptr, int timeoutMs = 5000);
    void disconnect();
    bool isAppChannelConnected() const noexcept;

    // Opens a 1:1 app view route session (`[BC-C2]`) returning an `IAppRouteSession`
    // directly usable by `LogosQmlBridge` v2 / `DynamicReplica` / `CborListModel`.
    std::shared_ptr<logos::qt::IAppRouteSession> openAppSession(
        const OpenSessionSpec& spec,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000);

    // Opens an operator inspector route session over `basecamp-inspector.sock`
    // (falls back to `basecamp.sock` only if no separate inspector socket is configured).
    std::shared_ptr<logos::qt::IAppRouteSession> openInspectorSession(
        const OpenSessionSpec& spec,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000);

    // Executes a shell-only `admin_op` over a separate admin-role connection
    // (`target`: "runtime_control" or "capability_authority").
    BridgeAdminResult adminOp(std::string_view target,
                              std::string_view method,
                              std::span<const std::uint8_t> paramsCbor,
                              std::uint64_t timeoutMs = 15000) const;

    BridgeAdminResult adminOpValue(std::string_view target,
                                   std::string_view method,
                                   const logos::sdk::cbor::Value& paramsMap,
                                   std::uint64_t timeoutMs = 15000) const;

private:
    class Channel;
    class DaemonAppRouteSession;

    std::string bridge_socket_path_;
    std::string inspector_socket_path_;

    mutable std::mutex mu_;
    std::shared_ptr<Channel> app_channel_;
    std::shared_ptr<Channel> inspector_channel_;
};

}  // namespace logos::lcn
