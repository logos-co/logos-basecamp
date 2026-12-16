#pragma once

#include <QHash>
#include <QSet>
#include <QQmlAbstractUrlInterceptor>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <atomic>
#include <memory>

namespace QmlSandbox {
class RefusalBudget;
}

// Gates every URL the QML engine resolves for a sandboxed ui_qml module.
//
// Three layers:
//   * Logos.* redirect — probes into an untrusted root that would try to
//                        resolve a shared design-system module (Logos.Icons,
//                        Logos.Theme, Logos.Controls, …) are blocked so Qt
//                        continues walking the import path and resolves the
//                        program's own copy (qrc:/qt/qml/Logos). The design
//                        system owns the Logos.*
//                        namespace; a plugin's local folders never answer for
//                        it, regardless of what they contain or how the
//                        filesystem case-folds names.
//   * allowedRoots   — only qrc: URLs and local files under one of these
//                      canonical roots, or directly in one of `exactDirs`
//                      (Qt's listed modules, each its own folder only; F10),
//                      are resolved; everything else (other schemes, files
//                      outside them) is blocked.
//   * untrustedRoots — a subset of the allowed roots whose qmldir files may NOT
//                      declare a native `plugin` directive. A qmldir under an
//                      untrusted root that lists a C++ plugin is rejected, which
//                      stops Qt from ever resolving and dlopen()ing that native
//                      library into the host process. This is what confines a
//                      ui_qml module to QML/JS: the module's own install dir is
//                      untrusted. The trusted dirs are Qt's listed modules' own
//                      folders (`exactDirs`, each exactly; they legitimately
//                      ship native plugins such as QtQuick's), and a trusted
//                      qmldir's plugin must load from one of them too. The app
//                      lib dir is not a root at all.
//
// Native plugin loading bypasses url interception entirely (Qt resolves the
// plugin path internally and hands it to QPluginLoader), so blocking the .so
// URL here would be useless — the qmldir that *declares* it is the only choke
// point the interceptor sees, hence the qmldir-level check.
//
// `pluginLabel` is threaded through so every diagnostic can identify which
// plugin engine the probe came from (empty = unlabeled, used by tests).
// `qtRoots` are Qt's import roots, only so a block there names the Qt modules
// apps may use (AllowedQtModules.h); they grant nothing.
class RestrictedUrlInterceptor : public QQmlAbstractUrlInterceptor {
public:
    explicit RestrictedUrlInterceptor(const QStringList& allowedRoots,
                                      const QStringList& untrustedRoots = {},
                                      const QString& pluginLabel = QString(),
                                      const QStringList& qtRoots = {},
                                      const QHash<QString, QString>& refusedDirs = {},
                                      const QStringList& exactDirs = {});
    QUrl intercept(const QUrl& url, DataType type) override;

    // While quiet, blocks are not logged (QmlSandbox::refusedModulesInProcess's own imports).
    void setQuiet(bool quiet) { m_quiet = quiet; }
    // The engine's refusals logged at most so many times (SandboxLogging.h); none set: every one.
    void setRefusalBudget(std::shared_ptr<QmlSandbox::RefusalBudget> budget) { m_budget = std::move(budget); }

private:
    bool isUnder(const QString& canonicalPath, const QStringList& roots) const;
    bool qmldirPluginsAreTrusted(const QString& reachedPath, const QString& canonicalPath) const;
    bool isReservedLogosProbeInUntrustedRoot(const QString& localPath,
                                             QString* matchedName) const;
    QString labelSuffix() const;
    bool logsThisRefusal() const;

    QStringList m_allowedRoots;
    QSet<QString> m_exactDirs;
    QStringList m_untrustedRoots;
    QStringList m_qtRoots;
    // Canonical dirs of Qt's refused modules (AllowedQtModules.h), with their names: refused even
    // under an allowed root.
    QHash<QString, QString> m_refusedDirs;
    QString m_pluginLabel;
    std::atomic<bool> m_quiet{false};
    std::shared_ptr<QmlSandbox::RefusalBudget> m_budget;
};
