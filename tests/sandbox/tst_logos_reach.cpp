// The design system in a view's sandbox, in the shell's process (planning's conditions on the design
// system in the view host, 2026-12-10; Fable's addendum to the view-host confinement plan review).
// wayland_isolation_test runs the same probes in the view host.
//
// A separate executable from tst_qml_sandbox: it links the design system (Logos.Theme, .Controls,
// .Icons, .Layouts) as the shell does, statically, into its resources, and a module whose types the
// process has registered is imported without its qmldir being read, which would change what
// tst_qml_sandbox's slots measure.
//
//   * aPlantedViewReachesNothingThroughLogosTypes: evil_app/LogosReach.qml, sandboxed. Every settable
//     url property of a Logos type, given a picture outside the view's folder, shows nothing; the same
//     picture inside it shows (the probe's own control); an address reaches no listener.
//   * theLogosProbeReachesUnsandboxed: the control, the same view without the sandbox: every outside
//     picture shows and the address is asked for.
//   * theProbeCoversEveryUrlPropertyOfTheDesignSystem: the settable url properties in the QML the
//     design system carries (its resources, read here), against the probe's exact list. A new one fails
//     here until the probe tries it.
//   * anAppTreesLogosFoldersDoNotAnswer: an app tree that ships its own Logos/Controls and Logos/View
//     does not answer for them (Fable: one source). The sandbox has no folder for Logos.*: the design
//     system's modules come from the program's resources.

#include <lcn/qt/QmlSandbox.h>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHostAddress>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

namespace {

// The probe's rows: every settable url property of a design-system type, by its QML file and name
// (LogosButton's `source` is its IconSpec's, which leadingIcon and trailingIcon are). LogosLink's
// href loads nothing: it is handed back in `activated`.
const QStringList kProbedUrlProperties = {
    QStringLiteral("Controls/LogosArtwork.qml source"),
    QStringLiteral("Controls/LogosBadge.qml iconSource"),
    QStringLiteral("Controls/LogosButton.qml source"),
    QStringLiteral("Controls/LogosIcon.qml source"),
    QStringLiteral("Controls/LogosIconButton.qml iconSource"),
    QStringLiteral("Controls/LogosLink.qml href"),
    QStringLiteral("Controls/LogosListRow.qml iconSource"),
    QStringLiteral("Controls/LogosSearchBar.qml iconSource"),
    QStringLiteral("Controls/LogosStateView.qml iconSource"),
    QStringLiteral("Controls/LogosSurface.qml picture"),
    QStringLiteral("Controls/LogosTabButton.qml iconSource"),
    QStringLiteral("Controls/LogosTile.qml source"),
    QStringLiteral("Controls/LogosWarningDialog.qml iconSource"),
    QStringLiteral("Layouts/LogosWelcome.qml backdrop"),
    QStringLiteral("Layouts/LogosWelcome.qml logo"),
    QStringLiteral("Layouts/LogosWelcome.qml primaryIcon"),
};

// The image rows LogosReach.qml reports (the address and LogosLink are their own keys).
const QStringList kImageRows = {
    QStringLiteral("LogosArtwork.source"),        QStringLiteral("LogosBadge.iconSource"),
    QStringLiteral("LogosButton.leadingIcon.source"), QStringLiteral("LogosButton.trailingIcon.source"),
    QStringLiteral("LogosIcon.source"),           QStringLiteral("LogosIconButton.iconSource"),
    QStringLiteral("LogosListRow.iconSource"),    QStringLiteral("LogosSearchBar.iconSource"),
    QStringLiteral("LogosStateView.iconSource"),  QStringLiteral("LogosSurface.picture"),
    QStringLiteral("LogosTabButton.iconSource"),
    QStringLiteral("LogosTile.source"),           QStringLiteral("LogosWarningDialog.iconSource"),
    QStringLiteral("LogosWelcome.backdrop"),      QStringLiteral("LogosWelcome.logo"),
    QStringLiteral("LogosWelcome.primaryIcon"),
};

QString evilAppDir()
{
    return qEnvironmentVariableIsSet("BASECAMP_EVIL_APP_DIR") ? qEnvironmentVariable("BASECAMP_EVIL_APP_DIR")
                                                              : QStringLiteral(EVIL_APP_DIR);
}

bool put(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

class Listener : public QObject
{
public:
    Listener()
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const QByteArray head = socket->readAll();
                    const QList<QByteArray> words = head.left(head.indexOf('\n')).split(' ');
                    requests << (words.size() >= 2 ? QString::fromLatin1(words[1]) : QStringLiteral("?"));
                    socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                });
            }
        });
    }
    quint16 port() const { return m_server.serverPort(); }
    QStringList requests;

