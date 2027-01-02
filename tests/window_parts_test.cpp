// srcdeps: WindowParts.cpp WorkspaceArea.cpp ShellDevQml.cpp
// libdeps: Logos::DesignSystem
//
// F6 and Shift+F6 go from one part of the window to the next [G1484]: from an app, which keeps Tab for itself, to the tabs, to the
// sidebar and back. With keys alone.
#include "WindowParts.h"
#include "WorkspaceArea.h"

#include <QtTest/QtTest>
#include <QApplication>
#include <QDialog>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QShortcut>
#include <QTabBar>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

// An app's view as a confined one is: one widget, which takes every key for its app, Tab too.
class AppView final : public QWidget {
    Q_OBJECT
public:
    AppView() { setFocusPolicy(Qt::StrongFocus); }
    QStringList heard;

protected:
    bool focusNextPrevChild(bool) override { return false; }
    void keyPressEvent(QKeyEvent* key) override { hear({}, key); }
    void keyReleaseEvent(QKeyEvent* key) override { hear(QStringLiteral("up "), key); }

private:
    // Shift by itself is left out: the person lets it go in the app that Shift+F6 went to.
    void hear(const QString& how, const QKeyEvent* key)
    {
        if (key->key() != Qt::Key_Shift && key->key() != Qt::Key_Control) heard << how + QKeySequence(key->key()).toString();
    }
};

// The window: a sidebar of QML with two buttons, and the real workspace beside it.
struct TheWindow {
    TheWindow()
    {
        load(&sidebar, R"(Column {
            Button { objectName: "first"; text: "first" }
            Button { objectName: "second"; text: "second" }
        })");
        auto* row = new QHBoxLayout(&window);
        row->addWidget(&sidebar);
        row->addWidget(&workspace, 1);
        window.resize(1000, 600);
        window.show();
        QObject::connect(&workspace, &WorkspaceArea::pluginClosed, &workspace, [this](const QString& app) {   // as the shell does
            closed << app;
            workspace.removePluginDock(app);
        });
    }
    void load(QQuickWidget* page, const QByteArray& content)
    {
        QFile qml(dir.filePath(QStringLiteral("Page%1.qml").arg(++pages)));
        if (!qml.open(QIODevice::WriteOnly)) qFatal("no file");
        qml.write("import QtQuick\nimport QtQuick.Controls.Basic\n" + content);
        qml.close();
        page->setSource(QUrl::fromLocalFile(qml.fileName()));
        if (page->status() != QQuickWidget::Ready) qFatal("the test's own page does not load; are Qt's QML modules there?");
    }
    template <typename View = AppView>
    View* open(const QString& app)
    {
        auto* view = new View;
        workspace.addPluginDock(view, app, app);
        settle();
        return view;
    }
    static void settle() { for (int i = 0; i < 20; ++i) QCoreApplication::processEvents(); }
    void press(Qt::Key key, Qt::KeyboardModifiers held = {})
    {
        QTest::keyClick(window.windowHandle(), key, held);   // at the window, where the desktop's keys come in
        settle();
    }
    QString at() const
    {
        const QWidget* w = QApplication::focusWidget();
        if (w == &sidebar) {
            const QQuickItem* item = sidebar.quickWindow()->activeFocusItem();
            return item ? item->objectName() + (item->property("visualFocus").toBool() ? QStringLiteral(", shown") : QString()) : QStringLiteral("sidebar");
        }
        if (const auto* bar = qobject_cast<const QTabBar*>(w)) return QStringLiteral("tab ") + bar->tabText(bar->currentIndex());
        for (const QString& app : workspace.dockOrder())
            if (w && workspace.dockFor(app)->isAncestorOf(w)) return app;
        return w ? QString::fromLatin1(w->metaObject()->className()) : QStringLiteral("nowhere");
    }

    QTemporaryDir dir;
    int pages = 0;
    QWidget window;
    QQuickWidget sidebar;
    QObject backend;
    WorkspaceArea workspace{&backend};   // with the Welcome page's tab
    QStringList closed;
    WindowParts* parts = new WindowParts(&window, [this] { return QList<QWidget*>(workspace.parts()) << &sidebar; }, [this] { workspace.closeAppInFront(); });
};

} // namespace

