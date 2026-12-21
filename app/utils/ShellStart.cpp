#include "ShellStart.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>

#include <optional>

namespace {

const QString kChoiceKey = QStringLiteral("shell");

QString choiceFile(const QString& userDirectory)
{
    return userDirectory + QStringLiteral("/shell.ini");
}

QString markerFile(const QString& userDirectory)
{
    return userDirectory + QStringLiteral("/shell-starting");
}

QString savedChoice(const QString& userDirectory)
{
    return QSettings(choiceFile(userDirectory), QSettings::IniFormat).value(kChoiceKey).toString();
}

bool saveChoice(const QString& userDirectory, const QString& id)
{
    QSettings settings(choiceFile(userDirectory), QSettings::IniFormat);
    settings.setValue(kChoiceKey, id);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

struct Marker {
    QString shell;
    int strikes = 0;
};

// A folder there isn't a marker, and a link is never read.
std::optional<Marker> readMarker(const QString& path)
{
    const QFileInfo at(path);
    if (at.isSymLink() || !at.exists() || at.isDir())
        return std::nullopt;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QStringList lines = QString::fromUtf8(file.read(1024)).split(QLatin1Char('\n'));
    return Marker{ lines.value(0).trimmed(), qMax(0, lines.value(1).trimmed().toInt()) };
}

// A link is removed, never followed; a folder is left alone.
void removeMarker(const QString& path)
{
    if (path.isEmpty())
        return;
    const QFileInfo at(path);
    if (at.isSymLink() || (at.exists() && !at.isDir()))
        QFile::remove(path);
}

// Made new, never opened: a link left there is removed, not written through;
// one planted again meanwhile fails the open.
void writeMarker(const QString& path, const Marker& marker)
{
    removeMarker(path);
    QFile file(path);
    const QByteArray text = (marker.shell + QLatin1Char('\n') + QString::number(marker.strikes)
                             + QLatin1Char('\n')).toUtf8();
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(text) != text.size())
        qWarning("ShellStart: couldn't write %s", qPrintable(path));
}

} // namespace

ShellStart::ShellStart(const Inputs& inputs)
    : m_userDirectory(inputs.userDirectory)
    , m_marker(inputs.keepsMarker ? markerFile(inputs.userDirectory) : QString())
{
    const QString saved = savedChoice(m_userDirectory);
    const ShellChoice::Start start = ShellChoice::startShell(inputs.environment, saved, inputs.shipped,
                                                             inputs.defaultShell);
    const QString wanted = !inputs.environment.isEmpty() ? inputs.environment : saved;
    if (!wanted.isEmpty() && wanted != start.id)
        qWarning().noquote() << "ShellStart: no shell" << wanted << "ships with this Basecamp; starting"
                             << start.id;
    m_shell = start.id;
    if (m_shell == ShellChoice::legacy()) {
        finish();
        return;
    }

    int strikes = 0;
    if (const auto marker = m_marker.isEmpty() ? std::nullopt : readMarker(m_marker);
        marker && marker->shell == m_shell)
        strikes = marker->strikes + 1;

    if (strikes >= ShellChoice::strikesToFallBack(start.chosen)) {
        // One BASECAMP_SHELL named is that run's to say. Otherwise Legacy is
        // the choice until the person makes another; until that is saved the
        // marker stays, so the next start sets the shell aside again.
        if (inputs.environment.isEmpty() && !saveChoice(m_userDirectory, ShellChoice::legacy())) {
            qWarning("ShellStart: couldn't save Legacy as the choice in %s; keeping %s",
                     qPrintable(choiceFile(m_userDirectory)), qPrintable(m_marker));
            m_keepsMarker = true;
        }
        setAside(QStringLiteral("unfinished"));
        return;
    }
    if (!m_marker.isEmpty())
        writeMarker(m_marker, { m_shell, strikes });
}

void ShellStart::failed(const QString& error)
{
    if (m_shell != ShellChoice::legacy())
        setAside(QStringLiteral("failed"), error);
}

void ShellStart::finish() const
{
    if (!m_keepsMarker)
        removeMarker(m_marker);
}

void ShellStart::setAside(const QString& reason, const QString& error)
{
    m_setAside = { { QStringLiteral("id"), m_shell }, { QStringLiteral("reason"), reason } };
    if (!error.isEmpty())
        m_setAside.insert(QStringLiteral("error"), error);
    qWarning().noquote() << "ShellStart: starting" << ShellChoice::legacy() << "instead of" << m_shell
                         << "(" + reason + (error.isEmpty() ? QString() : QStringLiteral(": ") + error) + ")";
    m_shell = ShellChoice::legacy();
    finish();
}

QString ShellStart::chosen(const QString& userDirectory, const QList<ShellChoice::Shell>& shipped,
                          const QString& defaultShell)
{
    return ShellChoice::startShell({}, savedChoice(userDirectory), shipped, defaultShell).id;
}

bool ShellStart::choose(const QString& userDirectory, const QString& id,
                        const QList<ShellChoice::Shell>& shipped)
{
    // The marker stays: it is a start's, maybe another instance's on this
    // user directory, and that start crashing must still count.
    return ShellChoice::find(id, shipped) && saveChoice(userDirectory, id);
}
