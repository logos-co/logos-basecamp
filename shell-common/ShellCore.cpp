#include "ShellCore.h"
#include "FrameClient.h"
#include "OverlayTooltip.h"
#include "ShellSections.h"
#include "ShellDevQml.h"
#include "ShellPicture.h"
#include "ThemeColours.h"
#include "ThemeSafeStart.h"
#include "ShortcutBridge.h"
#include "ViewPlacement.h"
#include <ThemeManager.h>

#include <QAbstractItemModel>
#include <QApplication>
#include <QKeyEvent>
#include <QQuickWidget>
#include <QQmlContext>
#include <QVBoxLayout>
#include <QDebug>
#include <QQuickItem>
#include <QQuickWindow>
#include <QEvent>
#include <QTimer>
#include <utility>

ShellCore::ShellCore(IShellHost* host, const FrameFactory& makeFrame, QWidget* parent)
    : QWidget(parent)
    , m_host(host)
{
    // Not a degraded mode — every host operation below goes through this
    // pointer, so a null one would surface as a null dereference in a click
    // handler rather than here.
    if (!m_host) {
        qFatal("ShellCore requires an IShellHost");
    }

    // Before any QML loads, so the saved theme applies from the first frame.
    m_themeManager = new Logos::ThemeManager(m_host->themesDirectory(), this);
    // Dark for this start, if asked or if the last start with the theme
    // didn't get going; the marker goes once this one has (below).
    m_safeStart = std::make_unique<ThemeSafeStart>(
        m_themeManager,
        ThemeSafeStart::markerFor(m_host->themesDirectory()),
        qEnvironmentVariableIntValue("LOGOS_DARK_THEME") == 1);
    QTimer::singleShot(15000, this, [this] { m_safeStart->finish(); });
    // The theme's picture, on the shell's own views and the chrome between.
    m_picture = new ShellPicture(m_themeManager, this);

    // The window's background, gradient and all; the views paint over it.
    ThemeColours::paintBackground(this);

    QObject* backend = m_host->backendObject();
    m_api = new FrameClient(backend ? backend->property("frame").value<QObject*>() : nullptr, this);
    if (!m_api->apps()) {
        qFatal("ShellCore requires Basecamp's frame service (backend.frame)");
    }
    m_settingsView = makeSettingsView();
    m_views.setSettings(m_settingsView);
    // Before the frame's: a stopped app's panel is there when the frame shows it.
    connect(m_api->apps(), &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& from, const QModelIndex& to) {
                showStoppedApps(from.row(), to.row());
            });
    m_frame = makeFrame({m_api, &m_views, backend, this});
    if (!m_frame) {
        qFatal("ShellCore requires a frame");
    }
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_frame);

    ShellDevQml::load(m_settingsView,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/ContentViews.qml")),
        [this](QObject* root) {
            Logos::ThemeManager::followViewWidth(qobject_cast<QQuickItem*>(root));
            root->setProperty("themeSetAside", m_safeStart->setAside());
            root->setProperty("layoutHelp", m_frame->layoutHelp());
        });

    setupOverlays();

    // The frame's view in front, whichever it is; none under a cover.
    m_shortcutBridge = new ShortcutBridge(this, [this] {
        return m_frame && !cover() ? m_frame->viewInFront() : nullptr;
    });
    connect(m_frame, &ShellFrame::viewInFrontChanged,
            m_shortcutBridge, &ShortcutBridge::rebindDeferred);
    connect(m_frame, &ShellFrame::tooltipRequested, this, &ShellCore::onTooltipRequested);
    // Tab past a cover's last control, or a new window's first focus, would
    // take the keyboard under it.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (m_covering && now != m_covering && isAncestorOf(now)) m_covering->setFocus(Qt::OtherFocusReason);
    });

    // Subscribe to the host. These arrive as IShellObserver virtual calls
    // rather than signals: a signal/slot connection would make both sides agree
    // on a metaobject, which is the coupling this boundary exists to avoid.
    // Detached again in detachFromHost().
    m_host->setObserver(this);

    // As narrow as a phone, as Status's desktop window: the views follow
    // their width, down to the phone layouts of the design system.
    setMinimumSize(360, 480);

    qDebug() << "ShellCore created";
}

