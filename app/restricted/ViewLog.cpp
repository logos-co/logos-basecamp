#include "restricted/ViewLog.h"

#include "restricted/SandboxLogging.h"

#include <QList>
#include <QMutex>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <dlfcn.h>
#endif

// QtQml's private API (Qt 6.10.2; ViewLog.h): an engine's JavaScript stack top and its running frame.
#include <QtQml/private/qv4engine_p.h>
#include <QtQml/private/qv4stackframe_p.h>

namespace QmlSandbox {

namespace {

constexpr qsizetype kViewTextBytes = 1500;        // under the Linux forwarder's 2048, with its prefix
constexpr qsizetype kOtherTextBytes = 16 * 1024;
constexpr qsizetype kCategoryBytes = 64;
constexpr qint64 kViewBytesPerEngine = 1024 * 1024;
constexpr char kViewCategory[] = "basecamp.view";
constexpr char kOtherCategory[] = "other";

struct ViewEngine {
    QPointer<QQmlEngine> engine;
    // The engine's address, compared only, never followed: the parent of a thread Qt makes for the
    // engine (a WorkerScript's, its image reader's). Kept while the engine is being deleted, when both
    // pointers are clear but its worker may still log.
    const QObject* address = nullptr;
    // Gone first: ~QQmlEngine deletes its root context, after the view's onDestruction handlers and
    // before ~QJSEngine frees the JavaScript engine (`engine` is cleared only after that).
    QPointer<QQmlContext> root;
    QThread* thread = nullptr;
    const QV4::Value* rest = nullptr;  // the JavaScript stack top when configure() named it
    QString label;
    qint64 logged = 0;
    bool dropped = false;
};
using ViewEngines = QList<std::shared_ptr<ViewEngine>>;

QMutex g_lock;
std::vector<std::shared_ptr<ViewEngine>> g_engines;
QList<const void*> g_shellModules;
QtMessageHandler g_previous = nullptr;
std::atomic<bool> g_installed{false};

// The module (shared library, or the program) that holds `address`, as the loader names it.
const void* moduleOf(const void* address)
{
    if (!address) return nullptr;
#ifdef Q_OS_WIN
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(address), &module))
        return nullptr;
    return module;
#else
    Dl_info info;
    if (!dladdr(address, &info)) return nullptr;
    return info.dli_fbase;
#endif
}

bool isTheShells(const char* category)
{
    const void* module = moduleOf(category);
    if (!module) return false;
    QMutexLocker locked(&g_lock);
    return g_shellModules.contains(module);
}

qsizetype utf8Size(char32_t c)
{
    return c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
}

// UTF-8 bytes of `text`, counted without making them: what QString::toUtf8 makes, but a lone surrogate
// counts 3 bytes (U+FFFD's), where toUtf8 drops it (Qt 6.10.2 and 6.12.1). A count a little high only
// makes a limit stricter.
qsizetype utf8Size(QStringView text)
{
    qsizetype n = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const char16_t c = text[i].unicode();
        if (QChar::isHighSurrogate(c) && i + 1 < text.size() && QChar::isLowSurrogate(text[i + 1].unicode())) {
            n += 4;
            ++i;
        } else {
            n += utf8Size(char32_t(c));
        }
    }
    return n;
}

// The engines of views at work on this thread, the innermost alone when its running frame is the
// message's. On a thread Qt made for a view's engine (a WorkerScript's, the image reader's: the thread's
// parent is the engine, qquickworkerscript.cpp), that view (Fable's view-log review §2).
ViewEngines enginesAtWork(const QMessageLogContext& context)
{
    QThread* const here = QThread::currentThread();
    ViewEngines atWork;
    QMutexLocker locked(&g_lock);
    if (const QObject* owner = here->parent()) {
        for (const auto& view : g_engines)
            if (view->address == owner) return {view};
    }
    for (const auto& view : g_engines) {
        if (view->thread != here) continue;
        QQmlEngine* engine = view->engine.data();
        if (!engine || !view->root) continue;
        if (engine->handle()->jsStackTop != view->rest) atWork << view;
    }
    if (atWork.size() < 2 || !context.file) return atWork;
    ViewEngines framed;
    for (const auto& view : atWork) {
        const QV4::CppStackFrame* frame = view->engine->handle()->currentStackFrame;
        if (frame && frame->lineNumber() == context.line && frame->source().toUtf8() == context.file)
            framed << view;
    }
    return framed.size() == 1 ? framed : atWork;
}

void pass(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    if (g_previous)
        g_previous(type, context, text);
    else
        qt_message_output(type, context, text);  // not installed (tests): to whatever handler is
}

