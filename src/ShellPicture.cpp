#include "ShellPicture.h"

#include <ThemeManager.h>

#include <QEvent>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScreen>
#include <QWidget>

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
    , m_engine(new QQmlEngine(this))
{
    g_current = this;
    m_pool.setMaxThreadCount(1);
    Logos::ThemeManager::addPictureProvider(m_engine);
    connect(themes, &Logos::ThemeManager::pictureChanged, this, [this] {
        for (const QPointer<QQuickWidget>& view : std::as_const(m_views))
            if (view)
                setRoot(view);
        read();
    });
    window->installEventFilter(this);
    read();
}

ShellPicture::~ShellPicture()
{
    if (g_current == this)
        g_current = nullptr;
    // A read under way uses m_engine's provider.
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
    return screen ? screen->size() * screen->devicePixelRatio() : QSize();
}

bool ShellPicture::eventFilter(QObject*, QEvent* event)
{
    if (event->type() == QEvent::ScreenChangeInternal
        || event->type() == QEvent::DevicePixelRatioChange)
        read();
    return false;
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
    auto* provider = dynamic_cast<QQuickImageProvider*>(m_engine->imageProvider(url.host()));
    if (url.isEmpty() || !provider)
        return;
    const QString id = url.path().mid(1);
    m_pool.start([this, provider, id, size, read] {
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
