#pragma once
// Every QQuickWidget of the shell's own UI comes from here, so each engine refuses the six Qt modules
// that hand a view file paths before it loads anything (A4 on 8d64782; lcn/qt/RefusedModulesInterceptor.h).
// tst_qml_sandbox holds src/ to it: no other `new QQuickWidget` there.
#include <lcn/qt/RefusedModulesInterceptor.h>

#include <QQuickWidget>

inline QQuickWidget* makeShellQuickWidget(QWidget* parent = nullptr)
{
    auto* widget = new QQuickWidget(parent);
    // Basecamp's name in the refusal's line, as BasecampEmbedder.h gives it to the library: main_ui takes
    // the header-only target, so it passes the name itself (lcn/qt/RefusedModulesInterceptor.h).
    ::lcn::qt::sandbox::refuseHandingModules(widget->engine(), QStringLiteral("Logos Basecamp"));
    return widget;
}
