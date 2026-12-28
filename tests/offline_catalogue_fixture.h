#pragma once
// A session in a folder, as logosd and the Package Manager keep it, and a catalogue to add to it: real files, digests and CBOR.
// Played are the node (it takes a trust file and a list by core's rules, and can be told to fail) and lcn-pkg, for which a
// package is a line `name version signer`.

#include "lcn/OfflineCatalogue.h"
#include "utils/InstallTrust.h"
#include "utils/PublisherKeyring.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>
#include <map>
#include <memory>

namespace catalogue_fixture {

using logos::lcn::CatalogueOps;
using logos::lcn::CataloguePin;
using logos::lcn::ChildAnswer;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

inline QByteArray read(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
inline bool write(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(bytes) == bytes.size();
}
inline QByteArray digest(const QByteArray& bytes) {
    const auto d = logos::installer::hash::blake3_256(
        {reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())});
    return QByteArray(reinterpret_cast<const char*>(d.data()), static_cast<qsizetype>(d.size()));
}
inline Value bytes(const QByteArray& b) { return Value::bytes(std::vector<std::uint8_t>(b.begin(), b.end())); }
inline Value text(const QString& t) { return Value::text(t.toStdString()); }
inline QByteArray encoded(const Value& v) {
    const auto b = logos::sdk::cbor::encode(v);
    return QByteArray(reinterpret_cast<const char*>(b.data()), static_cast<qsizetype>(b.size()));
}
inline Value decoded(const QByteArray& b) {
    return logos::sdk::cbor::decode({reinterpret_cast<const std::uint8_t*>(b.constData()), static_cast<std::size_t>(b.size())}).value();
}

inline QByteArray bytesOf(const Value* v) {
    return QByteArray(reinterpret_cast<const char*>(v->data().data()), static_cast<qsizetype>(v->data().size()));
}

struct Package {
    QString name, version;
    QByteArray object;       // 32 bytes
    QString storage = QStringLiteral("local");
    bool provenance = false;
};

inline QByteArray document(std::uint64_t number, std::vector<Package> packages) {
    std::sort(packages.begin(), packages.end(), [](const Package& a, const Package& b) { return a.name < b.name; });
    std::vector<Value> entries;
    for (const Package& p : packages) {
        std::vector<Entry> source{{Value::text("kind"), Value::text("lgx")}, {Value::text("object"), bytes(p.object)},
                                  {Value::text("storage"), text(p.storage)}};
        if (p.provenance) source.push_back({Value::text("provenance_object"), bytes(p.object)});
        entries.push_back(Value::map({{Value::text("identity"), Value::map({{Value::text("package"), text(p.name)}, {Value::text("version"), text(p.version)}})},
                                      {Value::text("source"), Value::map(std::move(source))}}));
    }
    return encoded(Value::map({{Value::text("entries"), Value::array(std::move(entries))},
                               {Value::text("format"), Value::text("logos-core-nim.catalog.v1")},
                               {Value::text("sequence"), Value::uint(number)}}));
}

inline const QString kOurs = QStringLiteral("logos-basecamp-ours");
inline QString keyHex(int n) { return QStringLiteral("%1").arg(n, 2, 16, QLatin1Char('0')).repeated(48); }

struct Session {
    QTemporaryDir tmp;
    QString root = QDir(tmp.path()).canonicalPath();
    QString dir = root + QStringLiteral("/session"), store = dir + QStringLiteral("/store"), pm = dir + QStringLiteral("/state/modules/pm");
    logos::catalogue::Key key{kOurs, keyHex(0x11), false};
    bool inUse = false;      // the Package Manager has a list
    // Failures to order.
    int refuseLists = 0;     // so many of the next lists are not taken, after logosd has said ok
    QString trustError, catalogError;
    std::map<QString, ChildAnswer> readerSays;   // by lcn-pkg's subcommand
    // What happened.
    QStringList calls;

    Session() {
        const auto own = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
        QDir().mkpath(pm);
        QDir().mkpath(store);
        for (const QString& d : {dir, store}) QFile::setPermissions(d, own);
        const QByteArray empty = document(1, {});
        write(store + QLatin1Char('/') + QString::fromLatin1(digest(empty).toHex()), empty);
        pinTo({QStringLiteral("local"), digest(empty), digest(empty)});
        take();
        logos::trust::TrustDocument trust;
        trust.format = std::string(logos::trust::kTrustFormatV2);
        trust.signing_profile = std::string(logos::trust::kSigningProfileSlhDsa192s);
        trust.revision = 1;
        writeTrust(trust);
    }

