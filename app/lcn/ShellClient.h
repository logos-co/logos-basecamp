#pragma once

// The shell's own connection to `basecamp_shell`, the shell's view instance ([G967 on];
// tier5-plans/basecamp-per-app-plan.md §2.4): one `shell` connection over
// `basecamp-shell.sock`, whose `ready` lists the instance's targets by name, in index order:
// `package_manager` (the Package Manager's read methods and its change event) and, when daemon-config
// names it, `intents` (the intents module's presenter methods). The shell calls nothing else this
// way; what the Capability Authority granted basecamp_shell is all it can reach.

#include <logos/qt/contract_desc.hpp>
#include <logos/qt/ui_view_client.hpp>

#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace logos::lcn {

inline constexpr const char* kShellTargetPackageManager = "package_manager";
inline constexpr const char* kShellTargetIntents = "intents";

class ShellClient {
public:
    // Brings basecamp_shell up when its socket is absent or refuses; true once the socket should
    // be tried again (the owner starts it through the logosctl instance).
    using Activator = std::function<bool(int timeoutMs, QString* errorOut)>;

    ShellClient() = default;
    explicit ShellClient(QString socketPath) : m_socketPath(std::move(socketPath)) {}
    ~ShellClient();
    ShellClient(const ShellClient&) = delete;
    ShellClient& operator=(const ShellClient&) = delete;

    void setSocketPath(QString path);
    QString socketPath() const;
    void setActivator(Activator activator);

    // Greets on an already connected descriptor's connection (`hello shell`) and keeps it, as a
    // connection made here would be: it must answer as basecamp_shell. For tests and for a descriptor
    // handed in.
    bool adoptConnection(std::shared_ptr<logos::qt::uiview::Connection> conn, int timeoutMs,
                         QString* errorOut = nullptr);

    // Connects and greets (`hello shell`) unless connected already.
    bool ensureConnected(int timeoutMs, QString* errorOut = nullptr);
    bool isConnected() const;
    void disconnect();

    QStringList targetNames() const;
    // Counts the connections made: a subscription made on an earlier one is gone.
    std::uint64_t connectionGeneration() const {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_generation;
    }
    std::optional<std::uint8_t> targetIndex(const QString& name) const;

    // The target's contract, when the shell has it (the intents target's is intents_module's own
    // description). A call to a method it marks sensitive, on its request or its response, goes
    // flagged `sensitive: true`, and the call's request and answer bytes are wiped (S6; QML surface
    // design §3.9, G1052). A target with no contract here flags nothing: logosd refuses an unflagged
    // call to a marked method, so a mark the shell does not know fails closed.
    void setTargetContract(const QString& target, std::shared_ptr<const logos::qt::ContractDescription> contract);
    // Whether `method` (its bare name, as `call` takes it) is marked on either side in `target`'s contract.
    bool isMarked(const QString& target, const QString& method) const;

    // One call to the named target, waiting up to `timeoutMs`. `params` is the request map
    // (deterministic CBOR through the schema-free codec); the answer is the response map.
    QVariantMap call(const QString& target, const QString& method, const QVariantMap& params,
                     int timeoutMs = 15000, QString* errorOut = nullptr);
    // A subscription to one of the named target's events; 0 on refusal.
    std::uint64_t subscribe(const QString& target, const QString& eventName,
                            logos::qt::IAppRouteSession::EventCallback onEvent, QString* errorOut = nullptr);
    void unsubscribe(std::uint64_t subId);

private:
    std::shared_ptr<logos::qt::uiview::Connection> connection() const;
    bool connectOnce(int timeoutMs, QString* errorOut);

    mutable std::mutex m_mu;
    QString m_socketPath;
    Activator m_activator;
    std::shared_ptr<logos::qt::uiview::Connection> m_conn;
    std::map<QString, std::shared_ptr<const logos::qt::ContractDescription>> m_contracts;
    std::uint64_t m_generation = 0;
};

}  // namespace logos::lcn