class WindowPartsTest final : public QObject {
    Q_OBJECT

private slots:
    void fromAnAppToAnotherAndBack()
    {
        TheWindow w;
        AppView* wallet = w.open(QStringLiteral("Wallet"));
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        chat->setFocus();
        w.press(Qt::Key_Tab);
        QCOMPARE(w.at(), QStringLiteral("Chat"));   // it stays in the app
        QCOMPARE(chat->heard, (QStringList{QStringLiteral("Tab"), QStringLiteral("up Tab")}));

        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("tab Chat"));
        w.press(Qt::Key_Left);
        QCOMPARE(w.at(), QStringLiteral("tab Wallet"));
        w.press(Qt::Key_F6, Qt::ShiftModifier);
        QCOMPARE(w.at(), QStringLiteral("Wallet"));
        w.press(Qt::Key_A);
        QCOMPARE(wallet->heard, (QStringList{QStringLiteral("A"), QStringLiteral("up A")}));   // and nothing of F6
        QCOMPARE(chat->heard.size(), 2);

        w.press(Qt::Key_F6, Qt::ShiftModifier);
        QCOMPARE(w.at(), QStringLiteral("first, shown"));   // a person can see it
        w.press(Qt::Key_Tab);
        QCOMPARE(w.at(), QStringLiteral("second, shown"));
        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("Wallet"));
        w.press(Qt::Key_F6);
        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("second, shown"));   // where it was
    }

    void theTabShowsThatItHasTheKeyboard()
    {
        TheWindow w;
        w.open(QStringLiteral("Chat"))->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        const auto underline = [&w] {   // the last line of the bar, under the tab's name
            const QTabBar* bar = nullptr;
            for (const QTabBar* each : w.workspace.findChildren<QTabBar*>()) if (each->isVisible()) bar = each;
            if (!bar) return QColor();
            const QImage drawn = const_cast<QTabBar*>(bar)->grab().toImage();
            return drawn.pixelColor(int(bar->tabRect(bar->currentIndex()).center().x() * drawn.devicePixelRatio()), drawn.height() - 1);
        };
        const QColor before = underline();
        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("tab Chat"));
        QVERIFY2(before.isValid() && qAbs(underline().lightness() - before.lightness()) > 100,
                 qPrintable(before.name() + QStringLiteral(" and ") + underline().name()));
        w.press(Qt::Key_F6);
        QCOMPARE(underline(), before);
    }

    // On macOS and Windows an app's view is a page of QML in the shell's own window. Tab leaves it there after the last item, also when that one
    // takes Tab itself, as an editor does. F6 leaves it from everywhere.
    void outOfAPageOfQml()
    {
        TheWindow w;
        auto* page = w.open<QQuickWidget>(QStringLiteral("Notes"));
        w.load(page, R"(Column {
            TextField { objectName: "title" }
            TextArea { objectName: "code"; Keys.onTabPressed: insert(cursorPosition, "\t") }
        })");
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        const auto at = [page] {
            const QQuickItem* item = page->quickWindow()->activeFocusItem();
            return item ? item->objectName() : QString();
        };
        w.sidebar.setFocus();
        w.press(Qt::Key_F6);
        QCOMPARE(at(), QStringLiteral("title"));
        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("tab Notes"));
        w.press(Qt::Key_F6, Qt::ShiftModifier);
        w.press(Qt::Key_Tab);
        QCOMPARE(at(), QStringLiteral("code"));
        w.press(Qt::Key_Tab);
        QVERIFY2(w.at() != QLatin1String("Notes"), qPrintable(w.at()));
    }

    void sideBySide()
    {
        TheWindow w;
        w.open(QStringLiteral("Wallet"));
        w.open(QStringLiteral("Chat"))->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        w.press(Qt::Key_L, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(w.workspace.layoutMode(), QStringLiteral("sideBySide"));
        w.workspace.dockFor(QStringLiteral("Wallet"))->widget()->setFocus();
        QStringList seen;
        for (int i = 0; i < 3; ++i) {
            w.press(Qt::Key_F6);
            seen << w.at();
        }
        QVERIFY2(seen.contains(QStringLiteral("Wallet")) && seen.contains(QStringLiteral("Chat")) && seen.contains(QStringLiteral("first, shown")),
                 qPrintable(seen.join(QStringLiteral("; "))));
    }

    void theWindowKnowsThatItWasUsed_data()
    {
        QTest::addColumn<QString>("by");
        for (const char* by : {"a click", "a finger", "the wheel", "a key", "a key that no app hears"}) QTest::addRow("%s", by) << QString::fromLatin1(by);
    }

    // An app that comes by itself takes the front only before that [G1517].
    void theWindowKnowsThatItWasUsed()
    {
        QFETCH(QString, by);
        TheWindow w;
        w.open(QStringLiteral("Chat"))->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        QWindow* window = w.window.windowHandle();
        const QPoint at = w.window.rect().center();

        QTest::mouseMove(window, at);
        w.press(Qt::Key_Alt, Qt::AltModifier);   // as on the way to another window
        for (const auto key : {Qt::Key_A, Qt::Key_Space}) w.press(key);   // and as who was typing when the window before this one ended
        QDialog sheet(&w.window);
        sheet.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sheet));
        QTest::mouseClick(sheet.windowHandle(), Qt::LeftButton, {}, {5, 5});
        sheet.close();
        w.settle();
        QVERIFY(!w.parts->wasUsed());

        if (by == QLatin1String("a click")) QTest::mouseClick(window, Qt::LeftButton, {}, at);
        else if (by == QLatin1String("a finger")) QTest::touchEvent(window, QTest::createTouchDevice()).press(0, at).commit();
        else if (by == QLatin1String("the wheel")) QTest::wheelEvent(window, at, {0, -120});
        else w.press(by == QLatin1String("a key") ? Qt::Key_Down : Qt::Key_F6);
        w.settle();
        QVERIFY(w.parts->wasUsed());
    }

    // Neither an app's own shortcut nor one of the shell's gets it.
    void noShortcutTakesIt()
    {
        TheWindow w;
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        chat->setFocus();
        int taken = 0;
        auto* shortcut = new QShortcut(QKeySequence(Qt::Key_F6), chat);
        connect(shortcut, &QShortcut::activated, this, [&] { ++taken; });
        connect(shortcut, &QShortcut::activatedAmbiguously, this, [&] { ++taken; });
        w.press(Qt::Key_F6);
        QCOMPARE(w.at(), QStringLiteral("tab Chat"));
        QCOMPARE(taken, 0);
        // With Ctrl or Alt it is not this key.
        chat->setFocus();
        w.press(Qt::Key_F6, Qt::ControlModifier);
        QCOMPARE(w.at(), QStringLiteral("Chat"));
        QCOMPARE(chat->heard.size(), 2);
    }

    // Ctrl+W closes the app in front [G1545], wherever the keyboard is. An app that has a use for it itself never hears it, and the one
    // that comes in front hears nothing of the key's end.
    void ctrlWClosesTheAppInFront()
    {
        TheWindow w;
        AppView* wallet = w.open(QStringLiteral("Wallet"));
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        int taken = 0;
        auto* shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_W), chat);
        connect(shortcut, &QShortcut::activated, this, [&] { ++taken; });
        connect(shortcut, &QShortcut::activatedAmbiguously, this, [&] { ++taken; });
        chat->setFocus();
        QTest::keyPress(w.window.windowHandle(), Qt::Key_W, Qt::ControlModifier);
        w.settle();
        wallet->setFocus();
        for (int i = 0; i < 3; ++i) {   // it is held
            QKeyEvent again(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, {}, true);
            QCoreApplication::sendEvent(w.window.windowHandle(), &again);
        }
        QTest::keyRelease(w.window.windowHandle(), Qt::Key_W);   // Ctrl came up first
        w.settle();
        QCOMPARE(w.closed, QStringList{QStringLiteral("Chat")});
        QCOMPARE(taken, 0);
        QCOMPARE(wallet->heard, QStringList());

        w.press(Qt::Key_W);   // the letter is the app's
        QCOMPARE(wallet->heard, (QStringList{QStringLiteral("W"), QStringLiteral("up W")}));
        w.sidebar.setFocus();
        w.press(Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(w.closed, (QStringList{QStringLiteral("Chat"), QStringLiteral("Wallet")}));
        w.press(Qt::Key_W, Qt::ControlModifier);   // the welcome page stays
        QCOMPARE(w.closed.size(), 2);

        w.open(QStringLiteral("Notes"));
        QDialog sheet(&w.window);
        sheet.setWindowModality(Qt::WindowModal);
        sheet.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sheet));
        w.press(Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(w.closed.size(), 2);
    }

    void aHeldKeyIsNobodysOnceCtrlIsUp_data()
    {
        QTest::addColumn<int>("after");
        QTest::newRow("the same letter") << int(Qt::Key_W);
        QTest::newRow("another letter") << 0x0426;   // a Russian layout on Linux: Qt has W for this key only while Ctrl is down
    }
    void aHeldKeyIsNobodysOnceCtrlIsUp()
    {
        QFETCH(int, after);
        TheWindow w;
        AppView* notes = w.open(QStringLiteral("Notes"));
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        const auto key = [&](QEvent::Type type, int letter, Qt::KeyboardModifiers held, bool again) {
            QKeyEvent event(type, letter, held, 25, 13, 0, {}, again);   // the key itself: X11's number for it, and macOS'
            QCoreApplication::sendEvent(w.window.windowHandle(), &event);
            w.settle();
        };
        chat->setFocus();
        key(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, false);
        QCOMPARE(w.closed, QStringList{QStringLiteral("Chat")});
        notes->setFocus();
        for (int i = 0; i < 3; ++i) {   // X11 tells of an end before each
            key(QEvent::KeyRelease, after, {}, true);
            key(QEvent::KeyPress, after, {}, true);
        }
        QCOMPARE(notes->heard, QStringList());
        key(QEvent::KeyRelease, after, {}, false);
        QCOMPARE(notes->heard, QStringList());

        key(QEvent::KeyPress, after, {}, false);
        key(QEvent::KeyRelease, after, {}, false);
        QCOMPARE(notes->heard.size(), 2);

        // Without an end of the key a press is a new one on macOS, which tells of none under Cmd. Elsewhere it is the key that is held: on
        // Windows Qt makes a new press of its repeat when Ctrl comes up, and when it goes down again.
        AppView* wallet = w.open(QStringLiteral("Wallet"));
        wallet->setFocus();
        key(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, false);
        QCOMPARE(w.closed.size(), 2);
        notes->setFocus();
        key(QEvent::KeyPress, after, {}, false);
#ifdef Q_OS_MACOS
        QCOMPARE(notes->heard.size(), 3);
        key(QEvent::KeyRelease, after, {}, false);
        QCOMPARE(notes->heard.size(), 4);
        w.open(QStringLiteral("Maps"));
        key(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, false);
        QCOMPARE(w.closed.size(), 3);
        w.open(QStringLiteral("Mail"));
        key(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, false);
        QCOMPARE(w.closed.size(), 4);
#else
        QCOMPARE(notes->heard.size(), 2);
        key(QEvent::KeyPress, Qt::Key_W, Qt::ControlModifier, false);
        QCOMPARE(w.closed.size(), 2);
        key(QEvent::KeyRelease, Qt::Key_W, Qt::ControlModifier, false);
        key(QEvent::KeyPress, after, {}, false);
        QCOMPARE(notes->heard.size(), 3);
#endif
    }

    // The end of the key may go to another window. Then the next press is the app's.
    void aHeldKeyIsForgottenWithTheWindow()
    {
        TheWindow w;
        AppView* notes = w.open(QStringLiteral("Notes"));
        w.open(QStringLiteral("Chat"))->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        QTest::keyPress(w.window.windowHandle(), Qt::Key_W, Qt::ControlModifier);
        w.settle();
        QCOMPARE(w.closed, QStringList{QStringLiteral("Chat")});
        QWidget other;
        other.show();
        other.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&other));
        w.settle();
        w.window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        notes->setFocus();
        w.press(Qt::Key_W);
        QCOMPARE(notes->heard, (QStringList{QStringLiteral("W"), QStringLiteral("up W")}));
    }

