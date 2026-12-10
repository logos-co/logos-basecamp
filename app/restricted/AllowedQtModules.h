#pragma once

#include <QString>
#include <QStringList>

#include <vector>

// The Qt QML modules a sandboxed ui_qml app may import, as directories under
// each of Qt's import roots (submodules included, less kRefusedQtModules()).
// Every other Qt module is blocked: QtWebView, QtWebEngine and QtRemoteObjects,
// for example, open connections of their own that the deny-all network manager
// never sees.
//
// QML holds QtQml's builtins; QtQuick.Controls' TableViewDelegate imports
// Qt.labs.qmlmodels.
//
// This holds only while Basecamp's own process loads none of the other Qt QML
// modules (linked, or imported by the shell's QML): Qt imports a module whose
// types are already registered in the process without reading its qmldir
// (tst_qml_sandbox's aRefusedModuleTheProcessLoadedIsCaughtAtLoad).
// QmlSandbox::refusedModulesInProcess() checks that for kRefusedQtModules()
// before a view loads.
inline const QStringList& kAllowedQtModules()
{
    static const QStringList v = {
        QStringLiteral("QtQuick"),
        QStringLiteral("QtQml"),
        QStringLiteral("QML"),
        QStringLiteral("Qt/labs/qmlmodels"),
    };
    return v;
}

// Qt's modules that hand a view a file path, or write a file where the view
// says (Fable's review of the QML surface design, P1; a planted view did both
// through the sandbox at 70b4d0a). Refused even inside an allowed module's tree
// (QtQuick.Dialogs, QtQuick.LocalStorage), and named here so the load check
// and the shell's own QML (tst_qml_sandbox) can be held to the same list.
// What replaces them is the view surface's Host.pickFile and its save service.
struct RefusedQtModule {
    QString dir;  // under each of Qt's import roots
    QString uri;
    QString why;
};

inline const std::vector<RefusedQtModule>& kRefusedQtModules()
{
    static const std::vector<RefusedQtModule> v = {
        {QStringLiteral("QtCore"), QStringLiteral("QtCore"),
         QStringLiteral("its Settings writes a file where a view says, and StandardPaths names the person's folders")},
        {QStringLiteral("Qt/labs/folderlistmodel"), QStringLiteral("Qt.labs.folderlistmodel"),
         QStringLiteral("its FolderListModel lists any folder the process can read")},
        {QStringLiteral("QtQuick/Dialogs"), QStringLiteral("QtQuick.Dialogs"),
         QStringLiteral("its FileDialog and FolderDialog hand a view a path")},
        {QStringLiteral("QtQuick/LocalStorage"), QStringLiteral("QtQuick.LocalStorage"),
         QStringLiteral("it writes a database outside the view's folder")},
        {QStringLiteral("Qt/labs/settings"), QStringLiteral("Qt.labs.settings"),
         QStringLiteral("its Settings writes a file where a view says")},
        {QStringLiteral("Qt/labs/platform"), QStringLiteral("Qt.labs.platform"),
         QStringLiteral("its FileDialog and FolderDialog hand a view a path")},
    };
    return v;
}
