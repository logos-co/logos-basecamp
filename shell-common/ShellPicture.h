#pragma once

#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QThreadPool>
#include <QUrl>

#include <functional>

class QQmlEngine;
class QQuickWidget;
class QWidget;
namespace Logos { class ThemeManager; }

// The theme's background picture on the shell's own views and on the C++
// chrome between them (the design system's docs/themes.md, "Showing the
// picture"). Only the views shown here get the picture provider: never an
// app's view, nor the dialogs' overlay. One per window, made before its views.
class ShellPicture : public QObject
{
    Q_OBJECT

public:
    ShellPicture(Logos::ThemeManager* themes, QWidget* window);
    ~ShellPicture() override;

    // The window's, while it lives; else null.
    static ShellPicture* current();

    // Lets `view` show the picture: the provider on its engine, and its
    // root's `picture`, where the root has one, kept on the current theme's.
    void show(QQuickWidget* view);

    // The picture as the window shows it, tinted; null without one, or
    // until it is read.
    QImage image() const { return m_image; }
    // What it is read at: the window's screen in the window's device pixels,
    // as the shell's QML asks for it (LogosSurface's `picture`), so both show
    // the same.
    QSize requestSize() const;

    // Tests: called on the reading thread as each read starts, with its size.
    static inline std::function<void(QSize)> beforeReadForTests;

signals:
    void changed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void read();
    void watchScreen();
    void setRoot(QQuickWidget* view);

    QPointer<Logos::ThemeManager> m_themes;
    QPointer<QWidget> m_window;
    // Its own engine, for a provider that lives as long as the reads.
    QQmlEngine* m_engine = nullptr;
    QMetaObject::Connection m_screenGeometry;
    QThreadPool m_pool;
    QList<QPointer<QQuickWidget>> m_views;
    QUrl m_url;
    QSize m_size;
    QImage m_image;
    int m_reads = 0;
};
