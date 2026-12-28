#pragma once
// The person's own access rules in the shell: which app is not started in this run, and what the window says of the rules
// (OwnRules.js makes the sentences). The facts are the launcher's (OwnRulesFiles.h).

#include "KnownApps.h"
#include "StartGuard.h"
#include "../interfaces/InstanceNames.h"

#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

class QSettings;

namespace logos::lcn {

std::filesystem::path pathOf(const QString& s);
// Whole or not at all, and for this account alone.
bool writeWhole(const std::filesystem::path& file, const logos::ownrules::Bytes& bytes);

std::shared_ptr<logos::ownrules::KnownApps> knownAppsOf(const QString& sessionDir, const QString& pmStateDir, std::uint64_t logosdSinceMs);

// Holds no part of Basecamp back, whatever an app calls its modules.
StartGuard guardOf(std::shared_ptr<logos::ownrules::KnownApps> apps, logos::builtin::InstanceNames names);

// What follows "It cannot be set up:" where logosd gave this reason. It has the reason in it, whatever it is, and before it
// the person's rule that lets something control an app of this module. Any thread.
QString whyNotSetUp(const logos::ownrules::KnownApps& apps, const QString& module, const QString& reason);

// What the rules do in this run: `readable`, `folder`, `apps` with their counts, `asBefore`, `refused`, and `grown` (what look()
// found). Empty where there is nothing to say.
QVariantMap ownRulesNow(const logos::ownrules::KnownApps& apps, const QString& sessionDir, const std::vector<std::string>& grown = {});
// The apps of a look()'s `news` alone.
QVariantMap ownRulesGrown(const std::vector<std::string>& news, const QString& sessionDir);
// The part of it that the person was not told yet, with what happened at this start alone: `taken`, `gone`, `backAgain`.
// `told` remembers it.
QVariantMap ownRulesNews(const logos::ownrules::KnownApps& apps, const QString& sessionDir, QSettings& told);

}  // namespace logos::lcn
