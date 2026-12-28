#include "OfflineCatalogue.h"

#include "../utils/PublisherKeyring.h"
#include "../utils/SemverRange.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <utility>

#if !defined(Q_OS_WIN)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

constexpr auto kDocumentFormat = "logos-core-nim.catalog.v1";
constexpr auto kKeptFormat = "logos-core-nim.catalog-kept.v1";
constexpr auto kBinding = "local";       // package_manager.storage's binding of the session's own store
constexpr qint64 kPiece = qint64{1} << 20;
constexpr auto kPrivateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
constexpr auto kPrivateFolder = kPrivateFile | QFileDevice::ExeOwner;

QString textOf(const Value* v) {
    if (!v || !v->is(Kind::Text)) return {};
    const auto t = v->text_view();
    return QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
}

QByteArray bytesOf(const Value* v) {
    if (!v || !v->is(Kind::Bytes)) return {};
    return QByteArray(reinterpret_cast<const char*>(v->data().data()), static_cast<qsizetype>(v->data().size()));
}

std::span<const std::uint8_t> spanOf(const QByteArray& b) {
    return {reinterpret_cast<const std::uint8_t*>(b.constData()), static_cast<std::size_t>(b.size())};
}

std::optional<Value> valueOf(const std::optional<QByteArray>& bytes) {
    if (!bytes) return std::nullopt;
    auto v = logos::sdk::cbor::decode(spanOf(*bytes));
    return v ? std::optional<Value>(std::move(*v)) : std::nullopt;
}

bool hasOnly(const Value& map, std::initializer_list<std::string_view> keys) {
    if (!map.is(Kind::Map)) return false;
    return std::all_of(map.entries().begin(), map.entries().end(), [&keys](const Entry& e) {
        return e.key.is(Kind::Text) && std::find(keys.begin(), keys.end(), e.key.text_view()) != keys.end();
    });
}

bool isDigest(const QString& name) {
    return name.size() == 64 && std::all_of(name.begin(), name.end(), [](QChar c) {
        return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
    });
}

// What a folder or a program says, as a part of one of our sentences: one line, and not a long one.
QString quoted(const QString& text) { return QString::fromStdString(logos::trust::shown(text.toStdString())); }

// What a program says can quote what a folder says: a character that turns the direction of a line, or has no form, is a space here.
QString lineOf(const QByteArray& err) {
    QString line = QString::fromUtf8(err);
    for (QChar& c : line)
        if (c.category() == QChar::Other_Format || c.category() == QChar::Other_Control) c = QLatin1Char(' ');
    line = line.simplified();
    if (line.startsWith(QLatin1String("lcn-pkg: "))) line.remove(0, 9);
    return line.size() > 300 ? line.left(300) + QStringLiteral("…") : line;
}

enum class Plain { Yes, Missing, NotPlain, Failed };

// Opens a plain file. A link is not followed, and a pipe or a device is not read.
Plain openPlain(const QString& path, QFile& file, QString* why) {
#if defined(Q_OS_WIN)
    const QFileInfo info(path);
    if (info.isSymLink() || info.isJunction()) return Plain::NotPlain;
    if (!info.exists()) return Plain::Missing;
    if (!info.isFile()) return Plain::NotPlain;
    file.setFileName(path);
    if (file.open(QIODevice::ReadOnly)) return Plain::Yes;
    if (why) *why = file.errorString();
    return Plain::Failed;
#else
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        const int e = errno;
        if (e == ENOENT || e == ENOTDIR) return Plain::Missing;
        if (e == ELOOP) return Plain::NotPlain;
        if (why) *why = qt_error_string(e);
        return Plain::Failed;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return Plain::NotPlain;
    }
    if (file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return Plain::Yes;
    ::close(fd);
    if (why) *why = file.errorString();
    return Plain::Failed;
#endif
}

std::optional<QByteArray> readPlain(const QString& path, qint64 most, bool* missing = nullptr) {
    QFile file;
    const Plain opened = openPlain(path, file, nullptr);
    if (missing) *missing = opened == Plain::Missing;
    if (opened != Plain::Yes) return std::nullopt;
    QByteArray all = file.read(most + 1);
    if (all.size() > most || file.error() != QFileDevice::NoError) return std::nullopt;
    return all;
}

// Whether what was written is on the disk, and not on its way there.
bool settle(QFile& out) {
    if (!out.flush()) return false;
#if !defined(Q_OS_WIN)
    if (::fsync(out.handle()) != 0) return false;
#endif
    return true;
}

struct Copy {
    enum class Result { Done, Missing, NotPlain, TooLarge, NotRead, NotWritten } result = Result::Done;
    qint64 size = 0;
    QString why;
};

