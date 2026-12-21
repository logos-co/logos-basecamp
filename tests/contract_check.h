#pragma once

// A contract (contracts/*.lidl) and the service that implements it say the
// same thing: each method of the contract is a property or method of the
// service, each event a signal, with the same parameters and types, and the
// service offers nothing the contract doesn't. Events carry no data.
// tests/settings_contract_test.cpp and tests/home_contract_test.cpp.

#include <QFile>
#include <QHash>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QRegularExpression>
#include <QSet>
#include <QTest>

namespace contract_check {

// The contract's type for a Qt one; lists of rows and maps go as JSON.
inline QString lidlType(const QByteArray& qt)
{
    static const QHash<QByteArray, QString> types{
        {"QString", "tstr"}, {"bool", "bool"}, {"int", "int"}, {"QStringList", "[tstr]"},
        {"QVariantList", "tstr"}, {"QVariantMap", "tstr"}, {"QAbstractItemModel*", "tstr"}};
    return types.value(qt, QStringLiteral("no LIDL type for ") + QString::fromLatin1(qt));
}

inline QString signature(const QMetaMethod& m)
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
inline QSet<QString> declared(const QString& contract, const QString& keyword)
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

// Fails the running test unless `contract` (a path under BASECAMP_SRC_DIR/..)
// and `service` match.
inline void compare(const QString& contract, const QMetaObject& service)
{
    QFile file(QStringLiteral(BASECAMP_SRC_DIR "/../") + contract);
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
    const QString text = QString::fromUtf8(file.readAll());

    const QSet<QString> contractMethods = declared(text, QStringLiteral("method"));
    const QSet<QString> contractEvents = declared(text, QStringLiteral("event"));
    QVERIFY(!contractMethods.isEmpty());
    QVERIFY(!contractEvents.isEmpty());

    QSet<QString> serviceMethods;
    QSet<QString> serviceSignals;
    for (int i = service.propertyOffset(); i < service.propertyCount(); ++i) {
        const QMetaProperty p = service.property(i);
        serviceMethods << QString::fromLatin1(p.name()) + "() -> " + lidlType(p.typeName());
    }
    for (int i = service.methodOffset(); i < service.methodCount(); ++i) {
        const QMetaMethod m = service.method(i);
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

} // namespace contract_check