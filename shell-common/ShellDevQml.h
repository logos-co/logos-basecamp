#ifndef SHELL_DEV_QML_H
#define SHELL_DEV_QML_H

#include <QString>
#include <QUrl>

#include <functional>

class QObject;
class QQuickWidget;

// Without DEV_QML_PATH, load() is setSource(). With it (folders, separated as
// in PATH), a Basecamp module's QML comes from the first folder that has the
// file. LOGOS_QML_HOT_RELOAD=0 keeps the source trees but stops watching.
namespace ShellDevQml {

void load(QQuickWidget* view, const QUrl& qrcUrl,
          std::function<void(QObject* root)> wire = {});

// The file DEV_QML_PATH puts behind a Basecamp module's resource URL, or the
// URL itself.
QUrl sourceOf(const QUrl& url);

} // namespace ShellDevQml

#endif // SHELL_DEV_QML_H
