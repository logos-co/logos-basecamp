// A frame's tooltip is drawn by the overlay view, which covers the window, at a
// place the frame gives in its own coordinates. Legacy's sidebar sits inside
// the window's margins: passed on as they were, every tooltip sat 8 px high.

#include "OverlayTooltip.h"

#include <QtTest/QtTest>
#include <QHBoxLayout>
#include <QWidget>

class OverlayTooltipTest : public QObject
{
    Q_OBJECT

private slots:
    void the_place_is_moved_into_the_overlay()
    {
        QWidget window;
        window.resize(400, 300);
        auto* layout = new QHBoxLayout(&window);
        layout->setContentsMargins(8, 8, 4, 8);   // LegacyFrame's
        auto* sidebar = new QWidget(&window);
        layout->addWidget(sidebar);
        // Outside the layout, over the whole window, as ShellCore's.
        auto* overlay = new QWidget(&window);
        overlay->setGeometry(0, 0, 400, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        QCOMPARE(sidebar->pos(), QPoint(8, 8));
        QCOMPARE(OverlayTooltip::map(sidebar, overlay, QPointF(60, 100)), QPointF(68, 108));
        overlay->move(0, 20);
        QCOMPARE(OverlayTooltip::map(sidebar, overlay, QPointF(60, 100)), QPointF(68, 88));
    }
};

QTEST_MAIN(OverlayTooltipTest)
#include "overlay_tooltip_test.moc"
