#include <QtTest/QtTest>

#include <QFile>
#include <QRegularExpression>

// Bringing an app to the front announces currentVisibleAppChanged and nothing
// else. It also emitted launcherAppsChanged, though no launcherApps row depends
// on which app is in front (the sidebar highlight reads currentVisibleApp), so
// every reader of the list rebuilt it on each switch to an app tab.
//
// Reads the source: UIPluginManager.h includes logos_api.h, and the class links
// against PluginLoader, CoreModuleManager, PackageCoordinator, liblogos and the
// view-module runtime, none of which this suite builds.
class CurrentVisibleAppSignalsTest : public QObject {
    Q_OBJECT

    // The source without comments, so prose may still name the signal.
    static QString codeOf(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
        QString text = QString::fromUtf8(file.readAll());
        text.remove(QRegularExpression(QStringLiteral(R"(/\*.*?\*/)"),
                                       QRegularExpression::DotMatchesEverythingOption));
        text.remove(QRegularExpression(QStringLiteral(R"(//[^\n]*)")));
        return text;
    }

    // The body of the definition that starts with `signature`, braces matched.
    static QString bodyOf(const QString& code, const QString& signature)
    {
        const int start = code.indexOf(signature);
        if (start < 0) return QString();
        const int open = code.indexOf(QLatin1Char('{'), start);
        if (open < 0) return QString();
        int depth = 0;
        for (int i = open; i < code.size(); ++i) {
            if (code.at(i) == QLatin1Char('{')) ++depth;
            else if (code.at(i) == QLatin1Char('}') && --depth == 0)
                return code.mid(open, i - open + 1);
        }
        return QString();
    }

    QString m_code;

private slots:
    void initTestCase()
    {
        m_code = codeOf(QStringLiteral(BASECAMP_SRC_DIR "/UIPluginManager.cpp"));
        QVERIFY(!m_code.isEmpty());
    }

    void switching_the_app_in_front_announces_only_that()
    {
        const QString body = bodyOf(m_code,
            QStringLiteral("void UIPluginManager::setCurrentVisibleApp("));
        QVERIFY2(!body.isEmpty(), "setCurrentVisibleApp not found");
        QVERIFY(body.contains(QStringLiteral("emit currentVisibleAppChanged();")));
        QVERIFY2(!body.contains(QStringLiteral("launcherAppsChanged")),
                 "setCurrentVisibleApp re-announces the launcher list");
    }

    // Why it may stay silent: no launcher row reads the app in front. A row
    // that starts to must bring the emit back.
    void no_launcher_row_reads_the_app_in_front()
    {
        const QStringList builders = {
            QStringLiteral("QVariantMap UIPluginManager::buildAppRow("),
            QStringLiteral("QVariantList UIPluginManager::launcherApps("),
        };
        for (const QString& signature : builders) {
            const QString body = bodyOf(m_code, signature);
            QVERIFY2(!body.isEmpty(), qPrintable(signature + " not found"));
            QVERIFY2(!body.contains(QStringLiteral("currentVisibleApp"))
                         && !body.contains(QStringLiteral("m_currentVisibleApp")),
                     qPrintable(signature + " reads the app in front"));
        }
    }
};

QTEST_GUILESS_MAIN(CurrentVisibleAppSignalsTest)
#include "current_visible_app_signals_test.moc"