Copy copyPlain(const QString& from, const QString& to, qint64 most) {
    QFile in;
    Copy copy;
    switch (openPlain(from, in, &copy.why)) {
    case Plain::Yes: break;
    case Plain::Missing: copy.result = Copy::Result::Missing; return copy;
    case Plain::NotPlain: copy.result = Copy::Result::NotPlain; return copy;
    case Plain::Failed: copy.result = Copy::Result::NotRead; return copy;
    }
    QFile out(to);
    const auto notWritten = [&copy, &out] {
        copy.result = Copy::Result::NotWritten;
        copy.why = out.error() == QFileDevice::NoError ? qt_error_string(errno) : out.errorString();
        out.close();
        out.remove();
        return copy;
    };
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered, kPrivateFile)) return notWritten();
    for (;;) {
        const QByteArray piece = in.read(kPiece);
        if (piece.isEmpty()) break;
        copy.size += piece.size();
        if (copy.size > most) {
            copy.result = Copy::Result::TooLarge;
            out.close();
            out.remove();
            return copy;
        }
        if (out.write(piece) != piece.size()) return notWritten();
    }
    if (in.error() != QFileDevice::NoError) {
        copy.result = Copy::Result::NotRead;
        copy.why = in.errorString();
        out.close();
        out.remove();
        return copy;
    }
    if (!settle(out)) return notWritten();
    return copy;
}

QString digestOfFile(const QString& path) {
    const auto d = logos::installer::hash::blake3_256_file(QFile::encodeName(path).toStdString());
    return d ? QString::fromStdString(logos::installer::hash::to_hex_lower(*d)) : QString();
}

QByteArray digestOf(const QByteArray& bytes) {
    const auto d = logos::installer::hash::blake3_256(spanOf(bytes));
    return QByteArray(reinterpret_cast<const char*>(d.data()), static_cast<qsizetype>(d.size()));
}

bool writeNew(const QString& path, const QByteArray& bytes, QString* why) {
    QFile out(path);
    if (out.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered, kPrivateFile) && out.write(bytes) == bytes.size() &&
        settle(out))
        return true;
    if (why) *why = out.errorString();
    return false;
}

// A folder that is there and that no other account can write into.
bool ownFolder(const QString& path) {
#if defined(Q_OS_WIN)
    const QFileInfo info(path);
    return info.isDir() && !info.isSymLink() && !info.isJunction();
#else
    struct stat st {};
    return ::lstat(QFile::encodeName(path).constData(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == ::geteuid() &&
           (st.st_mode & 0022) == 0;
#endif
}

std::error_code renameOver(const QString& from, const QString& to) {
    std::error_code ec;
    std::filesystem::rename(QFileInfo(from).filesystemAbsoluteFilePath(), QFileInfo(to).filesystemAbsoluteFilePath(), ec);
    return ec;
}

QStringList namesOf(const std::vector<CatalogueEntry>& entries) {
    QStringList out;
    for (const CatalogueEntry& e : entries) out << e.package + QLatin1Char(' ') + e.version;
    return out;
}

const CatalogueEntry* entryOf(const std::vector<CatalogueEntry>& entries, const QString& package) {
    const CatalogueEntry* best = nullptr;
    for (const CatalogueEntry& e : entries)
        if (e.package == package &&
            (!best || logos::semver::compare(e.version.toStdString(), best->version.toStdString()) > 0))
            best = &e;
    return best;
}

// logosd takes no new settings while somebody's edit of the same file waits for its next start.
QString inWords(const QString& error) {
    if (error.contains(QLatin1String("on disk")))
        return QStringLiteral("The session's settings were changed by hand while Logos Basecamp was running. Quit Logos Basecamp, start "
                              "it again, and try once more. (%1)").arg(lineOf(error.toUtf8()));
    return error.isEmpty() ? QStringLiteral("Logos Core gave no reason.") : QStringLiteral("Logos Core did not do it: %1.").arg(lineOf(error.toUtf8()));
}

}  // namespace

std::optional<CatalogueDocument> readCatalogueDocument(const QByteArray& bytes, QString* why) {
    const auto no = [why](const char* text) {
        if (why) *why = QString::fromLatin1(text);
        return std::nullopt;
    };
    const auto v = logos::sdk::cbor::decode(spanOf(bytes));
    if (!v || !hasOnly(*v, {"entries", "format", "sequence"})) return no("it is no list of packages");
    if (textOf(v->find("format")) != QLatin1String(kDocumentFormat)) return no("it has a form that this version does not know");
    const Value *number = v->find("sequence"), *entries = v->find("entries");
    if (!number || !number->is(Kind::Uint) || !entries || !entries->is(Kind::Array)) return no("it is no list of packages");
    CatalogueDocument doc;
    doc.number = number->arg();
    for (const Value& item : entries->items()) {
        const Value* identity = hasOnly(item, {"identity", "source"}) ? item.find("identity") : nullptr;
        const Value* source = item.find("source");
        if (!identity || !hasOnly(*identity, {"package", "version"}) || !source ||
            !hasOnly(*source, {"kind", "object", "provenance_object", "storage"}) || textOf(source->find("kind")) != QLatin1String("lgx"))
            return no("one of its entries is no package");
        CatalogueEntry e{textOf(identity->find("package")), textOf(identity->find("version")), textOf(source->find("storage")),
                         bytesOf(source->find("object")), source->find("provenance_object") != nullptr};
        if (e.package.isEmpty() || e.version.isEmpty() || e.storage.isEmpty() || e.object.isEmpty())
            return no("one of its entries is no package");
        doc.entries.push_back(std::move(e));
    }
    return doc;
}

QByteArray emptyCatalogueDocument(std::uint64_t number) {
    const auto bytes = logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("entries"), Value::array({})},
        Entry{Value::text("format"), Value::text(kDocumentFormat)},
        Entry{Value::text("sequence"), Value::uint(number)},
    }));
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

