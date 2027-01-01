// srcdeps: lcn/KeptState.cpp
//
// What an app stored before it was removed: the two questions to logosd and the reading of its answers, with the fields that its
// `ctl.cddl` has for them (`kept-states`, `upgrade-instance`).

#include "lcn/KeptState.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using namespace logos::lcn;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

namespace {

using Fields = std::vector<Entry>;
Entry field(const char* name, Value v) { return Entry{Value::text(name), std::move(v)}; }

Value state(const char* instance, const char* module, std::uint64_t seq, Fields more = {}, bool hasFacts = true) {
    Fields out{field("instance", Value::text(instance)), field("size_bytes", Value::uint(14200000u))};
    if (hasFacts)
        out.push_back(field("facts", Value::map({field("module", Value::text(module)), field("package", Value::text("half_app")),
                                                 field("version", Value::text("3.1.0")), field("manifest_root", Value::bytes(std::vector<std::uint8_t>(32u, 1u))),
                                                 field("signer", Value::bytes(std::vector<std::uint8_t>(48u, 2u))), field("retired_seq", Value::uint(seq)),
                                                 field("retired_at", Value::uint(1796299200u))})));
    for (Entry& e : more) out.push_back(std::move(e));
    return Value::map(std::move(out));
}
Entry refused(const char* code, Fields more = {}) {
    more.push_back(field("code", Value::text(code)));
    return field("refusal", Value::map(std::move(more)));
}
std::vector<std::uint8_t> answer(std::vector<Value> states) {
    return logos::sdk::cbor::encode(Value::map({field("states", Value::array(std::move(states)))}));
}
KeptOffer offered(std::vector<Value> states, const QStringList& programs = {"half_backend"}) {
    const auto read = keptStatesFrom(answer(std::move(states)));
    return read ? offerOf(*read, {programs, {"half_view"}}) : KeptOffer{};
}
TakeAnswer taken(Fields fields) { return takeAnswerFrom(logos::sdk::cbor::encode(Value::map(std::move(fields)))); }
QStringList instances(const KeptOffer& offer) {
    QStringList out;
    for (const KeptState& s : offer.choices) out << s.instance;
    return out;
}

}  // namespace

class KeptStateTest : public QObject {
    Q_OBJECT
private slots:
    void theQuestionNamesThePackageToInstall() {
        const auto asked = logos::sdk::cbor::decode(logos::sdk::cbor::encode(keptStatesCommand("half_app", "4.0.0", QByteArray(48, 's'))));
        QCOMPARE(asked->find("op")->text_view(), "kept-states");
        QCOMPARE(asked->find("package")->text_view(), "half_app");
        QVERIFY(!asked->find("module"));   // at most one of the two
        const Value* target = asked->find("package_to_install");
        QCOMPARE(target->entries().size(), std::size_t(3));
        QCOMPARE(target->find("package")->text_view(), "half_app");
        QCOMPARE(target->find("version")->text_view(), "4.0.0");
        QCOMPARE(target->find("signer")->data().size(), std::size_t(48));
    }

    void theLastRetiredComesFirstWhateverTheClockSays() {
        const auto offer = offered({state("i-1", "half_backend", 4), state("i-2", "half_backend", 9), state("i-3", "half_backend", 7)});
        QCOMPARE(instances(offer), (QStringList{"i-2", "i-3", "i-1"}));
        QVERIFY(!offer.refusal);
        QCOMPARE(offer.choices.front().version, QString("3.1.0"));
        QCOMPARE(offer.choices.front().bytes, quint64(14200000));
    }

    void onlyTheAppsOwnProgramIsOffered() {
        const auto offer = offered({state("i-1", "half_backend", 4), state("v-1", "half_view", 5), state("o-1", "gone_backend", 6)});
        QCOMPARE(instances(offer), QStringList{"i-1"});
        QVERIFY(!offer.refusal);
    }

