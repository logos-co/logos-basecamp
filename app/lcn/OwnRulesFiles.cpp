#include "OwnRulesFiles.h"

#include <logos/sdk/cbor.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string_view>
#include <utility>

#if defined(_WIN32)
#include "OwnAccess.h"
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#endif

namespace logos::ownrules {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

// Of the list of the apps, and of the facts.
constexpr std::uint64_t kListForm = 1u, kStateForm = 2u;

Entry entry(std::string_view key, Value value) { return Entry{Value::text(key), std::move(value)}; }

// Another field, one that is missing or one of another kind makes the whole file unknown.
class Fields {
public:
    Fields(const Value& v, std::initializer_list<const char*> names) : m_v(v), m_ok(v.is(Kind::Map) && v.entries().size() == names.size()) {
        for (const char* n : names) m_ok = m_ok && v.find(n);
    }
    std::string text(const char* name) {
        const Value* f = at(name, Kind::Text);
        return f ? std::string(f->text_view()) : std::string();
    }
    std::uint32_t count(const char* name) {
        const Value* f = at(name, Kind::Uint);
        m_ok = m_ok && f->arg() <= UINT32_MAX;
        return m_ok ? static_cast<std::uint32_t>(f->arg()) : 0u;
    }
    bool yes(const char* name) {
        const Value* f = at(name, Kind::Bool);
        return f && f->as_bool();
    }
    const std::vector<Value>& items(const char* name) {
        static const std::vector<Value> none;
        const Value* f = at(name, Kind::Array);
        return f ? f->items() : none;
    }
    const std::vector<Entry>& entries(const char* name) {
        static const std::vector<Entry> none;
        const Value* f = at(name, Kind::Map);
        return f ? f->entries() : none;
    }
    void require(bool yes) { m_ok = m_ok && yes; }
    bool ok() const { return m_ok; }

private:
    const Value* at(const char* name, Kind kind) {
        const Value* f = m_ok ? m_v.find(name) : nullptr;
        m_ok = f && f->is(kind);
        return m_ok ? f : nullptr;
    }
    const Value& m_v;
    bool m_ok;
};

bool isHex(std::string_view s, std::size_t digits) {
    return s.size() == digits && s.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

Value texts(const auto& all) {
    std::vector<Value> out;
    for (const std::string& one : all) out.push_back(Value::text(one));
    return Value::array(std::move(out));
}

}  // namespace

bool SeenApp::fitsTheList() const {
    const auto isShort = [](const std::string& name) { return name.size() <= kLongestModule; };
    return package.size() <= kLongestPackage && version.size() <= kLongestPackage && modules.size() <= kMostModules &&
           contracts.size() <= kMostModules && std::all_of(modules.begin(), modules.end(), isShort) &&
           std::all_of(contracts.begin(), contracts.end(), [&isShort](const auto& c) { return isShort(c.first); });
}

Bytes encodeApps(const std::vector<SeenApp>& apps) {
    std::vector<Value> all;
    for (const SeenApp& a : apps) {
        std::vector<Entry> contracts;
        for (const auto& [name, root] : a.contracts) contracts.push_back(entry(name, Value::text(root)));
        all.push_back(Value::map({entry("contracts", Value::map(std::move(contracts))), entry("installed", Value::boolean(a.installed)),
                                  entry("modules", texts(a.modules)), entry("package", Value::text(a.package)),
                                  entry("signer", Value::text(a.signer)), entry("version", Value::text(a.version))}));
    }
    return logos::sdk::cbor::encode(Value::map({entry("apps", Value::array(std::move(all))), entry("form", Value::uint(kListForm))}));
}

std::optional<std::vector<SeenApp>> decodeApps(std::span<const std::uint8_t> bytes) {
    const auto v = logos::sdk::cbor::decode(bytes);
    if (!v) return std::nullopt;
    Fields file(*v, {"apps", "form"});
    file.require(file.count("form") == kListForm);
    std::vector<SeenApp> out;
    for (const Value& item : file.items("apps")) {
        Fields f(item, {"contracts", "installed", "modules", "package", "signer", "version"});
        SeenApp a{f.text("package"), f.text("version"), f.text("signer"), f.yes("installed"), {}, {}};
        f.require(!a.package.empty() && (a.signer.empty() || isHex(a.signer, 96u)));
        for (const Value& m : f.items("modules")) {
            f.require(m.is(Kind::Text) && !m.text_view().empty());
            if (f.ok()) a.modules.emplace_back(m.text_view());
        }
        for (const Entry& c : f.entries("contracts")) {
            f.require(c.key.is(Kind::Text) && !c.key.text_view().empty() && c.value.is(Kind::Text) && isHex(c.value.text_view(), 64u));
            if (f.ok()) a.contracts.emplace(c.key.text_view(), c.value.text_view());
        }
        if (!f.ok()) return std::nullopt;
        out.push_back(std::move(a));
    }
    return file.ok() ? std::optional(std::move(out)) : std::nullopt;
}

Bytes encodeState(const State& s) {
    std::vector<Entry> apps, controlled, denied, rules;
    std::vector<Value> modules;
    for (const auto& [name, a] : s.lasting.apps)
        apps.push_back(entry(name, Value::map({entry("another", Value::uint(a.another)), entry("former", Value::uint(a.former)),
                                               entry("one_version", Value::uint(a.oneVersion)), entry("several", Value::uint(a.several)), entry("stay", Value::uint(a.stay)),
                                               entry("unknown", Value::uint(a.unknown)), entry("wait", Value::uint(a.wait))})));
    for (const auto& [name, restartHelps] : s.controlled) controlled.push_back(entry(name, Value::boolean(restartHelps)));
    for (const auto& [name, roots] : s.denied) denied.push_back(entry(name, texts(roots)));
    for (const auto& [name, rule] : s.rules) rules.push_back(entry(name, Value::text(rule)));
    for (const ModuleDeny& d : s.modules)
        modules.push_back(Value::map({entry("module", Value::text(d.module)), entry("package", Value::text(d.package)),
                                      entry("rule", Value::text(d.rule)), entry("signer", Value::text(d.signer))}));
    return logos::sdk::cbor::encode(Value::map({
        entry("apps", Value::map(std::move(apps))),
        entry("as_before", Value::uint(s.lasting.asBefore)),
        entry("at", Value::text(s.at)),
        entry("back_again", Value::uint(s.backAgain)),
        entry("controlled", Value::map(std::move(controlled))),
        entry("denied", Value::map(std::move(denied))),
        entry("follow", Value::boolean(s.follow)),
        entry("form", Value::uint(kStateForm)),
        entry("gone", Value::uint(s.gone)),
        entry("modules", Value::array(std::move(modules))),
        entry("refused", Value::uint(s.lasting.refused)),
        entry("rules", Value::map(std::move(rules))),
        entry("taken", Value::uint(s.taken)),
        entry("unmatched", Value::uint(s.lasting.unmatched)),
    }));
}

std::optional<State> decodeState(std::span<const std::uint8_t> bytes) {
    const auto v = logos::sdk::cbor::decode(bytes);
    if (!v) return std::nullopt;
    Fields file(*v, {"apps", "as_before", "at", "back_again", "controlled", "denied", "follow", "form", "gone", "modules", "refused", "rules",
                     "taken", "unmatched"});
    file.require(file.count("form") == kStateForm);
    State s;
    s.at = file.text("at");
    for (const Entry& e : file.entries("apps")) {
        Fields f(e.value, {"another", "former", "one_version", "several", "stay", "unknown", "wait"});
        const State::ForApp a{f.count("stay"), f.count("one_version"), f.count("wait"), f.count("another"), f.count("several"),
                              f.count("unknown"), f.count("former")};
        if (!f.ok() || !e.key.is(Kind::Text) || e.key.text_view().empty()) return std::nullopt;
        s.lasting.apps.emplace(e.key.text_view(), a);
    }
    s.lasting.asBefore = file.count("as_before");
    s.lasting.refused = file.count("refused");
    s.lasting.unmatched = file.count("unmatched");
    s.taken = file.count("taken");
    s.gone = file.count("gone");
    s.backAgain = file.count("back_again");
    const Value* follow = v->find("follow");
    file.require(follow && follow->is(Kind::Bool));
    s.follow = follow && follow->is(Kind::Bool) && follow->as_bool();
    for (const Entry& e : file.entries("denied")) {
        if (!e.key.is(Kind::Text) || e.key.text_view().empty() || !e.value.is(Kind::Array)) return std::nullopt;
        auto& roots = s.denied[std::string(e.key.text_view())];
        for (const Value& root : e.value.items()) {
            if (!root.is(Kind::Text) || !isHex(root.text_view(), 64u)) return std::nullopt;
            roots.emplace(root.text_view());
        }
    }
    for (const Entry& e : file.entries("rules")) {
        if (!e.key.is(Kind::Text) || e.key.text_view().empty() || !e.value.is(Kind::Text)) return std::nullopt;
        s.rules.emplace(e.key.text_view(), e.value.text_view());
    }
    for (const Value& item : file.items("modules")) {
        Fields f(item, {"module", "package", "rule", "signer"});
        ModuleDeny d{f.text("module"), f.text("package"), f.text("signer"), f.text("rule")};
        f.require(!d.module.empty() && (d.signer.empty() || isHex(d.signer, 96u)));
        if (!f.ok()) return std::nullopt;
        s.modules.push_back(std::move(d));
    }
    for (const Entry& e : file.entries("controlled")) {
        if (!e.key.is(Kind::Text) || e.key.text_view().empty() || !e.value.is(Kind::Bool)) return std::nullopt;
        s.controlled.emplace(e.key.text_view(), e.value.as_bool());
    }
    return file.ok() ? std::optional(std::move(s)) : std::nullopt;
}

const ModuleDeny* moduleLost(const std::string& package, const std::string& signer, const std::vector<std::string>& before,
                             const std::vector<std::string>& now, const std::vector<ModuleDeny>& denied) {
    const auto has = [](const std::vector<std::string>& all, const std::string& name) { return std::find(all.begin(), all.end(), name) != all.end(); };
    const auto it = std::find_if(denied.begin(), denied.end(), [&](const ModuleDeny& d) {
        return has(before, d.module) && !has(now, d.module) && (d.package.empty() || d.package == package) &&
               (d.signer.empty() || signer.empty() || d.signer == signer);   // an unknown key can be this one
    });
    return it == denied.end() ? nullptr : &*it;
}

std::string forThePackage(const std::string& rule, const std::string& module, const std::string& package) {
    // An app chooses the name of its package. One that would be more than a word of the line gives no line.
    const char* const plain = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    if (package.empty() || package.find_first_not_of(plain) != std::string::npos || rule.rfind("policy add-rule ", 0) != 0) return {};
    if (rule.find_first_of("\t\n\v\f\r") != std::string::npos) return {};   // the reader splits there too, and the words below do not
    std::vector<std::string> words;   // an option and its value, as `--name=value` or in two words
    for (std::size_t from = 0, to = 0; from < rule.size(); from = to + 1u) {
        to = std::min(rule.find(' ', from), rule.size());
        words.push_back(rule.substr(from, to - from));
    }
    // The reader puts the values of an option that comes twice together, takes `:` for `=`, and joins the parts of a subject or a
    // target by "and". A line that is written so gets none: with one word changed it could be for less, or for another app.
    const auto valueOf = [&words](std::size_t i) { return words[i].find('=') == std::string::npos && i + 1u < words.size() ? words[i + 1u] : words[i].substr(words[i].find('=') + 1u); };
    const auto isAsked = [](const std::string& name) { return name == "--provider-module" || name == "--target-module" || name == "--module"; };
    // Whether the line is about the module as the one that asks, or as the one that is started or stopped. Both at once, or as one
    // whose contract is used, has no such line.
    bool asks = false, execution = false;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string name = words[i].substr(0, words[i].find_first_of("=:"));
        asks = asks || name == "--subject-module";
        execution = execution || (name == "--scope" && valueOf(i) == "module-execution");
    }
    if (asks) execution = false;
    const std::string side = execution ? "--target-" : "--subject-";
    std::set<std::string> once;
    std::string out;
    bool changed = false;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string name = words[i].substr(0, words[i].find_first_of("=:"));
        std::string word = words[i];
        if (name.rfind("--", 0) == 0) {
            if (name.size() < word.size() && word[name.size()] == ':') return {};
            if ((name.rfind(side, 0) == 0 || (execution && name == "--scope")) && !once.insert(name).second) return {};
            if (name == side + "instance" || name == side + "runtime") return {};
            if (execution && (name == "--module" || name == "--package")) return {};   // other words for the target's
            if (name == side + "package" && valueOf(i) != package) return {};
            if (isAsked(name) && name != side + "module" && ("," + valueOf(i) + ",").find("," + module + ",") != std::string::npos) return {};
            if (name == side + "module") {
                if (valueOf(i) != module) return {};   // several can be of several packages
                if (word.find('=') == std::string::npos) ++i;
                word = side + "package=" + package;
                changed = true;
            } else if (name == side + "package") {   // it is there once, in the module's place
                if (word.find('=') == std::string::npos) ++i;
                continue;
            }
        }
        out += (out.empty() ? "" : " ") + word;
    }
    return changed ? out : std::string();
}

