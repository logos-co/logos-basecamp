#include "restricted/RestrictedUrlInterceptor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include "restricted/AllowedQtModules.h"
#include "restricted/SandboxLogging.h"
#include "restricted/SharedLogosModules.h"

#include <private/qqmldirparser_p.h>

namespace {
const char* dataTypeName(QQmlAbstractUrlInterceptor::DataType type)
{
    switch (type) {
        case QQmlAbstractUrlInterceptor::QmlFile:        return "QML file";
        case QQmlAbstractUrlInterceptor::JavaScriptFile: return "JavaScript file";
        case QQmlAbstractUrlInterceptor::QmldirFile:     return "qmldir file";
        case QQmlAbstractUrlInterceptor::UrlString:      return "URL";
    }
    return "resource";
}
}

RestrictedUrlInterceptor::RestrictedUrlInterceptor(const QStringList& allowedRoots,
                                                   const QStringList& untrustedRoots,
                                                   const QString& pluginLabel,
                                                   const QStringList& qtRoots,
                                                   const QHash<QString, QString>& refusedDirs,
                                                   const QStringList& exactDirs)
    : m_pluginLabel(pluginLabel)
{
    for (const QString& dir : exactDirs) {
        const QString canonical = QDir(dir).canonicalPath();
        if (!canonical.isEmpty()) m_exactDirs.insert(canonical);
    }
    for (auto it = refusedDirs.cbegin(); it != refusedDirs.cend(); ++it) {
        const QString canonical = QDir(it.key()).canonicalPath();
        if (!canonical.isEmpty()) m_refusedDirs.insert(canonical, it.value());
    }
    for (const QString& root : allowedRoots) {
        const QString canonical = QDir(root).canonicalPath();
        if (!canonical.isEmpty()) {
            m_allowedRoots.append(canonical);
        }
    }
    for (const QString& root : untrustedRoots) {
        const QString canonical = QDir(root).canonicalPath();
        if (!canonical.isEmpty()) {
            m_untrustedRoots.append(canonical);
        }
    }
    for (const QString& root : qtRoots) {
        const QString canonical = QDir(root).canonicalPath();
        if (!canonical.isEmpty()) {
            m_qtRoots.append(canonical);
        }
    }
}

bool RestrictedUrlInterceptor::logsThisRefusal() const
{
    return !m_quiet && (!m_budget || m_budget->take());
}

QString RestrictedUrlInterceptor::labelSuffix() const
{
    return m_pluginLabel.isEmpty()
        ? QString()
        : QStringLiteral(" [plugin=%1]").arg(m_pluginLabel);
}

bool RestrictedUrlInterceptor::isUnder(const QString& canonicalPath,
                                       const QStringList& roots) const
{
    for (const QString& root : roots) {
        if (!root.isEmpty()
            && (canonicalPath == root
                || canonicalPath.startsWith(root + QLatin1Char('/')))) {
            return true;
        }
    }
    return false;
}

// `reachedPath` is the qmldir as Qt reached it, links unresolved;
// `canonicalPath` is the file it reads.
bool RestrictedUrlInterceptor::qmldirPluginsAreTrusted(const QString& reachedPath,
                                                       const QString& canonicalPath) const
{
    QFile file(canonicalPath);
    if (!file.open(QIODevice::ReadOnly)) {
        // Fail closed: if we cannot read the qmldir to vet it, treat it as if it
        // declared a plugin so a sandboxed module cannot smuggle one past us.
        return false;
    }
    // Read and parsed as Qt's type loader does (QQmlTypeLoader::qmldirContent),
    // so this sees every `plugin` line Qt will load. A pattern of our own
    // missed lines spaced with Unicode spaces, which Qt accepts (U+00A0, …).
    QQmlDirParser parser;
    parser.parse(QString::fromUtf8(file.readAll()));
    const QList<QQmlDirParser::Plugin> plugins = parser.plugins();
    if (plugins.isEmpty())
        return true;
    if (isUnder(canonicalPath, m_untrustedRoots))
        return false;
    // A trusted qmldir's plugin must load from a trusted dir too. Qt looks for
    // it beside the qmldir as reached, links unresolved, and at its path,
    // absolute or joined onto that (QQmlPluginImporter; QmlSandbox::configure
    // keeps the engine's plugin path list at "."). So a link from an app's dir
    // to a trusted qmldir would load the app's library under the trusted name.
    // A trusted dir is under an allowed root, or one of Qt's listed modules'
    // own folders, exactly (F10): QtQml's plugin sits beside its qmldir, and a
    // folder under a listed one is trusted only if it is listed itself.
    const QString reachedDir = QFileInfo(reachedPath).absolutePath();
    QStringList dirs{reachedDir};
    for (const QQmlDirParser::Plugin& plugin : plugins) {
        if (!plugin.path.isEmpty())
            dirs << (QDir::isAbsolutePath(plugin.path)
                         ? plugin.path
                         : QDir::cleanPath(reachedDir + QLatin1Char('/') + plugin.path));
    }
    for (const QString& dir : std::as_const(dirs)) {
        const QString real = QDir(dir).canonicalPath();
        // A dir that doesn't exist holds nothing to load.
        if (!real.isEmpty()
            && (isUnder(real, m_untrustedRoots)
                || !(isUnder(real, m_allowedRoots) || m_exactDirs.contains(real))))
            return false;
    }
    return true;
}

