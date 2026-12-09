// srcdeps: SettingsService.cpp ModuleInstanceModel.cpp
//
// contracts/basecamp_api_settings.lidl and SettingsService say the same thing:
// each method of the contract is a property or method of the service, each
// event a signal, with the same parameters and types, and the service offers
// nothing the contract doesn't. Events carry no data.

#include "SettingsService.h"

#include <QFile>
#include <QHash>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QRegularExpression>
#include <QSet>
#include <QTest>

namespace {

// The contract's type for a Qt one; lists of rows go as JSON.
QString lidlType(const QByteArray& qt)
{
    static const QHash<QByteArray, QString> types{
        {"QString", "tstr"}, {"bool", "bool"}, {"int", "int"}, {"QStringList", "[tstr]"},
        {"QVariantList", "tstr"}, {"QAbstractItemModel*", "tstr"}};
    return types.value(qt, QStringLiteral("no LIDL type for ") + QString::fromLatin1(qt));
}

QString signature(const QMetaMethod& m)
{
    QStringList params;
    for (int i = 0; i < m.parameterCount(); ++i)
        params << QString::fromLatin1(m.parameterNames().at(i)) + ": "
                      + lidlType(m.parameterTypes().at(i));
    QString s = QString::fromLatin1(m.name()) + "(" + params.join(", ") + ")";
    if (m.methodType() != QMetaMethod::Signal) s += " -> " + lidlType(m.typeName());
    return s;
}

// "name(a: T, b: U) -> R" or, for an event, without the return.
QSet<QString> declared(const QString& contract, const QString& keyword)
{
    const QRegularExpression line(QStringLiteral(R"(^\s*%1\s+(\w+)\s*\(([^)]*)\)(?:[ \t]*->[ \t]*(\S+))?)")
                                      .arg(keyword),
                                  QRegularExpression::MultilineOption);
    static const QRegularExpression param(QStringLiteral(R"(^\s*(\w+)\s*:\s*(\S+)\s*$)"));
    QSet<QString> found;
    int read = 0;
    for (auto it = line.globalMatch(contract); it.hasNext(); ++read) {
        const auto match = it.next();
        QStringList params;
        for (const QString& p : match.captured(2).split(',', Qt::SkipEmptyParts)) {
            const auto pm = param.match(p);
            params << (pm.hasMatch() ? pm.captured(1) + ": " + pm.captured(2) : "unreadable " + p);
        }
        QString s = match.captured(1) + "(" + params.join(", ") + ")";
        if (!match.captured(3).isEmpty()) s += " -> " + match.captured(3);
        found << s;
    }
    // A line this misread would otherwise go unchecked.
    const QRegularExpression start(QStringLiteral(R"(^[ \t]*%1\b)").arg(keyword),
                                   QRegularExpression::MultilineOption);
    int lines = 0;
    for (auto it = start.globalMatch(contract); it.hasNext(); it.next()) ++lines;
    if (read != lines)
        found << QStringLiteral("read %1 of %2 %3 lines").arg(read).arg(lines).arg(keyword);
    return found;
}

} // namespace

class SettingsContractTest : public QObject {
    Q_OBJECT

private slots:
    void serviceAndContractMatch()
    {
        QFile file(QStringLiteral(BASECAMP_SRC_DIR "/../contracts/basecamp_api_settings.lidl"));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
        const QString contract = QString::fromUtf8(file.readAll());

        const QSet<QString> contractMethods = declared(contract, QStringLiteral("method"));
        const QSet<QString> contractEvents = declared(contract, QStringLiteral("event"));
        QVERIFY(!contractMethods.isEmpty());
        QVERIFY(!contractEvents.isEmpty());

        QSet<QString> serviceMethods;
        QSet<QString> serviceSignals;
        const QMetaObject& meta = SettingsService::staticMetaObject;
        for (int i = meta.propertyOffset(); i < meta.propertyCount(); ++i) {
            const QMetaProperty p = meta.property(i);
            serviceMethods << QString::fromLatin1(p.name()) + "() -> " + lidlType(p.typeName());
        }
        for (int i = meta.methodOffset(); i < meta.methodCount(); ++i) {
            const QMetaMethod m = meta.method(i);
            (m.methodType() == QMetaMethod::Signal ? serviceSignals : serviceMethods) << signature(m);
        }

        QCOMPARE(contractMethods - serviceMethods, QSet<QString>());
        QCOMPARE(serviceMethods - contractMethods, QSet<QString>());
        QCOMPARE(contractEvents - serviceSignals, QSet<QString>());
        QCOMPARE(serviceSignals - contractEvents, QSet<QString>());

        // Events say only that something changed: today's core delivers them
        // to every module (docs/roles-and-contracts.md, rule 5).
        for (const QString& event : contractEvents)
            QVERIFY2(event.endsWith(QStringLiteral("()")), qPrintable(event));
    }
};

QTEST_GUILESS_MAIN(SettingsContractTest)
#include "settings_contract_test.moc"