    void aPackageWithSeveralProgramsOrNoneGetsNoChoice() {
        for (const QStringList& programs : {QStringList{"half_backend", "half_store"}, QStringList{}}) {
            const auto offer = offered({state("i-1", "half_backend", 4)}, programs);
            QVERIFY(offer.choices.empty());
            QVERIFY(offer.refusal && offer.refusal->code.isEmpty());   // the sheet says that it cannot be used
        }
    }

    // The uninstall said that it is offered again.
    void whatAGoneProgramStoredIsNamedAndAViewsIsNot() {
        const auto gone = offered({state("o-1", "gone_backend", 6), state("v-1", "half_view", 7)});
        QVERIFY(gone.choices.empty());
        QVERIFY(gone.refusal && gone.refusal->code.isEmpty());
        QVERIFY(!offered({state("v-1", "half_view", 7)}).refusal);
        QVERIFY(!offered({}).refusal);
        // The own program's reason goes before it.
        QCOMPARE(offered({state("o-1", "gone_backend", 6), state("i-1", "half_backend", 4, {refused("other-publisher")})}).refusal->code, QString("other-publisher"));
    }

    void aRefusedStateIsNoChoiceAndSaysWhyOnlyWhenThereIsNone() {
        const auto some = offered({state("i-1", "half_backend", 4), state("i-2", "half_backend", 9, {refused("other-publisher")})});
        QCOMPARE(instances(some), QStringList{"i-1"});
        QVERIFY(!some.refusal);
        const auto none = offered({state("i-1", "half_backend", 4, {refused("other-publisher")}),
                                   state("i-2", "half_backend", 9, {refused("floor", {field("version", Value::text("5.0.0"))})})});
        QVERIFY(none.choices.empty());
        QCOMPARE(none.refusal->code, QString("floor"));   // the last retired one's
        QCOMPARE(none.refusal->version, QString("5.0.0"));
    }

    void aRefusalThatCannotBeReadIsARefusal() {
        const auto offer = offered({state("i-1", "half_backend", 4, {field("refusal", Value::text("no"))})});
        QVERIFY(offer.choices.empty() && offer.refusal);
    }

    void aStateWithoutFactsIsNotListed() { QVERIFY(keptStatesFrom(answer({state("i-1", "", 0, {refused("no-facts")}, false)}))->empty()); }

    void anotherAnswerIsNone() {
        QVERIFY(!keptStatesFrom(logos::sdk::cbor::encode(Value::map({field("pins", Value::array({}))}))));
        const std::vector<std::uint8_t> broken{0xa1, 0x66};
        QVERIFY(!keptStatesFrom(broken));
    }

    void theMoveNamesTheInstanceAndThePin() {
        const auto asked = logos::sdk::cbor::decode(
            logos::sdk::cbor::encode(takeCommand({"i-1", "half_backend", "half_app", "4.0.0", "sandbox", QByteArray(32, 'r')})));
        QCOMPARE(asked->entries().size(), std::size_t(7));   // no other key accepted, nothing only checked
        QCOMPARE(asked->find("op")->text_view(), "upgrade-instance");
        QCOMPARE(asked->find("from")->text_view(), "i-1");
        QCOMPARE(asked->find("module")->text_view(), "half_backend");
        QCOMPARE(asked->find("package")->text_view(), "half_app");
        QCOMPARE(asked->find("version")->text_view(), "4.0.0");
        QCOMPARE(asked->find("placement")->text_view(), "sandbox");
        QCOMPARE(asked->find("expected_manifest_root")->data().size(), std::size_t(32));
        QVERIFY(!takeCommand({}).find("placement"));
    }

