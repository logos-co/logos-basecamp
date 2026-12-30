// What every shell shares (shell-common/) names no shell, and a shell
// (shells/<name>/, and the test shell, tests/test-shell/shell/) builds from
// the shell API alone: its own files,
// shell-common's, and the contract headers in app/interfaces/. The core
// (ShellCore) has no branch for any one shell. No frame holds what is the
// core's: the dialogs, onboarding, the offline notice, "app stopped",
// Settings, the theme manager and its safe start, shortcuts. Nor does a frame
// name the host (IShellHost, IShellObserver): it reads and asks Basecamp's
// frame service (FrameClient), which doesn't either. The backend object a
// frame is handed only goes on to its QML contexts, for UI tests and the
// Welcome tab's `home`; Legacy's other QML reads `frame`, never `backend`. A
// frame is a *Frame.{h,cpp} in a shell's folder, and each has one. Comments
// don't count; strings (a QML file's URL) do.

#include "boundary_check.h"

#include <algorithm>

namespace {

const QString kRoot = QStringLiteral(BASECAMP_SRC_DIR "/..");
const QString kCommon = kRoot + QStringLiteral("/shell-common");
const QString kShells = kRoot + QStringLiteral("/shells");
const QString kInterfaces = kRoot + QStringLiteral("/app/interfaces");

const QStringList kLegacyParts{"WorkspaceArea", "Sidebar", "QStackedWidget", "QDockWidget",
                               "WelcomeTab", "DockedLayoutHelp"};
const QStringList kCoreParts{"OverlayDialogs", "OnboardingShell", "OfflineToast",
                             "AppStoppedPanel", "ContentViews", "ThemeManager",
                             "ThemeSafeStart", "ShortcutBridge"};

QString shown(const QString& path)
{
    return QDir(kRoot).relativeFilePath(path);
}

QString read(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QStringLiteral("unreadable ") + path;
    return QString::fromUtf8(f.readAll());
}

QStringList filesUnder(const QString& dir, const QStringList& patterns)
{
    QStringList files;
    QDirIterator it(dir, patterns, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) files << it.next();
    files.sort();
    return files;
}

const QStringList kCode{"*.h", "*.cpp"};
const QStringList kQml{"*.qml", "*.js"};

// Every shell: shells/<name>/, and the test shell.
QStringList shellDirs()
{
    QStringList dirs;
    for (const QString& name : QDir(kShells).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        dirs << kShells + QLatin1Char('/') + name;
    // The test shell, held to the same API.
    dirs << kRoot + QStringLiteral("/tests/test-shell/shell");
    return dirs;
}

// The QML modules a folder's CMakeLists.txt builds, by URI.
QStringList modulesIn(const QString& dir)
{
    QStringList uris;
    static const QRegularExpression uri(QStringLiteral(R"(^\s*URI\s+([\w.]+))"),
                                        QRegularExpression::MultilineOption);
    const QString cmake = read(dir + QStringLiteral("/CMakeLists.txt"));
    for (auto it = uri.globalMatch(cmake); it.hasNext();) uris << it.next().captured(1);
    return uris;
}

// What a shell is made of, by name: its folder, its QML modules and its
// files; for C++ (`classes`), its classes too, named after their files. A QML
// type of a shell can't be used without its module, so a file's bare name is
// not looked for in QML, where a short one (Tabs.qml) would match too much.
QStringList shellNames(bool classes)
{
    QStringList names{QStringLiteral("shells/")};
    for (const QString& dir : shellDirs()) {
        for (const QString& uri : modulesIn(dir))
            names << uri << QString(uri).replace(QLatin1Char('.'), QLatin1Char('/'));
        for (const QString& file : filesUnder(dir, kCode + kQml)) {
            const QFileInfo info(file);
            names << info.fileName();
            if (classes && kCode.contains(QStringLiteral("*.") + info.suffix())
                && !names.contains(info.completeBaseName()))
                names << info.completeBaseName();
        }
    }
    names.removeDuplicates();
    return names;
}

QStringList frameFiles()
{
    QStringList files;
    for (const QString& dir : shellDirs())
        for (const QString& name : QDir(dir).entryList({"*Frame.h", "*Frame.cpp"}, QDir::Files))
            files << dir + QLatin1Char('/') + name;
    return files;
}

// A whole name: Shell.qml is not in OnboardingShell.qml.
QRegularExpression wholeName(const QString& name)
{
    const auto word = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
    QString pattern = QRegularExpression::escape(name);
    if (word(name.front())) pattern.prepend(QStringLiteral("(?<![\\w])"));
    if (word(name.back())) pattern.append(QStringLiteral("(?![\\w])"));
    return QRegularExpression(pattern);
}

QStringList crossings(const QString& file, const QString& text, const QStringList& names)
{
    QStringList found;
    const QStringList lines = boundary_check::scan(text).code.split(QLatin1Char('\n'));
    for (const QString& name : names) {
        const QRegularExpression whole = wholeName(name);
        for (int i = 0; i < lines.size(); ++i)
            if (lines.at(i).contains(whole))
                found << QStringLiteral("%1:%2: names %3").arg(file).arg(i + 1).arg(name);
    }
    std::stable_sort(found.begin(), found.end(), [](const QString& a, const QString& b) {
        const auto line = [](const QString& f) { return f.section(QLatin1Char(':'), 1, 1).toInt(); };
        return line(a) < line(b);
    });
    return found;
}

// An include that leaves `dirs`: one in quotes found in none of them, one in
// quotes or <> that "../" takes out of the folder it was found through (each is
// an include directory), or one in <> that is a file of app/'s, which compiles
// only if app/ became an include directory. Any other in <> is Qt's or the system's.
QStringList includesOutside(const QString& file, const QString& text, const QStringList& dirs)
{
    QStringList found;
    static const QRegularExpression include(QStringLiteral("^[ \\t]*#[ \\t]*include[ \\t]*([\"<])([^\">]+)[\">]"),
                                            QRegularExpression::MultilineOption);
    const QString code = boundary_check::scan(text).code;
    for (auto it = include.globalMatch(code); it.hasNext();) {
        const auto m = it.next();
        const bool quoted = m.captured(1) == QLatin1String("\"");
        const QString header = m.captured(2);
        bool inside = false, leaves = false;
        for (const QString& dir : dirs) {
            const QString path = QFileInfo(dir + QLatin1Char('/') + header).canonicalFilePath();
            if (path.isEmpty()) continue;
            (path.startsWith(QDir(dir).canonicalPath() + QLatin1Char('/')) ? inside : leaves) = true;
        }
        if (!inside && QFileInfo::exists(QStringLiteral(BASECAMP_SRC_DIR "/") + header)) leaves = true;
        if (leaves || (quoted && !inside))
            found << QStringLiteral("%1:%2: includes %3").arg(file)
                         .arg(boundary_check::lineOf(code, m.capturedStart())).arg(header);
    }
    return found;
}

// A QML import or a JavaScript `.import` other than Qt's, the design system's,
// `modules` and a file beside it.
QStringList importsOutside(const QString& file, const QString& text, const QStringList& modules)
{
    QStringList found;
    const QString code = boundary_check::scan(text).code;
    for (auto it = boundary_check::importLine().globalMatch(code); it.hasNext();) {
        const auto m = it.next();
        const QString what = m.captured(1);
        const bool allowed = what.startsWith(QLatin1String("Qt"))
            || what.startsWith(QLatin1String("Logos.")) || modules.contains(what)
            || (what.startsWith(QLatin1Char('"')) && boundary_check::importsBeside(what));
        if (!allowed)
            found << QStringLiteral("%1:%2: imports %3").arg(file)
                         .arg(boundary_check::lineOf(code, m.capturedStart())).arg(what);
    }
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

// A shell's QML reading the global `backend`, but for `home` handed on by its
// home page, `homeFile`. `sure`, a file it has, fails the check if missing: a
// folder moved away would leave nothing checked.
QStringList qmlBackendReads(const QString& shell, const QString& sure, const QString& homeFile)
{
    const QStringList files = filesUnder(kShells + QLatin1Char('/') + shell + QStringLiteral("/Basecamp"), kQml);
    if (!std::any_of(files.begin(), files.end(), [&sure](const QString& file) {
            return file.endsWith(QLatin1Char('/') + sure);
        }))
        return {shell + QStringLiteral(": no ") + sure};
    QStringList found;
    for (const QString& file : files) {
        QString text = read(file);
        if (file.endsWith(QLatin1Char('/') + homeFile))
            text.replace(QRegularExpression(QStringLiteral(R"(\bbackend\.home\b)")), QStringLiteral("home"));
        found << backendReads(shown(file), text);
    }
    return found;
}

} // namespace

class ShellCoreBoundaryTest : public QObject {
    Q_OBJECT

private slots:
    void theSharedPartsNameNoShell()
    {
        const QStringList code = kLegacyParts + shellNames(true);
        const QStringList qml = kLegacyParts + shellNames(false);
        QVERIFY(code.contains(QStringLiteral("LegacyFrame")));
        QVERIFY(qml.contains(QStringLiteral("SidebarPanel.qml")));
        QVERIFY(qml.contains(QStringLiteral("Basecamp.Legacy")));
        QVERIFY(!qml.contains(QStringLiteral("LegacyFrame")));
        QVERIFY(filesUnder(kCommon, kCode + kQml).size() > 20);
        QStringList found;
        for (const QString& file : filesUnder(kCommon, kCode))
            found << crossings(shown(file), read(file), code);
        for (const QString& file : filesUnder(kCommon, kQml))
            found << crossings(shown(file), read(file), qml);
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // Its own files, shell-common's and the contract headers: nothing a
    // shell's CMakeLists.txt could widen its way past.
    void aShellBuildsFromTheShellApiAlone()
    {
        // Legacy and the test shell at least, each with code and QML: a
        // folder moved away would leave nothing checked.
        QVERIFY(shellDirs().size() >= 2);
        for (const QString& dir : shellDirs())
            QVERIFY2(!filesUnder(dir, kCode).isEmpty() && !filesUnder(dir, kQml).isEmpty(),
                     qPrintable(dir));
        const QStringList common = modulesIn(kCommon);
        QVERIFY(common.contains(QStringLiteral("Basecamp.Shell")));
        QStringList found;
        for (const QString& dir : shellDirs()) {
            for (const QString& file : filesUnder(dir, kCode))
                found << includesOutside(shown(file), read(file),
                                         {QFileInfo(file).absolutePath(), kCommon, kInterfaces});
            for (const QString& file : filesUnder(dir, kQml))
                found << importsOutside(shown(file), read(file), common + modulesIn(dir));
        }
        for (const QString& file : filesUnder(kCommon, kCode))
            found << includesOutside(shown(file), read(file),
                                     {QFileInfo(file).absolutePath(), kCommon, kInterfaces});
        for (const QString& file : filesUnder(kCommon, kQml))
            found << importsOutside(shown(file), read(file), common);
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    void noFrameHoldsTheCoresParts()
    {
        // A frame renamed out of *Frame.* would leave its shell unchecked.
        const QStringList frames = frameFiles();
        for (const QString& dir : shellDirs())
            QVERIFY2(std::any_of(frames.begin(), frames.end(),
                                 [&dir](const QString& f) { return f.startsWith(dir + '/'); }),
                     qPrintable(dir + QStringLiteral(": no *Frame.h/.cpp")));
        QStringList found;
        for (const QString& file : frameFiles())
            found << crossings(shown(file), read(file), kCoreParts);
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    void noFrameNorItsClientReachesTheHost()
    {
        QStringList files = frameFiles();
        for (const char* name : {"ShellFrame.h", "ShellFrame.cpp", "FrameClient.h",
                                 "FrameClient.cpp", "ShellViews.h"})
            files << kCommon + QLatin1Char('/') + QLatin1String(name);
        QStringList found;
        for (const QString& file : files)
            found << crossings(shown(file), read(file), {"IShellHost", "IShellObserver"});
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // Its QML contexts carry it; the frame itself goes through FrameClient.
    void noFrameUsesTheBackend()
    {
        QStringList found;
        for (const QString& file : frameFiles())
            found << backendUses(shown(file), read(file));
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // The Welcome tab hands on `backend.home` and reads nothing else of it;
    // the rest reads `frame`.
    void legacysQmlReadsTheFrameNotTheBackend()
    {
        const QStringList found = qmlBackendReads(QStringLiteral("legacy"), QStringLiteral("SidebarPanel.qml"),
                                                  QStringLiteral("WelcomeTab.qml"));
        QVERIFY2(found.isEmpty(), qPrintable(found.join('\n')));
    }

    // So does Basecampium's: its New tab is Home's page.
    void basecampiumsQmlReadsTheFrameNotTheBackend()
    {
        const QStringList found = qmlBackendReads(QStringLiteral("basecampium"), QStringLiteral("TabStrip.qml"),
                                                  QStringLiteral("NewTab.qml"));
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
        // Another shell's short file name, whole: not inside a longer one.
        const QString shared = QStringLiteral(
            "import Basecamp.Shell\n"
            "Loader { source: \"OnboardingShell.qml\" }\n"
            "Loader { source: \"Shell.qml\" }\n");
        QCOMPARE(crossings("ContentViews.qml", shared, {"Shell.qml", "Basecamp.Tabs"}),
                 QStringList{"ContentViews.qml:3: names Shell.qml"});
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

    // A shell reaching past the API, each found.
    void theCheckFindsAShellReachingPastTheApi()
    {
        const QString dir = kShells + QStringLiteral("/legacy");
        const QString code = QStringLiteral(
            "#include \"ShellCore.h\"\n"
            "#include \"IShellHost.h\"\n"
            "#include \"LegacyFrame.h\"\n"
            "#include \"MainUIBackend.h\"\n"
            "// #include \"logos_api.h\"\n"
            "#include <QWidget>\n");
        QCOMPARE(includesOutside("Shell.cpp", code, {dir, kCommon, kInterfaces}),
                 QStringList{"Shell.cpp:4: includes MainUIBackend.h"});
        // app/interfaces/../FrameService.h is there, but outside the interfaces,
        // in quotes or in <>, as app/interfaces/ is an include directory.
        const QString climbing = QStringLiteral(
            "#include \"../FrameService.h\"\n"
            "#include \"../../app/utils/HostProfile.h\"\n"
            "#include <../FrameService.h>\n"
            "#include <ShellCore.h>\n"
            "\n"
            "// app/ as an include directory\n"
            "#include <MainUIBackend.h>\n"
            "#include <utils/HostProfile.h>\n");
        QCOMPARE(includesOutside("Shell.cpp", climbing, {dir, kCommon, kInterfaces}),
                 (QStringList{"Shell.cpp:1: includes ../FrameService.h",
                              "Shell.cpp:2: includes ../../app/utils/HostProfile.h",
                              "Shell.cpp:3: includes ../FrameService.h",
                              "Shell.cpp:7: includes MainUIBackend.h",
                              "Shell.cpp:8: includes utils/HostProfile.h"}));
        const QString qml = QStringLiteral(
            "import QtQuick\n"
            "import Logos.Controls\n"
            "import Basecamp.Shell\n"
            "import Basecamp.Legacy\n"
            "import Basecamp.Tabs\n"
            "import \"../../app/qml\"\n"
            "import \"Parts.js\" as Parts\n"
            "import \"..\"\n"
            "import \"qrc:App\"\n"
            "import Basecamp.Home;\n");
        QCOMPARE(importsOutside("Shell.qml", qml, modulesIn(kCommon) + modulesIn(dir)),
                 (QStringList{"Shell.qml:5: imports Basecamp.Tabs",
                              "Shell.qml:6: imports \"../../app/qml\"",
                              "Shell.qml:8: imports \"..\"",
                              "Shell.qml:9: imports \"qrc:App\""}));
        // A JavaScript file imports with `.import`.
        const QString js = QStringLiteral(
            ".pragma library\n"
            ".import \"Words.js\" as Words\n"
            ".import \"../../app/Helpers.js\" as Helpers\n"
            ".import QtQuick 2.15 as QQ\n");
        QCOMPARE(importsOutside("Shell.js", js, modulesIn(kCommon) + modulesIn(dir)),
                 QStringList{"Shell.js:3: imports \"../../app/Helpers.js\""});
    }
};

QTEST_MAIN(ShellCoreBoundaryTest)
#include "shell_core_boundary_test.moc"