// Detects "the plugin tree is trying to answer for a Logos.<Reserved> import."
// A raw local path is checked against every untrusted root — if it lives under
// one and the sub-path (case-folded) begins with "Logos/<Reserved>/…" or is
// exactly "Logos/<Reserved>", the caller returns an invalid QUrl so Qt keeps
// walking the import path and resolves the module from the program's own
// resources (qrc:/qt/qml/Logos) instead.
//
// Uses the raw (pre-canonicalisation) path on purpose: on case-insensitive
// filesystems a leftover qml/icons/ inside the plugin can be Qt's probe target
// while looking for Logos.Icons, and that probe is what needs shadowing before
// Qt reaches deeper into the (junk) directory tree.
bool RestrictedUrlInterceptor::isReservedLogosProbeInUntrustedRoot(
    const QString& localPath, QString* matchedName) const
{
    for (const QString& root : m_untrustedRoots) {
        if (root.isEmpty()) continue;
        if (localPath != root && !localPath.startsWith(root + QLatin1Char('/'))) continue;
        const QString rel = localPath == root
            ? QString()
            : localPath.mid(root.size() + 1);
        if (!rel.startsWith(QStringLiteral("Logos/"), Qt::CaseInsensitive)
            && rel.compare(QStringLiteral("Logos"), Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QString afterLogos = rel.size() > 6 ? rel.mid(6) : QString();
        const QString firstSeg = afterLogos.section(QLatin1Char('/'), 0, 0);
        if (firstSeg.isEmpty()) continue;
        for (const QString& reserved : kReservedLogosModules()) {
            if (firstSeg.compare(reserved, Qt::CaseInsensitive) == 0) {
                if (matchedName) *matchedName = reserved;
                return true;
            }
        }
    }
    return false;
}

QUrl RestrictedUrlInterceptor::intercept(const QUrl& url, DataType type)
{
    if (!url.isValid()) {
        return QUrl();
    }

    if (url.scheme() == QLatin1String("qrc")) {
        return url;
    }

    // Only an opaque raster image ID, served by THIS engine's image provider.
    // Reject image://other, query strings, non-hex IDs and every non-URL use.
    if (type == UrlString && url.scheme() == QLatin1String("image") &&
        url.host() == QLatin1String("sandbox-media") &&
        url.userInfo().isEmpty() && url.port() == -1 &&
        !url.hasQuery() && !url.hasFragment() &&
        QRegularExpression(QStringLiteral("^/[0-9a-f]{24}$")).match(url.path()).hasMatch()) {
        return url;
    }

    if (url.isLocalFile()) {
        const QString raw   = url.toLocalFile();

        // Keep Logos.<Reserved> from resolving in a plugin tree: it resolves from
        // the program's own resources (qrc:/qt/qml/Logos), further down the path.
        // This runs before the canonicalise+allowedRoots
        // checks below because it uses the raw probe path — a leftover
        // qml/icons/ inside the plugin can shadow Logos.Icons on
        // case-insensitive filesystems (RCA for basecamp 0.2.2-RC1). By
        // returning an invalid QUrl, Qt treats this candidate as "not here"
        // and continues walking the import path.
        {
            QString reserved;
            if (isReservedLogosProbeInUntrustedRoot(raw, &reserved)) {
                if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                    << QStringLiteral("Redirected Logos.%1 probe away from plugin tree %2%3: "
                                      "shared Logos.* modules resolve from the program's own resources.")
                           .arg(reserved, QmlSandbox::quoted(raw), labelSuffix());
                return QUrl();
            }
        }

        const QString local = QDir(raw).canonicalPath();
        if (local.isEmpty()) {
            // Empty canonical path = the path doesn't exist. Qt's module
            // resolution probes many non-existent qmldir candidates before
            // hitting the real one, so let misses through (they can't load
            // anything; a real hit re-enters here and is vetted then). Only an
            // existing-but-uncanonicalisable path (symlink loop) fails closed.
            if (!QFile::exists(raw)) {
                return url;
            }
            if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                << QStringLiteral("Blocked %1 import %2%3: path exists but could not "
                                  "be canonicalised and cannot be vetted against the "
                                  "sandbox allowed roots.")
                       .arg(QString::fromLatin1(dataTypeName(type)), QmlSandbox::quoted(raw), labelSuffix());
            return QUrl();
        }
        // Qt's modules that hand a view paths, refused even inside QtQuick's tree.
        for (auto it = m_refusedDirs.cbegin(); it != m_refusedDirs.cend(); ++it) {
            if (local != it.key() && !local.startsWith(it.key() + QLatin1Char('/'))) continue;
            if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                << QStringLiteral("Blocked %1 import %2%3: no view may use %4: it hands a view file "
                                  "paths or writes files outside the view's folder. A view picks a file "
                                  "through the shell.")
                       .arg(QString::fromLatin1(dataTypeName(type)), QmlSandbox::quoted(url.toLocalFile()),
                            labelSuffix(), it.value());
            return QUrl();
        }
        // A listed Qt module is its exact folder: a file in it, never one in a folder under it.
        const bool inExactDir = m_exactDirs.contains(local) || m_exactDirs.contains(QFileInfo(local).path());
        if (!inExactDir && !isUnder(local, m_allowedRoots)) {
            if (isUnder(local, m_qtRoots)) {
                if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                    << QStringLiteral("Blocked %1 import %2%3: of Qt's QML modules, apps may "
                                      "use only %4 (logos/qt/view/qml_imports.hpp).")
                           .arg(QString::fromLatin1(dataTypeName(type)), QmlSandbox::quoted(url.toLocalFile()),
                                labelSuffix(), kViewImportableQtModules().join(QStringLiteral(", ")));
                return QUrl();
            }
            if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                << QStringLiteral("Blocked %1 import %2%3: path is outside the basecamp plugin sandbox. "
                                  "Allowed roots: %4")
                       .arg(QString::fromLatin1(dataTypeName(type)),
                            QmlSandbox::quoted(url.toLocalFile()),
                            labelSuffix(),
                            m_allowedRoots.join(QStringLiteral(", ")));
            return QUrl();  // Block file access outside allowed roots
        }

        // A ui_qml module is QML/JS only. A qmldir living in the module's own
        // (untrusted) install dir must not declare a native C++ plugin: Qt
        // resolves that plugin internally and dlopen()s it into the host
        // process WITHOUT routing the .so through this interceptor, so the
        // qmldir is the only place we can stop it. Rejecting the qmldir here
        // makes the module "not installed" instead of granting it native code
        // execution. Trusted roots (the app's vetted lib dir, Qt's own module
        // dirs that legitimately ship plugins like QtQuick) are exempt, as long
        // as Qt would load their plugins from a trusted dir.
        if (type == QmldirFile && !qmldirPluginsAreTrusted(raw, local)) {
            if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
                << QStringLiteral("Blocked qmldir %1%2: a sandboxed ui_qml module may not declare a "
                                  "native plugin (QML-only modules cannot load C++ plugins into the host).")
                       .arg(QmlSandbox::quoted(url.toLocalFile()), labelSuffix());
            return QUrl();
        }
        return url;
    }

    if (logsThisRefusal()) qCWarning(lcBasecampSandbox).noquote()
        << QStringLiteral("Blocked %1 import %2%3: scheme %4 is not allowed in the basecamp "
                          "plugin sandbox (only qrc: and local files inside allowed roots are permitted).")
               .arg(QString::fromLatin1(dataTypeName(type)),
                    QmlSandbox::quoted(url.toString()),
                    labelSuffix(),
                    QmlSandbox::quoted(url.scheme()));
    return QUrl();  // Block http/https and any other scheme
}