    void pinTo(const CataloguePin& pin) {
        const QByteArray own = encoded(Value::map({{Value::text("root"), text(store)}}));
        write(dir + QStringLiteral("/daemon-config.cbor"),
              encoded(Value::map(
                  {{Value::text("modules"), Value::array({Value::map({{Value::text("instance"), Value::text("store_1")},
                                                                      {Value::text("provisioned_configuration"), bytes(own)}})})},
                   {Value::text("package_manager"),
                    Value::map({{Value::text("catalog"), Value::map({{Value::text("digest"), bytes(pin.digest)}, {Value::text("object"), bytes(pin.object)},
                                                                     {Value::text("storage"), text(pin.storage)}})},
                                {Value::text("storage"), Value::array({Value::map({{Value::text("binding"), Value::text("local")},
                                                                                   {Value::text("instance"), Value::text("store_1")}})})}})}})));
    }
    CataloguePin pin() const {
        const Value v = decoded(read(dir + QStringLiteral("/daemon-config.cbor")));
        const Value* c = v.find("package_manager")->find("catalog");
        return {QStringLiteral("local"), bytesOf(c->find("object")), bytesOf(c->find("digest"))};
    }
    QByteArray keptDocument() const {
        const QByteArray raw = read(pm + QStringLiteral("/catalog.kept"));
        if (raw.isEmpty()) return {};
        const Value v = decoded(raw);
        return bytesOf(v.find("document"));
    }
    logos::lcn::CatalogueDocument kept() const { return logos::lcn::readCatalogueDocument(keptDocument()).value_or(logos::lcn::CatalogueDocument{}); }

    // The Package Manager starts: the kept list when it is the pinned one, else the pinned one out of the store, by its number.
    void take() {
        const CataloguePin p = pin();
        const QByteArray keptRaw = read(pm + QStringLiteral("/catalog.kept"));
        if (!keptRaw.isEmpty()) {
            const Value v = decoded(keptRaw);
            if (bytesOf(v.find("object")) == p.object) {
                inUse = true;
                return;
            }
        }
        inUse = false;
        if (refuseLists > 0) {
            --refuseLists;
            return;
        }
        const QByteArray raw = read(store + QLatin1Char('/') + QString::fromLatin1(p.object.toHex()));
        const auto doc = logos::lcn::readCatalogueDocument(raw);
        if (digest(raw) != p.digest || !doc || (!keptRaw.isEmpty() && doc->number <= kept().number)) return;
        write(pm + QStringLiteral("/catalog.kept"),
              encoded(Value::map({{Value::text("digest"), bytes(p.digest)}, {Value::text("document"), bytes(raw)},
                                  {Value::text("format"), Value::text("logos-core-nim.catalog-kept.v1")}, {Value::text("object"), bytes(p.object)},
                                  {Value::text("storage"), Value::text("local")}})));
        inUse = true;
    }

    void writeTrust(const logos::trust::TrustDocument& t) {
        const auto b = logos::trust::encodeTrustCbor(t);
        write(dir + QStringLiteral("/trust.cbor"), QByteArray(reinterpret_cast<const char*>(b.data()), static_cast<qsizetype>(b.size())));
    }
    logos::trust::TrustDocument trust() const {
        const QByteArray b = read(dir + QStringLiteral("/trust.cbor"));
        std::string why;
        return logos::trust::parseTrustCbor({reinterpret_cast<const std::uint8_t*>(b.constData()), static_cast<std::size_t>(b.size())}, &why)
            .value_or(logos::trust::TrustDocument{});
    }
    QStringList trustedNames() const {
        QStringList out;
        for (const auto& a : trust().anchors)
            if (QByteArray(reinterpret_cast<const char*>(a.kid.data()), static_cast<qsizetype>(a.kid.size())) == kOurs.toUtf8())
                for (const auto& p : a.packages) out << QString::fromStdString(p);
        return out;
    }
    QStringList stored() const { return QDir(store).entryList(QDir::Files | QDir::Hidden, QDir::Name); }