// A view's line: named, its category shown when it chose one, counted whole against each named engine
// with room. Dropped only when no named engine has room (Fable's view-log review §4): a line of Qt's
// with two names, one of them a view that used up its limit, is still the other view's. "more output
// dropped" names only the engines that just reached their limit.
void passViewLine(const ViewEngines& views, QtMsgType type, const QString& text, const char* category)
{
    QString names;
    {
        QMutexLocker locked(&g_lock);
        for (const auto& view : views) {
            if (!names.isEmpty()) names += QStringLiteral(", ");
            names += quoted(view->label);
        }
    }
    QString line = names + QStringLiteral(": ") + oneLogLine(text, kViewTextBytes);
    const QByteArray chosen(category ? category : "");
    if (!chosen.isEmpty() && chosen != "qml" && chosen != "js" && chosen != "default")
        line += QStringLiteral(" (as \"%1\")")
                    .arg(oneLogLine(QString::fromUtf8(chosen), kCategoryBytes)
                             .replace(QLatin1Char('"'), QStringLiteral("\\\"")));
    // The whole line as the log holds it: the category, its ": ", the text and the line feed.
    const qint64 bytes = qint64(sizeof(kViewCategory)) + 2 + utf8Size(line);

    QString justDropped;  // the engines this line takes past their limit, by name
    bool room = false;
    {
        QMutexLocker locked(&g_lock);
        for (const auto& view : views) {
            if (view->dropped) continue;
            if (view->logged + bytes > kViewBytesPerEngine) {
                view->dropped = true;
                if (!justDropped.isEmpty()) justDropped += QStringLiteral(", ");
                justDropped += quoted(view->label);
            } else {
                room = true;
            }
        }
        if (room)
            for (const auto& view : views)
                if (!view->dropped) view->logged += bytes;
    }
    // No file or function: they are the view's to choose.
    const QMessageLogContext viewContext(nullptr, 0, nullptr, kViewCategory);
    if (!justDropped.isEmpty())
        pass(QtWarningMsg, viewContext, justDropped + QStringLiteral(": more output dropped"));
    if (room) pass(type, viewContext, line);
}

void viewLogHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (isTheShells(context.category)) {
        pass(type, context, oneLogLine(message, kOtherTextBytes));
        return;
    }
    const ViewEngines views = enginesAtWork(context);
    if (!views.isEmpty()) {
        passViewLine(views, type, message, context.category);
        return;
    }
    const QString category = QString::fromUtf8(context.category ? context.category : "default");
    const QMessageLogContext otherContext(context.file, context.line, context.function, kOtherCategory);
    pass(type, otherContext,
         oneLogLine(category, kCategoryBytes) + QStringLiteral(": ") + oneLogLine(message, kOtherTextBytes));
}

}  // namespace

QString oneLogLine(QStringView text, qsizetype maxBytes)
{
    QString out;
    qsizetype bytes = 0;
    const qsizetype n = text.size();
    qsizetype i = 0;
    while (i < n) {
        char32_t c = text[i].unicode();
        qsizetype units = 1;
        if (QChar::isHighSurrogate(c) && i + 1 < n && QChar::isLowSurrogate(text[i + 1].unicode())) {
            c = QChar::surrogateToUcs4(text[i], text[i + 1]);
            units = 2;
        }
        const bool shown = c == U'\t'
                           || (QChar::isPrint(c) && c != 0x2028 && c != 0x2029 && !QChar::isSurrogate(c));
        QString escaped;
        if (!shown) {
            if (c == U'\n')
                escaped = QStringLiteral("\\n");
            else if (c == U'\r')
                escaped = QStringLiteral("\\r");
            else if (c > 0xffff)
                escaped = QStringLiteral("\\U%1").arg(uint(c), 8, 16, QLatin1Char('0'));
            else
                escaped = QStringLiteral("\\u%1").arg(uint(c), 4, 16, QLatin1Char('0'));
        }
        const qsizetype size = shown ? utf8Size(c) : escaped.size();
        if (bytes + size > maxBytes) {
            out += QStringLiteral(" … (cut, %1 bytes more)").arg(utf8Size(text.mid(i)));
            break;
        }
        if (shown)
            out.append(text.mid(i, units));
        else
            out += escaped;
        bytes += size;
        i += units;
    }
    return out;
}

void installViewLog()
{
    if (g_installed.exchange(true)) return;
    static const char here = 0;
    addShellModule(&here);
    g_previous = qInstallMessageHandler(viewLogHandler);
}

bool viewLogInstalled()
{
    return g_installed;
}

void addShellModule(const void* address)
{
    const void* module = moduleOf(address);
    if (!module) return;
    QMutexLocker locked(&g_lock);
    if (!g_shellModules.contains(module)) g_shellModules << module;
}

void removeShellModuleForTesting(const void* address)
{
    const void* module = moduleOf(address);
    QMutexLocker locked(&g_lock);
    g_shellModules.removeAll(module);
}

void logViewEngine(QQmlEngine* engine, const QString& label)
{
    if (!engine) return;
    {
        // configure() again on the same engine: a new label, the same lines.
        QMutexLocker locked(&g_lock);
        for (const auto& known : g_engines) {
            if (known->engine != engine) continue;
            known->label = label;
            return;
        }
    }
    auto view = std::make_shared<ViewEngine>();
    view->engine = engine;
    view->address = engine;
    view->root = engine->rootContext();
    view->thread = engine->thread();
    view->rest = engine->handle()->jsStackTop;
    view->label = label;
    {
        QMutexLocker locked(&g_lock);
        g_engines.erase(std::remove_if(g_engines.begin(), g_engines.end(),
                                       [](const auto& e) { return !e->engine || !e->root; }),
                        g_engines.end());
        g_engines.push_back(view);
    }
    // QML warnings and errors: named by their engine, also outside script, one line each.
    engine->setOutputWarningsToStandardError(false);
    QObject::connect(engine, &QQmlEngine::warnings, engine, [view](const QList<QQmlError>& warnings) {
        for (const QQmlError& warning : warnings)
            passViewLine({view}, warning.messageType(), warning.toString(), nullptr);
    });
}

}  // namespace QmlSandbox
