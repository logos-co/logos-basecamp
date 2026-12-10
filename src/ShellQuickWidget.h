#pragma once
// Every QQuickWidget of the shell's own UI comes from here, so each engine refuses the six Qt modules
// that hand a view file paths before it loads anything (A4 on 8d64782; RefusedModulesInterceptor.h).
// tst_qml_sandbox holds src/ to it: no other `new QQuickWidget` there.
#include "RefusedModulesInterceptor.h"

#include <QQuickWidget>

inline QQuickWidget* makeShellQuickWidget(QWidget* parent = nullptr)
{
    auto* widget = new QQuickWidget(parent);
    QmlSandbox::refuseHandingModules(widget->engine());
    return widget;
}
