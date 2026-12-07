// srcdeps: utils/InstalledIntegrity.cpp utils/InstalledPlacement.cpp

#include "../app/utils/InstalledIntegrity.h"

#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString writeModuleDir(const QString& root, const QString& name, const QString& version)
{
    using namespace logos::sdk::cbor;
    const QString dir = QDir(root).filePath(name);
    QDir().mkpath(dir);
    const auto cbor = encode(Value::map({
        Entry{Value::text("package"), Value::text(name.toStdString())},
        Entry{Value::text("version"), Value::text(version.toStdString())},
    }));
    QFile f(QDir(dir).filePath(QStringLiteral("manifest.cbor")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(reinterpret_cast<const char*>(cbor.data()), static_cast<qint64>(cbor.size()));
    }
    return dir;
}

}  // namespace

class CopyThatRunsTest : public QObject {
    Q_OBJECT
private slots:
    void picksHighestSemverAcrossModuleDirs()
    {
        QTemporaryDir d1, d2, d3;
        QVERIFY(d1.isValid() && d2.isValid() && d3.isValid());

        const QString p1 = writeModuleDir(d1.path(), QStringLiteral("storage_module"), QStringLiteral("1.0.0-rc.1"));
        const QString p2 = writeModuleDir(d2.path(), QStringLiteral("storage_module"), QStringLiteral("1.0.0"));
        const QString p3 = writeModuleDir(d3.path(), QStringLiteral("storage_module"), QStringLiteral("0.9.9"));

        const QString winner = logos::integrity::copyThatRuns(
            QStringLiteral("storage_module"), {d1.path(), d2.path(), d3.path()});
        QCOMPARE(winner, p2);
        QVERIFY(winner != p1 && winner != p3);
    }

    void laterDirWinsTieBreak()
    {
        QTemporaryDir d1, d2;
        QVERIFY(d1.isValid() && d2.isValid());

        writeModuleDir(d1.path(), QStringLiteral("chat_module"), QStringLiteral("2.1.0"));
        const QString p2 = writeModuleDir(d2.path(), QStringLiteral("chat_module"), QStringLiteral("2.1.0"));

        const QString winner = logos::integrity::copyThatRuns(
            QStringLiteral("chat_module"), {d1.path(), d2.path()});
        QCOMPARE(winner, p2);
    }

    void returnsEmptyWhenAbsent()
    {
        QTemporaryDir d1;
        QVERIFY(d1.isValid());
        QCOMPARE(logos::integrity::copyThatRuns(QStringLiteral("missing"), {d1.path()}), QString());
    }
};

QTEST_GUILESS_MAIN(CopyThatRunsTest)
#include "copy_that_runs_test.moc"
