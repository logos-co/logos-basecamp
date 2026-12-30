#pragma once

#include "IShellHost.h"
#include "ShellFrame.h"
#include "ShellViews.h"

#include <QPointer>
#include <QWidget>
#include <functional>
#include <memory>

class FrameClient;
class QQuickWidget;
class QTimer;
namespace Logos { class ThemeManager; }
class ShellPicture;
class ThemeSafeStart;
class ShortcutBridge;

// ShellCore — what every shell has: the dialogs, first-run onboarding, the
// offline notice, "app stopped", the theme (manager, safe start, picture),
// shortcuts, and Settings, which answers the shell's intents. It keeps the
// widgets behind the open apps (ShellViews). The layout is a ShellFrame
// (Legacy's: LegacyFrame), bound to Basecamp's frame service
// (basecamp.api.frame); the core has no branch for any one of them
// (tests/shell_core_boundary_test.cpp). Which apps are open, which is in
// front and what happens to them is Basecamp's.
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
    FrameClient* api() const { return m_api; }
    const ShellViews& views() const { return m_views; }

    // Stops the host from calling back into this object. Idempotent: the
    // shell plugin's destroyShell() calls it before deleting, and the
    // destructor calls it again for the path where Qt's parent-child teardown
    // gets here first.
    void detachFromHost();

    // ── IShellObserver ──────────────────────────────────────────────────────
    void onPluginWindowRequested(QWidget* widget, const QString& name) override;
    void onPluginWindowRemoveRequested(QWidget* widget) override;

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
    void syncOverlay();
    void onOnboardingFinished();
    void onOnlineChanged();
    void closeOfflineToast();
    void updateOfflineToast();
    void maskOfflineToast();
    void onStoppedAppReopenRequested(const QString& name);
    void onStoppedAppCloseRequested(const QString& name);

private:
    QQuickWidget* makeSettingsView();
    QQuickWidget* makeAppStoppedPanel(const QString& name, const QString& title, bool closable);
    // A panel for each stopped app among the rows, once.
    void showStoppedApps(int first, int last);
    void setupOverlays();
    // What is over the frame and takes the whole window; null for nothing.
    QQuickWidget* cover() const;
    void syncKeyboard();
    bool keepsFromTheCovered(QObject* watched, QEvent* event) const;

    // Not owned — Window owns it and it outlives this widget.
    IShellHost* m_host;

    FrameClient* m_api = nullptr;
    // The widgets behind the frame's apps, for the frame to place.
    ShellViews m_views;
    ShellFrame* m_frame = nullptr;

    // Settings, with Appearance; placed by the frame.
    QQuickWidget* m_settingsView = nullptr;

    // Full-window overlay for the dependency-aware dialogs and tooltips,
    // over the frame whatever it shows.
    QQuickWidget* m_overlayWidget = nullptr;
    // The cover that has the keyboard, what had it before, and the view that
    // was in front then.
    QPointer<QWidget> m_covering;
    QPointer<QWidget> m_covered;
    QPointer<QQuickWidget> m_coveredView;

    // First-run onboarding, over the whole window until it finishes; null
    // otherwise.
    QPointer<QQuickWidget> m_onboardingWidget;

    bool isOffline() const;
    void placeOfflineToast();
    void sizeOverlay();
    void placeOverlayContent();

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
