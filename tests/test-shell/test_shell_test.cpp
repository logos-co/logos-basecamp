// The test shell (shell/), built from the shell API alone, loaded as Basecamp
// loads a shell and run on shell-preview's fixture host: its bar shows the
// sections Basecamp offers; a click on Settings shows Settings, its page in
// front; Settings shows its Repositories page when asked; and a theme
// installed and picked through the theme manager Settings is handed repaints
// the shell's own QML and Settings alike. A shell needs nothing of Basecamp's
// but shell-common and app/interfaces/ (docs/making-a-shell.md).

#include "FixtureShellHost.h"
#include "IShellView.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMainWindow>
#include <QPluginLoader>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace {

// By the QObject tree, then the item tree: a Repeater's items are only in
// the second.
QObject* findIn(QQuickWidget* view, const QString& objectName)
{
    if (!view || !view->rootObject()) return nullptr;
    if (QObject* found = view->rootObject()->findChild<QObject*>(objectName)) return found;
    const auto walk = [&objectName](const auto& self, QQuickItem* item) -> QQuickItem* {
        const auto children = item->childItems();
        for (QQuickItem* child : children) {
            if (child->objectName() == objectName) return child;
            if (QQuickItem* found = self(self, child)) return found;
        }
        return nullptr;
    };
    auto* root = qobject_cast<QQuickItem*>(view->rootObject());
    return root ? walk(walk, root) : nullptr;
}

// What a surface is painted with, with no gradient (the test theme has none).
QColor fill(QObject* surface)
{
    return surface->property("color").value<QColor>();
}

} // namespace

class TestShellTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_temp;
    QPluginLoader m_loader{QStringLiteral(TEST_SHELL_PLUGIN)};
    IShellView* m_view = nullptr;
    std::unique_ptr<FixtureShellHost> m_host;
    std::unique_ptr<QMainWindow> m_window;
    QWidget* m_shell = nullptr;

    QObject* frame() const
    {
        return m_host->backendObject()->property("frame").value<QObject*>();
    }
    QQuickWidget* bar() const
    {
        return m_shell->findChild<QQuickWidget*>(QStringLiteral("testShell.barView"));
    }
    QStackedWidget* pages() const
    {
        return m_shell->findChild<QStackedWidget*>(QStringLiteral("testShell.pages"));
    }
    QQuickWidget* settings() const
    {
        const auto views = m_shell->findChildren<QQuickWidget*>();
        for (QQuickWidget* view : views)
            if (findIn(view, QStringLiteral("settingsPage.view"))) return view;
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_temp.isValid());
        // The fixture host keeps its themes under the temporary folder.
        qputenv("TMPDIR", m_temp.path().toUtf8());
        QVERIFY(QDir().mkpath(m_temp.filePath(QStringLiteral("basecamp-shell-preview/themes"))));

        QVERIFY2(m_loader.load(), qPrintable(m_loader.errorString()));
        m_view = qobject_cast<IShellView*>(m_loader.instance());
        QVERIFY2(m_view, "the test shell is not an IShellView");
        QCOMPARE(m_view->hostAbiVersion(), IShellHost_abi);

        QFile fixture(QStringLiteral(PREVIEW_FIXTURE));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        m_host = std::make_unique<FixtureShellHost>(QJsonDocument::fromJson(fixture.readAll()).object());

        m_window = std::make_unique<QMainWindow>();
        m_shell = m_view->createShell(m_host.get());
        QVERIFY(m_shell);
        m_window->setCentralWidget(m_shell);
        m_window->resize(1280, 860);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }

    void cleanupTestCase()
    {
        if (m_window) m_view->destroyShell(m_window->takeCentralWidget());
        m_window.reset();
    }

    void theBarShowsTheSectionsOffered()
    {
        QQuickWidget* view = bar();
        QVERIFY(view);
        QVERIFY2(view->errors().isEmpty(), qPrintable(view->errors().value(0).toString()));
        QVERIFY(view->rootObject());
        const QStringList sections = frame()->property("sections").toStringList();
        QVERIFY(sections.contains(QStringLiteral("settings")));
        for (const QString& section : sections)
            QVERIFY2(findIn(view, QStringLiteral("testShell.") + section), qPrintable(section));
    }

    // A click on the bar's button, where it is drawn.
    void itShowsSettings()
    {
        QQuickWidget* view = settings();
        QVERIFY(view);
        QVERIFY2(view->errors().isEmpty(), qPrintable(view->errors().value(0).toString()));
        QVERIFY(pages());
        QVERIFY(pages()->currentWidget() != view);
        QVERIFY(!view->isVisible());

        auto* button = qobject_cast<QQuickItem*>(findIn(bar(), QStringLiteral("testShell.settings")));
        QVERIFY(button);
        QVERIFY(button->width() > 0 && button->height() > 0);
        const QPoint centre =
            button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint();
        QVERIFY(bar()->rect().contains(centre));
        // Nothing covers it.
        QCOMPARE(m_window->childAt(bar()->mapTo(m_window.get(), centre)), bar());
        QTest::mouseClick(bar(), Qt::LeftButton, {}, centre);
        QTRY_COMPARE(frame()->property("section").toString(), QStringLiteral("settings"));

        QTRY_COMPARE(pages()->currentWidget(), view);
        QVERIFY(view->isVisible());
        QVERIFY(bar()->isVisible());
    }

    void itOpensRepositories()
    {
        bool shown = false;
        QVERIFY(QMetaObject::invokeMethod(frame(), "go", Q_RETURN_ARG(bool, shown),
                                          Q_ARG(QString, QStringLiteral("settings"))));
        QVERIFY(shown);
        QTRY_VERIFY(settings()->isVisible());
        QObject* page = findIn(settings(), QStringLiteral("settingsPage.view"));
        QVERIFY(page);
        QObject* refresh = findIn(settings(), QStringLiteral("repositories.refreshButton"));
        QVERIFY(refresh);
        QVERIFY(!refresh->property("visible").toBool());

        QVERIFY(QMetaObject::invokeMethod(page, "showRepositories"));
        QTRY_VERIFY(refresh->property("visible").toBool());
    }

    void itSwitchesTheTheme()
    {
        QVERIFY(settings() && settings()->rootContext());
        QObject* themes = settings()->rootContext()->contextProperty(QStringLiteral("themeManager"))
                              .value<QObject*>();
        QVERIFY(themes);
        QObject* barRoot = bar()->rootObject();
        QVERIFY(barRoot);
        QObject* settingsView = findIn(settings(), QStringLiteral("settingsPage.view"));
        QVERIFY(settingsView);
        const QColor navy(QStringLiteral("#102438"));
        QVERIFY(fill(barRoot) != navy);
        QVERIFY(fill(settingsView) != navy);

        QVariantMap installed;
        QVERIFY(QMetaObject::invokeMethod(themes, "install", Q_RETURN_ARG(QVariantMap, installed),
                                          Q_ARG(QUrl, QUrl::fromLocalFile(QStringLiteral(TEST_THEME))),
                                          Q_ARG(QString, QString())));
        QVERIFY2(installed.value(QStringLiteral("ok")).toBool(),
                 qPrintable(installed.value(QStringLiteral("errors")).toStringList().join(u'\n')));
        bool selected = false;
        QVERIFY(QMetaObject::invokeMethod(themes, "select", Q_RETURN_ARG(bool, selected),
                                          Q_ARG(QString, QStringLiteral("test.navy"))));
        QVERIFY(selected);

        // What the shell's own QML and the shared Settings paint, alike.
        QTRY_COMPARE(fill(barRoot), navy);
        QTRY_COMPARE(fill(settingsView), navy);
    }
};

QTEST_MAIN(TestShellTest)
#include "test_shell_test.moc"