ShellCore::~ShellCore()
{
    // Belt-and-braces: the shell plugin's destroyShell() detaches before
    // deleting, but this covers the path where Qt's parent-child teardown destroys the
    // central widget first. Idempotent.
    detachFromHost();
    // Nothing the frame asks on its way out reaches Basecamp, nor this
    // object: it goes first, and a half-destroyed frame must not be asked for
    // its content area.
    if (QAbstractItemModel* apps = m_api->apps()) apps->disconnect(this);
    m_api->detach();
    if (ShellFrame* frame = std::exchange(m_frame, nullptr)) {
        frame->disconnect(this);
        if (QWidget* area = frame->contentArea()) area->removeEventFilter(this);
        delete frame;
    }
    m_safeStart->finish();
    qDebug() << "ShellCore destroyed";
}

void ShellCore::detachFromHost()
{
    if (!m_host) {
        return;
    }
    m_host->setObserver(nullptr);
}

QQuickWidget* ShellCore::makeSettingsView()
{
    auto* view = new QQuickWidget(this);
    view->setResizeMode(QQuickWidget::SizeRootObjectToView);
    ThemeColours::clearToBackground(view);
    ViewPlacement::follow(view);
    m_picture->show(view);
    view->rootContext()->setContextProperty("backend", m_host->backendObject());
    view->rootContext()->setContextProperty("themeManager", m_themeManager);
    return view;
}

void ShellCore::setupOverlays()
{
    // === OFFLINE TOAST (QML) ===
    // Over the frame's content, outside any layout so nothing moves; only its
    // own rectangle takes input.
    m_offlineToast = new QQuickWidget(this);
    m_offlineToast->setObjectName(QStringLiteral("offlineToast"));
    m_offlineToast->setResizeMode(QQuickWidget::SizeRootObjectToView);
    m_offlineToast->setAttribute(Qt::WA_AlwaysStackOnTop);
    m_offlineToast->setAttribute(Qt::WA_TranslucentBackground);
    m_offlineToast->setClearColor(Qt::transparent);
    m_offlineToast->setFocusPolicy(Qt::TabFocus);   // a press leaves the keyboard where it was
    m_offlineToast->setVisible(false);
    ShellDevQml::load(m_offlineToast,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/OfflineToast.qml")),
        [this](QObject* root) {
            connect(root, SIGNAL(toastRectChanged()), this, SLOT(maskOfflineToast()));
            connect(root, SIGNAL(dismissed()), this, SLOT(closeOfflineToast()));
        });
    m_offlineToastReturn = new QTimer(this);
    m_offlineToastReturn->setSingleShot(true);
    m_offlineToastReturn->setInterval(5 * 60 * 1000);
    connect(m_offlineToastReturn, &QTimer::timeout, this, [this]() {
        m_offlineToastClosed = false;
        updateOfflineToast();
    });
    // A backend without `online` (shell-preview) never shows it.
    if (m_host->backendObject()->metaObject()->indexOfSignal("onlineChanged()") >= 0) {
        connect(m_host->backendObject(), SIGNAL(onlineChanged()),
                this, SLOT(onOnlineChanged()));
    }
    // It follows the frame's content, which the layouts size after the window.
    if (QWidget* area = m_frame->contentArea()) area->installEventFilter(this);
    updateOfflineToast();

    // === OVERLAY DIALOGS (QML) ===
    // Outside the layout: it floats across the whole window, over the frame.
    // resizeEvent keeps its geometry in sync with this widget.
    m_overlayWidget = new QQuickWidget(this);
    m_overlayWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // Transparent clear so the frame stays visible through the overlay. The
    // dialog itself paints its own opaque background.
    m_overlayWidget->setAttribute(Qt::WA_AlwaysStackOnTop);
    m_overlayWidget->setAttribute(Qt::WA_TranslucentBackground);
    m_overlayWidget->setClearColor(Qt::transparent);
    // Start transparent-to-input so the user can interact with the
    // normal UI; flipped off in onOverlayActiveChanged while a dialog
    // is visible so the dialog itself can receive clicks.
    m_overlayWidget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_overlayWidget->setFocusPolicy(Qt::TabFocus);   // as the offline toast
    m_overlayWidget->rootContext()->setContextProperty("backend", m_host->backendObject());
    ShellDevQml::load(m_overlayWidget,
        QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/OverlayDialogs.qml")),
        [this](QObject* root) {
            Logos::ThemeManager::followViewWidth(qobject_cast<QQuickItem*>(root));
            connect(root, SIGNAL(overlayActiveChanged(bool)),
                    this, SLOT(onOverlayActiveChanged(bool)));
            sizeOverlay();
            placeOverlayContent();
            // Queued: showing the overlay lays the toast out, and its new size
            // would change toastRect inside this very change (a binding loop
            // that keeps the old rect, and the mask cuts the toast short).
            connect(root, SIGNAL(toastRectChanged()), this, SLOT(syncOverlay()), Qt::QueuedConnection);
        });
    m_overlayWidget->setVisible(false);

    // === FIRST-RUN ONBOARDING (QML) ===
    // Until the user has chosen how apps download, the backend holds back the
    // downloader and with it the storage node. A backend without the property
    // (shell-preview) never shows it.
    if (m_host->backendObject()->property("onboardingRequired").toBool()) {
        m_onboardingWidget = new QQuickWidget(this);
        m_onboardingWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
        ThemeColours::clearToBackground(m_onboardingWidget);
        ViewPlacement::follow(m_onboardingWidget);
        m_onboardingWidget->rootContext()->setContextProperty("backend", m_host->backendObject());
        ShellDevQml::load(m_onboardingWidget,
            QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/OnboardingShell.qml")),
            [this](QObject* root) {
                Logos::ThemeManager::followViewWidth(qobject_cast<QQuickItem*>(root));
                connect(root, SIGNAL(finished()), this, SLOT(onOnboardingFinished()));
            });
        m_onboardingWidget->raise();
        syncKeyboard();
    }
}