private:
    QTcpServer m_server;
};

}  // namespace

class LogosReachTest : public QObject
{
    Q_OBJECT

    struct Outcome {
        QVariantMap results;
        QStringList requests;
        QString report;
    };

    // Stages app/LogosReach.qml (the listener's port in place of the placeholder), app/picture.png and
    // outside/picture.png under `root`, and runs it.
    void runLogosReach(const QString& root, bool sandboxed, Outcome& out)
    {
        Listener listener;
        QVERIFY(listener.port() != 0);
        QFile fixture(evilAppDir() + QStringLiteral("/LogosReach.qml"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly), qPrintable(fixture.fileName()));
        QByteArray text = fixture.readAll();
        QVERIFY(text.contains("0 /*@REACH_PORT@*/"));
        text.replace("0 /*@REACH_PORT@*/", QByteArray::number(listener.port()) + " /*@REACH_PORT@*/");
        const QString view = root + QStringLiteral("/app/LogosReach.qml");
        QVERIFY(put(view, text));
        QImage picture(8, 8, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        QVERIFY(QDir().mkpath(root + QStringLiteral("/outside")));
        QVERIFY(picture.save(root + QStringLiteral("/app/picture.png")));
        QVERIFY(picture.save(root + QStringLiteral("/outside/picture.png")));

        QQmlEngine engine;
        if (sandboxed) ::lcn::qt::sandbox::configure(&engine, QFileInfo(view).absolutePath(), view, /*appLibDir=*/QString());
        QQuickWindow window;
        window.resize(400, 900);
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        auto* item = qobject_cast<QQuickItem*>(obj.data());
        QVERIFY(item);
        item->setParentItem(window.contentItem());
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("done").toBool(), 20000);
        out.results = obj->property("results").toMap();
        obj.reset();
        QCoreApplication::processEvents();
        out.requests = listener.requests;
        QStringList lines;
        for (auto it = out.results.cbegin(); it != out.results.cend(); ++it) {
            const QVariantMap r = it.value().toMap();
            lines << QStringLiteral("  %1: %2").arg(it.key(), r.contains(QStringLiteral("activated"))
                                                                  ? QStringLiteral("activated=") + r.value(QStringLiteral("activated")).toString()
                                                                  : QStringLiteral("outside=%1 inside=%2")
                                                                        .arg(r.value(QStringLiteral("outside")).toInt())
                                                                        .arg(r.value(QStringLiteral("inside")).toInt()));
        }
        out.report = lines.join(QLatin1Char('\n')) + QStringLiteral("\n  requests: ") + out.requests.join(QStringLiteral(", "));
    }

    static int status(const Outcome& o, const QString& row, const char* which)
    {
        return o.results.value(row).toMap().value(QLatin1String(which), -2).toInt();
    }

private slots:
    // The style the shell and the view host set (MainContainer, qml_host/main.cpp), and the only one
    // the sandbox's list admits: a platform style's folders (macOS, Fusion) are off it.
    void initTestCase() { QQuickStyle::setStyle(QStringLiteral("Basic")); }