    ChildAnswer lcnPkg(const QStringList& args, const QString& folder) {
        calls << args.first();
        if (const auto it = readerSays.find(args.first()); it != readerSays.end()) return it->second;
        const auto no = [](const QByteArray& why) { ChildAnswer a; a.ended = true; a.exit = 1; a.err = "lcn-pkg: " + why + '\n'; return a; };
        ChildAnswer yes;
        yes.ended = true;
        yes.exit = 0;
        if (args.first() == QLatin1String("catalog-from")) {
            std::vector<Package> packages;
            QJsonArray entries;
            quint64 number = 0;
            QString out;
            for (const QString& a : args) {
                if (a.startsWith(QLatin1String("--sequence:"))) number = a.mid(11).toULongLong();
                if (a.startsWith(QLatin1String("--out:"))) out = folder + QLatin1Char('/') + a.mid(6);
                if (!a.startsWith(QLatin1String("--entry:"))) continue;
                const QStringList said = a.mid(8).split(QLatin1Char('='));
                const QList<QByteArray> f = read(folder + QLatin1Char('/') + said[0]).split(' ');
                if (f.size() != 3) return no("invalid-package: no archive");
                packages.push_back({QString::fromUtf8(f[0]), QString::fromUtf8(f[1]), QByteArray::fromHex(said[1].toLatin1())});
                entries.append(QJsonObject{{QStringLiteral("package"), QString::fromUtf8(f[0])}, {QStringLiteral("version"), QString::fromUtf8(f[1])},
                                           {QStringLiteral("storage"), QStringLiteral("local")}, {QStringLiteral("object"), said[1]}});
            }
            write(out, document(number, packages));
            yes.out = QJsonDocument(QJsonObject{{QStringLiteral("entries"), entries}}).toJson();
            return yes;
        }
        const QList<QByteArray> f = read(folder + QLatin1Char('/') + args[1]).split(' ');
        const QJsonObject anchor = QJsonDocument::fromJson(read(folder + QLatin1Char('/') + args[2].mid(8))).object()[QStringLiteral("anchors")][0].toObject();
        if (!anchor[QStringLiteral("packages")].toArray().contains(QString::fromUtf8(f[0]))) return no("signature-verification-failed: no accepted anchor for it");
        if (f[2] != anchor[QStringLiteral("public_key")].toString().toUtf8()) return no("signature-verification-failed: another key");
        yes.out = "package: " + f[0] + ' ' + f[1] + "\nsigner: " + anchor[QStringLiteral("kid")].toString().toUtf8().toHex() + '\n';
        return yes;
    }

    CatalogueOps ops() {
        CatalogueOps o;
        o.lcnPkg = [this](const QStringList& args, const QString& folder) { return lcnPkg(args, folder); };
        o.reloadTrust = [this](const std::vector<std::uint8_t>& cbor, QString* err) {
            calls << QStringLiteral("trust");
            if (!trustError.isEmpty()) {
                *err = trustError;
                return false;
            }
            write(dir + QStringLiteral("/trust.cbor"), QByteArray(reinterpret_cast<const char*>(cbor.data()), static_cast<qsizetype>(cbor.size())));
            return true;
        };
        o.reloadCatalog = [this](const CataloguePin& p, QString* err) {
            calls << QStringLiteral("list");
            if (!catalogError.isEmpty()) {
                *err = catalogError;
                return false;
            }
            pinTo(p);
            take();
            return true;
        };
        o.listed = [this](QString* err) -> std::optional<QStringList> {
            if (!inUse) {
                if (err) *err = QStringLiteral("package-unavailable: no catalog is in use");
                return std::nullopt;
            }
            QStringList out;
            for (const auto& e : kept().entries) out << e.package + QLatin1Char(' ') + e.version;
            return out;
        };
        o.pause = [](int) {};
        return o;
    }
    std::shared_ptr<logos::lcn::OfflineCatalogue> catalogue() {
        logos::lcn::CatalogueLimits limits;
        limits.lookMs = 0;
        return std::make_shared<logos::lcn::OfflineCatalogue>(dir, pm, QStringList{QStringLiteral("app_manager_ui"), QStringLiteral("core")}, ops(), key, limits);
    }

    // A catalogue in a folder of its own. Each app is "name version", signed with key `signer`.
    QString folder(const QString& name, const QStringList& apps, std::uint64_t number = 1, int signer = 0x11) {
        const QString at = root + QLatin1Char('/') + name;
        QDir().mkpath(at + QStringLiteral("/objects"));
        std::vector<Package> packages;
        for (const QString& app : apps) {
            const QByteArray file = (app + QLatin1Char(' ') + keyHex(signer)).toUtf8();
            packages.push_back({app.section(QLatin1Char(' '), 0, 0), app.section(QLatin1Char(' '), 1, 1), digest(file)});
            write(objectAt(at, digest(file)), file);
        }
        write(at + QStringLiteral("/catalog.cbor"), document(number, packages));
        return at;
    }
    static QString objectAt(const QString& folder, const QByteArray& object) {
        return folder + QStringLiteral("/objects/") + QString::fromLatin1(object.toHex());
    }
    static QByteArray objectOf(const QString& app, int signer = 0x11) { return digest((app + QLatin1Char(' ') + keyHex(signer)).toUtf8()); }

    // Everything that adding a catalogue may change, to see that something changed nothing.
    QList<QByteArray> all() const {
        QList<QByteArray> out{read(dir + QStringLiteral("/daemon-config.cbor")), read(dir + QStringLiteral("/trust.cbor")),
                              read(pm + QStringLiteral("/catalog.kept"))};
        for (const QString& f : stored()) out << f.toUtf8() + read(store + QLatin1Char('/') + f);
        return out;
    }
    bool copyIsGone() const { return !QFileInfo::exists(dir + QStringLiteral("/offline-catalogue/copy")); }
};

}  // namespace catalogue_fixture
