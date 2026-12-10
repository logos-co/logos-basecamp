#include "views/ViewHostEnvironment.h"

#include <QDir>
#include <QFileInfo>

namespace logos::views {

namespace {

QString canonical(const QString& path) {
    return path.isEmpty() ? QString() : QFileInfo(path).canonicalFilePath();
}

void addRoot(QStringList& roots, const QString& path) {
    const QString c = canonical(path);
    if (!c.isEmpty() && !roots.contains(c)) roots << c;
}

bool within(const QString& path, const QStringList& roots) {
    for (const QString& r : roots) {
        if (path == r || path.startsWith(r.endsWith(QLatin1Char('/')) ? r : r + QLatin1Char('/'))) return true;
    }
    return false;
}

// `value`'s entries that exist and lie within `roots`, in their order; the others named in `dropped`.
QStringList keptEntries(const QString& key, const QStringList& entries, const QStringList& roots,
                        QStringList* dropped) {
    QStringList kept;
    for (const QString& e : entries) {
        if (e.isEmpty()) continue;
        const QString c = QDir::isAbsolutePath(e) ? canonical(e) : QString();
        if (!c.isEmpty() && within(c, roots)) {
            kept << e;
        } else if (dropped) {
            *dropped << key + QStringLiteral(": ") + e;
        }
    }
    return kept;
}

}  // namespace

ViewHostReadable viewHostReadableFor(const QString& hostExecutable) {
    ViewHostReadable r;
    addRoot(r.qtRoots, QStringLiteral("/nix/store"));
    const QString exe = canonical(hostExecutable);
    if (!exe.isEmpty()) {
        const QString dir = QFileInfo(exe).absolutePath();
        addRoot(r.qtRoots, dir);
        addRoot(r.qtRoots, dir + QStringLiteral("/../lib"));
    }
    addRoot(r.fontConfigRoots, QStringLiteral("/nix/store"));
    addRoot(r.fontConfigRoots, QStringLiteral("/etc/fonts"));
    return r;
}

QProcessEnvironment viewHostPassedEnvironment(const QProcessEnvironment& from, const ViewHostReadable& readable,
                                              QStringList* droppedOut) {
    QProcessEnvironment out;
    const QChar sep = QDir::listSeparator();
    const auto passList = [&](const QString& key, const QStringList& roots) {
        if (!from.contains(key)) return;
        const QStringList kept = keptEntries(key, from.value(key).split(sep), roots, droppedOut);
        if (!kept.isEmpty()) out.insert(key, kept.join(sep));
    };
    for (const char* key : {"QT_PLUGIN_PATH", "QML2_IMPORT_PATH", "QML_IMPORT_PATH", "LD_LIBRARY_PATH"})
        passList(QLatin1String(key), readable.qtRoots);
    passList(QStringLiteral("FONTCONFIG_PATH"), readable.fontConfigRoots);
    if (from.contains(QStringLiteral("FONTCONFIG_FILE"))) {
        const QStringList kept = keptEntries(QStringLiteral("FONTCONFIG_FILE"),
                                             {from.value(QStringLiteral("FONTCONFIG_FILE"))},
                                             readable.fontConfigRoots, droppedOut);
        if (!kept.isEmpty()) out.insert(QStringLiteral("FONTCONFIG_FILE"), kept.first());
    }
    if (from.contains(QStringLiteral("QT_LOGGING_RULES")))
        out.insert(QStringLiteral("QT_LOGGING_RULES"), from.value(QStringLiteral("QT_LOGGING_RULES")));
    for (const char* k : kViewHostLocaleKeys) {
        const QString key = QLatin1String(k);
        if (!from.contains(key)) continue;
        const QString value = from.value(key);
        if (value.contains(QLatin1Char('/'))) {
            if (droppedOut) *droppedOut << key + QStringLiteral(": ") + value;
        } else {
            out.insert(key, value);
        }
    }
    return out;
}

}  // namespace logos::views