std::string wordsForThePackage(const std::string& line, const std::string& package) {
    // The key counts on the side that names the package: the other side can have one of its own.
    bool anyPublisher = false;
    for (const std::string side : {" --subject-", " --target-"})
        anyPublisher = anyPublisher || ((line + " ").find(side + "package=" + package + " ") != std::string::npos && line.find(side + "signer") == std::string::npos);
    return std::string("This one says the same of every module of the app, whatever it is called") +
           (anyPublisher ? ", and of a package of that name from another publisher too" : "") + ":";
}

#if defined(_WIN32)
Found readPrivate(const std::filesystem::path& file, Bytes& out, std::string& why, std::size_t most) {
    const access::Self self;
    const auto notOurs = [&self, &why](const std::filesystem::path& what, HANDLE open, const char* kind) {
        const auto rights = self.sid() ? access::accessOf(open, self.sid()) : access::Access{ERROR_ACCESS_DENIED, {}, {}, false};
        if (rights.error != ERROR_SUCCESS) why = "the rights of " + what.string() + " cannot be read: Windows error " + std::to_string(rights.error);
        else if (rights.othersCanChange()) why = what.string() + kind + " that this account alone can change (" + rights.who() + " can)";
        else return false;
        return true;
    };
    const auto notOpened = [&why](const std::filesystem::path& what) {
        const DWORD e = ::GetLastError();
        why = what.string() + " cannot be opened: Windows error " + std::to_string(e);
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? Found::No : Found::Unfit;
    };
    // Who can write into the folder can replace the file. Where the folder is a link, what it leads to counts.
    const std::filesystem::path folder = file.parent_path();
    const HANDLE f = ::CreateFileW(folder.wstring().c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (f == INVALID_HANDLE_VALUE) return notOpened(folder);
    const bool unfit = notOurs(folder, f, " is not a folder");
    ::CloseHandle(f);
    if (unfit) return Found::Unfit;
    const HANDLE h = ::CreateFileW(file.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return notOpened(file);
    if (notOurs(file, h, " is not a file")) {
        ::CloseHandle(h);
        return Found::Unfit;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool regular = ::GetFileType(h) == FILE_TYPE_DISK && ::GetFileInformationByHandle(h, &info) &&
                         (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0;
    Bytes all(most + 1u);
    std::size_t size = 0;
    bool read = regular;
    for (DWORD got = 1; read && got != 0 && size < all.size(); size += got)
        read = ::ReadFile(h, all.data() + size, static_cast<DWORD>(all.size() - size), &got, nullptr) != 0;
    ::CloseHandle(h);
    if (!read || size > most) {
        why = file.string() + (!regular ? " is not a regular file" : !read ? " cannot be read" : " is too large");
        return Found::Unfit;
    }
    all.resize(size);
    out = std::move(all);
    return Found::Yes;
}
#else
Found readPrivate(const std::filesystem::path& file, Bytes& out, std::string& why, std::size_t most) {
    const auto unfit = [&why](const std::filesystem::path& what, const std::string& how) {
        why = what.string() + how;
        return Found::Unfit;
    };
    // Who can write into the folder can replace the file.
    struct stat st {};
    const std::filesystem::path folder = file.parent_path();
    if (::lstat(folder.c_str(), &st) != 0) return unfit(folder, std::string(" cannot be read: ") + std::strerror(errno));
    if (!S_ISDIR(st.st_mode) || st.st_uid != ::geteuid() || (st.st_mode & 0022) != 0)
        return unfit(folder, " is not a folder that this account alone can change");
    const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) return Found::No;
        return unfit(file, errno == ELOOP ? " is a link" : std::string(" cannot be opened: ") + std::strerror(errno));
    }
    Bytes all(most + 1u);
    std::size_t size = 0;
    std::string wrong;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) wrong = " is not a regular file";
    else if (st.st_uid != ::geteuid()) wrong = " belongs to another account";
    else if ((st.st_mode & 07777) != 0600) wrong = " can be read or changed by others, or has other rights than 0600";
    while (wrong.empty() && size < all.size()) {
        const ssize_t got = ::read(fd, all.data() + size, all.size() - size);
        if (got == 0) break;
        if (got < 0 && errno != EINTR) wrong = std::string(" cannot be read: ") + std::strerror(errno);
        if (got > 0) size += static_cast<std::size_t>(got);
    }
    ::close(fd);
    if (wrong.empty() && size > most) wrong = " is larger than " + std::to_string(most) + " bytes";
    if (!wrong.empty()) return unfit(file, wrong);
    all.resize(size);
    out = std::move(all);
    return Found::Yes;
}
#endif

std::optional<std::string> primaryRoot(std::span<const std::uint8_t> description) {
    const auto v = logos::sdk::cbor::decode(description);
    const Value* documents = v && v->is(Kind::Map) ? v->find("documents") : nullptr;
    if (!documents || !documents->is(Kind::Array)) return std::nullopt;
    for (const Value& d : documents->items()) {
        const Value *place = d.find("place"), *root = d.find("root");
        if (!place || !place->is(Kind::Text) || place->text_view() != "primary") continue;
        if (!root || !root->is(Kind::Bytes) || root->data().size() != 32u) return std::nullopt;
        std::string hex;
        for (const std::uint8_t b : root->data()) (hex += "0123456789abcdef"[b >> 4u]) += "0123456789abcdef"[b & 15u];
        return hex;
    }
    return std::nullopt;
}

std::filesystem::path contractFile(const std::filesystem::path& session, const std::string& root) {
    return session / kContracts / (root + ".lcnbd");
}

}  // namespace logos::ownrules