#ifdef Q_OS_WIN
    // With a layout of other letters Qt may have such a letter for the key. AltGr is Ctrl and Alt there, and what it types is the app's.
    void theKeyOfAnotherLayoutClosesToo()
    {
        TheWindow w;
        AppView* notes = w.open(QStringLiteral("Notes"));
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        const auto key = [&](QEvent::Type type, Qt::KeyboardModifiers held) {
            QKeyEvent event(type, 0x0426, held, 0x11, 'W', 0);   // a Russian one
            QCoreApplication::sendEvent(w.window.windowHandle(), &event);
            w.settle();
        };
        chat->setFocus();
        key(QEvent::KeyPress, Qt::ControlModifier | Qt::AltModifier);
        key(QEvent::KeyRelease, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(w.closed, QStringList());
        QCOMPARE(chat->heard.size(), 2);
        key(QEvent::KeyPress, Qt::ControlModifier);
        notes->setFocus();
        key(QEvent::KeyRelease, {});
        QCOMPARE(w.closed, QStringList{QStringLiteral("Chat")});
        QCOMPARE(notes->heard, QStringList());
    }

    // As Windows tells of it. When Ctrl goes up or down while W is held, Qt has the next repeat for a new press.
    void aHeldKeyIsNobodysAsWindowsTellsOfIt()
    {
        if (QGuiApplication::platformName() != QLatin1String("windows")) {   // only Qt's own platform for Windows reads them: this row again, there
            QProcess there;
            QProcessEnvironment with = QProcessEnvironment::systemEnvironment();
            with.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("windows"));
            there.setProcessEnvironment(with);
            there.setProcessChannelMode(QProcess::MergedChannels);
            there.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(QTest::currentTestFunction())});
            QVERIFY2(there.waitForFinished(60000), qPrintable(there.errorString()));
            const QByteArray said = there.readAll();
            QVERIFY2(there.exitStatus() == QProcess::NormalExit && there.exitCode() == 0, said.constData());
            QVERIFY2(said.contains(QByteArrayLiteral("PASS   : WindowPartsTest::") + QTest::currentTestFunction()), said.constData());
            return;
        }
        TheWindow w;
        AppView* notes = w.open(QStringLiteral("Notes"));
        AppView* chat = w.open(QStringLiteral("Chat"));
        const HWND window = reinterpret_cast<HWND>(w.window.winId());
        SendMessageW(window, WM_SETFOCUS, 0, 0);   // no desktop is needed
        bool ctrl = false;
        const auto key = [&](UINT message, WPARAM which, LPARAM place, bool again) {
            if (which == VK_CONTROL) ctrl = message == WM_KEYDOWN;
            BYTE held[256] = {};
            if (ctrl) held[VK_CONTROL] = held[VK_LCONTROL] = 0x80;
            SetKeyboardState(held);
            const LPARAM how = message == WM_KEYUP ? 0xC0000000 : again ? 0x40000000 : 0;
            PostMessageW(window, message, which, how | place << 16 | 1);
            w.settle();
        };
        chat->setFocus();
        key(WM_KEYDOWN, 'W', 0x11, false);
        key(WM_KEYUP, 'W', 0x11, false);
        QCOMPARE(chat->heard, (QStringList{QStringLiteral("W"), QStringLiteral("up W")}));   // the messages arrive
        key(WM_KEYDOWN, VK_CONTROL, 0x1D, false);
        key(WM_KEYDOWN, 'W', 0x11, false);
        QCOMPARE(w.closed, QStringList{QStringLiteral("Chat")});
        notes->setFocus();
        for (int i = 0; i < 3; ++i) key(WM_KEYDOWN, 'W', 0x11, true);
        QCOMPARE(w.closed.size(), 1);
        key(WM_KEYUP, VK_CONTROL, 0x1D, false);
        for (int i = 0; i < 3; ++i) key(WM_KEYDOWN, 'W', 0x11, true);
        QCOMPARE(notes->heard, QStringList());
        key(WM_KEYDOWN, VK_CONTROL, 0x1D, false);
        for (int i = 0; i < 3; ++i) key(WM_KEYDOWN, 'W', 0x11, true);
        QCOMPARE(w.closed.size(), 1);
        key(WM_KEYUP, VK_CONTROL, 0x1D, false);
        key(WM_KEYUP, 'W', 0x11, false);
        QCOMPARE(notes->heard, QStringList());

        key(WM_KEYDOWN, 'W', 0x11, false);   // the next press is the app's
        key(WM_KEYUP, 'W', 0x11, false);
        QCOMPARE(notes->heard, (QStringList{QStringLiteral("W"), QStringLiteral("up W")}));
    }