void ShellCore::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_onboardingWidget) {
        m_onboardingWidget->setGeometry(0, 0, width(), height());
        m_onboardingWidget->raise();
    }
    if (m_offlineToast && !m_offlineToast->isHidden()) placeOfflineToast();
    if (m_overlayWidget) {
        m_overlayWidget->setGeometry(0, 0, width(), height());
        sizeOverlay();
        placeOverlayContent();
        // Qt re-stacks siblings on resize in some cases; keep the
        // overlay on top explicitly.
        m_overlayWidget->raise();
    }
}

// Hidden, the overlay gets its resize event only when it shows, which is once
// a dialog has opened: the dialog would lay out in a 0×0 root, which
// LogosDialog takes for a phone. So it is sized here as QQuickWidget sizes it
// (SizeRootObjectToView): its window, the window's content item and the root.
void ShellCore::sizeOverlay()
{
    const QSize size = m_overlayWidget->size();
    if (QQuickWindow* window = m_overlayWidget->quickWindow()) {
        window->resize(size);
        window->contentItem()->setSize(size);
    }
    if (auto* root = qobject_cast<QQuickItem*>(m_overlayWidget->rootObject()))
        root->setSize(size);
}

bool ShellCore::isOffline() const
{
    const QVariant online = m_host->backendObject()->property("online");
    return online.isValid() && !online.toBool();
}

void ShellCore::onOnlineChanged()
{
    // Each time the connection goes, the toast comes back.
    if (!isOffline()) {
        m_offlineToastClosed = false;
        m_offlineToastReturn->stop();
    }
    updateOfflineToast();
}

void ShellCore::closeOfflineToast()
{
    m_offlineToastClosed = true;
    m_offlineToastReturn->start();
    updateOfflineToast();
}

void ShellCore::updateOfflineToast()
{
    if (!m_offlineToast) return;
    const bool show = isOffline() && !m_offlineToastClosed;
    m_offlineToast->setVisible(show);
    // Once shown: while hidden, the widget does not pass a new size on.
    if (show) placeOfflineToast();
}

// Over the frame's content, under dialogs and onboarding.
void ShellCore::placeOfflineToast()
{
    QWidget* area = m_frame ? m_frame->contentArea() : nullptr;
    if (!m_offlineToast || !area) return;
    m_offlineToast->setGeometry(QRect(area->mapTo(this, QPoint(0, 0)), area->size()));
    maskOfflineToast();
    m_offlineToast->raise();
    if (m_overlayWidget && m_overlayWidget->isVisible()) m_overlayWidget->raise();
    if (m_onboardingWidget) m_onboardingWidget->raise();
}

