#pragma once

#include <QPointF>
#include <QUrl>
#include <QWidget>

class FrameClient;
class QQuickWidget;
class ShellViews;

// What a frame is made from. The frame is the core's child.
struct ShellFrameParts {
    // Basecamp's frame service; the frame's QML binds to api->service().
    FrameClient* api;
    const ShellViews* views;
    // The host's object, which the frame's QML contexts carry as `backend`:
    // UI tests reach Basecamp through it, and a home screen reads `home` on
    // it. The frame itself reads only `api` (shell_core_boundary_test).
    QObject* backend;
    QWidget* parent;
};

// ShellFrame — a shell's layout: where apps, Settings and the navigation go.
// ShellCore holds the rest, the same in every shell (dialogs, onboarding, the
// offline notice, "app stopped", the theme, shortcuts, Settings and its
// intents). Legacy's is LegacyFrame; a test drives the core with its own
// (tests/shell_core_test.cpp).
//
// A frame binds to Basecamp's frame service (basecamp.api.frame): it shows
// the open apps where its layout puts them, the app in front and the section,
// and asks the service (open, close, bring to front, go). Basecamp decides
// what happens; the frame decides how it looks. The core never calls the
// frame, nor does the frame reach the host. What is left here is the widgets:
// the frame places ShellViews' widgets and says which view is in front, for
// its shortcuts.
class ShellFrame : public QWidget
{
    Q_OBJECT

public:
    explicit ShellFrame(const ShellFrameParts& parts);
    ~ShellFrame() override;

    // The QML view in front, whose shortcuts work; null if none.
    virtual QQuickWidget* viewInFront() const = 0;
    // Where notices float: over the apps, not the navigation.
    virtual QWidget* contentArea() const = 0;
    // Help for this layout, under Settings → Appearance; empty for none.
    virtual QUrl layoutHelp() const { return {}; }

signals:
    // viewInFront() may be another view, or have new QML.
    void viewInFrontChanged();
    // `at`: the tooltip's left edge, in the frame's coordinates. Empty text
    // hides it. The core shows it, over everything.
    void tooltipRequested(const QString& text, const QPointF& at);

protected:
    FrameClient* api() const { return m_api; }
    const ShellViews& views() const { return *m_views; }
    QObject* backend() const { return m_backend; }

    // An app's QML view: the widget itself, or the one in its container (an
    // app run from its sources has a new view there after each save).
    static QQuickWidget* quickViewOf(QWidget* widget);
    // Tells the design system in a view the view's width and its place in the
    // window, from now on: its layouts, touch sizes and background follow
    // them. For each view the frame places, once its QML is loaded: its own
    // (ShellDevQml::load's callback) and every app's.
    void follow(QWidget* widget);

private slots:
    void followQuickView(QQuickWidget* view);

private:
    FrameClient* m_api;
    const ShellViews* m_views;
    QObject* m_backend;
};
