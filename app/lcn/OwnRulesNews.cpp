#include "OwnRulesNews.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QVariantList>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace logos::lcn {

using logos::ownrules::KnownApps;
using logos::ownrules::State;

std::filesystem::path pathOf(const QString& s) {
#if defined(Q_OS_WIN)
    return std::filesystem::path(s.toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(s).toStdString());
#endif
}

bool writeWhole(const std::filesystem::path& file, const logos::ownrules::Bytes& bytes) {
#if defined(Q_OS_WIN)
    const QString name = QString::fromStdWString(file.wstring());
#else
    const QString name = QFile::decodeName(QByteArray::fromStdString(file.string()));
#endif
    const QString folder = QFileInfo(name).path();
    if (!QFileInfo::exists(folder) && !QDir().mkdir(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) return false;
    QSaveFile out(name);
    if (!out.open(QIODevice::WriteOnly)) return false;
    out.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const auto size = static_cast<qint64>(bytes.size());
    return out.write(reinterpret_cast<const char*>(bytes.data()), size) == size && out.commit();
}

namespace {

QVariantMap lastingOf(const State& s) {
    QVariantList apps;
    for (const auto& [name, a] : s.lasting.apps)
        apps << QVariantMap{{QStringLiteral("app"), QString::fromStdString(name)},
                            {QStringLiteral("stay"), a.stay},
                            {QStringLiteral("oneVersion"), a.oneVersion},
                            {QStringLiteral("wait"), a.wait},
                            {QStringLiteral("another"), a.another},
                            {QStringLiteral("several"), a.several},
                            {QStringLiteral("unknown"), a.unknown},
                            {QStringLiteral("former"), a.former}};
    if (apps.isEmpty() && s.lasting.asBefore + s.lasting.refused + s.lasting.unmatched == 0u) return {};
    return {{QStringLiteral("apps"), apps},
            {QStringLiteral("asBefore"), s.lasting.asBefore},
            {QStringLiteral("refused"), s.lasting.refused},
            {QStringLiteral("unmatched"), s.lasting.unmatched}};
}

QStringList namesOf(const std::vector<std::string>& packages) {
    QStringList out;
    for (const std::string& p : packages) out << QString::fromStdString(p).simplified();
    return out;
}

QVariantMap named(QVariantMap facts, const QString& sessionDir) {
    if (facts.isEmpty()) return facts;
    if (!facts.contains(QStringLiteral("readable"))) facts.insert(QStringLiteral("readable"), true);
    facts.insert(QStringLiteral("folder"), QDir::toNativeSeparators(sessionDir));
    return facts;
}

// An app chooses the names of its contracts and modules. So each is one word on one line here, and there are not too many.
QString whatTheRuleIsFor(const KnownApps::Answer& a) {
    constexpr std::size_t kMost = 8u;
    const auto shown = [](const std::string& name) { return QString::fromStdString(name).simplified(); };
    QStringList names;
    for (std::size_t i = 0; i < std::min(a.names.size(), kMost); ++i) names << shown(a.names[i]);
    QString has = names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", "));
    if (a.names.size() > kMost) has += QStringLiteral(" and %1 more").arg(a.names.size() - kMost);
    QString out = (a.module ? QStringLiteral("\nThe rule is for the module: ") : QStringLiteral("\nThe rule is for the contract: ")) + shown(a.name) +
                  QStringLiteral("\nThis version has: ") + has;
    if (!a.rule.empty()) out += QStringLiteral("\nThe rule: ") + QString::fromStdString(a.rule);
    out += a.lasting.empty() ? QStringLiteral("\n") + QString::fromLatin1(logos::ownrules::kForTheNamedOne)
                             : QStringLiteral("\n") + QString::fromStdString(logos::ownrules::wordsForThePackage(a.lasting, a.package) + " " + a.lasting);
    return out;
}

}  // namespace

std::shared_ptr<KnownApps> knownAppsOf(const QString& sessionDir, const QString& pmStateDir, std::uint64_t logosdSinceMs) {
    return std::make_shared<KnownApps>(pathOf(sessionDir), pathOf(pmStateDir), static_cast<std::int64_t>(logosdSinceMs), &writeWhole,
                                       [](const std::string& line) { qWarning().noquote() << "own rules:" << QString::fromStdString(line); });
}

