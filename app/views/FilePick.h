#pragma once

// The shell's file picker for one app's view ([G967 on]; plan §2.3, "Files"): the shell shows the
// dialog, opens the chosen file read-only, passes the descriptor to the app's view instance on its
// shell connection, and answers the view with the `file_id` it got. The view never sees a path,
// a token or a descriptor, and the id ends with the view's connection.

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace logos::lcn {
class ViewConnection;
}

namespace logos::views {

using FilePickDone = std::function<void(const QVariantMap& result, const QString& errorCode)>;

// Runs the dialog on `context`'s thread after the current event; `done` gets {fileId (decimal
// text), filename, totalBytes}, or "cancelled", "unavailable" or "failed".
void pickFileForView(std::weak_ptr<logos::lcn::ViewConnection> view, const QString& title,
                     const QString& filter, QObject* context, FilePickDone done);

}  // namespace logos::views
