#pragma once

#include <QString>
#include <QStringList>

// The Qt QML modules a sandboxed ui_qml app may import, as directories under
// each of Qt's import roots (submodules included). Every other Qt module is
// blocked: QtWebView, QtWebEngine and QtRemoteObjects, for example, open
// connections of their own that the deny-all network manager never sees.
//
// QML holds QtQml's builtins; QtQuick.Dialogs' non-native dialogs import
// Qt.labs.folderlistmodel, and QtQuick.Controls' TableViewDelegate imports
// Qt.labs.qmlmodels.
//
// This holds only while Basecamp's own process loads none of the other Qt QML
// modules (linked, or imported by the shell's QML): Qt imports a module whose
// types are already registered in the process without reading its qmldir.
inline const QStringList& kAllowedQtModules()
{
    static const QStringList v = {
        QStringLiteral("QtQuick"),
        QStringLiteral("QtQml"),
        QStringLiteral("QtCore"),
        QStringLiteral("QML"),
        QStringLiteral("Qt/labs/folderlistmodel"),
        QStringLiteral("Qt/labs/qmlmodels"),
    };
    return v;
}
