// A sidebar button's tooltip is drawn by the overlay view, which covers the
// window, at a y the button gives in the sidebar's view, which sits inside the
// window's margins. Passed on as it was, every tooltip sat 8 px high.

#include "SidebarTooltip.h"

#include <QtTest/QtTest>
#include <QHBoxLayout>
#include <QWidget>

class SidebarTooltipTest : public QObject
{
    Q_OBJECT

private slots:
    void the_y_is_moved_into_the_overlay()
    {
        QWidget window;
        window.resize(400, 300);
        auto* layout = new QHBoxLayout(&window);
        layout->setContentsMargins(8, 8, 4, 8);   // MainContainer's
        auto* sidebar = new QWidget(&window);
        layout->addWidget(sidebar);
        // Outside the layout, over the whole window, as MainContainer's.
        auto* overlay = new QWidget(&window);
        overlay->setGeometry(0, 0, 400, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        QCOMPARE(sidebar->y(), 8);
        QCOMPARE(SidebarTooltip::overlayY(sidebar, overlay, 100), 108.0);
        overlay->move(0, 20);
        QCOMPARE(SidebarTooltip::overlayY(sidebar, overlay, 100), 88.0);
    }
};

QTEST_MAIN(SidebarTooltipTest)
#include "sidebar_tooltip_test.moc"
