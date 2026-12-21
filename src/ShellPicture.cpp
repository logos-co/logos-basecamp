#include "ShellPicture.h"

#include <ThemeManager.h>

#include <QEvent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScreen>
#include <QWidget>
#include <QWindow>

namespace {

ShellPicture* g_current = nullptr;

void setPicture(QQuickWidget* view, const QUrl& picture)
{
    QObject* root = view->rootObject();
    if (root && root->metaObject()->indexOfProperty("picture") >= 0)
        root->setProperty("picture", picture);
}

} // namespace

ShellPicture::ShellPicture(Logos::ThemeManager* themes, QWidget* window)
    : QObject(window)
    , m_themes(themes)
    , m_window(window)
{
    g_current = this;
    m_pool.setMaxThreadCount(1);
    connect(themes, &Logos::ThemeManager::pictureChanged, this, [this] {
        for (const QPointer<QQuickWidget>& view : std::as_const(m_views))
            if (view)
                setRoot(view);
        read();
    });
    window->installEventFilter(this);
    watchScreen();
    read();
}

ShellPicture::~ShellPicture()
{
    if (g_current == this)
        g_current = nullptr;
    // A read under way uses m_engine's provider; one not started yet is dropped.
    m_pool.clear();
    m_pool.waitForDone();
}

ShellPicture* ShellPicture::current()
{
    return g_current;
}

void ShellPicture::show(QQuickWidget* view)
{
    m_views.removeAll(nullptr);
    if (!view || m_views.contains(view))
        return;
    m_views << view;
    if (!view->engine()->imageProvider(QStringLiteral("logos-theme")))
        Logos::ThemeManager::addPictureProvider(view->engine());
    // Again each time its QML loads: hot reload, a late load.
    QPointer<QQuickWidget> guard(view);
    connect(view, &QQuickWidget::statusChanged, this, [this, guard] {
        if (guard)
            setRoot(guard);
    });
    setRoot(view);
}

void ShellPicture::setRoot(QQuickWidget* view)
{
    setPicture(view, m_themes ? m_themes->picture() : QUrl());
}

QSize ShellPicture::requestSize() const
{
    const QScreen* screen = m_window ? m_window->screen() : nullptr;
    if (!screen)
        return {};
    // The window's ratio, which Qt Quick asks at: on Wayland with fractional
    // scaling it isn't the screen's. The screen's until the window is made.
    const QWindow* handle = m_window->window()->windowHandle();
    return screen->size() * (handle ? handle->devicePixelRatio() : screen->devicePixelRatio());
}

bool ShellPicture::eventFilter(QObject*, QEvent* event)
{
    if (event->type() == QEvent::ScreenChangeInternal)
        watchScreen();
    if (event->type() == QEvent::ScreenChangeInternal
        || event->type() == QEvent::DevicePixelRatioChange)
        read();
    return false;
}

// A new resolution on the same screen changes the size QML asks for too.
void ShellPicture::watchScreen()
{
    disconnect(m_screenGeometry);
    if (QScreen* screen = m_window ? m_window->screen() : nullptr)
        m_screenGeometry = connect(screen, &QScreen::geometryChanged, this, [this] { read(); });
}

void ShellPicture::read()
{
    const QUrl url = m_themes ? m_themes->picture() : QUrl();
    const QSize size = requestSize();
    if (url == m_url && size == m_size)
        return;
    const bool otherPicture = url != m_url;
    m_url = url;
    m_size = size;
    const int read = ++m_reads;
    // Another theme's picture is gone at once; on another screen it stays
    // until the new size is read.
    if (otherPicture && !m_image.isNull()) {
        m_image = QImage();
        emit changed();
    }
    // Reads asked for before this one aren't wanted now.
    m_pool.clear();
    if (url.isEmpty())
        return;
    // Made with the first picture: a theme without one needs no engine.
    if (!m_engine) {
        m_engine = new QQmlEngine(this);
        Logos::ThemeManager::addPictureProvider(m_engine);
    }
    auto* provider = dynamic_cast<QQuickImageProvider*>(m_engine->imageProvider(url.host()));
    if (!provider)
        return;
    const QString id = url.path().mid(1);
    m_pool.start([this, provider, id, size, read] {
        if (beforeReadForTests)
            beforeReadForTests(size);
        QSize full;
        const QImage image = provider->requestImage(id, &full, size);
        QMetaObject::invokeMethod(this, [this, image, read] {
            if (read != m_reads)
                return;
            m_image = image;
            emit changed();
        }, Qt::QueuedConnection);
    });
}
