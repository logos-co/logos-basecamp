#include "ShellClient.h"

#include "DaemonCtlClient.h"
#include "ViewPairs.h"

#include <logos/qt/cbor_variant.hpp>
#include <logos/sdk/wipe.hpp>

#include <QThread>

#include <algorithm>
#include <chrono>
#include <condition_variable>

namespace logos::lcn {

namespace uv = logos::qt::uiview;

ShellClient::~ShellClient() { disconnect(); }

void ShellClient::setSocketPath(QString path) {
    std::lock_guard<std::mutex> lock(m_mu);
    if (path == m_socketPath) return;
    m_socketPath = std::move(path);
    if (m_conn) {
        m_conn->close();
        m_conn.reset();
    }
}

QString ShellClient::socketPath() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_socketPath;
}

void ShellClient::setActivator(Activator activator) {
    std::lock_guard<std::mutex> lock(m_mu);
    m_activator = std::move(activator);
}

std::shared_ptr<uv::Connection> ShellClient::connection() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_conn;
}

bool ShellClient::isConnected() const {
    const auto c = connection();
    return c && c->isOpen();
}

void ShellClient::disconnect() {
    std::shared_ptr<uv::Connection> c;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        c = std::move(m_conn);
    }
    if (c) c->close();
}

bool ShellClient::connectOnce(int timeoutMs, QString* errorOut) {
    const QString path = socketPath();
    std::string err;
    const int fd = connectOwnerSocket(path.toStdString(), std::max(1, std::min(timeoutMs, 5000)), &err);
    if (fd < 0) {
        if (errorOut) *errorOut = QStringLiteral("basecamp_shell: %1").arg(QString::fromStdString(err));
        return false;
    }
    return adoptConnection(uv::Connection::adopt(fd, /*verifyPeer=*/true), timeoutMs, errorOut);
}

bool ShellClient::adoptConnection(std::shared_ptr<uv::Connection> conn, int timeoutMs, QString* errorOut) {
    const QString path = socketPath();
    std::string err;
    if (!conn->open(uv::Role::Shell, timeoutMs, &err)) {
        conn->close();
        if (errorOut) *errorOut = QStringLiteral("basecamp_shell: %1").arg(QString::fromStdString(err));
        return false;
    }
    // The instance names itself in `ready` (G975): this socket must be basecamp_shell's.
    if (conn->instance() != kShellInstance) {
        conn->close();
        if (errorOut) {
            *errorOut = QStringLiteral("%1 answers as %2, not as basecamp_shell")
                            .arg(path, QString::fromStdString(conn->instance()));
        }
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mu);
    if (m_conn) m_conn->close();
    m_conn = std::move(conn);
    ++m_generation;
    return true;
}

bool ShellClient::ensureConnected(int timeoutMs, QString* errorOut) {
    if (isConnected()) return true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    QString err;
    if (connectOnce(timeoutMs, &err)) return true;
    Activator activator;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        activator = m_activator;
    }
    if (!activator) {
        if (errorOut) *errorOut = err;
        return false;
    }
    auto left = [&]() {
        return static_cast<int>(std::max<long long>(
            0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
                   .count()));
    };
    QString activationError;
    if (!activator(left(), &activationError)) {
        if (errorOut) *errorOut = activationError.isEmpty() ? err : activationError;
        return false;
    }
    int backoffMs = 20;
    while (left() > 0) {
        if (connectOnce(left(), &err)) return true;
        QThread::msleep(static_cast<unsigned long>(std::min(backoffMs, std::max(left(), 1))));
        backoffMs = std::min(backoffMs * 2, 500);
    }
    if (errorOut) *errorOut = err;
    return false;
}

QStringList ShellClient::targetNames() const {
    QStringList out;
    if (const auto c = connection()) {
        for (const auto& t : c->targets()) out << QString::fromStdString(t.name);
    }
    return out;
}

std::optional<std::uint8_t> ShellClient::targetIndex(const QString& name) const {
    const auto c = connection();
    if (!c) return std::nullopt;
    const auto targets = c->targets();
    for (std::size_t i = 0; i < targets.size() && i < 256; ++i) {
        if (QString::fromStdString(targets[i].name) == name) return static_cast<std::uint8_t>(i);
    }
    return std::nullopt;
}