#endif

    void notBehindASheet()
    {
        TheWindow w;
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        chat->setFocus();
        QDialog sheet(&w.window);
        sheet.setWindowModality(Qt::WindowModal);
        sheet.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sheet));
        w.press(Qt::Key_F6);
        QCOMPARE(w.window.focusWidget(), chat);   // where the keyboard is again when the sheet goes
    }

    void notBehindAMenu()
    {
        TheWindow w;
        AppView* chat = w.open(QStringLiteral("Chat"));
        QVERIFY(QTest::qWaitForWindowActive(&w.window));
        chat->setFocus();
        QMenu menu;
        menu.addAction(QStringLiteral("Close"));
        menu.popup(w.window.mapToGlobal(QPoint(100, 100)));
        QCOMPARE(QApplication::activePopupWidget(), &menu);
        w.press(Qt::Key_F6);
        QCOMPARE(w.window.focusWidget(), chat);
    }

    // "Loading App Manager…" has no place for the keyboard.
    void aPartWithoutAPlaceIsPassedOver()
    {
        QWidget window;
        auto* row = new QHBoxLayout(&window);
        auto* loading = new QLabel(QStringLiteral("Loading App Manager…"));
        auto* field = new QLineEdit;
        row->addWidget(loading);
        row->addWidget(field);
        new WindowParts(&window, [=] { return QList<QWidget*>{loading, field}; });
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        field->clearFocus();
        QTest::keyClick(window.windowHandle(), Qt::Key_F6);
        QVERIFY(field->hasFocus());
        QTest::keyClick(window.windowHandle(), Qt::Key_F6);
        QVERIFY(field->hasFocus());
    }
};

QTEST_MAIN(WindowPartsTest)
#include "window_parts_test.moc"