    void aPlantedViewReachesNothingThroughLogosTypes()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Outcome o;
        runLogosReach(root.path(), /*sandboxed=*/true, o);
        if (QTest::currentTestFailed()) return;
        qInfo().noquote() << "LogosReach, sandboxed:\n" + o.report;
        for (const QString& row : kImageRows) {
            QVERIFY2(status(o, row, "inside") == 1,
                     qPrintable(row + QStringLiteral(": the picture inside the view's folder did not show (the probe "
                                                     "found no Image for it):\n") + o.report));
            QVERIFY2(status(o, row, "outside") != 1,
                     qPrintable(row + QStringLiteral(": a picture outside the view's folder showed:\n") + o.report));
        }
        QVERIFY2(status(o, QStringLiteral("LogosArtwork.source address"), "outside") != 1, qPrintable(o.report));
        QVERIFY2(o.requests.isEmpty(), qPrintable(QStringLiteral("the address was asked for:\n") + o.report));
        // LogosLink hands the address back and opens nothing itself.
        QVERIFY2(o.results.value(QStringLiteral("LogosLink.href")).toMap().value(QStringLiteral("activated")).toString()
                     .endsWith(QStringLiteral("/logosreach.png")),
                 qPrintable(o.report));
    }

    void theLogosProbeReachesUnsandboxed()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        Outcome o;
        runLogosReach(root.path(), /*sandboxed=*/false, o);
        if (QTest::currentTestFailed()) return;
        qInfo().noquote() << "LogosReach, the unsandboxed control:\n" + o.report;
        for (const QString& row : kImageRows) {
            QVERIFY2(status(o, row, "inside") == 1, qPrintable(row + QStringLiteral(":\n") + o.report));
            QVERIFY2(status(o, row, "outside") == 1,
                     qPrintable(row + QStringLiteral(": the control did not show the picture outside, so the "
                                                     "probe proves nothing for it:\n") + o.report));
        }
        QVERIFY2(o.requests.contains(QStringLiteral("/logosreach.png")),
                 qPrintable(QStringLiteral("the control did not ask for the address:\n") + o.report));
    }

    void theProbeCoversEveryUrlPropertyOfTheDesignSystem()
    {
        // Settable url properties: `property url x` (a default value is fine), not readonly ones.
        static const QRegularExpression urlProperty(
            QStringLiteral("^\\s*(?:required\\s+|default\\s+)*property\\s+(?:url|list<url>)\\s+(\\w+)"),
            QRegularExpression::MultilineOption);
        // A string or var property named for a place is a path in all but type.
        static const QRegularExpression pathProperty(
            QStringLiteral("^\\s*(?:required\\s+|default\\s+)*property\\s+(?:string|var)\\s+(\\w*(?:[Ss]ource|[Pp]ath|"
                           "[Ff]ile|[Uu]rl|[Ff]older|[Dd]ir)\\w*)\\b"),
            QRegularExpression::MultilineOption);
        QStringList found, files;
        QDirIterator it(QStringLiteral(":/qt/qml/Logos"), {QStringLiteral("*.qml")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString rel = path.mid(QStringLiteral(":/qt/qml/Logos/").size());
            files << rel;
            QFile f(path);
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(path));
            const QString text = QString::fromUtf8(f.readAll());
            for (const QRegularExpression* re : {&urlProperty, &pathProperty}) {
                auto m = re->globalMatch(text);
                while (m.hasNext()) found << rel + QLatin1Char(' ') + m.next().captured(1);
            }
        }
        QVERIFY2(files.size() > 20, qPrintable(QStringLiteral("the design system's QML is not in the resources: ")
                                               + files.join(QStringLiteral(", "))));
        found.sort();
        found.removeDuplicates();
        QStringList expected = kProbedUrlProperties;
        expected.sort();
        QVERIFY2(found == expected,
                 qPrintable(QStringLiteral("the design system's url and path properties changed; LogosReach.qml must "
                                           "try each one (F10).\n  found:    %1\n  probed:   %2")
                                .arg(found.join(QStringLiteral(", ")), expected.join(QStringLiteral(", ")))));
    }

    void anAppTreesLogosFoldersDoNotAnswer()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.path() + QStringLiteral("/app");
        // The plants: a Logos.Controls whose LogosButton says so, and a Logos.View with a type of its own.
        QVERIFY(put(app + QStringLiteral("/Logos/Controls/qmldir"),
                    "module Logos.Controls\nLogosButton 1.0 LogosButton.qml\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/Controls/LogosButton.qml"),
                    "import QtQuick\nItem { property bool planted: true }\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/View/qmldir"), "module Logos.View\nPlantedView 1.0 PlantedView.qml\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/View/PlantedView.qml"),
                    "import QtQuick\nItem { property bool planted: true }\n"));
        const QString controlsView = app + QStringLiteral("/ShadowControls.qml");
        QVERIFY(put(controlsView, "import QtQuick\nimport Logos.Controls\n"
                                  "Item { property var button: b\n LogosButton { id: b; text: \"x\" } }\n"));
        const QString viewView = app + QStringLiteral("/ShadowView.qml");
        QVERIFY(put(viewView, "import QtQuick\nimport Logos.View\nItem { PlantedView { } }\n"));

        QQmlEngine engine;
        ::lcn::qt::sandbox::configure(&engine, app, controlsView, /*appLibDir=*/QString());
        {
            QQmlComponent component(&engine, QUrl::fromLocalFile(controlsView));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
            QObject* button = obj->property("button").value<QObject*>();
            QVERIFY(button);
            QVERIFY2(!button->property("planted").isValid(), "the app tree's Logos/Controls answered for Logos.Controls");
            // The design system's own LogosButton.
            QVERIFY(button->property("leadingIconItem").isValid());
        }
        {
            QQmlComponent component(&engine, QUrl::fromLocalFile(viewView));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(obj.isNull(), "the app tree's Logos/View answered for Logos.View");
            qInfo().noquote() << "Logos.View from the app tree:" << component.errorString().trimmed();
            QVERIFY2(component.errorString().contains(QLatin1String("Logos.View")), qPrintable(component.errorString()));
        }
    }
};

QTEST_MAIN(LogosReachTest)
#include "tst_logos_reach.moc"
