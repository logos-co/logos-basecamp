// srcdeps: ShellCore.cpp ShellFrame.cpp FrameClient.cpp FrameService.cpp OpenAppsStore.cpp ShellDevQml.cpp ShellPicture.cpp ShortcutBridge.cpp
// libdeps: Logos::DesignSystem
//
// ShellCore with a frame of the test's own, over Basecamp's frame service (a
// real FrameService on a fake host): the views the host gives are kept by app
// name, a stopped app gets its panel before the frame shows it, and what the
// frame and the panels ask reaches Basecamp through FrameClient. No Legacy
// code is built in. The shell's QML isn't in unit tests, so the core's views
// load nothing here; tests/qml and the UI tests cover them.

#include "FrameClient.h"
#include "ShellCore.h"
#include "ShellSections.h"
#include "fake_shell_host.h"

#include <QAbstractItemModel>
#include <QPointer>
#include <QQuickWidget>
#include <QShortcut>
#include <QSignalSpy>
#include <QtTest/QtTest>

namespace {

// Places nothing: what is in front is the test's to say, or a stopped app's
// panel, which takes its view's place unannounced.
class FakeFrame : public ShellFrame {
public:
    explicit FakeFrame(const ShellFrameParts& parts)
        : ShellFrame(parts), given(parts), area(new QWidget(this))
    {
        connect(parts.api->apps(), &QAbstractItemModel::dataChanged, this, [this](const QModelIndex& row) {
            const FrameClient::App app = api()->at(row.row());
            if (app.stopped) front = qobject_cast<QQuickWidget*>(views().stoppedPanel(app.name));
        });
    }
    ~FakeFrame() override
    {
        if (!closesOnItsWayOut.isEmpty()) api()->close(closesOnItsWayOut);
    }

    ShellFrameParts given;
    QWidget* area;
    QPointer<QQuickWidget> front;
    QString closesOnItsWayOut;

    QQuickWidget* viewInFront() const override { return front; }
    QWidget* contentArea() const override { return area; }
    int tooltipListeners() const { return receivers(SIGNAL(tooltipRequested(QString,QPointF))); }
};

struct Shell {
    FakeShellHost host;
    FakeFrame* frame = nullptr;
    ShellCore core{&host, [this](const ShellFrameParts& parts) {
        frame = new FakeFrame(parts);
        return frame;
    }};
    FrameService& service() { return host.service(); }
    QStringList& calls() { return host.frameHost().calls; }
};

// An app's view with a Ctrl+K shortcut.
QQuickWidget* makeShortcutPane(QWidget* parent)
{
    auto* pane = new QQuickWidget(parent);
    pane->setSource(QUrl(QStringLiteral("data:text/plain,") + QString::fromUtf8(QByteArray(
        "import QtQuick\nItem { Shortcut { sequence: \"Ctrl+K\" } }\n").toPercentEncoding())));
    return pane;
}

void pump()
{
    for (int i = 0; i < 2; ++i) {
        QCoreApplication::sendPostedEvents();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
}

} // namespace

class ShellCoreTest : public QObject {
    Q_OBJECT

private slots:
    void theFrameIsTheCoresAndHasItsParts()
    {
        Shell shell;
        QVERIFY(shell.frame);
        QCOMPARE(shell.frame->parentWidget(), &shell.core);
        QCOMPARE(shell.frame->given.api, shell.core.api());
        QCOMPARE(shell.core.api()->service(), static_cast<QObject*>(&shell.service()));
        QCOMPARE(shell.frame->given.views, &shell.core.views());
        QVERIFY(shell.core.views().settings());
        QCOMPARE(shell.frame->given.backend, &shell.host.backend);
        QCOMPARE(shell.host.observer, static_cast<IShellObserver*>(&shell.core));
    }

    // The view comes before its row, and goes after it.
    void anAppsViewIsKeptByName()
    {
        Shell shell;
        QWidget view;
        QStringList seen;
        QObject watching;
        connect(shell.service().apps(), &QAbstractItemModel::rowsInserted, &watching,
                [&] { seen << (shell.core.views().view("chat_ui") ? "view" : "none"); });
        connect(shell.service().apps(), &QAbstractItemModel::rowsRemoved, &watching,
                [&] { seen << (shell.core.views().view("chat_ui") ? "view" : "none"); });
        shell.host.openView(&view, "chat_ui");
        QCOMPARE(shell.core.views().view("chat_ui"), &view);
        QCOMPARE(shell.core.api()->rowOf("chat_ui"), 0);
        shell.host.closeView(&view, "chat_ui");
        QVERIFY(!shell.core.views().view("chat_ui"));
        QCOMPARE(seen, (QStringList{"view", "view"}));
        shell.core.onPluginWindowRemoveRequested(&view);   // gone: nothing
    }

