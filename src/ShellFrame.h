#pragma once

#include <QUrl>
#include <QWidget>

class QQuickWidget;
class ShellModel;
class ShellViews;

// What a frame is made from. The frame is the core's child.
struct ShellFrameParts {
    ShellModel* model;
    const ShellViews* views;
    // The `backend` QML binds, for the frame's own views (a sidebar, home).
    // The host's object: the boundary test keeps frames off IShellHost, not
    // off this, until frames get their own API (basecamp.api.frame).
    QObject* backend;
    QWidget* parent;
};

// ShellFrame — a shell's layout: where apps, Settings and the navigation go.
// ShellCore holds the rest, the same in every shell (dialogs, onboarding, the
// offline notice, "app stopped", the theme, shortcuts, Settings and its
// intents). Legacy's is LegacyFrame; a test drives the core with its own
// (tests/shell_core_test.cpp).
//
// A frame binds to the ShellModel: it shows the model's apps where its layout
// puts them, the app in front and the destination, and asks through the
// model's slots (open, close, bring to front, navigate, a tooltip). The core
// keeps the model true; it never calls the frame, nor does the frame reach
// the host. What is left here is the widgets: the frame places
// ShellViews' widgets and says which view is in front, for its shortcuts.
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

protected:
    ShellModel* model() const { return m_model; }
    const ShellViews& views() const { return *m_views; }
    QObject* backend() const { return m_backend; }

private:
    ShellModel* m_model;
    const ShellViews* m_views;
    QObject* m_backend;
};
