// srcdeps: lcn/ShortSocketDir.cpp

#include "../app/lcn/ShortSocketDir.h"

#include <QFileInfo>
#include <QtTest>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace logos::lcn;

class ShortSocketDirTest : public QObject {
    Q_OBJECT
private slots:
    void endpointDirFitsMacOsSunPathEvenForLongSessionKey()
    {
        const QString veryLongSession = QStringLiteral(
            "/Users/someone-with-a-very-long-home-directory-name/Library/Application Support/Logos/LogosBasecamp");
        const auto res = ensureShortSocketDir(veryLongSession);
        QVERIFY2(res.ok, qUtf8Printable(res.error));
        QVERIFY2(res.endpointDir.toUtf8().size() <= static_cast<int>(kMaxEndpointDirBytesMacOs),
                 qUtf8Printable(QStringLiteral("endpointDir too long: %1 (%2 bytes)")
                                    .arg(res.endpointDir)
                                    .arg(res.endpointDir.toUtf8().size())));
        QVERIFY(endpointDirFitsMacOs(res.endpointDir));

        const QString longestSock = res.endpointDir
            + QStringLiteral("/12345678/logos_membership_allocation_client_module.sock");
        QVERIFY(fitsSunPath(longestSock, /*macOsLimit=*/true));

#ifdef Q_OS_UNIX
        struct stat st {};
        QCOMPARE(::lstat(res.runDir.toUtf8().constData(), &st), 0);
        QVERIFY(S_ISDIR(st.st_mode));
        QCOMPARE(st.st_uid, ::geteuid());
        QCOMPARE(static_cast<unsigned int>(st.st_mode & 0777), 0700u);
#endif
    }
};

QTEST_GUILESS_MAIN(ShortSocketDirTest)
#include "short_socket_dir_test.moc"
