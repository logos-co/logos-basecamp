#pragma once

#include <ThemeManager.h>
#include <ThemeStore.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QVariant>
#include <QVariantMap>

// A start in Dark that leaves the saved theme as it is, for when a theme may be
// what keeps Basecamp from starting: asked for (--dark-theme, which main.cpp
// turns into LOGOS_DARK_THEME=1), or the last start with a theme didn't get
// going. `marker` is left while a start with a theme isn't done yet: the next
// start that finds it shows Dark. Settings → Appearance says so, and offers
// the theme again (AppearanceView's `setAside`). An empty `marker` is none,
// read or written, for an instance sharing its user directory with another.
class ThemeSafeStart
{
public:
    // Before any QML loads, so the first frame is already Dark.
    ThemeSafeStart(Logos::ThemeManager* themes, const QString& marker, bool asked)
        : m_marker(marker)
    {
        const QString shown = Logos::ThemeStore::instance()->current();
        // A folder there isn't a marker, or every start would be in Dark.
        const QFileInfo at(marker);
        const bool unfinished = !marker.isEmpty() && at.exists() && !at.isDir();
        if (shown == QLatin1String("dark") || asked || unfinished) {
            if (shown != QLatin1String("dark") && themes->preview(QStringLiteral("dark")))
                m_setAside = QVariantMap{ { "id", shown },
                                          { "reason", asked ? "asked" : "unfinished" } };
            finish();
            return;
        }
        if (marker.isEmpty())
            return;
        // Made new, never opened: a link left there is removed, not written
        // through (QSaveFile would follow it); one planted again meanwhile
        // fails the open.
        finish();
        QFile file(marker);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(shown.toUtf8()) < 0)
            qWarning("ThemeSafeStart: couldn't write %s", qPrintable(marker));
    }

    // Beside the themes folder, in the user directory; none for an instance
    // that may share it (--new-instance or a dev host: LOGOS_NEW_INSTANCE=1
    // from main.cpp), which would read the other one's.
    static QString markerFor(const QString& themesDirectory)
    {
        if (qEnvironmentVariableIntValue("LOGOS_NEW_INSTANCE") == 1)
            return QString();
        return QFileInfo(QDir::cleanPath(themesDirectory)).absolutePath()
               + QStringLiteral("/theme-starting");
    }

    // { id, reason: "asked" | "unfinished" } when a theme was set aside, else null.
    QVariant setAside() const { return m_setAside; }

    // The start went fine, or Basecamp quit before it could tell.
    void finish() const
    {
        if (m_marker.isEmpty())
            return;
        // A link is removed, never followed; a folder is left alone.
        const QFileInfo at(m_marker);
        if (at.isSymLink() || (at.exists() && !at.isDir()))
            QFile::remove(m_marker);
    }

private:
    QString m_marker;
    QVariant m_setAside;
};
