// srcdeps: ShellPicture.cpp
// libdeps: Logos::DesignSystem Qt6::GuiPrivate
//
// S2.7: the theme's picture on the shell's own views and on the C++ chrome
// between them (ShellPicture, ThemeColours::background). Which pages draw it,
// and where, is tst_PageBackgrounds.qml's.
#include "ShellPicture.h"
#include "ThemeColours.h"

#include <ThemeManager.h>
#include <ThemeStore.h>

#include <QBuffer>
#include <QMutex>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QScreen>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <qpa/qwindowsysteminterface.h>

#include <atomic>
#include <thread>

namespace {

// A theme file whose picture is `left` on its left half and `right` on its right.
QString writePictureTheme(const QTemporaryDir& dir, const QString& id, const QColor& left,
                          const QColor& right)
{
    QImage image(200, 100, QImage::Format_RGB32);
    image.fill(right);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width() / 2; ++x)
            image.setPixelColor(x, y, left);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "JPEG", 95);
    const QString path = dir.filePath(id + ".theme.json");
    QFile file(path);
    file.open(QIODevice::WriteOnly);
    file.write("{\"formatVersion\": 1, \"id\": \"" + id.toUtf8() + "\", \"name\": \"" + id.toUtf8()
               + "\", \"author\": \"tests\", \"mode\": \"dark\", \"pictures\": {\"background\":"
                 " {\"image\": \"data:image/jpeg;base64," + jpeg.toBase64() + "\"}}}");
    return path;
}

QQuickWidget* viewOf(const QTemporaryDir& dir, const QByteArray& qml, QWidget* parent = nullptr)
{
    const QString path = dir.filePath(QStringLiteral("View%1.qml").arg(qHash(qml)));
    QFile file(path);
    file.open(QIODevice::WriteOnly);
    file.write(qml);
    file.close();
    auto* view = new QQuickWidget(parent);
    view->setSource(QUrl::fromLocalFile(path));
    return view;
}

} // namespace

class ShellPictureTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        m_themes = std::make_unique<Logos::ThemeManager>(m_dir.filePath(QStringLiteral("themes")));
        const auto r = m_themes->install(QUrl::fromLocalFile(
            writePictureTheme(m_dir, QStringLiteral("test.split"), Qt::black, QColor(0xa0, 0, 0))),
            QStringLiteral("test.split"));
        QVERIFY2(r.value("ok").toBool(), qPrintable(r.value("errors").toStringList().join("; ")));
    }

    void cleanup()
    {
        m_themes->select(QStringLiteral("dark"));
        m_themes.reset();
    }

    // The provider goes on the views shown, and their root's `picture`
    // follows the theme, through a reload too; no other view gets either.
    void viewsShownGetThePictureAndNoOthers()
    {
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        const QByteArray withPicture = "import QtQuick\nItem { property url picture }\n";
        std::unique_ptr<QQuickWidget> shown(viewOf(m_dir, withPicture));
        std::unique_ptr<QQuickWidget> other(viewOf(m_dir, withPicture));
        std::unique_ptr<QQuickWidget> without(viewOf(m_dir, "import QtQuick\nItem {}\n"));
        QVERIFY(shown->rootObject() && other->rootObject() && without->rootObject());
        picture.show(shown.get());
        picture.show(without.get());

        QVERIFY(shown->engine()->imageProvider(QStringLiteral("logos-theme")));
        QVERIFY(!other->engine()->imageProvider(QStringLiteral("logos-theme")));
        QCOMPARE(shown->rootObject()->property("picture").toUrl(), QUrl());

        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QVERIFY(m_themes->picture().toString().startsWith("image://logos-theme/test.split/"));
        QCOMPARE(shown->rootObject()->property("picture").toUrl(), m_themes->picture());
        QCOMPARE(other->rootObject()->property("picture").toUrl(), QUrl());
        QVERIFY2(without->rootObject()->dynamicPropertyNames().isEmpty(), "no property made up");

        // Hot reload: the new root is set as it loads.
        shown->setSource(QUrl());
        shown->setSource(QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("View%1.qml").arg(qHash(withPicture)))));
        QCOMPARE(shown->rootObject()->property("picture").toUrl(), m_themes->picture());

        QVERIFY(m_themes->select(QStringLiteral("dark")));
        QCOMPARE(shown->rootObject()->property("picture").toUrl(), QUrl());
    }

    // Asked for at the screen's size, as LogosSurface asks. (Its ratio is the
    // window's, which only differs from the screen's on Wayland with
    // fractional scaling: not something an offscreen test can make.)
    void readAtTheScreensSize()
    {
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        const QScreen* screen = window.screen();
        QVERIFY(screen);
        QCOMPARE(picture.requestSize(), screen->size() * screen->devicePixelRatio());
    }

    // The chrome paints the part of the picture where it sits, the picture
    // covering the window and centred, as Image.PreserveAspectCrop draws it.
    void chromePaintsThePictureWhereItSits()
    {
        QWidget window;
        window.resize(400, 400);
        ShellPicture picture(m_themes.get(), &window);
        QSignalSpy changed(&picture, &ShellPicture::changed);
        QWidget left(&window), right(&window);
        left.setGeometry(0, 0, 100, 400);
        right.setGeometry(300, 0, 100, 400);
        ThemeColours::paintBackground(&left);
        ThemeColours::paintBackground(&right);
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.show();
        QCOMPARE(ThemeColours::background(&left).style(), Qt::SolidPattern);

        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QTRY_VERIFY(!picture.image().isNull());
        QVERIFY(changed.count() >= 1);
        QCOMPARE(ThemeColours::background(&left).style(), Qt::TexturePattern);

        // 200 × 100 over 400 × 400: scaled to 800 × 400, 200 cut off each
        // side, so the window's left half is the picture's left half. The
        // tint darkens the red; it stays redder than the black.
        const QImage image = picture.image();
        const QColor dark = image.pixelColor(image.width() / 4, image.height() / 2);
        const QColor light = image.pixelColor(image.width() * 3 / 4, image.height() / 2);
        QVERIFY2(light.red() - dark.red() > 30, qPrintable(light.name() + " vs " + dark.name()));
        const auto near = [](const QColor& a, const QColor& b) {
            return qAbs(a.red() - b.red()) <= 8 && qAbs(a.green() - b.green()) <= 8
                && qAbs(a.blue() - b.blue()) <= 8;
        };
        const QColor atLeft = left.grab().toImage().pixelColor(50, 200);
        const QColor atRight = right.grab().toImage().pixelColor(50, 200);
        QVERIFY2(near(atLeft, dark), qPrintable(atLeft.name() + " vs " + dark.name()));
        QVERIFY2(near(atRight, light), qPrintable(atRight.name() + " vs " + light.name()));

        // No picture: the flat colour again.
        QVERIFY(m_themes->select(QStringLiteral("dark")));
        QVERIFY(picture.image().isNull());
        QCOMPARE(ThemeColours::background(&left).style(), Qt::SolidPattern);
    }

    // Another theme's picture is dropped at once, not shown under its colours
    // while the new one is read.
    void anotherThemesPictureIsDroppedAtOnce()
    {
        const auto r = m_themes->install(QUrl::fromLocalFile(
            writePictureTheme(m_dir, QStringLiteral("test.other"), Qt::darkBlue, Qt::darkBlue)), QStringLiteral("test.other"));
        QVERIFY(r.value("ok").toBool());
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QTRY_VERIFY(!picture.image().isNull());
        QVERIFY(m_themes->select(QStringLiteral("test.other")));
        QVERIFY(picture.image().isNull());
        QTRY_VERIFY(!picture.image().isNull());
        const QImage image = picture.image();
        QVERIFY(image.pixelColor(5, image.height() / 2).blue() > image.pixelColor(5, image.height() / 2).red());
    }

    // Switching on while a picture is read: only the newest read waits its
    // turn, not every one asked for meanwhile.
    void aNewerReadDropsTheQueuedOnes()
    {
        installOther();
        QSemaphore hold;
        std::atomic<int> reads = 0;
        ShellPicture::beforeReadForTests = [&](QSize) {
            if (reads++ == 0)
                hold.acquire();
        };
        auto reset = qScopeGuard([] { ShellPicture::beforeReadForTests = nullptr; });
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        auto unblock = qScopeGuard([&] { hold.release(8); });
        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QTRY_COMPARE(reads.load(), 1);
        QVERIFY(m_themes->select(QStringLiteral("test.other")));
        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QVERIFY(m_themes->select(QStringLiteral("test.other")));
        hold.release();
        QTRY_VERIFY(!picture.image().isNull());
        QCOMPARE(reads.load(), 2);
        const QImage image = picture.image();
        QVERIFY(image.pixelColor(5, image.height() / 2).blue() > image.pixelColor(5, image.height() / 2).red());
    }

    // Quitting waits for the read under way only.
    void quittingDropsTheQueuedReads()
    {
        installOther();
        QSemaphore hold;
        std::atomic<int> reads = 0;
        ShellPicture::beforeReadForTests = [&](QSize) {
            if (reads++ == 0)
                hold.acquire();
        };
        auto reset = qScopeGuard([] { ShellPicture::beforeReadForTests = nullptr; });
        std::thread release;
        auto join = qScopeGuard([&] {
            if (release.joinable())
                release.join();
        });
        {
            QWidget window;
            ShellPicture picture(m_themes.get(), &window);
            auto unblock = qScopeGuard([&] {
                if (!release.joinable())
                    hold.release(8);
            });
            QVERIFY(m_themes->select(QStringLiteral("test.split")));
            QTRY_COMPARE(reads.load(), 1);
            QVERIFY(m_themes->select(QStringLiteral("test.other")));
            release = std::thread([&] {
                QThread::msleep(100);
                hold.release();
            });
        }
        QCOMPARE(reads.load(), 1);
    }

    // A theme without a picture makes no engine.
    void anEngineOnlyForAPicture()
    {
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        QVERIFY(!picture.findChild<QQmlEngine*>());
        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QVERIFY(picture.findChild<QQmlEngine*>());
        QTRY_VERIFY(!picture.image().isNull());
    }

    // A new resolution on the same screen: read again at its size, as QML's
    // Screen asks again.
    void aNewResolutionIsReadAgain()
    {
        QMutex lock;
        QList<QSize> sizes;
        ShellPicture::beforeReadForTests = [&](QSize size) {
            QMutexLocker locked(&lock);
            sizes << size;
        };
        auto reset = qScopeGuard([] { ShellPicture::beforeReadForTests = nullptr; });
        QWidget window;
        ShellPicture picture(m_themes.get(), &window);
        QVERIFY(m_themes->select(QStringLiteral("test.split")));
        QTRY_VERIFY(!picture.image().isNull());
        QScreen* screen = window.screen();
        QVERIFY(screen);
        const QRect geometry = screen->geometry();
        const QRect available = screen->availableGeometry();
        auto restore = qScopeGuard([&] {
            QWindowSystemInterface::handleScreenGeometryChange(screen, geometry, available);
            QCoreApplication::processEvents();
        });
        const QRect larger(geometry.topLeft(), geometry.size() + QSize(320, 200));
        QWindowSystemInterface::handleScreenGeometryChange(screen, larger, larger);
        QTRY_COMPARE(screen->size(), larger.size());
        QCOMPARE(picture.requestSize(), larger.size() * screen->devicePixelRatio());
        QTRY_VERIFY([&] {
            QMutexLocker locked(&lock);
            return sizes.contains(picture.requestSize());
        }());
    }

    // Only while it lives: ThemeColours asks it.
    void currentIsTheLiveOne()
    {
        QVERIFY(!ShellPicture::current());
        {
            QWidget window;
            ShellPicture picture(m_themes.get(), &window);
            QCOMPARE(ShellPicture::current(), &picture);
        }
        QVERIFY(!ShellPicture::current());
    }

private:
    void installOther()
    {
        const auto r = m_themes->install(QUrl::fromLocalFile(
            writePictureTheme(m_dir, QStringLiteral("test.other"), Qt::darkBlue, Qt::darkBlue)), QStringLiteral("test.other"));
        QVERIFY(r.value("ok").toBool());
    }

    QTemporaryDir m_dir;
    std::unique_ptr<Logos::ThemeManager> m_themes;
};

QTEST_MAIN(ShellPictureTest)
#include "shell_picture_test.moc"
