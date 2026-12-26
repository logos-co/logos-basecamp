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
    QString ofTheOpened() const { return words.arg(QStringLiteral("this app")); }
    QString byName() const { return words.arg(app); }
};
// `package` and `version` may be empty: the Runtime's list of modules does not have them. Any thread.
using StartGuard =
    std::function<std::optional<StartHeld>(const QString& instance, const QString& module, const QString& package, const QString& version)>;

// Asked once logosd has refused to set up an app of this module: the words for the person, where a rule of theirs is the
// cause. Any thread.
using WhyNotSetUp = std::function<std::optional<QString>(const QString& module)>;

}  // namespace logos::lcn