void ShellClient::setTargetContract(const QString& target,
                                    std::shared_ptr<const logos::qt::ContractDescription> contract) {
    std::lock_guard<std::mutex> lock(m_mu);
    if (contract) m_contracts[target] = std::move(contract);
    else m_contracts.erase(target);
}

bool ShellClient::isMarked(const QString& target, const QString& method) const {
    std::lock_guard<std::mutex> lock(m_mu);
    const auto it = m_contracts.find(target);
    if (it == m_contracts.end()) return false;
    const std::string name = method.toStdString();
    for (const auto& m : it->second->methods)
        if (m.bare == name || m.local_name == name) return m.sensitive_request || m.sensitive_response;
    return false;
}

QVariantMap ShellClient::call(const QString& target, const QString& method, const QVariantMap& params,
                              int timeoutMs, QString* errorOut) {
    if (!ensureConnected(std::min(timeoutMs, 10000), errorOut)) return {};
    const auto idx = targetIndex(target);
    const auto conn = connection();
    if (!idx || !conn) {
        if (errorOut) *errorOut = QStringLiteral("basecamp_shell has no %1 target").arg(target);
        return {};
    }
    auto enc = logos::qt::CborVariantCodec::encodeFromVariant(params);
    if (!enc) {
        if (errorOut) *errorOut = QString::fromStdString(enc.error());
        return {};
    }
    const bool flagged = isMarked(target, method);
    struct Wait {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        logos::qt::CallResult result;
    };
    auto w = std::make_shared<Wait>();
    const std::uint64_t reqId = conn->submitCall(
        idx, method.toStdString(), *enc,
        [w](logos::qt::CallResult r) {
            {
                std::lock_guard<std::mutex> lock(w->mu);
                w->result = std::move(r);
                w->done = true;
            }
            w->cv.notify_all();
        },
        {}, static_cast<std::uint64_t>(timeoutMs), flagged);
    if (flagged) ::logos::sdk::wipe(*enc);
    logos::qt::CallResult result;
    bool done = false;
    {
        std::unique_lock<std::mutex> lock(w->mu);
        w->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs + 1000), [&] { return w->done; });
        done = w->done;
        if (done) result = std::move(w->result);
    }
    if (!done) {
        conn->cancelCall(reqId);
        if (errorOut) *errorOut = QStringLiteral("basecamp_shell: %1.%2 timed out").arg(target, method);
        return {};
    }
    if (result.code != 0) {
        if (errorOut) {
            *errorOut = result.message.empty() ? QStringLiteral("%1.%2 failed (code %3)").arg(target, method).arg(result.code)
                                               : QString::fromStdString(result.message);
        }
        return {};
    }
    auto dec = logos::qt::CborVariantCodec::decodeToVariant(result.payload_cbor);
    if (flagged) ::logos::sdk::wipe(result.payload_cbor);
    if (!dec) {
        if (errorOut) *errorOut = QString::fromStdString(dec.error());
        return {};
    }
    return dec->toMap();
}

std::uint64_t ShellClient::subscribe(const QString& target, const QString& eventName,
                                     logos::qt::IAppRouteSession::EventCallback onEvent, QString* errorOut) {
    if (!ensureConnected(10000, errorOut)) return 0;
    const auto idx = targetIndex(target);
    const auto conn = connection();
    if (!idx || !conn) {
        if (errorOut) *errorOut = QStringLiteral("basecamp_shell has no %1 target").arg(target);
        return 0;
    }
    const std::uint64_t id = conn->subscribe(idx, eventName.toStdString(), std::move(onEvent));
    if (id == 0 && errorOut) *errorOut = QStringLiteral("basecamp_shell refused %1.%2").arg(target, eventName);
    return id;
}

void ShellClient::unsubscribe(std::uint64_t subId) {
    if (const auto c = connection()) c->unsubscribe(subId);
}

}  // namespace logos::lcn