ChildAnswer runBounded(const QString& program, const QStringList& args, const QString& folder, int timeoutMs, qint64 mostBytes) {
    ChildAnswer answer;
    QProcess child;
    QProcessEnvironment env;
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    env.insert(QStringLiteral("TMPDIR"), folder);
#if defined(Q_OS_WIN)
    for (const char* name : {"SYSTEMROOT", "WINDIR"}) env.insert(QString::fromLatin1(name), qEnvironmentVariable(name));
    env.insert(QStringLiteral("TEMP"), folder);
#endif
    child.setProcessEnvironment(env);
    child.setWorkingDirectory(folder);
    child.setStandardInputFile(QProcess::nullDevice());
    QElapsedTimer time;
    time.start();
    child.start(program, args, QIODevice::ReadOnly);
    if (!child.waitForStarted(std::min(timeoutMs, 10'000))) {
        answer.failure = QStringLiteral("it did not start: %1").arg(child.errorString());
        return answer;
    }
    const auto stop = [&child, &answer](const QString& why) {
        child.kill();
        child.waitForFinished(5'000);
        answer.failure = why;
    };
    for (;;) {
        const bool ended = child.state() == QProcess::NotRunning;
        answer.out += child.readAllStandardOutput();
        answer.err += child.readAllStandardError();
        if (answer.out.size() + answer.err.size() > mostBytes) {
            stop(QStringLiteral("it wrote more than %1 bytes").arg(mostBytes));
            return answer;
        }
        if (ended) break;
        const qint64 left = timeoutMs - time.elapsed();
        if (left <= 0) {
            stop(QStringLiteral("it did not end within %1 s").arg(timeoutMs / 1000));
            return answer;
        }
        // By the piece, since what it writes to the other channel ends no wait.
        child.waitForReadyRead(static_cast<int>(std::min<qint64>(left, 100)));
    }
    if (child.exitStatus() != QProcess::NormalExit) {
        answer.failure = QStringLiteral("it crashed");
        return answer;
    }
    answer.ended = true;
    answer.exit = child.exitCode();
    return answer;
}

QString lcnPkgBeside(const QString& folder) {
#if defined(Q_OS_WIN)
    const QString name = QStringLiteral("lcn-pkg.exe");
#else
    const QString name = QStringLiteral("lcn-pkg");
#endif
    const QFileInfo info(QDir(folder).filePath(name));
    return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
}

// The last list that the Package Manager took, which it keeps.
struct OfflineCatalogue::Kept {
    QByteArray object, digest;
    std::optional<CatalogueDocument> list;
};

std::optional<OfflineCatalogue::Kept> OfflineCatalogue::kept() const {
    const auto v = valueOf(readPlain(QDir(m_pmState).filePath(QStringLiteral("catalog.kept")), m_limits.documentBytes + 8192));
    if (!v || !v->is(Kind::Map) || textOf(v->find("format")) != QLatin1String(kKeptFormat)) return std::nullopt;
    return Kept{bytesOf(v->find("object")), bytesOf(v->find("digest")), readCatalogueDocument(bytesOf(v->find("document")))};
}

// What the session has, from its files.
struct OfflineCatalogue::Now {
    QString store;                          // the folder of the local store
    CataloguePin pin;
    std::optional<CatalogueDocument> last;  // the last list that the Package Manager took
    bool inUse = false;                     // and it is the one that it is to use
    std::uint64_t highest = 0;
    logos::trust::TrustDocument trust;
};

OfflineCatalogue::OfflineCatalogue(QString sessionDir, QString pmStateDir, QStringList reserved, CatalogueOps ops,
                                   logos::catalogue::Key key, CatalogueLimits limits)
    : m_session(QDir::cleanPath(sessionDir)),
      m_pmState(QDir::cleanPath(pmStateDir)),
      m_reserved(std::move(reserved)),
      m_ops(std::move(ops)),
      m_key(std::move(key)),
      m_limits(limits) {}

std::optional<OfflineCatalogue::Now> OfflineCatalogue::read(QString* why) const {
    const auto no = [why](const QString& text) {
        if (why) *why = text;
        return std::nullopt;
    };
    const QString nowhere = QStringLiteral("This session cannot take an offline catalogue: %1.");
    const auto raw = readPlain(QDir(m_session).filePath(QStringLiteral("daemon-config.cbor")), qint64{64} << 20);
    const auto config = valueOf(raw);
    if (!config || !config->is(Kind::Map)) return no(nowhere.arg(QStringLiteral("its settings cannot be read")));

    Now now;
    const Value* pm = config->find("package_manager");
    const Value* catalog = pm ? pm->find("catalog") : nullptr;
    const Value* bindings = pm ? pm->find("storage") : nullptr;
    const Value* modules = config->find("modules");
    if (!catalog || !bindings || !bindings->is(Kind::Array) || !modules || !modules->is(Kind::Array))
        return no(nowhere.arg(QStringLiteral("it has no Package Manager")));
    now.pin = {textOf(catalog->find("storage")), bytesOf(catalog->find("object")), bytesOf(catalog->find("digest"))};

    QString instance;
    for (const Value& b : bindings->items())
        if (textOf(b.find("binding")) == QLatin1String(kBinding)) instance = textOf(b.find("instance"));
    for (const Value& m : modules->items()) {
        if (instance.isEmpty() || textOf(m.find("instance")) != instance) continue;
        const auto own = logos::sdk::cbor::decode(spanOf(bytesOf(m.find("provisioned_configuration"))));
        if (own && own->is(Kind::Map)) now.store = QDir::cleanPath(textOf(own->find("root")));
    }
    if (now.store.isEmpty() || !QDir::isAbsolutePath(now.store)) return no(nowhere.arg(QStringLiteral("it has no store of its own")));
    if (!ownFolder(now.store)) return no(nowhere.arg(QStringLiteral("others can write into %1").arg(QDir::toNativeSeparators(now.store))));

    if (const auto k = kept()) {
        now.last = k->list;
        now.inUse = k->list && k->object == now.pin.object && k->digest == now.pin.digest;
    }
    if (now.last) now.highest = now.last->number;
    // One that is to be used and was not taken yet, or never: its number counts too, should it be taken in the meantime.
    if (!now.inUse && now.pin.storage == QLatin1String(kBinding)) {
        const auto pinned = readPlain(QDir(now.store).filePath(QString::fromLatin1(now.pin.object.toHex())), m_limits.documentBytes);
        const auto doc = pinned ? readCatalogueDocument(*pinned) : std::nullopt;
        if (doc) now.highest = std::max(now.highest, doc->number);
        if (doc && !now.last) now.last = doc;
    }

    bool missing = false;
    const auto trust = readPlain(QDir(m_session).filePath(QStringLiteral("trust.cbor")), qint64{1} << 20, &missing);
    std::string wrong;
    const auto parsed = trust ? logos::trust::parseTrustCbor(spanOf(*trust), &wrong) : std::nullopt;
    if (!parsed)
        return no(QStringLiteral("The list of trusted publishers of this session %1.")
                      .arg(missing ? QStringLiteral("is missing") : QStringLiteral("cannot be read")));
    now.trust = *parsed;
    return now;
}

CatalogueState OfflineCatalogue::state() const {
    const auto now = read(nullptr);
    CatalogueState s;
    if (!now) return s;
    if (now->last) s.apps = namesOf(now->last->entries);
    // The empty list that a session begins with is in use or not: it says nothing to the person.
    s.kind = s.apps.isEmpty() ? CatalogueState::Kind::Empty : now->inUse ? CatalogueState::Kind::InUse : CatalogueState::Kind::NotInUse;
    return s;
}

namespace {

QString ownOf(const QString& session) { return QDir(session).filePath(QStringLiteral("offline-catalogue")); }
QString copyOf(const QString& session) { return QDir(ownOf(session)).filePath(QStringLiteral("copy")); }
QString recordOf(const QString& session) { return QDir(ownOf(session)).filePath(QStringLiteral("objects.json")); }

}  // namespace

QString OfflineCatalogue::takeKeyOut() const {
    return QStringLiteral("logosctl --session-dir \"%1\" trust anchor remove --kid %2").arg(QDir::toNativeSeparators(m_session), m_key.kid);
}

void OfflineCatalogue::dropCopy() {
    if (ownFolder(ownOf(m_session)) && ownFolder(copyOf(m_session))) QDir(copyOf(m_session)).removeRecursively();
}

QStringList OfflineCatalogue::placedByUs() const {
    const auto raw = readPlain(recordOf(m_session), qint64{1} << 20);
    QStringList out;
    if (!raw) return out;
    for (const QJsonValue& v : QJsonDocument::fromJson(*raw).array())
        if (isDigest(v.toString())) out << v.toString();
    return out;
}

bool OfflineCatalogue::notePlaced(const QStringList& objects) const {
    QSaveFile out(recordOf(m_session));
    if (!out.open(QIODevice::WriteOnly)) return false;
    out.setPermissions(kPrivateFile);
    const QByteArray text = QJsonDocument(QJsonArray::fromStringList(objects)).toJson(QJsonDocument::Compact);
    return out.write(text) == text.size() && out.commit();
}

CatalogueCheck OfflineCatalogue::check(const QString& folder) {
    CatalogueCheck result;
    const auto refuse = [this, &result](const QString& why) {
        dropCopy();
        result.refusal = why;
        return result;
    };
    QString why;
    const auto now = read(&why);
    if (!now) return refuse(why);
    // Before anything is copied: the key could not be added in the end.
    const QString held = logos::trust::keyNamed(now->trust, m_key.kid);
    if (!held.isEmpty() && held.compare(m_key.publicKey, Qt::CaseInsensitive) != 0)
        return refuse(QStringLiteral("This session already trusts another key under the name %1, which the catalogue's key has. Take that "
                                     "one out first, with Logos Basecamp closed: %2").arg(m_key.kid, takeKeyOut()));
    if (now->highest == std::numeric_limits<std::uint64_t>::max())
        return refuse(QStringLiteral("This session's list of apps has the highest number that there is, so no other list can follow it."));

    if (!m_ops.lcnPkg)
        return refuse(QStringLiteral("This package of Logos Basecamp comes without lcn-pkg, the program that checks a catalogue, so it can add none."));

    // The copy.
    const QString copy = copyOf(m_session);
    dropCopy();
    if ((!QFileInfo::exists(ownOf(m_session)) && !QDir().mkdir(ownOf(m_session), kPrivateFolder)) || !ownFolder(ownOf(m_session)) ||
        !QDir().mkdir(copy, kPrivateFolder) || !QDir().mkdir(QDir(copy).filePath(QStringLiteral("objects")), kPrivateFolder))
        return refuse(QStringLiteral("The session's folder cannot be written: %1").arg(QDir::toNativeSeparators(ownOf(m_session))));
    const QDir from(folder), into(copy);
    const auto notCopied = [](const Copy& c, const QString& name) {
        switch (c.result) {
        case Copy::Result::Missing: return QStringLiteral("The file %1 is missing. Unpack or copy the catalogue once more.").arg(name);
        case Copy::Result::NotPlain: return QStringLiteral("%1 is a link or something else that is not a file.").arg(name);
        case Copy::Result::TooLarge: return QStringLiteral("The file %1 is too large.").arg(name);
        case Copy::Result::NotRead: return QStringLiteral("The file %1 cannot be read: %2").arg(name, c.why);
        default: return QStringLiteral("The catalogue cannot be copied into the session: %1").arg(c.why);
        }
    };
    const QString listName = QStringLiteral("catalog.cbor");
    if (folder.isEmpty() || !QFileInfo::exists(from.filePath(listName)))
        return refuse(QStringLiteral("There is no offline catalogue in this folder. Choose the folder that has the file %1 in it.").arg(listName));
    if (const Copy c = copyPlain(from.filePath(listName), into.filePath(listName), m_limits.documentBytes); c.result != Copy::Result::Done)
        return refuse(notCopied(c, listName));
    const auto listBytes = readPlain(into.filePath(listName), m_limits.documentBytes);
    const auto list = listBytes ? readCatalogueDocument(*listBytes, &why) : std::nullopt;
    if (!list) return refuse(QStringLiteral("The file %1 cannot be read: %2.").arg(listName, why));
    if (list->entries.empty()) return refuse(QStringLiteral("This catalogue is empty."));
    if (list->entries.size() > static_cast<std::size_t>(m_limits.packages))
        return refuse(QStringLiteral("This catalogue has %1 packages, and this version takes no more than %2.")
                          .arg(list->entries.size()).arg(m_limits.packages));

    const QString objects = QStringLiteral("objects/");
#if defined(Q_OS_WIN)
    const bool linked = QFileInfo(from.filePath(QStringLiteral("objects"))).isJunction() || QFileInfo(from.filePath(QStringLiteral("objects"))).isSymLink();
#else
    const bool linked = QFileInfo(from.filePath(QStringLiteral("objects"))).isSymLink();
#endif
    if (linked) return refuse(QStringLiteral("The folder \"objects\" of the catalogue is a link."));
    std::map<QString, const CatalogueEntry*> byName;
    QSet<QString> seen;
    qint64 all = 0;
    for (const CatalogueEntry& e : list->entries) {
        // Else the Package Manager would fetch from where the folder says.
        if (e.storage != QLatin1String(kBinding) || e.object.size() != 32 || e.provenance)
            return refuse(QStringLiteral("The entry \"%1\" of this catalogue does not lead to a file in its folder.").arg(quoted(e.package)));
        const QString object = QString::fromLatin1(e.object.toHex());
        if (!byName.emplace(e.package, &e).second || seen.contains(object))
            return refuse(QStringLiteral("This catalogue has \"%1\" twice.").arg(quoted(e.package)));
        seen.insert(object);
        const Copy c = copyPlain(from.filePath(objects + object), into.filePath(objects + object), m_limits.packageBytes);
        if (c.result != Copy::Result::Done) return refuse(notCopied(c, objects + object));
        if ((all += c.size) > m_limits.allBytes) return refuse(QStringLiteral("This catalogue is too large."));
        if (digestOfFile(into.filePath(objects + object)) != object)
            return refuse(QStringLiteral("The file %1 is damaged or was changed. Unpack or copy the catalogue once more.").arg(objects + object));
    }

    // The packages' names, as the packages say them. Nobody vouches for them yet, and they go nowhere but into the next question.
    const std::uint64_t number = now->highest + 1;
    const QString written = QStringLiteral("list");
    QStringList args{QStringLiteral("catalog-from"), QStringLiteral("--storage:") + QLatin1String(kBinding),
                     QStringLiteral("--sequence:%1").arg(number), QStringLiteral("--out:") + written, QStringLiteral("--json")};
    for (const QString& object : std::as_const(seen)) args << QStringLiteral("--entry:%1%2=%2").arg(objects, object);
    const auto readerFailed = [](const ChildAnswer& a) {
        return QStringLiteral("The catalogue cannot be checked: lcn-pkg, which reads packages, failed (%1).").arg(a.failure);
    };
    const ChildAnswer listed = m_ops.lcnPkg(args, copy);
    if (!listed.ended) return refuse(readerFailed(listed));
    if (listed.exit != 0) return refuse(QStringLiteral("A file of this catalogue is no package of an app: %1").arg(lineOf(listed.err)));
    const QJsonArray claims = QJsonDocument::fromJson(listed.out).object().value(QStringLiteral("entries")).toArray();
    if (claims.size() != static_cast<qsizetype>(list->entries.size())) return refuse(readerFailed({.failure = QStringLiteral("its answer is not clear")}));
    QJsonArray names;
    for (const QJsonValue& v : claims) {
        const QString package = v[QStringLiteral("package")].toString(), version = v[QStringLiteral("version")].toString();
        const auto e = byName.find(package);
        if (e == byName.end() || e->second->version != version ||
            QString::fromLatin1(e->second->object.toHex()) != v[QStringLiteral("object")].toString())
            return refuse(QStringLiteral("This catalogue's list and its packages do not agree: a file is \"%1\" %2, and the list says something else.")
                              .arg(quoted(package), quoted(version)));
        names.append(package);
    }

    // The signature, by the one key, and with it the name and the version.
    const QJsonObject anchor{{QStringLiteral("kid"), m_key.kid}, {QStringLiteral("public_key"), m_key.publicKey}, {QStringLiteral("packages"), names}};
    const QString trustFile = QStringLiteral("trust.json");
    if (!writeNew(into.filePath(trustFile), QJsonDocument(QJsonObject{{QStringLiteral("anchors"), QJsonArray{anchor}}}).toJson(), &why))
        return refuse(QStringLiteral("The catalogue cannot be copied into the session: %1").arg(why));
    const QByteArray signer = "signer: " + m_key.kid.toUtf8().toHex();
    for (const CatalogueEntry& e : list->entries) {
        const QString file = objects + QString::fromLatin1(e.object.toHex());
        const ChildAnswer a = m_ops.lcnPkg({QStringLiteral("verify"), file, QStringLiteral("--trust:") + trustFile}, copy);
        if (!a.ended) return refuse(readerFailed(a));
        if (a.exit != 0) {
            const QString said = lineOf(a.err);
            if (said.contains(QLatin1String("signature-verification-failed")))
                return refuse(QStringLiteral("\"%1\" is not signed with the key of Logos Basecamp's own publisher (%2). This version adds no other "
                                             "publisher's catalogue.").arg(quoted(e.package), m_key.kid));
            if (said.contains(QLatin1String("incompatible-platform")))
                return refuse(QStringLiteral("\"%1\" has nothing for this computer: %2").arg(quoted(e.package), said));
            return refuse(QStringLiteral("\"%1\" is damaged, or no package of an app: %2").arg(quoted(e.package), said));
        }
        const QList<QByteArray> lines = a.out.split('\n');
        if (!lines.contains("package: " + e.package.toUtf8() + ' ' + e.version.toUtf8()) || !lines.contains(signer))
            return refuse(QStringLiteral("This catalogue's list and its packages do not agree about \"%1\".").arg(quoted(e.package)));
    }

    // From here on the names are the publisher's.
    for (const auto& [package, e] : byName)
        if (m_reserved.contains(package, Qt::CaseInsensitive))
            return refuse(QStringLiteral("\"%1\" is the name of a part of Logos Basecamp, and no app can have it.").arg(package));
    CatalogueOffer offer;
    offer.key = m_key;
    offer.fingerprint = logos::trust::fingerprintOfKey(m_key.publicKey);
    offer.number = number;
    offer.before = now->pin;
    const std::vector<CatalogueEntry> none;
    const auto& until = now->last ? now->last->entries : none;
    bool same = now->inUse && until.size() == list->entries.size();
    for (const auto& [package, e] : byName) {
        const CatalogueEntry* had = entryOf(until, package);
        if (had && logos::semver::compare(e->version.toStdString(), had->version.toStdString()) < 0)
            return refuse(QStringLiteral("This catalogue is older than the one you have: it has \"%1\" %2, and your list has %3.")
                              .arg(package, e->version, quoted(had->version)));
        const QString object = QString::fromLatin1(e->object.toHex());
        same = same && had && *had == *e && digestOfFile(QDir(now->store).filePath(object)) == object;
        offer.apps.push_back({package, e->version, had && had->version != e->version ? had->version : QString(), object});
    }
    for (const CatalogueEntry& e : until)
        if (byName.count(e.package) == 0 && !offer.leaving.contains(e.package)) offer.leaving << e.package;

    // lcn-pkg wrote the list in the Package Manager's own order. It has to be these packages and nothing else.
    const auto document = readPlain(into.filePath(written), m_limits.documentBytes);
    const auto made = document ? readCatalogueDocument(*document) : std::nullopt;
    if (!made || made->number != number || made->entries.size() != list->entries.size() ||
        !std::all_of(made->entries.begin(), made->entries.end(), [&byName](const CatalogueEntry& e) {
            const auto it = byName.find(e.package);
            return it != byName.end() && *it->second == e;
        }))
        return refuse(readerFailed({.failure = QStringLiteral("the list that it made is not clear")}));
    offer.document = QString::fromLatin1(digestOf(*document).toHex());
    if (renameOver(into.filePath(written), into.filePath(objects + offer.document)))
        return refuse(QStringLiteral("The session's folder cannot be written: %1").arg(QDir::toNativeSeparators(copy)));

    QStringList packages;
    for (const auto& app : offer.apps) packages << app.package;
    const auto trust = logos::trust::withPublisher(now->trust, m_key.kid, m_key.publicKey, packages, &why);
    if (!trust) return refuse(why);
    if (same && trust->revision == now->trust.revision && m_ops.listed(nullptr)) {
        dropCopy();
        result.same = true;
        return result;
    }
    result.offer = std::move(offer);
    return result;
}

bool OfflineCatalogue::place(const QString& store, const QString& object, QStringList* put, QString* why) const {
    const QString from = QDir(copyOf(m_session)).filePath(QStringLiteral("objects/") + object), to = QDir(store).filePath(object);
    if (digestOfFile(from) != object) {
        *why = QStringLiteral("the session's copy of %1 was changed").arg(object);
        return false;
    }
    const QFileInfo there(to);
    const bool taken = there.exists() || there.isSymLink();
    if (taken && !there.isSymLink() && there.isFile() && digestOfFile(to) == object) return true;
    if (const std::error_code ec = renameOver(from, to)) {
        // Another disk. The store serves only what has 64 hex digits as its name.
        const QString beside = QDir(store).filePath(QStringLiteral(".adding-") + object);
        QFile::remove(beside);
        const Copy c = copyPlain(from, beside, std::max(m_limits.packageBytes, m_limits.documentBytes));
        const bool whole = c.result == Copy::Result::Done && digestOfFile(beside) == object;
        const std::error_code again = whole ? renameOver(beside, to) : ec;
        if (again) {
            QFile::remove(beside);
            *why = c.result != Copy::Result::Done ? c.why : whole ? QString::fromStdString(again.message())
                                                                  : QStringLiteral("the copy of %1 in it is not the same").arg(object);
            return false;
        }
    }
    if (!taken) *put << object;
    return true;
}

bool OfflineCatalogue::waitFor(const std::function<bool(const QStringList&)>& fits, QString* err) const {
    QElapsedTimer time;
    time.start();
    for (;;) {
        QString why;
        const auto offered = m_ops.listed(&why);
        if (offered && fits(*offered)) return true;
        *err = offered ? QStringLiteral("it uses another one") : why;
        if (time.elapsed() >= m_limits.lookMs) return false;
        m_ops.pause(500);
    }
}

// The list `document` is in the store. Makes the Package Manager use it, or goes back to the one before.
//   keep     what the new list needs, and the list itself
//   ours     what this function has put into the store, now and earlier
//   put      of these: now
CatalogueOutcome OfflineCatalogue::use(const Now& now, const QString& document, const QStringList& expected, const QStringList& keep,
                                       const QStringList& ours, const QStringList& put) {
    const auto takeOut = [this, &now, &ours](const QStringList& objects) {
        QStringList left = ours;
        for (const QString& object : objects)
            if (const QString file = QDir(now.store).filePath(object); QFile::remove(file) || !QFileInfo::exists(file)) left.removeAll(object);
        (void)notePlaced(left);
    };
    const QByteArray digest = QByteArray::fromHex(document.toLatin1());
    const CataloguePin fresh{QLatin1String(kBinding), digest, digest};
    const auto isIt = [&expected](const QStringList& offered) {
        return offered.size() == expected.size() &&
               std::all_of(expected.begin(), expected.end(), [&offered](const QString& e) { return offered.contains(e); });
    };
    const auto used = [this, &takeOut, &ours, &keep] {
        QStringList old;
        for (const QString& object : ours)
            if (!keep.contains(object)) old << object;
        takeOut(old);
        dropCopy();
        return CatalogueOutcome{true, {}};
    };
    // A slow Package Manager takes the list when nobody waits for it any more. Then there is no way back, since it takes no list with
    // a lower number; but the last one that it took is in use at once where it is the one that is to be used.
    const auto tookIt = [this, &digest] {
        const auto k = kept();
        return k && k->list && k->object == digest && k->digest == digest;
    };
    const auto isPinned = [this](const CataloguePin& pin) {
        const auto after = read(nullptr);
        return after && after->pin == pin;
    };

    QString err;
    const bool pinned = m_ops.reloadCatalog(fresh, &err);
    if (pinned && (waitFor(isIt, &err) || tookIt())) return used();

    // logosd refused it and changed nothing, or the Package Manager did not take it and has no list now.
    const auto notUsed = [](const QString& reason) { return QStringLiteral("The Package Manager does not use the list: %1.").arg(lineOf(reason.toUtf8())); };
    const QString why = pinned ? notUsed(err) : inWords(err);
    QString back;
    bool asBefore = isPinned(now.pin);
    if (!asBefore) {
        asBefore = m_ops.reloadCatalog(now.pin, &back);
        if (!asBefore) back = inWords(back);
        // Whether it came in the meantime. After a yes it cannot come any more: logosd ends that Package Manager before it answers. After
        // a no it still can, and it is the pinned one then: nothing is taken out of the store below.
        if (tookIt()) {
            if (isPinned(fresh) || m_ops.reloadCatalog(fresh, &back)) return used();
            asBefore = false;
            back = inWords(back);
        }
    }
    if (asBefore && now.inUse && !waitFor([](const QStringList&) { return true; }, &back)) {
        asBefore = false;
        back = notUsed(back);
    }
    dropCopy();
    if (!asBefore)
        return {false, QStringLiteral("%1 The list that you had could not be brought back either. %2 Quit Logos Basecamp, start it again, and "
                                      "try once more.").arg(why, back)};
    takeOut(put);
    return {false, QStringLiteral("%1 Your list of apps is as it was before.").arg(why)};
}

CatalogueOutcome OfflineCatalogue::add(const CatalogueOffer& offer) {
    const auto stop = [this](const QString& why) {
        dropCopy();
        return CatalogueOutcome{false, why};
    };
    QString why;
    const auto now = read(&why);
    if (!now) return stop(why);
    if (!(now->pin == offer.before) || now->highest + 1 != offer.number)
        return stop(QStringLiteral("The session's list of apps has changed in the meantime. Add the catalogue once more."));
    QStringList names, expected, keep{offer.document};
    for (const auto& app : offer.apps) {
        names << app.package;
        expected << app.package + QLatin1Char(' ') + app.version;
        keep << app.object;
    }
    const auto trust = logos::trust::withPublisher(now->trust, offer.key.kid, offer.key.publicKey, names, &why);
    if (!trust) return stop(why);

    // Noted before they are there, so that none is forgotten.
    const QStringList earlier = placedByUs();
    QStringList ours = earlier, put;
    for (const QString& object : std::as_const(keep))
        if (!ours.contains(object) && !QFileInfo::exists(QDir(now->store).filePath(object))) ours << object;
    const auto takeBack = [this, &now, &earlier, &put] {
        for (const QString& object : std::as_const(put)) QFile::remove(QDir(now->store).filePath(object));
        (void)notePlaced(earlier);
    };
    if (!notePlaced(ours)) return stop(QStringLiteral("The session's folder cannot be written: %1").arg(QDir::toNativeSeparators(ownOf(m_session))));
    for (const QString& object : std::as_const(keep)) {
        if (place(now->store, object, &put, &why)) continue;
        takeBack();
        return stop(QStringLiteral("The packages cannot be put into the session's store: %1. Nothing was changed.").arg(why));
    }
    if (trust->revision != now->trust.revision && !m_ops.reloadTrust(logos::trust::encodeTrustCbor(*trust), &why)) {
        takeBack();
        return stop(QStringLiteral("The publisher could not be added. %1").arg(inWords(why)));
    }
    CatalogueOutcome outcome = use(*now, offer.document, expected, keep, ours, put);
    if (!outcome.ok && trust->revision != now->trust.revision) outcome.message += QStringLiteral(" The publisher stays trusted for these apps.");
    return outcome;
}

CatalogueOutcome OfflineCatalogue::remove() {
    QString why;
    const auto now = read(&why);
    if (!now) return {false, why};
    if (now->highest == std::numeric_limits<std::uint64_t>::max())
        return {false, QStringLiteral("This session's list of apps has the highest number that there is, so no other list can follow it.")};
    dropCopy();
    const QString own = ownOf(m_session), copy = copyOf(m_session);
    const QByteArray document = emptyCatalogueDocument(now->highest + 1);
    const QString object = QString::fromLatin1(digestOf(document).toHex());
    if ((!QFileInfo::exists(own) && !QDir().mkdir(own, kPrivateFolder)) || !ownFolder(own) || !QDir().mkdir(copy, kPrivateFolder) ||
        !QDir().mkdir(QDir(copy).filePath(QStringLiteral("objects")), kPrivateFolder) ||
        !writeNew(QDir(copy).filePath(QStringLiteral("objects/") + object), document, &why)) {
        dropCopy();
        return {false, QStringLiteral("The session's folder cannot be written: %1").arg(QDir::toNativeSeparators(own))};
    }
    QStringList ours = placedByUs(), put;
    if (!ours.contains(object) && !QFileInfo::exists(QDir(now->store).filePath(object))) ours << object;
    if (!notePlaced(ours) || !place(now->store, object, &put, &why)) {
        dropCopy();
        return {false, QStringLiteral("The empty list cannot be put into the session's store: %1").arg(why)};
    }
    return use(*now, object, {}, {object}, ours, put);
}

}  // namespace logos::lcn
