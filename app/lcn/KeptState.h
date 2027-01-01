#pragma once
// What an app stored before it was removed, and its way into a new install of the same app. logosd keeps the state of a retired instance, lists
// it (`kept-states`) and moves one of them into a new instance (`upgrade-instance`; DECISIONS G1504 to G1506 of logos-core-nim). The person
// chooses on the install sheet; the app that asks for the install hears nothing of it. Everything here is pure: the calls are StoreOps'.

#include <logos/sdk/cbor.hpp>

#include <QByteArray>
#include <QJsonObject>
#include <QLocale>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace logos::lcn {

// Why logosd does not move a state into this package. `version` is the one that a `floor` names.
struct KeptRefusal {
    QString code;
    QString version;
};

struct KeptState {
    QString instance;
    QString module;
    QString version;
    quint64 bytes = 0;
    bool atLeast = false;   // logosd stopped counting
    quint64 retiredSeq = 0;   // orders the states
    qint64 retiredAt = 0;     // Unix seconds, only to show
    std::optional<KeptRefusal> refusal;   // none: on offer
};

// What the install sheet has to say about it.
struct KeptOffer {
    std::vector<KeptState> choices;       // the last retired first
    std::optional<KeptRefusal> refusal;   // there is no choice, and this is why; without a code: nothing of this package's can have it
    bool isUnknown = false;               // logosd could not be asked
};

// The modules of an inspected package: the programs of the app, and its views.
struct PackageModules {
    QStringList programs, views;
};
PackageModules modulesIn(const QJsonObject& manifest);

logos::sdk::cbor::Value keptStatesCommand(const QString& package, const QString& version, const QByteArray& signer);
// Nullopt: not an answer to that. A state whose facts are missing is left out.
std::optional<std::vector<KeptState>> keptStatesFrom(std::span<const std::uint8_t> answer);
// Of these, what an install of a package with these modules offers. No choice for a package with more than one program: nothing says which
// states were removed together. A view's state is not worth a word; any other that nobody here can have is, since the uninstall spoke of it.
KeptOffer offerOf(const std::vector<KeptState>& states, const PackageModules& package);

struct TakeRequest {
    QString from, module, package, version;
    QString placement;   // as the module's pin has it; empty: it has none
    QByteArray root;     // 32 bytes
};
logos::sdk::cbor::Value takeCommand(const TakeRequest& request);

struct TakeAnswer {
    // Unfinished: the new instance has the state, but something after that failed; the same request again, or logosd's next start, finishes
    // it. Failed: this request changed nothing, which tells nothing of one before it that got no answer.
    enum class Is { Moved, Unfinished, NotAllowed, NotKnown, Failed };
    Is is = Is::NotKnown;
    QString instance;            // Moved, Unfinished
    bool isOwed = false;         // Moved: the directory is not in place yet, and the instance's next start puts it there
    std::optional<KeptRefusal> refusal;   // NotAllowed
    bool notNow = false;         // Failed: NOT_READY
    QString why;                 // Failed, Unfinished
};
// `upgrade-instance`'s result. An answer that is not known here is NotKnown: everything is kept, and it is asked again.
TakeAnswer takeAnswerFrom(std::span<const std::uint8_t> result);

// The sheet's words.
QString removedOn(const KeptState& state, const QLocale& locale);       // "3 December 2026"
QString sizeOf(const KeptState& state, const QLocale& locale);          // "14.2 MB", "at least 14.2 MB", "size not counted"
QString whyNotUsed(const QString& package, const KeptRefusal& refusal);

}  // namespace logos::lcn
