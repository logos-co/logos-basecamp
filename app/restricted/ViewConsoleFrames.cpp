#include "restricted/ViewConsoleFrames.h"

#include "restricted/SandboxLogging.h"

#include <QHash>
#include <QJSValue>
#include <QMutex>
#include <QObject>
#include <QQmlEngine>

#include <array>
#include <cstddef>
#include <utility>

// QtQml's private API (Qt 6.10.2; ViewConsoleFrames.h): the engine's global object, its locked
// console, and functions written in C++.
#include <QtQml/private/qjsvalue_p.h>
#include <QtQml/private/qv4engine_p.h>
#include <QtQml/private/qv4functionobject_p.h>
#include <QtQml/private/qv4object_p.h>
#include <QtQml/private/qv4persistent_p.h>
#include <QtQml/private/qv4scopedvalue_p.h>

namespace QmlSandbox {

namespace {

// Every function member of Qt 6.10.2's console (Heap::ConsoleObject::init): the five that read a
// missing frame, and the rest, so that a line a view logs with no caller still comes from a frame of
// that view's engine.
constexpr std::array<const char*, 13> kMembers = {"debug", "log",   "info",    "warn",    "error",
                                                  "exception", "assert", "count", "trace", "time",
                                                  "timeEnd",   "profile", "profileEnd"};

// The frame. Reflect.apply is Qt's, locked with the rest of the global object: a view cannot change
// what this calls.
constexpr char kFrame[] = "(function (f, t, a) { return Reflect.apply(f, t, a) })";
constexpr char kFrameName[] = "basecamp-console-frame";

struct Frames {
    QV4::PersistentValue frame;
    std::array<QV4::PersistentValue, kMembers.size()> qts;  // Qt's own members, by kMembers
};

QMutex g_lock;

QHash<const QJSEngine*, Frames*>& framesByEngine()
{
    static QHash<const QJSEngine*, Frames*> byEngine;
    return byEngine;
}

// A child of the engine, so it goes with it. Values the engine no longer holds are Qt's to free
// (PersistentValueStorage keeps their page until the last one goes).
class FramesOwner final : public QObject {
public:
    explicit FramesOwner(QQmlEngine* engine) : QObject(engine), m_engine(engine)
    {
        QMutexLocker locked(&g_lock);
        framesByEngine().insert(m_engine, &frames);
    }
    ~FramesOwner() override
    {
        QMutexLocker locked(&g_lock);
        framesByEngine().remove(m_engine);
    }

    Frames frames;

private:
    const QJSEngine* m_engine;
};

Frames* framesOf(const QJSEngine* engine)
{
    QMutexLocker locked(&g_lock);
    return framesByEngine().value(engine, nullptr);
}

QV4::ReturnedValue callWithAFrame(std::size_t which, const QV4::FunctionObject* self, const QV4::Value* thisObject,
                                  const QV4::Value* argv, int argc)
{
    QV4::ExecutionEngine* v4 = self->engine();
    Frames* frames = framesOf(v4->jsEngine());
    if (!frames) return QV4::Encode::undefined();
    QV4::Scope scope(v4);
    QV4::ScopedFunctionObject qts(scope, frames->qts[which].value());
    if (!qts) return QV4::Encode::undefined();
    // Called from JavaScript: Qt's member at once, with the caller's frame.
    if (v4->currentStackFrame) return qts->call(thisObject, argv, argc);

    // Called by Qt, with no frame: through the frame.
    QV4::ScopedFunctionObject frame(scope, frames->frame.value());
    if (!frame) return QV4::Encode::undefined();
    QV4::Value* args = scope.alloc(3);
    args[0] = qts;
    args[1] = thisObject ? thisObject->asReturnedValue() : QV4::Encode::undefined();
    args[2] = v4->newArrayObject(argv, argc);
    QV4::ScopedValue none(scope, QV4::Encode::undefined());
    return frame->call(none, args, 3);
}

template <std::size_t I>
QV4::ReturnedValue member(const QV4::FunctionObject* self, const QV4::Value* thisObject, const QV4::Value* argv,
                          int argc)
{
    return callWithAFrame(I, self, thisObject, argv, argc);
}

template <std::size_t... I>
constexpr std::array<QV4::VTable::Call, sizeof...(I)> membersFor(std::index_sequence<I...>)
{
    return {&member<I>...};
}

constexpr auto kCalls = membersFor(std::make_index_sequence<kMembers.size()>{});

}  // namespace

void giveConsoleCallsAFrame(QQmlEngine* engine)
{
    if (!engine || framesOf(engine)) return;
    QV4::ExecutionEngine* v4 = engine->handle();
    QV4::Scope scope(v4);
    QV4::ScopedString consoleName(scope, v4->newString(QStringLiteral("console")));
    QV4::ScopedObject console(scope, v4->globalObject->get(consoleName));
    const QJSValue frame = engine->evaluate(QString::fromLatin1(kFrame), QString::fromLatin1(kFrameName));
    if (!console || !frame.isCallable()) {
        qCWarning(lcBasecampSandbox) << "This engine's console was left as Qt made it: no console, or no frame";
        return;
    }

    auto* owner = new FramesOwner(engine);
    owner->frames.frame.set(v4, QJSValuePrivate::asReturnedValue(&frame));
    for (std::size_t i = 0; i < kMembers.size(); ++i) {
        QV4::ScopedString name(scope, v4->newString(QString::fromLatin1(kMembers[i])));
        const QV4::InternalClassEntry entry = console->internalClass()->find(name->toPropertyKey());
        if (!entry.isValid() || entry.attributes.isAccessor()) continue;
        QV4::ScopedFunctionObject qts(scope, *console->propertyData(entry.index));
        if (!qts) continue;
        owner->frames.qts[i].set(v4, qts);
        QV4::ScopedFunctionObject ours(scope, QV4::FunctionObject::createBuiltinFunction(v4, name, kCalls[i], 0));
        // The member's slot, under Qt's lock: its attributes stay read-only and not configurable.
        console->setProperty(entry.index, ours->d());
        v4->lockObject(ours);
    }
}

bool consoleCallsHaveAFrame(QQmlEngine* engine)
{
    return engine && framesOf(engine);
}

}  // namespace QmlSandbox
