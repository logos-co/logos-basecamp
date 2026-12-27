#pragma once
// Asked before Basecamp starts or recovers a module. The person's own access rules can hold an app back for this run
// (KnownApps.h); the shell gives the function that knows them, and without one nothing is held.

#include <QString>

#include <functional>
#include <optional>

namespace logos::lcn {

struct StartHeld {
    QString app;     // its package
    QString words;   // for the person, with %1 for the app
    QString more{};  // after them, as it is: it can have words of the person's or of an app
    QString ofTheOpened() const { return words.arg(QStringLiteral("this app")) + more; }
    QString byName() const { return words.arg(app) + more; }
};
// `package` and `version` may be empty: the Runtime's list of modules does not have them. Any thread.
using StartGuard =
    std::function<std::optional<StartHeld>(const QString& instance, const QString& module, const QString& package, const QString& version)>;

// Asked once logosd has refused to set up an app of this module, with logosd's reason: what the person reads, where a rule
// of theirs can be the cause. Any thread.
using WhyNotSetUp = std::function<QString(const QString& module, const QString& reason)>;

}  // namespace logos::lcn