// Only the notice draws and takes clicks; the content around it stays usable.
void ShellCore::maskOfflineToast()
{
    if (!m_offlineToast || !m_offlineToast->rootObject()) return;
    const QRectF r = m_offlineToast->rootObject()->property("toastRect").toRectF();
    if (r.isEmpty()) return;
    m_offlineToast->setMask(QRegion(r.toAlignedRect()));
}

// The overlay spans the window, the frame's navigation included; its toasts
// sit in the frame's content area, so they never cover the navigation or take
// its taps.
void ShellCore::placeOverlayContent()
{
    QWidget* area = m_frame ? m_frame->contentArea() : nullptr;
    if (!m_overlayWidget || !area) return;
    QObject* overlayRoot = m_overlayWidget->rootObject();
    if (!overlayRoot) return;
    overlayRoot->setProperty("contentArea",
                             QRectF(QRect(area->mapTo(this, QPoint(0, 0)), area->size())));
}

void ShellCore::onOnboardingFinished()
{
    if (!m_onboardingWidget) return;
    m_onboardingWidget->hide();
    m_onboardingWidget->deleteLater();
    syncKeyboard();
}

QQuickWidget* ShellCore::cover() const
{
    const QObject* overlay = m_overlayWidget ? m_overlayWidget->rootObject() : nullptr;
    if (overlay && overlay->property("anyDialogOpen").toBool()) return m_overlayWidget;
    return m_onboardingWidget && !m_onboardingWidget->isHidden() ? m_onboardingWidget : nullptr;
}

// A cover has the keyboard and leaves the frame no shortcuts, or both would
// act on what can't be seen. After it, the keyboard goes back to what had it,
// or to the view in front if that is gone or another view came in front.
void ShellCore::syncKeyboard()
{
    QWidget* now = cover();
    if (now == m_covering) return;
    QQuickWidget* view = m_frame ? m_frame->viewInFront() : nullptr;
    if (!m_covering) {
        m_covered = focusWidget();
        m_coveredView = view;
    }
    m_covering = now;
    if (now) qApp->installEventFilter(this);
    else qApp->removeEventFilter(this);

    QWidget* next = now;
    if (!next) {
        const bool stillThere = m_covered && m_covered->isVisible();
        next = stillThere && (!view || view == m_coveredView) ? m_covered.data() : view;
    }
    if (next) next->setFocus(Qt::OtherFocusReason);
    if (m_shortcutBridge) m_shortcutBridge->rebindDeferred();
}