    // The old row goes while the frame still has the old view.
    void aNewViewOfAnOpenAppReplacesIt()
    {
        Shell shell;
        QWidget earlier, later;
        shell.host.openView(&earlier, "chat_ui");
        shell.service().appStopped("chat_ui");
        QPointer<QWidget> panel = shell.core.views().stoppedPanel("chat_ui");
        QVERIFY(panel);
        QList<QWidget*> seen;
        QObject watching;
        const auto look = [&] { seen << shell.core.views().view("chat_ui"); };
        connect(shell.service().apps(), &QAbstractItemModel::rowsAboutToBeRemoved, &watching, look);
        connect(shell.service().apps(), &QAbstractItemModel::rowsInserted, &watching, look);
        shell.host.openView(&later, "chat_ui");
        QCOMPARE(seen, (QList<QWidget*>{&earlier, &later}));
        QCOMPARE(shell.core.views().view("chat_ui"), &later);
        QCOMPARE(shell.core.api()->count(), 1);
        QVERIFY(!shell.core.api()->at(0).stopped);
        QTRY_VERIFY(!panel);
    }

    // FrameClient: Basecamp's frame, read and asked by type.
    void theClientReadsAndAsksBasecamp()
    {
        Shell shell;
        shell.host.frameHost().titles.insert("chat_ui", "Chat");
        QWidget chat, apps;
        const QString appsName = sectionApp(ShellSection::AppManager);
        shell.host.openView(&chat, "chat_ui");
        shell.host.openView(&apps, appsName);
        FrameClient* client = shell.core.api();
        QCOMPARE(client->count(), 2);
        QCOMPARE(client->at(0).name, QString("chat_ui"));
        QCOMPARE(client->at(0).title, QString("Chat"));
        QCOMPARE(client->at(0).section, int(ShellSection::Workspace));
        QCOMPARE(client->at(1).section, int(ShellSection::AppManager));
        QCOMPARE(client->at(2).name, QString());
        QCOMPARE(client->rowOf(appsName), 1);
        QCOMPARE(client->rowOf("notes_ui"), -1);
        QCOMPARE(client->front(), QString("chat_ui"));
        QCOMPARE(client->section(), int(ShellSection::Workspace));

        QSignalSpy sections(client, &FrameClient::sectionChanged);
        QSignalSpy fronts(client, &FrameClient::frontChanged);
        QVERIFY(client->go(ShellSection::Settings));
        QCOMPARE(client->section(), int(ShellSection::Settings));
        QVERIFY(!client->go(-1));
        QVERIFY(client->bringToFront({}));
        QVERIFY(!client->bringToFront(appsName));
        QVERIFY(client->close("chat_ui"));
        QVERIFY(!client->close(appsName));
        QVERIFY(client->reopen(appsName));
        QVERIFY(client->open("notes_ui"));
        QVERIFY(!client->open({}));
        QTRY_COMPARE(shell.calls(),
                     (QStringList{"unload chat_ui", "restart " + appsName, "load notes_ui"}));
        QCOMPARE(sections.size(), 1);
        QCOMPARE(fronts.size(), 2);
    }

    // The core's panel is there by the time the frame hears of the stop.
    void aStoppedAppGetsItsPanelBeforeTheFrameShowsIt()
    {
        Shell shell;
        QWidget view;
        shell.host.openView(&view, "chat_ui");
        shell.service().appStopped("chat_ui");
        QPointer<QWidget> panel = shell.core.views().stoppedPanel("chat_ui");
        QVERIFY(panel);
        QCOMPARE(shell.frame->front.data(), panel.data());
        pump();
        QVERIFY(panel);   // the core's until its app goes

        // Once only, and only for an app whose view it has.
        shell.service().appStopped("chat_ui");
        QCOMPARE(shell.core.views().stoppedPanel("chat_ui"), panel.data());
        shell.service().appOpened("notes_ui");
        shell.service().appStopped("notes_ui");
        QVERIFY(!shell.core.views().stoppedPanel("notes_ui"));
    }

