#pragma once

#include <QObject>
#include <QString>
#include <QtQml/qqml.h>

// Which top-level section of the shell is in front.
class ShellSection : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use ShellSection.Workspace etc.; not instantiable.")
public:
    enum Value {
        Workspace = 0,       // the open apps, or home (Legacy: WorkspaceArea)
        AppManager = 1,      // the Apps slot's app (DefaultApps.h), hoisted into the stack
        PackageManager = 2,  // the Packages slot's app (DefaultApps.h), hoisted into the stack
        Settings = 3,        // the shell core's Settings view (ContentViews.qml)
    };
    Q_ENUM(Value)

    static QString toString(Value v) {
        switch (v) {
        case Workspace:      return QStringLiteral("workspace");
        case AppManager:     return QStringLiteral("app_manager");
        case PackageManager: return QStringLiteral("package_manager");
        case Settings:       return QStringLiteral("settings");
        }
        return QString();
    }

    static bool isValid(int v) {
        return v >= Workspace && v <= Settings;
    }

    // Its name in Basecamp's API (basecamp.api.frame); "" for none.
    static QString nameOf(int v) {
        return isValid(v) ? toString(Value(v)) : QString();
    }

    // The section named `name`, or -1.
    static int fromName(const QString& name) {
        for (int v = Workspace; v <= Settings; ++v) {
            if (toString(Value(v)) == name) return v;
        }
        return -1;
    }
};
