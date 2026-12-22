// The shell core (src/ShellCore.*) has no branch for any one shell: it names
// no frame but ShellFrame, and none of Legacy's parts. No frame holds what is
// the core's: the dialogs, onboarding, the offline notice, "app stopped",
// Settings, the theme manager and its safe start, shortcuts. Nor does a frame
// name the host (IShellHost, IShellObserver): it reads and asks Basecamp's
// frame service (FrameClient), which doesn't either. The backend object a
// frame is handed only goes on to its QML contexts, for UI tests and the
// Welcome tab's `home`; the sidebar's QML reads `frame`, never `backend`. A
// frame is a src/*Frame.{h,cpp} other than ShellFrame. Comments don't count;
// strings (a QML file's URL) do.

#include "boundary_check.h"

namespace {

const QString kSrc = QStringLiteral(BASECAMP_SRC_DIR "/../src");

const QStringList kLegacyParts{"WorkspaceArea", "Sidebar", "QStackedWidget", "QDockWidget",
                               "WelcomeTab", "DockedLayoutHelp"};
const QStringList kCoreParts{"OverlayDialogs", "OnboardingShell", "OfflineToast",
                             "AppStoppedPanel", "ContentViews", "ThemeManager",
                             "ThemeSafeStart", "ShortcutBridge"};

QStringList crossings(const QString& file, const QString& text, const QStringList& names)
{
    QStringList found;
    const QStringList lines = boundary_check::scan(text).code.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i)
        for (const QString& name : names)
            if (lines.at(i).contains(name))
                found << QStringLiteral("%1:%2: names %3").arg(file).arg(i + 1).arg(name);
    return found;
}

// A line of a frame's code using the backend object other than to hand it to
// a QML context or the Welcome tab's WorkspaceArea.
QStringList backendUses(const QString& file, const QString& text)
{
    QStringList found;
    const QStringList lines = boundary_check::scan(text).code.split(QLatin1Char('\n'));
    static const QRegularExpression handedOn(QStringLiteral(
        R"(setContextProperty\("backend", backend\(\)\)|new WorkspaceArea\(backend\(\),)"));
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i);
        line.remove(handedOn);
        if (line.contains(QLatin1String("backend()")))
            found << QStringLiteral("%1:%2: uses backend()").arg(file).arg(i + 1);
    }
    return found;
}

// A QML file reading the global `backend`.
QStringList backendReads(const QString& file, const QString& text)
{
    QStringList found;
    static const QRegularExpression global(QStringLiteral(R"((?<![.\w$])backend\b)"));
    const QString bare = boundary_check::scan(text).bare;
    for (auto it = global.globalMatch(bare); it.hasNext();) {
        const auto m = it.next();
        found << QStringLiteral("%1:%2: reads the global backend")
                     .arg(file).arg(boundary_check::lineOf(bare, m.capturedStart()));
    }
    return found;
}

QString read(const QString& file)
{
    QFile f(kSrc + QLatin1Char('/') + file);
    if (!f.open(QIODevice::ReadOnly)) return QStringLiteral("unreadable ") + file;
    return QString::fromUtf8(f.readAll());
}

QStringList frameFiles()
{
    QStringList files = QDir(kSrc).entryList({"*Frame.h", "*Frame.cpp"}, QDir::Files);
    files.removeAll(QStringLiteral("ShellFrame.h"));
    files.removeAll(QStringLiteral("ShellFrame.cpp"));
    return files;
}

QStringList frameNames()
{
    QStringList names;
    for (const QString& file : frameFiles()) {
        const QString name = QFileInfo(file).completeBaseName();
        if (!names.contains(name)) names << name;
    }
    return names;
}

} // namespace

class ShellCoreBoundaryTest : public QObject {
    Q_OBJECT

private slots:
    void theCoreNamesNoFrameNorLegacy()
    {
        QVERIFY(frameNames().contains(QStringLiteral("LegacyFrame")));
        QStringList found;
        for (const QString& file : {QStringLiteral("ShellCore.h"), QStringLiteral("ShellCore.cpp")})
            found << crossings(file, read(file), kLegacyParts + frameNames());
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    void noFrameHoldsTheCoresParts()
    {
        QStringList found;
        for (const QString& file : frameFiles())
            found << crossings(file, read(file), kCoreParts);
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    void noFrameNorItsClientReachesTheHost()
    {
        QStringList found;
        const QStringList files = frameFiles() + QStringList{"ShellFrame.h", "ShellFrame.cpp",
                                                             "FrameClient.h", "FrameClient.cpp",
                                                             "ShellViews.h"};
        for (const QString& file : files)
            found << crossings(file, read(file), {"IShellHost", "IShellObserver"});
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // Its QML contexts carry it; the frame itself goes through FrameClient.
    void noFrameUsesTheBackend()
    {
        QStringList found;
        for (const QString& file : frameFiles())
            found << backendUses(file, read(file));
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    void theSidebarReadsTheFrameNotTheBackend()
    {
        const QDir dir(kSrc + QStringLiteral("/Basecamp/Sidebar"));
        const QStringList files = dir.entryList({"*.qml", "*.js"}, QDir::Files);
        QVERIFY(files.contains(QStringLiteral("SidebarPanel.qml")));
        QStringList found;
        for (const QString& file : files)
            found << backendReads(file, read(QStringLiteral("Basecamp/Sidebar/") + file));
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // What MainContainer did, each found.
    void theCheckFindsTheOldWays()
    {
        const QString core = QStringLiteral(
            "#include \"LegacyFrame.h\"\n"
            "// a WorkspaceArea in a comment\n"
            "m_contentStack = new QStackedWidget(contentArea);\n"
            "load(QUrl(\"qrc:/qt/qml/Basecamp/Sidebar/SidebarPanel.qml\"));\n");
        QCOMPARE(crossings("ShellCore.cpp", core, kLegacyParts + QStringList{"LegacyFrame"}),
                 (QStringList{"ShellCore.cpp:1: names LegacyFrame",
                              "ShellCore.cpp:3: names QStackedWidget",
                              "ShellCore.cpp:4: names Sidebar"}));
        const QString frame = QStringLiteral(
            "m_overlay->setSource(QUrl(\"qrc:/qt/qml/Basecamp/Shell/OverlayDialogs.qml\"));\n"
            "auto* themes = new Logos::ThemeManager(dir, this);\n");
        QCOMPARE(crossings("LegacyFrame.cpp", frame, kCoreParts),
                 (QStringList{"LegacyFrame.cpp:1: names OverlayDialogs",
                              "LegacyFrame.cpp:2: names ThemeManager"}));

        // What the frame and the sidebar did before Basecamp's frame service.
        const QString wiring = QStringLiteral(
            "view->rootContext()->setContextProperty(\"backend\", backend());\n"
            "m_workspaceArea = new WorkspaceArea(backend(), m_contentStack);\n"
            "QMetaObject::invokeMethod(backend(), \"onAppLauncherClicked\");\n"
            "// backend() in a comment\n");
        QCOMPARE(backendUses("LegacyFrame.cpp", wiring),
                 QStringList{"LegacyFrame.cpp:3: uses backend()"});
        const QString sidebar = QStringLiteral(
            "Item {\n"
            "    property var apps: backend.launcherApps\n"
            "    property var running: frame.launcherApps\n"
            "    property string label: \"backend\"\n"
            "}\n");
        QCOMPARE(backendReads("SidebarPanel.qml", sidebar),
                 QStringList{"SidebarPanel.qml:2: reads the global backend"});
    }
};

QTEST_MAIN(ShellCoreBoundaryTest)
#include "shell_core_boundary_test.moc"