// Under a cover, Qt still matches the shortcuts of the views in this window:
// they do nothing, and take no plain key (Esc, Space) from the cover. The
// window's own, such as Ctrl+Q, work.
bool ShellCore::keepsFromTheCovered(QObject* watched, QEvent* event) const
{
    if (!m_covering || !window()->isActiveWindow()) return false;
    if (event->type() == QEvent::Shortcut) return watched->inherits("QQuickShortcut");
    if (event->type() != QEvent::ShortcutOverride) return false;
    if (static_cast<QKeyEvent*>(event)->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    event->accept();
    return true;
}

void ShellCore::onOverlayActiveChanged(bool)
{
    syncOverlay();
}

// The overlay draws over the frame only while it has something to show.
// A dialog takes the whole window, its clicks and its keys; a frame's tooltip
// shows the whole overlay, and every click passes through to what is under it;
// a toast alone shows only itself (masked, as the offline toast is) and takes
// the clicks on it, for its close button and link, and every other click passes.
void ShellCore::syncOverlay()
{
    if (!m_overlayWidget) return;
    QObject* overlayRoot = m_overlayWidget->rootObject();
    if (!overlayRoot) return;
    const bool dialogUp = overlayRoot->property("anyDialogOpen").toBool();
    const bool tipUp = !overlayRoot->property("tooltipText").toString().isEmpty();
    const QRect toast = overlayRoot->property("toastRect").toRectF().toAlignedRect();

    const bool toastAlone = !dialogUp && !tipUp && !toast.isEmpty();
    m_overlayWidget->setAttribute(Qt::WA_TransparentForMouseEvents, !dialogUp && !toastAlone);
    if (toastAlone) m_overlayWidget->setMask(QRegion(toast));
    else m_overlayWidget->clearMask();
    const bool show = dialogUp || tipUp || !toast.isEmpty();
    m_overlayWidget->setVisible(show);
    if (show) m_overlayWidget->raise();
    syncKeyboard();
}

void ShellCore::onTooltipRequested(const QString& text, const QPointF& at)
{
    if (!m_overlayWidget) return;
    QObject* overlayRoot = m_overlayWidget->rootObject();
    if (!overlayRoot) return;
    if (text.isEmpty()) {
        overlayRoot->setProperty("tooltipText", QString());
        syncOverlay();
        return;
    }
    const QPointF p = OverlayTooltip::map(m_frame, m_overlayWidget, at);
    overlayRoot->setProperty("tooltipText", text);
    overlayRoot->setProperty("tooltipX", p.x());
    overlayRoot->setProperty("tooltipY", p.y());
    syncOverlay();
}

bool ShellCore::eventFilter(QObject* watched, QEvent* event)
{
    if (keepsFromTheCovered(watched, event)) return true;
    // A frame may move its content without resizing it (a narrower bar).
    const bool moved = event->type() == QEvent::Resize || event->type() == QEvent::Move;
    if (moved && m_frame && watched == m_frame->contentArea()) {
        if (m_offlineToast && !m_offlineToast->isHidden()) placeOfflineToast();
        placeOverlayContent();
    }
    return QWidget::eventFilter(watched, event);
}

void ShellCore::onPluginWindowRequested(QWidget* widget, const QString& name)
{
    if (!widget || name.isEmpty()) return;
    // A new view of an open app replaces it.
    if (m_views.view(name) != widget) m_views.remove(name);
    m_views.setView(name, widget);
}

void ShellCore::onPluginWindowRemoveRequested(QWidget* widget)
{
    const QString name = m_views.nameOf(widget);
    if (!name.isEmpty()) m_views.remove(name);
}

QQuickWidget* ShellCore::makeAppStoppedPanel(const QString& name, const QString& title, bool closable)
{
    // The core's until a frame places it; not shown until then.
    auto* panel = new QQuickWidget(this);
    panel->setResizeMode(QQuickWidget::SizeRootObjectToView);
    ThemeColours::clearToBackground(panel);
    ViewPlacement::follow(panel);
    m_picture->show(panel);
    panel->setSource(QUrl(QStringLiteral(
        "qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/AppStoppedPanel.qml")));
    QObject* root = panel->rootObject();
    if (!root) {
        qWarning() << "ShellCore: AppStoppedPanel.qml failed to load:" << panel->errors();
        return panel;
    }
    root->setProperty("appId", name);
    root->setProperty("appName", title.isEmpty() ? name : title);
    root->setProperty("closable", closable);
    connect(root, SIGNAL(reopenRequested(QString)), this, SLOT(onStoppedAppReopenRequested(QString)));
    connect(root, SIGNAL(closeRequested(QString)), this, SLOT(onStoppedAppCloseRequested(QString)));
    return panel;
}

void ShellCore::showStoppedApps(int first, int last)
{
    for (int row = first; row <= last; ++row) {
        const FrameClient::App app = m_api->at(row);
        if (!app.stopped || m_views.stoppedPanel(app.name) || !m_views.view(app.name)) continue;
        // A section's app can't be closed, only reopened; a docked one can.
        m_views.setStoppedPanel(app.name, makeAppStoppedPanel(
            app.name, app.title, app.section == ShellSection::Workspace));
        // The stopped app's shortcuts go with its view.
        if (m_shortcutBridge) m_shortcutBridge->rebindDeferred();
        qInfo() << "ShellCore: showing the stopped panel for" << app.name;
    }
}

void ShellCore::onStoppedAppReopenRequested(const QString& name)
{
    m_api->reopen(name);
}

void ShellCore::onStoppedAppCloseRequested(const QString& name)
{
    m_api->close(name);
}
