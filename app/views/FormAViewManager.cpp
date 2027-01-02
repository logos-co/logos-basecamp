#include "FormAViewManager.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QWidget>

#include <unistd.h>

#include <utility>

namespace logos::views {

FormAViewManager::FormAViewManager(const lcn_trusted_qt_host_v1_t* hostTable,
                                   QWidget* parentWindow,
                                   const QString& saveRecordsPath,
                                   QObject* parent)
    : QObject(parent),
      m_hostTable(hostTable),
      m_parentWindow(parentWindow),
      m_saveRecordsPath(saveRecordsPath) {}

FormAViewManager::~FormAViewManager() {
    shutdown();
}

void FormAViewManager::channelTrampoline(void* user,
                                         const char* channelName,
                                         const char* peerModule,
                                         const char* peerInstanceId,
                                         int fd) {
    auto* self = static_cast<FormAViewManager*>(user);
    if (!self || !channelName || !peerModule || !peerInstanceId) {
        if (fd >= 0) ::close(fd);
        return;
    }
    std::lock_guard<std::mutex> lock(self->m_channelMu);
    if (self->m_takesChannels) self->m_channelHost->acceptChannelFromMemberThread(channelName, peerModule, peerInstanceId, fd);
    else self->m_early.push_back({channelName, peerModule, peerInstanceId, fd});
}

bool FormAViewManager::listen(QString* errorOut) {
    if (m_channelRegistered || !m_hostTable || !m_hostTable->register_channel_handler) return true;
    if (m_hostTable->register_channel_handler(m_hostTable->host_ctx, &channelTrampoline, this) != 0) {
        if (errorOut) *errorOut = QStringLiteral("failed to register C2 channel handler on lcn-qt-host");
        return false;
    }
    m_channelRegistered = true;
    return true;
}

bool FormAViewManager::start(QString* errorOut) {
    if (m_stopped) {
        if (errorOut) *errorOut = QStringLiteral("FormAViewManager already shut down");
        return false;
    }
    if (m_compositor && m_compositor->isRunning()) {
        return true;
    }

    if (!m_saveRecordsPath.isEmpty()) {
        QDir().mkpath(QFileInfo(m_saveRecordsPath).absolutePath());
    }

    m_compositor = std::make_unique<::lcn::qt::embed::FormACompositor>(m_hostTable, this);
    QString compErr;
    if (!m_compositor->start(&compErr)) {
        if (errorOut) *errorOut = compErr.isEmpty() ? QStringLiteral("FormACompositor failed to start") : compErr;
        m_compositor.reset();
        return false;
    }

    ::lcn::qt::embed::FormAFileServiceOptions fileOpts;
    fileOpts.saveRecordsPath = m_saveRecordsPath;
    fileOpts.deploymentToken = QStringLiteral("logos-basecamp");
    fileOpts.hostTable = m_hostTable;
    fileOpts.parentWindow = m_parentWindow;
    m_fileService = std::make_unique<::lcn::qt::embed::FormAFileService>(fileOpts, nullptr, this);
    const int swept = m_fileService->cleanupAtStart();
    if (swept > 0) {
        qInfo().noquote() << "FormAFileService swept" << swept << "stale temp file(s)";
    }

    ::lcn::qt::embed::FormAChannelHostOptions chOpts;
    m_channelHost = std::make_unique<::lcn::qt::embed::FormAChannelHost>(
        m_compositor.get(), m_fileService.get(), chOpts, this);

    connect(m_compositor.get(), &::lcn::qt::embed::FormACompositor::viewSurfaceMounted,
            this, &FormAViewManager::viewSurfaceMounted);
    connect(m_compositor.get(), &::lcn::qt::embed::FormACompositor::viewSurfaceUnmounted,
            this, &FormAViewManager::viewSurfaceUnmounted);
    connect(m_compositor.get(), &::lcn::qt::embed::FormACompositor::viewFrameUpdated,
            this, &FormAViewManager::viewFrameUpdated);
    connect(m_channelHost.get(), &::lcn::qt::embed::FormAChannelHost::viewConnected,
            this, &FormAViewManager::viewConnected);
    connect(m_channelHost.get(), &::lcn::qt::embed::FormAChannelHost::viewDisconnected,
            this, &FormAViewManager::viewDisconnected);
    connect(m_channelHost.get(), &::lcn::qt::embed::FormAChannelHost::viewUnresponsive,
            this, &FormAViewManager::viewUnresponsive);
    connect(m_channelHost.get(), &::lcn::qt::embed::FormAChannelHost::viewResponsive,
            this, &FormAViewManager::viewResponsive);

    if (!listen(errorOut)) {
        shutdown();
        return false;
    }

    std::lock_guard<std::mutex> lock(m_channelMu);
    m_takesChannels = true;
    for (const EarlyChannel& c : std::exchange(m_early, {})) {
        qInfo("FormAViewManager: the view %s (%s) was there before the window", c.module.c_str(), c.instance.c_str());
        m_before.insert({QString::fromStdString(c.module), QString::fromStdString(c.instance)});
        m_channelHost->acceptChannelFromMemberThread(c.name.c_str(), c.module.c_str(), c.instance.c_str(), c.fd);
    }
    return true;
}

void FormAViewManager::shutdown() {
    if (m_stopped) return;
    m_stopped = true;

    if (m_channelRegistered && m_hostTable && m_hostTable->register_channel_handler) {
        m_hostTable->register_channel_handler(m_hostTable->host_ctx, nullptr, nullptr);
        m_channelRegistered = false;
    }
    {
        std::lock_guard<std::mutex> lock(m_channelMu);
        m_takesChannels = false;
        for (const EarlyChannel& c : std::exchange(m_early, {}))
            if (c.fd >= 0) ::close(c.fd);
    }

    // Destroy in strict reverse dependency order: channel host -> file service -> compositor.
    m_channelHost.reset();
    m_fileService.reset();
    m_compositor.reset();
}

bool FormAViewManager::isRunning() const noexcept {
    return !m_stopped && m_compositor && m_compositor->isRunning();
}

void FormAViewManager::setActiveView(const QString& moduleName, const QString& instanceId) {
    if (m_channelHost) {
        m_channelHost->setActiveView(moduleName, instanceId);
    }
}

void FormAViewManager::clearActiveView() {
    if (m_channelHost) {
        m_channelHost->clearActiveView();
    }
}

bool FormAViewManager::setDensity(const QString& density) {
    return m_channelHost ? m_channelHost->setDensity(density) : false;
}

void FormAViewManager::closeViewChannel(const QString& moduleName, const QString& instanceId) {
    if (m_channelHost) {
        m_channelHost->closeViewChannel(moduleName, instanceId);
    }
}

QWidget* FormAViewManager::surfaceWidget(const QString& moduleName, const QString& instanceId) const {
    return m_compositor ? m_compositor->surfaceWidget(moduleName, instanceId) : nullptr;
}

QImage FormAViewManager::lastFrame(const QString& moduleName, const QString& instanceId) const {
    return m_compositor ? m_compositor->lastFrame(moduleName, instanceId) : QImage{};
}

bool FormAViewManager::isTrustedDialogOpen() const noexcept {
    return m_compositor && m_compositor->isTrustedDialogOpen();
}

int FormAViewManager::openViewCount() const {
    return m_channelHost ? m_channelHost->openViewCount() : 0;
}

}  // namespace logos::views
