#pragma once
// Variables that would widen what a view's QML reaches, cleared at the start of every process that
// runs a view (the shell, the view host) before any engine exists. Planning workspace
// tier5-plans/fable-checks/qml-surface-design-review.md, "Addendum: WorkerScript", item 4.
//
// QML_XHR_ALLOW_FILE_READ and QML_XHR_ALLOW_FILE_WRITE let Qt's XMLHttpRequest read and write local
// files through any network manager that is not the sandbox's deny-all one. A person's shell can carry
// them. Qt reads each once, so clearing them after the first request would be too late.
#include <QtGlobal>

namespace logos::restricted {

inline constexpr const char* kViewWideningVariables[] = {
    "QML_XHR_ALLOW_FILE_READ",
    "QML_XHR_ALLOW_FILE_WRITE",
};

inline void clearViewWideningVariables()
{
    for (const char* name : kViewWideningVariables) qunsetenv(name);
}

}  // namespace logos::restricted