    void theAnswersOfTheMove() {
        using Is = TakeAnswer::Is;
        const auto moved = taken({field("answer", Value::text("moved")), field("instance", Value::text("i-2"))});
        QVERIFY(moved.is == Is::Moved && !moved.isOwed);
        QCOMPARE(moved.instance, QString("i-2"));
        QVERIFY(taken({field("answer", Value::text("moved")), field("instance", Value::text("i-2")), field("directory_owed", Value::boolean(true))}).isOwed);
        const auto partly = taken({field("answer", Value::text("unfinished")), field("instance", Value::text("i-2")), field("reason", Value::text("no grant"))});
        QVERIFY(partly.is == Is::Unfinished);
        QCOMPARE(partly.instance, QString("i-2"));
        QCOMPARE(partly.why, QString("no grant"));
        const auto no = taken({field("answer", Value::text("not-allowed")), refused("being-moved", {field("to", Value::text("i-3"))})});
        QVERIFY(no.is == Is::NotAllowed);
        QCOMPARE(no.refusal->code, QString("being-moved"));
        QVERIFY(taken({field("answer", Value::text("not-allowed"))}).refusal.has_value());
        // All that is not known here is not known: nothing is taken back for it.
        QVERIFY(taken({field("answer", Value::text("not-known"))}).is == Is::NotKnown);
        QVERIFY(taken({field("answer", Value::text("unfinished")), field("reason", Value::text("no grant"))}).is == Is::NotKnown);
        QVERIFY(taken({field("answer", Value::text("moved-in-part")), field("instance", Value::text("i-2"))}).is == Is::NotKnown);
        QVERIFY(taken({field("answer", Value::text("moved"))}).is == Is::NotKnown);
        QVERIFY(taken({field("answer", Value::text("allowed")), field("from", Value::text("i-1"))}).is == Is::NotKnown);
        QVERIFY(takeAnswerFrom({}).is == Is::NotKnown);
    }

    void aViewIsNoProgram() {
        const auto module = [](const char* name, const QJsonObject& configuration = {}) {
            QJsonObject m{{"module", name}};
            if (!configuration.isEmpty()) m.insert("configuration", configuration);
            return m;
        };
        const QJsonObject manifest{{"modules", QJsonArray{module("half_backend"), module("half_view", {{"root", "qt_view.config"}}),
                                                          module("half_store", {{"root", "half.config"}})}}};
        QCOMPARE(modulesIn(manifest).programs, (QStringList{"half_backend", "half_store"}));
        QCOMPARE(modulesIn(manifest).views, QStringList{"half_view"});
        QVERIFY(modulesIn({}).programs.isEmpty() && modulesIn({}).views.isEmpty());
    }

    void theWords() {
        KeptState s;
        s.bytes = 14200000;
        s.retiredAt = 1796299200;   // 3 December 2026, noon in UTC
        const QLocale english(QLocale::English, QLocale::UnitedStates);
        QVERIFY2(removedOn(s, english).contains("December 3, 2026"), qPrintable(removedOn(s, english)));
        QCOMPARE(sizeOf(s, english), QString("14.2 MB"));
        s.atLeast = true;
        QCOMPARE(sizeOf(s, english), QString("at least 14.2 MB"));
        s.bytes = 0;   // logosd's time for counting was up before this one
        QCOMPARE(sizeOf(s, english), QString("size not counted"));
        s.atLeast = false;
        QCOMPARE(sizeOf(s, english), QString("0 bytes"));
        QCOMPARE(whyNotUsed("half_app", {"other-publisher", {}}),
                 QString("What half_app stored before cannot be used by this install: it was installed from another publisher key."));
        QCOMPARE(whyNotUsed("half_app", {"floor", "5.0.0"}),
                 QString("What half_app stored before cannot be used by this install: version 5.0.0, which is newer, has used it."));
        QCOMPARE(whyNotUsed("half_app", {"no-state", {}}), QString("What half_app stored before cannot be used by this install: it is no longer there."));
        for (const char* code : {"floor", "other-package", "brand-new", ""})
            QCOMPARE(whyNotUsed("half_app", {code, {}}), QString("What half_app stored before cannot be used by this install: it does not fit this package."));
    }
};

QTEST_GUILESS_MAIN(KeptStateTest)
#include "kept_state_test.moc"
