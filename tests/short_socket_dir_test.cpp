// srcdeps: lcn/ShortSocketDir.cpp

#include "../app/lcn/ShortSocketDir.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace logos::lcn;

class ShortSocketDirTest : public QObject {
    Q_OBJECT
private slots:
    // logosd's bound ([G58], DAEMON.md §2): a session path of 75 bytes fits on macOS, 76 does not; on
    // Linux 79 and 80.
    void sessionBoundIsLogosds()
    {
#ifdef Q_OS_MAC
        const int fits = 75;
#else
        const int fits = 79;
#endif
        const QString atBound = QStringLiteral("/") + QString(fits - 1, QLatin1Char('a'));
        QCOMPARE(atBound.toUtf8().size(), fits);
        QVERIFY(sessionDirFitsSockets(atBound));
        QVERIFY(!sessionDirFitsSockets(atBound + QStringLiteral("b")));
        QVERIFY(!sessionDirFitsSockets(QString()));
    }

    // A data directory too long for the node's sockets gets a persistent session directory under the
    // home directory: never /tmp or TMPDIR, which the OS clears.
    void longDataDirGetsAPersistentShortSession()
    {
        const QString veryLongDataDir = QStringLiteral(
            "/Users/someone-with-a-very-long-home-directory-name/Library/Application Support/Logos/LogosBasecamp");
        QVERIFY(!sessionDirFitsSockets(veryLongDataDir + QStringLiteral("/node")));

#ifdef Q_OS_UNIX
        // A short, writable stand-in for $HOME (a Nix build's HOME does not exist).
        std::unique_ptr<QTemporaryDir> home;
        for (const QString& base : {QDir::tempPath(), QStringLiteral("/tmp")}) {
            auto dir = std::make_unique<QTemporaryDir>(base + QStringLiteral("/hXXXXXX"));
            if (dir->isValid() &&
                sessionDirFitsSockets(QDir(dir->path()).canonicalPath() + QStringLiteral("/.lcn-bc/01234567"))) {
                home = std::move(dir);
                break;
            }
        }
        if (!home) QSKIP("no temporary directory short enough to stand in for $HOME");
        const QString homeDir = QDir(home->path()).canonicalPath();
        qputenv("HOME", QFile::encodeName(homeDir));
        QCOMPARE(QDir::homePath(), homeDir);
#endif

        const auto res = ensureShortSessionDir(veryLongDataDir);
        QVERIFY2(res.ok, qUtf8Printable(res.error));
        QVERIFY(sessionDirFitsSockets(res.sessionDir));
#ifdef Q_OS_UNIX
        QVERIFY2(res.sessionDir.startsWith(homeDir + QStringLiteral("/.lcn-bc/")),
                 qUtf8Printable(res.sessionDir));
        // The location comes from $HOME alone: TMPDIR does not move it.
        const QByteArray oldTmp = qgetenv("TMPDIR");
        qputenv("TMPDIR", "/tmp/elsewhere");
        QCOMPARE(computeShortSessionDir(veryLongDataDir), res.sessionDir);
        qputenv("TMPDIR", oldTmp);
        // The session itself is left for `logosctl init`; its parent is private.
        const QString parent = QFileInfo(res.sessionDir).path();
        struct stat st {};
        QCOMPARE(::lstat(parent.toUtf8().constData(), &st), 0);
        QVERIFY(S_ISDIR(st.st_mode));
        QCOMPARE(st.st_uid, ::geteuid());
        QCOMPARE(static_cast<unsigned int>(st.st_mode & 0777), 0700u);
#endif
        // Same data directory, same session; another one, another session.
        QCOMPARE(computeShortSessionDir(veryLongDataDir), res.sessionDir);
        QVERIFY(computeShortSessionDir(veryLongDataDir + QStringLiteral("2")) != res.sessionDir);
    }
};

QTEST_GUILESS_MAIN(ShortSocketDirTest)
#include "short_socket_dir_test.moc"
