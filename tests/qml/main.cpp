#include <QtQuickTest/quicktest.h>
#include <QtQml/qqml.h>
#include <QAccessible>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQmlContext>
#include <QQmlEngine>
#include <QTemporaryDir>
#ifdef HAVE_LOGOS_DESIGN_SYSTEM
#include <ThemeManager.h>
#include <ThemeStore.h>
#endif

#include "AppsFilterProxy.h"
#include "AppsModel.h"
#include "ModulesFilterProxy.h"
#include "InstallEnums.h"
#include "ShellSections.h"

// The catalogue model, filled by a test as the backend fills it.
class TestAppsModel : public AppsModel {
    Q_OBJECT
public:
    using AppsModel::AppsModel;
    Q_INVOKABLE void setCatalog(const QVariantList& rows) { replaceCatalog(rows); }
    Q_INVOKABLE void install(const QString& name, const QString& version, const QString& installType)
    {
        markInstalled(name, version);
        setInstallType(name, installType);
    }
    Q_INVOKABLE void uninstallAll() { replaceInstalledSet({}, {}); }
};

// What a screen reader does to a control, through Qt's accessibility
// interface: set a value or run an action ("Toggle", "Increase"...). Qt then
// changes the control without the signals a click or a drag sends.
class ScreenReader : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE bool setValue(QQuickItem* item, const QVariant& value)
    {
        const Active active;
        QAccessibleInterface* iface = item ? QAccessible::queryAccessibleInterface(item) : nullptr;
        QAccessibleValueInterface* v = iface ? iface->valueInterface() : nullptr;
        if (!v)
            return false;
        v->setCurrentValue(value);
        return true;
    }
    Q_INVOKABLE bool doAction(QQuickItem* item, const QString& action)
    {
        const Active active;
        QAccessibleInterface* iface = item ? QAccessible::queryAccessibleInterface(item) : nullptr;
        QAccessibleActionInterface* a = iface ? iface->actionInterface() : nullptr;
        if (!a || !a->actionNames().contains(action))
            return false;
        a->doAction(action);
        return true;
    }

private:
    // Controls take their accessible roles (and so their actions) once
    // accessibility is on; off again after, for the tests that follow.
    struct Active {
        Active() { QAccessible::setActive(true); }
        ~Active() { QAccessible::setActive(false); }
    };
};

// A key held down, as the system repeats it: QtTest has no repeats.
class HeldKey : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE void repeat(QQuickItem* item, int key)
    {
        QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(), true);
        QCoreApplication::sendEvent(item->window(), &press);
    }
};

class Setup : public QObject {
    Q_OBJECT
public:
    Setup()
    {
        // The theme store saves the chosen theme; tst_AppearanceView reads
        // its theme files from fixtures/themes.
        QCoreApplication::setOrganizationName("Logos");
        QCoreApplication::setApplicationName("BasecampQmlTests");
        // The app's controls style (the shell plugin sets Basic), not the platform's.
        if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE"))
            qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
#ifdef HAVE_LOGOS_DESIGN_SYSTEM
        Logos::ThemeStore::instance()->addDirectory(
            qEnvironmentVariable("QUICK_TEST_SOURCE_DIR", QUICK_TEST_SOURCE_DIR)
            + "/fixtures/themes");
#endif
    }

public slots:
    void qmlEngineAvailable(QQmlEngine* engine)
    {
#ifdef HAVE_LOGOS_DESIGN_SYSTEM
        // The host's theme object, as ShellCore gives it to ContentViews,
        // and its pictures, as ShellPicture lets the shell's views show them.
        engine->rootContext()->setContextProperty("themeManager", &m_themeManager);
        Logos::ThemeManager::addPictureProvider(engine);
#endif
        engine->rootContext()->setContextProperty("screenReader", &m_screenReader);
        engine->rootContext()->setContextProperty("heldKey", &m_heldKey);
        // A user directory for tst_SettingsPage's fake service: Settings
        // writes there.
        engine->rootContext()->setContextProperty("testUserDirectory", m_userDir.path());
        qmlRegisterUncreatableType<InstallStatus>("Basecamp.Backend", 1, 0,
            "InstallStatus",
            QStringLiteral("Use InstallStatus.Installed etc.; not instantiable."));
        // The sidebar's sections, as main_ui's Basecamp.Backend has them.
        qmlRegisterUncreatableType<ShellSection>("Basecamp.Backend", 1, 0,
            "ShellSection",
            QStringLiteral("Use ShellSection.Workspace etc.; not instantiable."));
        // Home's search (HomeService::search), for the tests' fake services.
        qmlRegisterType<AppsFilterProxy>("BasecampTests", 1, 0, "AppsFilterProxy");
        qmlRegisterType<ModulesFilterProxy>("Basecamp.Backend", 1, 0, "ModulesFilterProxy");
        qmlRegisterType<TestAppsModel>("BasecampTests", 1, 0, "TestAppsModel");
    }

private:
    ScreenReader m_screenReader;
    HeldKey m_heldKey;
    QTemporaryDir m_userDir;
#ifdef HAVE_LOGOS_DESIGN_SYSTEM
    QTemporaryDir m_installDir;
    Logos::ThemeManager m_themeManager{ m_installDir.path() };
#endif
};

QUICK_TEST_MAIN_WITH_SETUP(qml_tests, Setup)

#include "main.moc"
