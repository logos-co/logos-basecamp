// libdeps: Logos::DesignSystem
//
// ViewPlacement: a view's Logos.Theme knows where the view sits in its window
// (Theme.windowOffset, Theme.windowSize), so the theme's background gradient
// runs across Basecamp's window instead of restarting in each view (S2.5).
#include "ViewPlacement.h"

#include <QtTest/QtTest>
#include <QApplication>
#include <QQuickItem>
#include <QQuickWidget>
#include <QTemporaryDir>

class ViewPlacementTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QUrl m_source;

    static QPointF offsetOf(QQuickWidget* view)
    {
        return view->rootObject()->property("offset").toPointF();
    }
    static QSizeF windowSizeOf(QQuickWidget* view)
    {
        return view->rootObject()->property("windowSize").toSizeF();
    }

private slots:
    void initTestCase()
    {
        QFile qml(m_dir.filePath("View.qml"));
        QVERIFY(qml.open(QIODevice::WriteOnly));
        qml.write("import QtQuick\nimport Logos.Theme\n"
                  "Item { property point offset: Theme.windowOffset; property size windowSize: Theme.windowSize }\n");
        qml.close();
        m_source = QUrl::fromLocalFile(m_dir.filePath("View.qml"));
    }

    void followsTheViewAndItsAncestors()
    {
        QWidget window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(800, 600);
        auto* frame = new QWidget(&window);
        frame->setGeometry(120, 40, 500, 400);
        auto* view = new QQuickWidget(frame);
        view->setResizeMode(QQuickWidget::SizeRootObjectToView);
        view->setGeometry(30, 20, 300, 200);
        // Followed before its QML loads, as MainContainer does, which then
        // loads with nothing moving.
        ViewPlacement::follow(view);
        window.show();
        view->setSource(m_source);
        QVERIFY2(view->rootObject(), qPrintable(view->errors().value(0).toString()));

        QCOMPARE(offsetOf(view), QPointF(150, 60));
        QCOMPARE(windowSizeOf(view), QSizeF(800, 600));

        frame->move(200, 10);
        QCOMPARE(offsetOf(view), QPointF(230, 30));
        view->move(0, 0);
        QCOMPARE(offsetOf(view), QPointF(200, 10));
        window.resize(1000, 700);
        QCOMPARE(windowSizeOf(view), QSizeF(1000, 700));

        // Moved into another part of the window, which then moves itself.
        auto* other = new QWidget(&window);
        other->setGeometry(0, 300, 400, 300);
        other->show();
        view->setParent(other);
        view->move(10, 5);
        view->show();
        QCOMPARE(offsetOf(view), QPointF(10, 305));
        other->move(50, 300);
        QCOMPARE(offsetOf(view), QPointF(60, 305));
        // The old parent no longer moves it.
        frame->move(0, 0);
        QCOMPARE(offsetOf(view), QPointF(60, 305));
    }

    // Each view has its own engine, so its own Theme and place.
    void eachViewHasItsOwnPlace()
    {
        QWidget window;
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(800, 600);
        auto* left = new QQuickWidget(m_source, &window);
        left->setGeometry(0, 0, 80, 600);
        auto* right = new QQuickWidget(m_source, &window);
        right->setGeometry(88, 8, 700, 584);
        ViewPlacement::follow(left);
        ViewPlacement::follow(right);
        ViewPlacement::follow(right);
        window.show();
        QCOMPARE(offsetOf(left), QPointF(0, 0));
        QCOMPARE(offsetOf(right), QPointF(88, 8));
        QCOMPARE(right->findChildren<QObject*>(ViewPlacement::kName, Qt::FindDirectChildrenOnly).size(), 1);
    }
};

QTEST_MAIN(ViewPlacementTest)
#include "view_placement_test.moc"
