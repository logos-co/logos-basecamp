// srcdeps: lcn/ModuleList.cpp
//
// The Runtime's module records, read whole (Fable's F4 on 70b4d0a; ModuleList.h): `list_modules`
// answers a page and a `next_cursor`, and the shell's check before the pin, and the cache uninstall
// picks its instances from, must see past the first page.

#include "lcn/ModuleList.h"

#include <QTest>

#include <map>
#include <string>

using logos::lcn::allModuleRecords;
using logos::lcn::kMaxModulePages;
using logos::lcn::ModulePageFetch;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

Value record(const std::string& instance, const std::string& module) {
    return Value::map({Entry{Value::text("instance"), Value::text(instance)},
                       Entry{Value::text("module"), Value::text(module)}});
}

std::string textOf(const Value& map, const char* key) {
    const Value* v = map.is(Kind::Map) ? map.find(key) : nullptr;
    return v && v->is(Kind::Text) ? std::string(v->text_view()) : std::string();
}

// A Runtime whose list is split in pages of `pageSize`, answering a cursor with the next page. It
// keeps the requests it saw.
struct Pages {
    std::vector<Value> all;
    std::size_t pageSize = 100;
    std::vector<Value> requests;
    bool endless = false;
    bool failSecond = false;

    ModulePageFetch fetch() {
        return [this](const Value& request, QString* err) -> std::optional<Value> {
            requests.push_back(request);
            const std::string module = textOf(request, "module");
            const std::string cursor = textOf(request, "cursor");
            if (failSecond && !cursor.empty()) {
                *err = QStringLiteral("deadline");
                return std::nullopt;
            }
            std::vector<Value> matching;
            for (const Value& r : all)
                if (module.empty() || textOf(r, "module") == module) matching.push_back(r);
            const std::size_t start = cursor.empty() ? 0 : std::stoul(cursor);
            std::vector<Value> page;
            for (std::size_t i = start; i < matching.size() && page.size() < pageSize; ++i) page.push_back(matching[i]);
            std::vector<Entry> answer{Entry{Value::text("modules"), Value::array(std::move(page))}};
            const std::size_t next = start + pageSize;
            if (endless || next < matching.size())
                answer.push_back(Entry{Value::text("next_cursor"), Value::text(std::to_string(endless ? start + 1 : next))});
            return Value::map(std::move(answer));
        };
    }
};

// 45 UI apps with a backend and a view each, then the module looked for, past the first page.
Pages fullNode() {
    Pages p;
    for (int i = 0; i < 90; ++i)
        p.all.push_back(record("i" + std::to_string(i), i % 2 ? "basecamp_view" : "app_backend_" + std::to_string(i)));
    for (int i = 0; i < 20; ++i) p.all.push_back(record("x" + std::to_string(i), "other"));
    p.all.push_back(record("chat", "chat_ui_backend"));
    return p;
}

bool contains(const std::vector<Value>& records, const std::string& module) {
    for (const Value& r : records)
        if (textOf(r, "module") == module) return true;
    return false;
}

}  // namespace

class TestModuleList : public QObject {
    Q_OBJECT
private slots:
    void anInstancePastTheFirstPageIsFound();
    void theModuleFilterIsSentAndKeptWithTheCursor();
    void aPageThatCannotBeReadIsCannotTell();
    void pagesThatDoNotEndAreCannotTell();
};

// Planted control: the first page alone, as 70b4d0a read it, misses the instance.
void TestModuleList::anInstancePastTheFirstPageIsFound() {
    Pages p = fullNode();
    QString err;
    const auto all = allModuleRecords(p.fetch(), QString(), &err);
    QVERIFY2(all.has_value(), qUtf8Printable(err));
    QCOMPARE(all->size(), p.all.size());
    QVERIFY(contains(*all, "chat_ui_backend"));
    QCOMPARE(p.requests.size(), std::size_t(2));

    Pages control = fullNode();
    const auto first = control.fetch()(Value::map({}), nullptr);
    QVERIFY(first.has_value());
    std::vector<Value> page;
    for (const Value& r : first->find("modules")->items()) page.push_back(r);
    QVERIFY(!contains(page, "chat_ui_backend"));
}

void TestModuleList::theModuleFilterIsSentAndKeptWithTheCursor() {
    Pages p = fullNode();
    p.pageSize = 1;
    p.all.push_back(record("chat2", "chat_ui_backend"));
    const auto mine = allModuleRecords(p.fetch(), QStringLiteral("chat_ui_backend"), nullptr);
    QVERIFY(mine.has_value());
    QCOMPARE(mine->size(), std::size_t(2));
    QCOMPARE(p.requests.size(), std::size_t(2));
    for (const Value& req : p.requests) QCOMPARE(textOf(req, "module"), std::string("chat_ui_backend"));
    QCOMPARE(textOf(p.requests[0], "cursor"), std::string());
    QCOMPARE(textOf(p.requests[1], "cursor"), std::string("1"));
}

void TestModuleList::aPageThatCannotBeReadIsCannotTell() {
    Pages p = fullNode();
    p.failSecond = true;
    QString err;
    QVERIFY(!allModuleRecords(p.fetch(), QString(), &err).has_value());
    QCOMPARE(err, QStringLiteral("deadline"));
    // Not a list_modules answer.
    const ModulePageFetch odd = [](const Value&, QString*) -> std::optional<Value> { return Value::text("x"); };
    QVERIFY(!allModuleRecords(odd, QString(), &err).has_value());
}

void TestModuleList::pagesThatDoNotEndAreCannotTell() {
    Pages p = fullNode();
    p.endless = true;
    QString err;
    QVERIFY(!allModuleRecords(p.fetch(), QString(), &err).has_value());
    QCOMPARE(p.requests.size(), std::size_t(kMaxModulePages));
}

QTEST_MAIN(TestModuleList)
#include "module_list_test.moc"
