#pragma once
// The folder in which a file dialog opens. Without one Qt takes the program's working folder, and the window's is logosd's session folder.
// On the window's thread only.

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

namespace logos::views {

inline QString& lastDialogFolder()
{
    static QString last;
    return last;
}

// Where the person last chose something in this session, else their Downloads, or their Documents for a file to save.
inline QString dialogFolder(bool saves = false)
{
    const auto place = saves ? QStandardPaths::DocumentsLocation : QStandardPaths::DownloadLocation;
    for (const QString& folder : {lastDialogFolder(), QStandardPaths::writableLocation(place)})
        if (!folder.isEmpty() && QFileInfo(folder).isDir()) return folder;
    return QDir::homePath();
}

// A file, or a folder that was itself chosen: the next dialog opens where it lies.
inline void chosenInDialog(const QString& path) { lastDialogFolder() = QFileInfo(path).absolutePath(); }

}  // namespace logos::views
