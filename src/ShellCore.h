#pragma once

#include "IShellHost.h"
#include "ShellFrame.h"
#include "ShellViews.h"

#include <QPointer>
#include <QWidget>
#include <functional>
#include <memory>

class QQuickWidget;
class QTimer;
namespace Logos { class ThemeManager; }
class ShellModel;
class ShellPicture;
class ThemeSafeStart;
class ShortcutBridge;

// ShellCore — what every shell has: the dialogs, first-run onboarding, the
// offline notice, "app stopped", the theme (manager, safe start, picture),
// shortcuts, and Settings, which answers the shell's intents. It keeps the
// ShellModel true to the host, and takes the model's requests to it. The
// layout is a ShellFrame (Legacy's: LegacyFrame), bound to the model; the core
// has no branch for any one of them (tests/shell_core_boundary_test.cpp).
//
// Holds exactly one host-side pointer, an IShellHost*: no LogosAPI*, no
// QtLogosCore*, no MainUIBackend*. QML reaches the backend as an opaque
// QObject* via IShellHost::backendObject(). That is what lets this class, and
// everything below it, compile against Qt alone.
class ShellCore : public QWidget, public IShellObserver
{
    Q_OBJECT

public:
    using FrameFactory = std::function<ShellFrame*(const ShellFrameParts&)>;

    // `host` is borrowed and outlives this widget. Must not be null.
    ShellCore(IShellHost* host, const FrameFactory& makeFrame, QWidget* parent = nullptr);
    ~ShellCore();

    ShellFrame* frame() const { return m_frame; }
    ShellModel* model() const { return m_model; }
    const ShellViews& views() const { return m_views; }

    // Stops the host from calling back into this object. Idempotent:
    // MainShellView::destroyShell() calls it before deleting, and the
    // destructor calls it again for the path where Qt's parent-child teardown
    // gets here first.
    void detachFromHost();

    // ── IShellObserver ──────────────────────────────────────────────────────
    void onSectionIndexChanged(int index) override;
    // The host's "show the apps" after a load: an app's arrival decides.
    void onNavigateToApps() override {}
    void onPluginWindowRequested(QWidget* widget, const QString& title) override;
    void onPluginWindowRemoveRequested(QWidget* widget) override;
    void onPresentAppRequested(QWidget* widget) override;
    void onAppStopped(QWidget* widget, const QString& name) override;

protected:
    // Keeps the overlay sized to the whole shell: it floats over the frame.
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    // Called from QML when the combined visibility of the overlay dialogs
    // flips. Toggles mouse-event passthrough on the overlay QQuickWidget:
    // transparent when no dialog is open, so the frame still receives clicks,
    // intercepting when one is.
    void onOverlayActiveChanged(bool active);
    void onTooltipRequested(const QString& text, const QPointF& at);
    void onFrontChanged();
    void onOnboardingFinished();
    void onOnlineChanged();
    void closeOfflineToast();
    void updateOfflineToast();
    void maskOfflineToast();
    void onStoppedAppReopenRequested(const QString& name);
    void onStoppedAppCloseRequested(const QString& name);

private:
    QQuickWidget* makeSettingsView();
    QQuickWidget* makeAppStoppedPanel(const QString& name, bool closable);
    // Where an app shows: its section where the host offers it, else the
    // workspace.
    int sectionFor(const QString& name) const;
    void connectModel();
    void setupOverlays();

    // Not owned — Window owns it and it outlives this widget.
    IShellHost* m_host;

    ShellModel* m_model = nullptr;
    // The widgets behind the model's names, for the frame to place.
    ShellViews m_views;
    ShellFrame* m_frame = nullptr;
    // While an app's row goes (onFrontChanged).
    bool m_removing = false;

    // Settings, with Appearance; placed by the frame.
    QQuickWidget* m_settingsView = nullptr;

    // Full-window overlay for the dependency-aware dialogs and tooltips,
    // over the frame whatever it shows.
    QQuickWidget* m_overlayWidget = nullptr;

    // First-run onboarding, over the whole window until it finishes; null
    // otherwise.
    QPointer<QQuickWidget> m_onboardingWidget;

    bool isOffline() const;
    void placeOfflineToast();
    void sizeOverlay();

    // Floats over the bottom of the content while offline, until closed;
    // comes back if still offline a while later, or offline again.
    QQuickWidget* m_offlineToast = nullptr;
    QTimer*       m_offlineToastReturn = nullptr;
    bool          m_offlineToastClosed = false;

    ShortcutBridge* m_shortcutBridge = nullptr;

    // Installs and switches themes. Given only to the Settings view, where
    // Settings → Appearance lives: apps may read the theme, not change it.
    Logos::ThemeManager* m_themeManager = nullptr;
    ShellPicture* m_picture = nullptr;
    std::unique_ptr<ThemeSafeStart> m_safeStart;
};
