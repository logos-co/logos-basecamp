#pragma once

#include <QDebug>
#include <QLoggingCategory>
#include <QString>

#include <atomic>

// One logging category for the entire ui_qml sandbox — url interceptor, network
// deny factory, engine setup. Defined once in SandboxLogging.cpp so DenyAllReply
// (which lives in a translation unit that used to have no logging at all) can
// share the same category as RestrictedUrlInterceptor without duplicating the
// Q_LOGGING_CATEGORY definition.
Q_DECLARE_LOGGING_CATEGORY(lcBasecampSandbox)

namespace QmlSandbox {

// `s` in quotes, with its quotes, backslashes, line breaks and other control characters escaped
// (QDebug's quoting): a path, URL or title a view chose, inside one of the shell's own lines, cannot end
// the quoted part and go on as the shell's words (Fable's log review §5).
inline QString quoted(const QString& s)
{
    QString out;
    QDebug(&out).nospace() << s;
    return out;
}

// How many of one engine's refusals (a blocked import, a blocked network request) are logged: the first
// kLogged, then one line saying the rest are not, so a view cannot rotate the shell's own history out of
// the log with refusals (Fable's log review §4.3). Shared by the engine's URL interceptor and its network
// factory; thread-safe, as Qt asks both from its loader threads.
class RefusalBudget {
public:
    static constexpr int kLogged = 200;

    // `label`: the plugin the refusals are for, if one. `what`: what is refused, when not one engine's
    // refusals ("Qt.openUrlExternally refusals").
    explicit RefusalBudget(const QString& label, const QString& what = QString()) : m_label(label), m_what(what) {}

    // Whether to log this refusal. The first one past the budget logs the line that says so. Past it, no
    // more counting, so the count cannot wrap and start logging again (Fable's view-log review §5).
    bool take()
    {
        if (m_taken.load(std::memory_order_relaxed) > kLogged) return false;
        const int n = ++m_taken;
        if (n == kLogged + 1)
            qCWarning(lcBasecampSandbox).noquote()
                << QStringLiteral("More %1 are not logged: the first %2 were")
                       .arg(!m_what.isEmpty()   ? m_what
                            : m_label.isEmpty() ? QStringLiteral("refusals")
                                                : QStringLiteral("refusals for plugin=") + quoted(m_label),
                            QString::number(kLogged));
        return n <= kLogged;
    }

private:
    const QString m_label;
    const QString m_what;
    std::atomic<int> m_taken{0};
};

}  // namespace QmlSandbox
