#pragma once

#include <ThemeManager.h>

#include <QEvent>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWidget>

// Keeps a view's Logos.Theme told where the view sits in its window
// (ThemeManager::placeView), so the theme's background gradient runs across
// the window instead of restarting in each view. Follows the view or any of
// its ancestors moving, resizing or changing parent, and its QML reloading.
class ViewPlacement : public QObject
{
public:
    // Once per view; later calls do nothing. Lives as long as the view.
    static void follow(QQuickWidget* view)
    {
        if (!view || view->findChild<QObject*>(kName, Qt::FindDirectChildrenOnly)) return;
        new ViewPlacement(view);
    }

    // Its object name, as it has no meta-object of its own to be found by.
    static constexpr const char* kName = "basecamp.viewPlacement";

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::ParentChange:
            watch();
            place();
            break;
        case QEvent::Move:
        case QEvent::Resize:
            place();
            break;
        default:
            break;
        }
        return false;
    }

private:
    explicit ViewPlacement(QQuickWidget* view)
        : QObject(view), m_view(view)
    {
        setObjectName(QLatin1String(kName));
        connect(view, &QQuickWidget::statusChanged, this, [this] { place(); });
        watch();
        place();
    }

    void watch()
    {
        for (const QPointer<QWidget>& w : std::as_const(m_watched))
            if (w) w->removeEventFilter(this);
        m_watched.clear();
        for (QWidget* w = m_view; w; w = w->parentWidget()) {
            w->installEventFilter(this);
            m_watched << w;
        }
    }

    void place()
    {
        auto* root = qobject_cast<QQuickItem*>(m_view->rootObject());
        if (!root) return;
        const QWidget* window = m_view->window();
        const QPoint offset = m_view->mapTo(window, QPoint(0, 0));
        if (root == m_root && offset == m_offset && window->size() == m_size) return;
        m_root = root;
        m_offset = offset;
        m_size = window->size();
        Logos::ThemeManager::placeView(root, offset, window->size());
    }

    QQuickWidget* m_view;
    QList<QPointer<QWidget>> m_watched;
    QPointer<QQuickItem> m_root;
    QPoint m_offset;
    QSize m_size;
};