    // Its Reopen and Close go to Basecamp, which says what happens.
    void aStoppedPanelAsksBasecamp()
    {
        Shell shell;
        QWidget view;
        shell.host.openView(&view, "chat_ui");
        shell.service().appStopped("chat_ui");
        QVERIFY(QMetaObject::invokeMethod(&shell.core, "onStoppedAppReopenRequested",
                                          Q_ARG(QString, "chat_ui")));
        QVERIFY(QMetaObject::invokeMethod(&shell.core, "onStoppedAppCloseRequested",
                                          Q_ARG(QString, "chat_ui")));
        QCOMPARE(shell.calls(), (QStringList{"restart chat_ui", "unload chat_ui"}));
    }

    void aStoppedPanelGoesWithItsApp()
    {
        Shell shell;
        QWidget view;
        shell.host.openView(&view, "chat_ui");
        shell.service().appStopped("chat_ui");
        QPointer<QWidget> panel = shell.core.views().stoppedPanel("chat_ui");
        QVERIFY(panel);
        shell.host.closeView(&view, "chat_ui");
        QTRY_VERIFY(!panel);
    }

    // The frame's tooltips show over everything: the core's overlay.
    void theCoreShowsTheFramesTooltips()
    {
        Shell shell;
        QCOMPARE(shell.frame->tooltipListeners(), 1);
    }

    // The shortcuts in force are those of the frame's view in front.
    void shortcutsFollowTheViewInFront()
    {
        Shell shell;
        shell.core.show();
        QQuickWidget* pane = makeShortcutPane(shell.frame);
        QTRY_COMPARE(pane->status(), QQuickWidget::Ready);
        pane->show();
        pump();
        QCOMPARE(shell.core.findChildren<QShortcut*>().size(), 0);

        shell.frame->front = pane;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 1);

        shell.frame->front = nullptr;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 0);
    }

    // A stopped app's shortcuts go with its view, whether or not the frame
    // says what's in front changed.
    void aStoppedAppsShortcutsGo()
    {
        Shell shell;
        shell.core.show();
        QQuickWidget* pane = makeShortcutPane(shell.frame);
        QTRY_COMPARE(pane->status(), QQuickWidget::Ready);
        pane->show();
        shell.host.openView(pane, "chat_ui");
        shell.frame->front = pane;
        emit shell.frame->viewInFrontChanged();
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 1);

        shell.service().appStopped("chat_ui");
        QTRY_COMPARE(shell.core.findChildren<QShortcut*>().size(), 0);
    }

    // The offline notice floats over the frame's content wherever the frame
    // puts it, moved or resized.
    void theOfflineNoticeFollowsTheContent()
    {
        FakeShellHost host;
        host.backend.setProperty("online", false);
        FakeFrame* frame = nullptr;
        ShellCore core(&host, [&frame](const ShellFrameParts& parts) {
            frame = new FakeFrame(parts);
            return frame;
        });
        core.resize(400, 300);
        core.show();
        QVERIFY(QTest::qWaitForWindowExposed(&core));
        auto* toast = core.findChild<QQuickWidget*>("offlineToast");
        QVERIFY(toast && !toast->isHidden());
        const auto over = [&] { return QRect(frame->area->mapTo(&core, QPoint()), frame->area->size()); };

        frame->area->setGeometry(0, 0, 200, 100);
        QTRY_COMPARE(toast->geometry(), over());
        frame->area->move(60, 40);
        QTRY_COMPARE(toast->geometry(), over());
    }

    void theHostLetsGoOfTheCore()
    {
        FakeShellHost host;
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) { return new FakeFrame(parts); });
            core.detachFromHost();
            QVERIFY(!host.observer);
            host.setObserver(&core);
        }
        QVERIFY(!host.observer);
    }

    // The core watches the frame's content (for the offline notice). The
    // frame goes first, and is no longer asked for its content as it goes:
    // a half-destroyed frame has no contentArea() to call.
    void theFrameGoesFirstUnasked()
    {
        FakeShellHost host;
        host.backend.setProperty("online", false);
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) { return new FakeFrame(parts); });
            core.show();
            QVERIFY(QTest::qWaitForWindowExposed(&core));
        }
        QVERIFY(!host.observer);
    }

    // Nothing the frame asks on its way out reaches Basecamp.
    void whatTheFrameAsksOnItsWayOutGoesNowhere()
    {
        FakeShellHost host;
        QWidget view;
        {
            ShellCore core(&host, [](const ShellFrameParts& parts) {
                auto* frame = new FakeFrame(parts);
                frame->closesOnItsWayOut = QStringLiteral("chat_ui");
                return frame;
            });
            host.openView(&view, "chat_ui");
        }
        QVERIFY(host.frameHost().calls.isEmpty());
    }
};

QTEST_MAIN(ShellCoreTest)
#include "shell_core_test.moc"
