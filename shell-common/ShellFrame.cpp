#include "ShellFrame.h"

#include "ViewPlacement.h"

#include <ThemeManager.h>

#include <QQuickItem>
#include <QQuickWidget>

ShellFrame::ShellFrame(const ShellFrameParts& parts)
    : QWidget(parts.parent)
    , m_api(parts.api)
    , m_views(parts.views)
    , m_backend(parts.backend)
{
}

// Out of line, so the frame's vtable and meta-object have a home.
ShellFrame::~ShellFrame() = default;

QQuickWidget* ShellFrame::quickViewOf(QWidget* widget)
{
    if (auto* view = qobject_cast<QQuickWidget*>(widget)) return view;
    return widget ? widget->findChild<QQuickWidget*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

void ShellFrame::follow(QWidget* widget)
{
    followQuickView(quickViewOf(widget));
    // The host's container (QmlHotReloadView), which a shell can't name.
    if (widget && widget->metaObject()->indexOfSignal("viewReplaced(QQuickWidget*)") >= 0)
        connect(widget, SIGNAL(viewReplaced(QQuickWidget*)),
                this, SLOT(followQuickView(QQuickWidget*)), Qt::UniqueConnection);
}

void ShellFrame::followQuickView(QQuickWidget* view)
{
    if (!view) return;
    if (auto* root = qobject_cast<QQuickItem*>(view->rootObject()))
        Logos::ThemeManager::followViewWidth(root);
    ViewPlacement::follow(view);
}
