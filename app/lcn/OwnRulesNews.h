#pragma once
// The person's own access rules in the shell: which app is not started in this run, and what the window says of the rules
// (OwnRules.js makes the sentences). The facts are the launcher's (OwnRulesFiles.h).

#include "KnownApps.h"
#include "StartGuard.h"
#include "../interfaces/InstanceNames.h"

#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <optional>

class QSettings;

namespace logos::lcn {

std::shared_ptr<logos::ownrules::KnownApps> knownAppsOf(const QString& sessionDir, const QString& pmStateDir, std::uint64_t logosdSinceMs);

// Holds no part of Basecamp back, whatever an app calls its modules.
StartGuard guardOf(std::shared_ptr<logos::ownrules::KnownApps> apps, logos::builtin::InstanceNames names);

// Why logosd sets up no app of this module now, where one of the person's rules is the cause: what follows "It cannot be
// set up:". Any thread.
std::optional<QString> whyNotSetUp(const logos::ownrules::KnownApps& apps, const QString& module);

// What the rules do in this run: `readable`, `folder`, `apps` with their counts, `asBefore`, `refused`. Empty where there
// is nothing to say.
QVariantMap ownRulesNow(const logos::ownrules::KnownApps& apps, const QString& sessionDir);
// The part of it that the person was not told yet, with what happened at this start alone: `taken`, `gone`, `backAgain`.
// `told` remembers it.
QVariantMap ownRulesNews(const logos::ownrules::KnownApps& apps, const QString& sessionDir, QSettings& told);

}  // namespace logos::lcn
