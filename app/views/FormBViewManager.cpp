#include "FormBViewManager.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QWidget>

namespace logos::views {

FormBViewManager::FormBViewManager(const lcn_form_b_host_v1_t* formBHost,
                                   const lcn_trusted_qt_host_v1_t* trustedHost,
                                   QWidget* parentWindow,
                                   const QString& saveRecordsPath,
                                   bool interceptQuit,
                                   QObject* parent)
    : QObject(parent),
      m_formBHost(formBHost),
      m_trustedHost(trustedHost),
      m_parentWindow(parentWindow),
      m_saveRecordsPath(saveRecordsPath),
      m_interceptQuit(interceptQuit) {}

FormBViewManager::~FormBViewManager() {
    shutdown();
}

bool FormBViewManager::start(QString* errorOut) {
    if (m_stopped) {
        if (errorOut) *errorOut = QStringLiteral("FormBViewManager already shut down");
        return false;
    }
    if (m_embedder && m_embedder->isRunning()) {
        return true;
    }

    if (!m_saveRecordsPath.isEmpty()) {
        QDir().mkpath(QFileInfo(m_saveRecordsPath).absolutePath());
    }

    ::lcn::qt::embed::FormBEmbedderOptions opts;
    opts.formBHost = m_formBHost;
    opts.trustedHost = m_trustedHost;
    opts.interceptQuit = m_interceptQuit;
    opts.fileServiceOptions.saveRecordsPath = m_saveRecordsPath;
    opts.fileServiceOptions.deploymentToken = QStringLiteral("logos-basecamp");
    opts.fileServiceOptions.hostTable = m_trustedHost;
    opts.fileServiceOptions.parentWindow = m_parentWindow;

    m_embedder = std::make_unique<::lcn::qt::embed::FormBEmbedder>(std::move(opts), nullptr, this);
    if (m_embedder->fileService()) {
        const int swept = m_embedder->fileService()->cleanupAtStart();
        if (swept > 0) {
            qInfo().noquote() << "FormBViewManager swept" << swept << "stale temp file(s)";
        }
    }

    connect(m_embedder.get(), &::lcn::qt::embed::FormBEmbedder::viewRegistered,
            this, &FormBViewManager::onEmbedderViewRegistered, Qt::DirectConnection);
    connect(m_embedder.get(), &::lcn::qt::embed::FormBEmbedder::viewWithdrawing,
            this, &FormBViewManager::onEmbedderViewWithdrawing, Qt::DirectConnection);
    connect(m_embedder.get(), &::lcn::qt::embed::FormBEmbedder::quitRequested,
            this, &FormBViewManager::quitRequested);

    m_pendingReplays.clear();
    m_starting = true;
    const bool ok = m_embedder->start();
    m_starting = false;
    if (!ok) {
        m_pendingReplays.clear();
        if (errorOut) {
            *errorOut = QStringLiteral("FormBEmbedder::start() refused or failed (lcn_form_b_host_v1 unavailable)");
        }
        m_embedder.reset();
        return false;
    }

    // Surfaces replayed synchronously inside `register_embedder` arrive before
    // `FormBEmbedder::start()` sets `registered_ = true`; acquire any replayed surfaces now.
    auto replays = std::move(m_pendingReplays);
    m_pendingReplays.clear();
    for (const auto& meta : replays) {
        if (m_handles.find(meta.surfaceId) == m_handles.end()) {
            onEmbedderViewRegistered(meta);
        }
    }
    return true;
}

void FormBViewManager::teardownWindow(QWidget* mainWindow, QQmlEngine* embedderEngine) {
    if (m_stopped) return;
    m_stopped = true;

    for (auto& [_, mh] : m_handles) {
        mh.handle.release();
    }
    m_handles.clear();

    if (m_embedder) {
        m_embedder->teardownWindow(mainWindow, embedderEngine);
        m_embedder.reset();
    }
}

void FormBViewManager::shutdown() {
    if (m_stopped) return;
    m_stopped = true;

    for (auto& [_, mh] : m_handles) {
        mh.handle.release();
    }
    m_handles.clear();

    if (m_embedder) {
        m_embedder->stop();
        m_embedder.reset();
    }
}

bool FormBViewManager::isRunning() const noexcept {
    return !m_stopped && m_embedder && m_embedder->isRunning();
}

bool FormBViewManager::setActiveView(const QString& moduleName, const QString& instanceId) {
    if (!m_embedder) return false;
    const std::uint64_t sid = surfaceIdFor(moduleName, instanceId);
    if (sid == 0u) return false;
    return m_embedder->setActiveView(sid);
}

void FormBViewManager::clearActiveView() {
    if (m_embedder) {
        m_embedder->clearActiveView();
    }
}

bool FormBViewManager::setDensity(const QString& density) {
    return m_embedder ? m_embedder->setDensity(density) : false;
}

QWidget* FormBViewManager::surfaceWidget(const QString& moduleName, const QString& instanceId) const {
    for (const auto& [_, mh] : m_handles) {
        if (mh.moduleName == moduleName && mh.instanceId == instanceId && mh.handle.isValid()) {
            return mh.handle.widget();
        }
    }
    return nullptr;
}

std::uint64_t FormBViewManager::surfaceIdFor(const QString& moduleName, const QString& instanceId) const {
    for (const auto& [sid, mh] : m_handles) {
        if (mh.moduleName == moduleName && mh.instanceId == instanceId && mh.handle.isValid()) {
            return sid;
        }
    }
    return 0u;
}

int FormBViewManager::openViewCount() const {
    return static_cast<int>(m_handles.size());
}

void FormBViewManager::onEmbedderViewRegistered(const ::lcn::qt::embed::FormBSurfaceMetadata& info) {
    if (!m_embedder || info.surfaceId == 0u) return;
    if (m_starting) {
        m_pendingReplays.push_back(info);
        return;
    }
    auto handle = m_embedder->acquireSurface(info.surfaceId);
    if (!handle.isValid()) return;
    QWidget* w = handle.widget();
    MountedHandle mh;
    mh.moduleName = info.moduleName;
    mh.instanceId = info.instanceId;
    mh.handle = std::move(handle);
    m_handles[info.surfaceId] = std::move(mh);
    emit viewSurfaceMounted(info.moduleName, info.instanceId, w);
}

void FormBViewManager::onEmbedderViewWithdrawing(quint64 surfaceId) {
    const auto it = m_handles.find(static_cast<std::uint64_t>(surfaceId));
    if (it == m_handles.end()) return;
    const QString mod = it->second.moduleName;
    const QString inst = it->second.instanceId;
    // [G1109] Notify listeners synchronously so any layout detaches the widget BEFORE release().
    emit viewSurfaceUnmounted(mod, inst);
    it->second.handle.release();
    m_handles.erase(it);
}

}  // namespace logos::views
