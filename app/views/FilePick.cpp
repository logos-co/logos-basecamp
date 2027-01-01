#include "FilePick.h"

#include "DialogFolder.h"
#include "lcn/ViewConnection.h"

#include <QApplication>
#include <QDebug>
#include <QFileDialog>
#include <QPointer>
#include <QTimer>

namespace logos::views {

void pickFileForView(std::weak_ptr<logos::lcn::ViewConnection> view, const QString& title,
                     const QString& filter, QObject* context, FilePickDone done) {
    QPointer<QObject> guard(context);
    QTimer::singleShot(0, context, [guard, view = std::move(view), title, filter, done = std::move(done)]() {
        if (!guard) return;
        const QString chosen = QFileDialog::getOpenFileName(
            QApplication::activeWindow(), title.isEmpty() ? QStringLiteral("Select File") : title, dialogFolder(),
            filter);
        if (chosen.isEmpty()) {
            done({}, QStringLiteral("cancelled"));
            return;
        }
        chosenInDialog(chosen);
        const auto vc = view.lock();
        if (!vc) {
            done({}, QStringLiteral("unavailable"));
            return;
        }
        QString err;
        const QVariantMap result = vc->passPickedFile(chosen, &err);
        if (result.isEmpty()) {
            qWarning().noquote() << "File pick for" << vc->appName() << "failed:" << err;
            done({}, QStringLiteral("failed"));
            return;
        }
        done(result, QString());
    });
}

}  // namespace logos::views
