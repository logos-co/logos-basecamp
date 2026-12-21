// srcdeps: ShellModel.cpp
//
// The shell's model on its own: the open apps, the app in front, the
// destination, and the frame's requests.

#include "ShellModel.h"

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QtTest/QtTest>

class ShellModelTest : public QObject {
    Q_OBJECT

private slots:
    void anOpenAppIsARow()
    {
        ShellModel model;
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        model.add({"package_manager_ui", "Packages", ShellSection::PackageManager, false});
        QCOMPARE(model.rowCount(), 2);
        const QModelIndex chat = model.index(0);
        QCOMPARE(model.data(chat, ShellModel::NameRole).toString(), QString("chat_ui"));
        QCOMPARE(model.data(chat, ShellModel::TitleRole).toString(), QString("Chat"));
        QCOMPARE(model.data(model.index(1), ShellModel::SectionRole).toInt(),
                 int(ShellSection::PackageManager));
        QCOMPARE(model.data(chat, ShellModel::StoppedRole).toBool(), false);
        QCOMPARE(model.roleNames().value(ShellModel::SectionRole), QByteArray("section"));
        QVERIFY(model.app("chat_ui"));
        QVERIFY(!model.app("notes_ui"));
    }

    // Qt's rules for a model, through each change the core makes.
    void itKeepsQtsModelRules()
    {
        ShellModel model;
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        model.add({"notes_ui", "Notes", ShellSection::Workspace, false});
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        model.setStopped("notes_ui");
        model.remove("notes_ui");
        model.remove("chat_ui");
        QCOMPARE(model.rowCount(), 0);
    }

    // A frame sees the old row go before the new one comes.
    void anAppAddedAgainReplacesItself()
    {
        ShellModel model;
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        model.setStopped("chat_ui");
        QStringList seen;
        connect(&model, &QAbstractItemModel::rowsAboutToBeRemoved, this, [&] { seen << "removed"; });
        connect(&model, &QAbstractItemModel::rowsInserted, this, [&] { seen << "added"; });
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        QCOMPARE(seen, (QStringList{"removed", "added"}));
        QCOMPARE(model.rowCount(), 1);
        QVERIFY(!model.app("chat_ui")->stopped);
    }

    void onlyAnOpenAppIsInFront()
    {
        ShellModel model;
        QSignalSpy changes(&model, &ShellModel::frontChanged);
        model.setFront("chat_ui");
        QCOMPARE(model.front(), QString());
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        model.bringToFront("chat_ui");
        model.bringToFront("chat_ui");
        QCOMPARE(model.front(), QString("chat_ui"));
        model.remove("chat_ui");
        QCOMPARE(model.front(), QString());
        QCOMPARE(changes.size(), 2);
    }

    // The frame's word of what is in front may come a turn late, so the
    // core's is announced even when it is already.
    void theCoresFrontIsAlwaysAnnounced()
    {
        ShellModel model;
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        QSignalSpy changes(&model, &ShellModel::frontChanged);
        model.setFront("chat_ui");
        model.setFront("chat_ui");
        model.bringToFront("chat_ui");
        QCOMPARE(changes.size(), 2);
    }

    void aStopChangesOneRoleOnce()
    {
        ShellModel model;
        model.add({"chat_ui", "Chat", ShellSection::Workspace, false});
        QSignalSpy changes(&model, &QAbstractItemModel::dataChanged);
        model.setStopped("chat_ui");
        model.setStopped("chat_ui");
        model.setStopped("notes_ui");
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes.first().at(2).value<QList<int>>(), QList<int>{ShellModel::StoppedRole});
        QVERIFY(model.app("chat_ui")->stopped);
    }

    // Navigating asks; the destination is the core's to set.
    void theFrameAsksThroughSignals()
    {
        ShellModel model;
        QSignalSpy opens(&model, &ShellModel::openRequested);
        QSignalSpy closes(&model, &ShellModel::closeRequested);
        QSignalSpy navigations(&model, &ShellModel::navigateRequested);
        QSignalSpy tooltips(&model, &ShellModel::tooltipRequested);
        QSignalSpy destinations(&model, &ShellModel::destinationChanged);

        model.open("chat_ui");
        model.open({});
        model.close("chat_ui");
        model.navigate(ShellSection::Settings);
        model.showTooltip("Chat", QPointF(60, 12));

        QCOMPARE(opens.size(), 1);
        QCOMPARE(closes.size(), 1);
        QCOMPARE(navigations.first().first().toInt(), int(ShellSection::Settings));
        QCOMPARE(tooltips.first().at(1).toPointF(), QPointF(60, 12));
        QCOMPARE(model.destination(), int(ShellSection::Workspace));
        QCOMPARE(destinations.size(), 0);

        model.setDestination(ShellSection::Settings);
        model.setDestination(ShellSection::Settings);
        QCOMPARE(destinations.size(), 1);
    }
};

QTEST_MAIN(ShellModelTest)
#include "shell_model_test.moc"
