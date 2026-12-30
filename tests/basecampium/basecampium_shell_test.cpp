// Basecampium (shells/basecampium/), loaded as Basecamp loads a shell and run
// on shell-preview's fixture host: a tab bar with the New tab, marked, over
// Home's Welcome page; Settings, when Basecamp shows it, with its own tab; a
// click on the New tab brings the Welcome page back; and the core's
// shortcuts reach the page in front (Ctrl+K, search).

#include "FixtureShellHost.h"
#include "IShellView.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMainWindow>
#include <QPluginLoader>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWidget>
#include <QShortcut>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace {

// By the QObject tree, then the item tree: a Repeater's items are only in
// the second.
QQuickItem* findIn(QQuickWidget* view, const QString& objectName)
{
    auto* root = view ? qobject_cast<QQuickItem*>(view->rootObject()) : nullptr;
    if (!root) return nullptr;
    if (auto* found = root->findChild<QQuickItem*>(objectName)) return found;
    const auto walk = [&objectName](const auto& self, QQuickItem* item) -> QQuickItem* {
        const auto children = item->childItems();
        for (QQuickItem* child : children) {
            if (child->objectName() == objectName) return child;
            if (QQuickItem* found = self(self, child)) return found;
        }
        return nullptr;
    };
    return walk(walk, root);
}

} // namespace

class BasecampiumShellTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_temp;
    QPluginLoader m_loader{QStringLiteral(BASECAMPIUM_PLUGIN)};
    IShellView* m_view = nullptr;
    std::unique_ptr<FixtureShellHost> m_host;
    std::unique_ptr<QMainWindow> m_window;
    QWidget* m_shell = nullptr;

    QObject* frame() const
    {
        return m_host->backendObject()->property("frame").value<QObject*>();
    }
    QQuickWidget* tabs() const
    {
        return m_shell->findChild<QQuickWidget*>(QStringLiteral("basecampium.tabsView"));
    }
    QQuickWidget* newTab() const
    {
        return m_shell->findChild<QQuickWidget*>(QStringLiteral("basecampium.newTabView"));
    }
    QStackedWidget* pages() const
    {
        return m_shell->findChild<QStackedWidget*>(QStringLiteral("basecampium.pages"));
    }
    int tabCount() const
    {
        return findIn(tabs(), QStringLiteral("basecampium.tabBar"))->property("count").toInt();
    }
    int marked() const
    {
        return findIn(tabs(), QStringLiteral("basecampium.tabBar"))->property("currentIndex").toInt();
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
        QVERIFY2(m_view, "Basecampium is not an IShellView");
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

    void itOpensOnTheNewTab()
    {
        QVERIFY(tabs() && newTab());
        QVERIFY2(tabs()->errors().isEmpty(), qPrintable(tabs()->errors().value(0).toString()));
        QVERIFY2(newTab()->errors().isEmpty(), qPrintable(newTab()->errors().value(0).toString()));
        QCOMPARE(tabCount(), 1);
        QCOMPARE(marked(), 0);
        QQuickItem* tab = findIn(tabs(), QStringLiteral("basecampium.newTab"));
        QVERIFY(tab);
        QCOMPARE(tab->property("text").toString(), QStringLiteral("New tab"));
        // Home's page, on the fixture's home service, under the bar.
        QVERIFY(newTab()->isVisible());
        QQuickItem* greeting = findIn(newTab(), QStringLiteral("welcomePage.greeting"));
        QVERIFY(greeting && greeting->isVisible());
        QVERIFY(tabs()->geometry().bottom() < newTab()->mapTo(m_shell, QPoint(0, 0)).y() + 1);
    }

    // The core binds the page in front's shortcuts: Ctrl+K reaches the
    // Welcome page's search.
    void theNewTabsShortcutsWork()
    {
        QObject* shortcut = findIn(newTab(), QStringLiteral("welcomePage.searchShortcut"));
        if (!shortcut) shortcut = newTab()->rootObject()->findChild<QObject*>(QStringLiteral("welcomePage.searchShortcut"));
        QVERIFY(shortcut);
        QTRY_VERIFY(m_shell->findChild<QShortcut*>(
            QStringLiteral("shortcutBridge.mirror.welcomePage.searchShortcut")));
        QSignalSpy activated(shortcut, SIGNAL(activated()));
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        QTest::keyClick(m_window.get(), Qt::Key_K, Qt::ControlModifier);
        QTRY_COMPARE(activated.size(), 1);
    }

    // Shown by Basecamp (a link, an intent), Settings has its own tab; a
    // click on the New tab, where it is drawn, brings the Welcome page back.
    void theNewTabLeavesSettings()
    {
        bool shown = false;
        QVERIFY(QMetaObject::invokeMethod(frame(), "go", Q_RETURN_ARG(bool, shown),
                                          Q_ARG(QString, QStringLiteral("settings"))));
        QVERIFY(shown);
        QTRY_COMPARE(tabCount(), 2);
        QCOMPARE(marked(), 1);
        QTRY_VERIFY(!newTab()->isVisible());
        QVERIFY(pages()->currentWidget() != newTab()->parentWidget());

        auto* tab = findIn(tabs(), QStringLiteral("basecampium.newTab"));
        QVERIFY(tab);
        // Drawn once, so the tabs are laid out again: the new one is on the
        // first until then.
        tabs()->grabFramebuffer();
        const QPoint centre = tab->mapToScene(QPointF(tab->width() / 2, tab->height() / 2)).toPoint();
        QVERIFY(tabs()->rect().contains(centre));
        // Nothing covers it.
        QCOMPARE(m_window->childAt(tabs()->mapTo(m_window.get(), centre)), tabs());
        QTest::mouseClick(tabs(), Qt::LeftButton, {}, centre);
        QTRY_COMPARE(frame()->property("section").toString(), QStringLiteral("workspace"));
        QTRY_VERIFY(newTab()->isVisible());
        QCOMPARE(tabCount(), 1);
        QCOMPARE(marked(), 0);
    }
};

QTEST_MAIN(BasecampiumShellTest)
#include "basecampium_shell_test.moc"
