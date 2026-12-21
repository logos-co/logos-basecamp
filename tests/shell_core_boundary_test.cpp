// The shell core (src/ShellCore.*) has no branch for any one shell: it names
// no frame but ShellFrame, and none of Legacy's parts. No frame holds what is
// the core's: the dialogs, onboarding, the offline notice, "app stopped",
// Settings, the theme manager and its safe start, shortcuts. Nor does a frame
// name the host (IShellHost, IShellObserver): it asks through the model, which
// doesn't either. The backend object a frame is handed for its QML isn't
// checked here. A frame is
// a src/*Frame.{h,cpp} other than ShellFrame. Comments don't count; strings
// (a QML file's URL) do.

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

    void noFrameNorTheModelReachesTheHost()
    {
        QStringList found;
        const QStringList files = frameFiles() + QStringList{"ShellFrame.h", "ShellFrame.cpp",
                                                             "ShellModel.h", "ShellModel.cpp",
                                                             "ShellViews.h"};
        for (const QString& file : files)
            found << crossings(file, read(file), {"IShellHost", "IShellObserver"});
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
    }
};

QTEST_MAIN(ShellCoreBoundaryTest)
#include "shell_core_boundary_test.moc"
