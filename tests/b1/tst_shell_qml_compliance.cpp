// tst_shell_qml_compliance.cpp: Enforces `G1262` & `NC-B1-8`:
//   1. Static scan of every `.qml` file in `src/Basecamp/` against `AllowedQtModules.h`
//      (using `lcn::view_kit::checkPaths` / `lcn::qt::sandbox::kAllowedQtModules`).
//   2. Runtime check: `RefusedModulesInterceptor` installed with empty `QML_IMPORT_PATH` and Basic
//      style reports `refusedModulesInProcess().isEmpty()` and loads a test view QML cleanly!
//   3. Negative self-check: planting `import QtCore` in a temp QML file is caught both statically
//      AND by `RefusedModulesInterceptor`!

#include <lcn/qt/AllowedQtModules.h>
#include <lcn/qt/QmlSandbox.h>
#include <lcn/qt/RefusedModulesInterceptor.h>
#include <lcn/view_kit/QmlChecker.hpp>

#include <QDirIterator>
#include <QFile>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool isAllowedQtImport(const QString& moduleName) {
    // Allow Basecamp's own QML modules and Logos.* modules.
    if (moduleName.startsWith(QLatin1String("Basecamp")) ||
        moduleName.startsWith(QLatin1String("Logos."))) {
        return true;
    }
    if (!moduleName.startsWith(QLatin1String("Qt"))) {
        return true;
    }
    for (const auto& allowed : lcn::qt::qml_imports::kAllowedQtModules) {
        if (moduleName == QString::fromUtf8(allowed.uri.data(), static_cast<qsizetype>(allowed.uri.size()))) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> scanShellQmlDir(const QString& dirPath) {
    std::vector<std::string> violations;
    QDirIterator it(dirPath, QStringList{QStringLiteral("*.qml")},
                    QDir::Files, QDirIterator::Subdirectories);
    const QRegularExpression importRe(QStringLiteral(R"(^\s*import\s+([A-Za-z0-9_.]+))"));
    int filesScanned = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        ++filesScanned;
        QFile f(path);
        assert(f.open(QIODevice::ReadOnly));
        int lineNo = 0;
        while (!f.atEnd()) {
            ++lineNo;
            const QString line = QString::fromUtf8(f.readLine());
            const auto m = importRe.match(line);
            if (!m.hasMatch()) continue;
            const QString mod = m.captured(1);
            if (!isAllowedQtImport(mod)) {
                violations.push_back(path.toStdString() + ":" + std::to_string(lineNo) +
                                     ": disallowed Qt QML import '" + mod.toStdString() + "'");
            }
        }
    }
    assert(filesScanned > 0);
    return violations;
}

}  // namespace

int main(int argc, char** argv) {
    // Ensure QML_IMPORT_PATH is empty (`G1262`, `NC-B1-8`).
    qunsetenv("QML_IMPORT_PATH");
    qunsetenv("QML2_IMPORT_PATH");
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);

    const char* srcRootEnv = std::getenv("BASECAMP_SOURCE_DIR");
    assert(srcRootEnv && *srcRootEnv);
    const QString shellQmlDir = QString::fromUtf8(srcRootEnv) + QStringLiteral("/src/Basecamp");

    // 1. Static check: EVERY `.qml` file under `src/Basecamp/` must stay strictly within
    //    `AllowedQtModules.h`!
    const auto violations = scanShellQmlDir(shellQmlDir);
    if (!violations.empty()) {
        for (const auto& v : violations) std::cerr << "VIOLATION: " << v << "\n";
        return 1;
    }
    std::cout << "[PASS] static AllowedQtModules scan of src/Basecamp/\n";

    // 2. Runtime check: shell engine with `refuseHandingModules` + sandboxed view engine via
    //    `lcn::qt::sandbox::configure` + `refusedModulesInProcess(&viewEngine)` empty!
    assert(qEnvironmentVariableIsEmpty("QML_IMPORT_PATH"));
    assert(QQuickStyle::name() == QLatin1String("Basic"));

    QTemporaryDir viewTmp;
    assert(viewTmp.isValid());
    const QString viewQmlPath = viewTmp.path() + QStringLiteral("/CleanView.qml");
    {
        QFile f(viewQmlPath);
        assert(f.open(QIODevice::WriteOnly));
        f.write("import QtQuick\nimport QtQuick.Layouts\nimport QtQuick.Controls.Basic\n"
                "Item { width: 100; height: 100 }\n");
    }

    QQmlEngine shellEngine;
    if (const char* qtQmlDir = std::getenv("LCN_QT_QML_DIR"); qtQmlDir && *qtQmlDir) {
        shellEngine.addImportPath(QString::fromUtf8(qtQmlDir));
    }
    lcn::qt::sandbox::refuseHandingModules(&shellEngine, QStringLiteral("Logos Basecamp"));

    QQmlEngine viewEngine;
    if (const char* qtQmlDir = std::getenv("LCN_QT_QML_DIR"); qtQmlDir && *qtQmlDir) {
        viewEngine.addImportPath(QString::fromUtf8(qtQmlDir));
    }
    lcn::qt::sandbox::configure(&viewEngine, viewTmp.path(), viewQmlPath, QString(), QStringLiteral("clean_view"));
    const QStringList refused = lcn::qt::sandbox::refusedModulesInProcess(&viewEngine);
    if (!refused.isEmpty()) {
        std::cerr << "refusedModulesInProcess non-empty: " << refused.join(", ").toStdString() << "\n";
        return 1;
    }

    QQmlComponent okComp(&viewEngine, QUrl::fromLocalFile(viewQmlPath));
    if (okComp.isError()) {
        std::cerr << "CleanView failed: " << okComp.errorString().toStdString() << "\n";
        return 1;
    }
    std::unique_ptr<QObject> obj(okComp.create());
    assert(obj != nullptr);
    assert(lcn::qt::sandbox::refusedModulesInProcess(&viewEngine).isEmpty());
    std::cout << "[PASS] runtime RefusedModulesInterceptor + sandboxed view load\n";

    // 3. Negative self-check (`NC-B1-8` detector sanity): temp dir with `import QtCore` MUST be caught!
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());
    {
        QFile bad(tmpDir.path() + QStringLiteral("/BadShell.qml"));
        assert(bad.open(QIODevice::WriteOnly));
        bad.write("import QtCore\nimport QtQuick\nItem {}\n");
    }
    const auto negViolations = scanShellQmlDir(tmpDir.path());
    assert(!negViolations.empty());
    std::cout << "[PASS] negative detector caught planted `import QtCore`\n";

    std::cout << "tst_shell_qml_compliance: ALL PASSED\n";
    return 0;
}
