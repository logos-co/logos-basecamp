// srcdeps: ShellDevQml.cpp
// DEV_QML_PATH names shell-common's folder and the shell's (nix run .#ui-dev):
// a Basecamp module's QML comes from the first of them that has the file.

#include "ShellDevQml.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

class ShellDevQmlTest : public QObject {
    Q_OBJECT

    QTemporaryDir m_common;
    QTemporaryDir m_shell;

    static void write(const QString& path)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nItem {}\n");
    }

    static QUrl fileIn(const QTemporaryDir& dir, const QString& relative)
    {
        return QUrl::fromLocalFile(QDir(dir.path()).canonicalPath() + QLatin1Char('/') + relative);
    }

private slots:
    void initTestCase()
    {
        write(m_common.filePath(QStringLiteral("Basecamp/Shell/ContentViews.qml")));
        write(m_common.filePath(QStringLiteral("Basecamp/Home/WelcomePage.qml")));
        write(m_shell.filePath(QStringLiteral("Basecamp/Legacy/SidebarPanel.qml")));
        write(m_shell.filePath(QStringLiteral("Basecamp/Home/WelcomePage.qml")));
        const QChar sep = QDir::listSeparator();
        qputenv("DEV_QML_PATH", (m_common.path() + sep + QStringLiteral("/no/such/folder") + sep
                                 + m_shell.path()).toUtf8());
        // Read once, at the first lookup: a folder that isn't there is skipped.
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("DEV_QML_PATH: not a directory: /no/such/folder")));
        ShellDevQml::sourceOf(QUrl(QStringLiteral("qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/None.qml")));
    }

    void eachModuleComesFromTheFolderThatHasIt()
    {
        QCOMPARE(ShellDevQml::sourceOf(QUrl(QStringLiteral(
                     "qrc:/qt/qml/Basecamp/Shell/Basecamp/Shell/ContentViews.qml"))),
                 fileIn(m_common, QStringLiteral("Basecamp/Shell/ContentViews.qml")));
        QCOMPARE(ShellDevQml::sourceOf(QUrl(QStringLiteral(
                     "qrc:/qt/qml/Basecamp/Legacy/Basecamp/Legacy/SidebarPanel.qml"))),
                 fileIn(m_shell, QStringLiteral("Basecamp/Legacy/SidebarPanel.qml")));
    }

    void theFirstFolderWins()
    {
        QCOMPARE(ShellDevQml::sourceOf(QUrl(QStringLiteral(
                     "qrc:/qt/qml/Basecamp/Home/Basecamp/Home/WelcomePage.qml"))),
                 fileIn(m_common, QStringLiteral("Basecamp/Home/WelcomePage.qml")));
    }

    void aFileInNoFolderStaysEmbedded()
    {
        const QUrl url(QStringLiteral("qrc:/qt/qml/Basecamp/Settings/Basecamp/Settings/SettingsPage.qml"));
        QCOMPARE(ShellDevQml::sourceOf(url), url);
    }

    void otherUrlsPassThrough()
    {
        for (const QString& text : {QStringLiteral("qrc:/qt/qml/Logos/Controls/LogosButton.qml"),
                                    QStringLiteral("file:///elsewhere/Basecamp/Shell/ContentViews.qml"),
                                    QStringLiteral("https://example.org/Main.qml")}) {
            const QUrl url(text);
            QCOMPARE(ShellDevQml::sourceOf(url), url);
        }
    }
};

QTEST_GUILESS_MAIN(ShellDevQmlTest)
#include "shell_dev_qml_test.moc"