StartGuard guardOf(std::shared_ptr<KnownApps> apps, logos::builtin::InstanceNames names) {
    return [apps = std::move(apps), names = std::move(names)](const QString& instance, const QString& module, const QString& package,
                                                              const QString& version) -> std::optional<StartHeld> {
        const std::string called = instance.toStdString();
        const auto& all = names.all();
        if (std::any_of(all.begin(), all.end(), [&called](const auto& n) { return n.present == called || n.first == called; })) return std::nullopt;
        const auto answer = apps->held(package.toStdString(), version.toStdString(), module.toStdString());
        const QString app = QString::fromStdString(answer.package);
        switch (answer.held) {
            case KnownApps::Held::No: break;
            case KnownApps::Held::Rule:
                return StartHeld{app, QStringLiteral("One of your rules is for %1. Restart Basecamp to open it.")};
            case KnownApps::Held::Contract:
                return StartHeld{app, QStringLiteral("One of your rules is for %1, but Basecamp cannot read what this version of it offers. "
                                                     "It does not open while the rule is there.")};
            case KnownApps::Held::Version:
                return StartHeld{app, QStringLiteral("One of your rules is for another version of %1. To open this version, take the rule out with "
                                                     "logosctl, or give it again for this version (logs/launcher.log says how), and restart Basecamp.")};
            case KnownApps::Held::Renamed:
                return StartHeld{app, (answer.module ? QStringLiteral("One of your rules is for a module") : QStringLiteral("One of your rules is for a contract")) +
                                          QStringLiteral(" that %1 had in another version. This version has none of that "
                                                         "name, and Basecamp cannot tell whether it is one of the others now. So it does not open. "
                                                         "Change the rule or take it out, and restart Basecamp."),
                                 whatTheRuleIsFor(answer)};
            case KnownApps::Held::Facts:
                return StartHeld{app, QStringLiteral("Basecamp cannot see whether one of your rules is for %1. Restart Basecamp to open it.")};
            case KnownApps::Held::List:
                return StartHeld{app, QStringLiteral("One of your rules is for %1, but Basecamp cannot read which version of it is installed. "
                                                     "Try again, or restart Basecamp.")};
            case KnownApps::Held::Unlisted:
                return StartHeld{app, QStringLiteral("Basecamp does not know which app one of your rules is for, and cannot list what %1 offers. "
                                                     "It does not open while that rule is there. logs/launcher.log names the rule.")};
        }
        return std::nullopt;
    };
}

QString whyNotSetUp(const KnownApps& apps, const QString& module, const QString& reason) {
    const auto facts = apps.facts();
    const std::string name = module.toStdString();
    if (!facts || facts->controlled.count(name) == 0u) return reason;
    return QStringLiteral("one of your own rules lets something start, stop or watch the app that had this name%1 logosd says: %2")
        .arg(facts->controlled.at(name) ? QStringLiteral(". Restart Basecamp, then install it again.")
                                        : QStringLiteral(", and Basecamp cannot read that rule any more. Put # before its line in "
                                                         "own-changes, restart Basecamp, then install it again."),
             reason);
}

QVariantMap ownRulesNow(const KnownApps& apps, const QString& sessionDir, const std::vector<std::string>& grown) {
    if (!apps.isKept()) return {};
    const auto facts = apps.facts();
    if (!facts) return named({{QStringLiteral("readable"), false}, {QStringLiteral("allWait"), apps.factsAreUnfit()}}, sessionDir);
    QVariantMap now = lastingOf(*facts);
    if (!grown.empty()) now.insert(QStringLiteral("grown"), namesOf(grown));
    return named(std::move(now), sessionDir);
}

QVariantMap ownRulesGrown(const std::vector<std::string>& news, const QString& sessionDir) {
    return news.empty() ? QVariantMap() : named({{QStringLiteral("grown"), namesOf(news)}}, sessionDir);
}

QVariantMap ownRulesNews(const KnownApps& apps, const QString& sessionDir, QSettings& told) {
    const auto facts = apps.facts();
    if (!apps.isKept() || !facts) return ownRulesNow(apps, sessionDir);
    QVariantMap news;
    // The launcher's own bytes for it say whether it is the same.
    State lasting;
    lasting.lasting = facts->lasting;
    const auto bytes = logos::ownrules::encodeState(lasting);
    const QByteArray now = QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())).toHex();
    const QString kLasting = QStringLiteral("own-rules/told"), kAt = QStringLiteral("own-rules/start");
    const QVariantMap all = lastingOf(*facts);
    if (told.value(kLasting).toByteArray() != now) {
        news = all;
        if (all.isEmpty()) told.remove(kLasting);
        else told.setValue(kLasting, now);
    }
    // Also after a restart of the shell alone, so once for each start of the launcher.
    const QString at = QString::fromStdString(facts->at);
    if (told.value(kAt).toString() != at) {
        told.setValue(kAt, at);
        if (facts->taken + facts->gone + facts->backAgain > 0u) {
            news.insert(QStringLiteral("taken"), facts->taken);
            news.insert(QStringLiteral("gone"), facts->gone);
            news.insert(QStringLiteral("backAgain"), facts->backAgain);
        }
    }
    return named(std::move(news), sessionDir);
}

}  // namespace logos::lcn
