#pragma once

// The shell's client of `lcn_call.sock`, the CLI module's socket (logosd DAEMON.md §7a; wire
// `logos-core-nim.cli.v1`, logosd `logos_daemon/cli/cli.cddl`). The shell is the launcher here, as
// `logosctl` is in a terminal: it passes a stdout and a stderr pipe as SCM_RIGHTS on the request's
// first byte, names one command, and reads the JSON envelope `lcn_call` writes to the stdout pipe
// itself. Nothing that authenticates crosses the socket: no binding, ticket or Runtime descriptor,
// and the shell never sees a route. The Module Inspector, describe, grant revocation and package
// removal go this way ([G967 on]; tier5-plans/basecamp-per-app-plan.md §2.6).

#include <logos/sdk/cbor.hpp>

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace logos::lcn {

inline constexpr const char* kCliProtocol = "logos-core-nim.cli.v1";
inline constexpr const char* kCliSocketName = "lcn_call.sock";
inline constexpr const char* kCliInstance = "lcn_call";
inline constexpr std::size_t kCliMaxFrameBytes = 16u * 1024u * 1024u;
inline constexpr qsizetype kCliMaxOutputBytes = 32 * 1024 * 1024;

// One decoded `lcn.cli_reply`.
struct CliReply {
    QString status;  // "accepted" | "done" | "refused"
    int exit = -1;   // done
    QString reason;  // refused: "protocol" | "too-large" | "busy" | "closing"
    QString message; // refused
};

// The outcome of one command.
struct LcnCallResult {
    bool transportOk = false;   // a `done` arrived
    int exit = -1;              // its exit status (0 is success; G349's codes otherwise)
    QString refusedReason;      // set when lcn_call refused the command
    QString error;              // what went wrong on this side, or the refusal's message
    QByteArray stdoutBytes;
    QByteArray stderrBytes;
    QJsonObject envelope;       // stdout's JSON envelope, when it was one object

    bool ok() const { return transportOk && exit == 0; }
    QJsonValue result() const { return envelope.value(QStringLiteral("result")); }
    // The envelope's `code`/`message`, else stderr, else `error`: what to show a user.
    QString failureText() const;
};

// ── Pure codec (unit-tested without sockets) ────────────────────────────────

// The CBOR body of `lcn.cli_message` with output "json", fds [stdout, stderr, file × fileCount].
std::vector<std::uint8_t> encodeCliMessage(const logos::sdk::cbor::Value& command, std::uint32_t deadlineMs,
                                           std::size_t fileCount = 0);
std::optional<CliReply> decodeCliReply(std::span<const std::uint8_t> body, QString* errorOut = nullptr);
// The one JSON object stdout holds (the last object line when lcn_call wrote notices first).
std::optional<QJsonObject> parseCliEnvelope(const QByteArray& stdoutBytes);

// Commands (lcn.cli_command). A provider names the module, and the instance when given.
logos::sdk::cbor::Value cliProvider(const QString& module, const QString& instance = {});
logos::sdk::cbor::Value cliDescribeCommand(const QString& module, const QString& instance = {});
// `json` is the whole request as one JSON object (lcn_call types each value from the method's
// request rule: integers in decimal, byte strings as hex).
logos::sdk::cbor::Value cliCallCommand(const QString& module, const QString& instance, const QString& method,
                                       const QJsonObject& request);
logos::sdk::cbor::Value cliGrantRevokeCommand(const QString& grantId);
logos::sdk::cbor::Value cliGrantIssueCommand(
    const QString& targetInstance,
    const std::array<std::uint8_t, 32>& contractRoot,
    const QStringList& actions,
    const QStringList& providers = {},
    const std::vector<std::array<std::uint8_t, 32>>& methodRoots = {});
logos::sdk::cbor::Value cliPackageCommand(const QString& action, const QString& package = {},
                                          const QString& version = {});

// A QVariantMap-shaped value as lcn_call's JSON request: byte arrays as lower-case hex, numbers as
// JSON numbers, maps and lists recursively.
QJsonObject variantMapToCliJson(const QVariantMap& map);

// ── The client ──────────────────────────────────────────────────────────────

class LcnCallClient {
public:
    // Brings `lcn_call` up when its socket is absent or refuses (the launcher's activation,
    // DAEMON.md §7a): the owner supplies it, through the logosctl instance. True once the caller
    // should try the socket again.
    using Activator = std::function<bool(int timeoutMs, QString* errorOut)>;

    LcnCallClient() = default;
    explicit LcnCallClient(QString socketPath) : m_socketPath(std::move(socketPath)) {}

    // Any thread, as DaemonCtlClient's.
    void setSocketPath(QString path) {
        std::lock_guard<std::mutex> lock(m_pathMu);
        m_socketPath = std::move(path);
    }
    QString socketPath() const {
        std::lock_guard<std::mutex> lock(m_pathMu);
        return m_socketPath;
    }
    void setActivator(Activator activator) { m_activator = std::move(activator); }

    // Runs one command and waits up to `timeoutMs` for its end; past that it shuts its write side
    // (lcn_call's cancel) and reports the timeout. One that lcn_call has no worker for is sent again, by the rule of askWhenFree().
    LcnCallResult run(const logos::sdk::cbor::Value& command, int timeoutMs = 20000) const;

private:
    LcnCallResult runWhenItIsUp(const logos::sdk::cbor::Value& command, int timeoutMs) const;
    LcnCallResult runOnce(const logos::sdk::cbor::Value& command, int timeoutMs, bool* connectFailed) const;

    mutable std::mutex m_pathMu;
    QString m_socketPath;
    Activator m_activator;
};

}  // namespace logos::lcn
