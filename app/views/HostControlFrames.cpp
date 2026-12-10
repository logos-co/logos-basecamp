#include "views/HostControlFrames.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace logos::views {

namespace qv = logos::qt::view;

namespace frames {

namespace {

QByteArray b64(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact).toBase64(); }

std::optional<QJsonObject> object(const QByteArray& b64Text)
{
    const auto decoded = QByteArray::fromBase64Encoding(b64Text, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) return std::nullopt;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(*decoded, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    return doc.object();
}

// An optional whole number of bytes, 0 to 2^32-1, at `key`; false when it is there and is not one.
bool sizeAt(const QJsonObject& o, const char* key, std::uint32_t* out)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined()) return true;
    if (!v.isDouble() || v.toDouble() < 0 || v.toDouble() > 4294967295.0 ||
        v.toDouble() != static_cast<double>(static_cast<qint64>(v.toDouble())))
        return false;
    *out = static_cast<std::uint32_t>(v.toDouble());
    return true;
}

QJsonArray filtersJson(const QList<qv::FileFilter>& filters)
{
    QJsonArray out;
    for (const qv::FileFilter& f : filters)
        out.append(QJsonObject{{QStringLiteral("name"), f.name},
                               {QStringLiteral("patterns"), QJsonArray::fromStringList(f.patterns)}});
    return out;
}

// Strict: every key of the expected type, nothing else read. A wrong type is not "absent".
bool text(const QJsonObject& o, const char* key, QString* out, bool required)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isUndefined()) return !required;
    if (!v.isString()) return false;
    *out = v.toString();
    return true;
}

bool filters(const QJsonObject& o, QList<qv::FileFilter>* out)
{
    const QJsonValue v = o.value(QStringLiteral("filters"));
    if (v.isUndefined()) return true;
    if (!v.isArray() || v.toArray().size() > 8) return false;
    for (const QJsonValue& fv : v.toArray()) {
        if (!fv.isObject()) return false;
        qv::FileFilter f;
        if (!text(fv.toObject(), "name", &f.name, false)) return false;
        const QJsonValue pv = fv.toObject().value(QStringLiteral("patterns"));
        if (!pv.isArray() || pv.toArray().size() > 8) return false;
        for (const QJsonValue& p : pv.toArray()) {
            if (!p.isString()) return false;
            f.patterns << p.toString();
        }
        out->append(f);
    }
    return true;
}

bool decimalId(const QJsonObject& o, std::uint64_t* out)
{
    QString s;
    if (!text(o, "id", &s, true)) return false;
    bool ok = false;
    *out = s.toULongLong(&ok);
    return ok && *out != 0;
}

}  // namespace

QByteArray encodePick(const qv::PickRequest& r)
{
    return b64(QJsonObject{{QStringLiteral("title"), r.title}, {QStringLiteral("filters"), filtersJson(r.filters)}});
}

QByteArray encodeSave(const qv::SaveRequest& r)
{
    return b64(QJsonObject{{QStringLiteral("title"), r.title},
                           {QStringLiteral("name"), r.name},
                           {QStringLiteral("filters"), filtersJson(r.filters)}});
}

QByteArray encodePicked(const qv::PickedFile& f)
{
    return b64(QJsonObject{{QStringLiteral("id"), QString::number(f.id)},
                           {QStringLiteral("name"), f.name},
                           {QStringLiteral("size"), QString::number(f.size)}});
}

QByteArray encodeSaveTarget(const qv::SaveTargetInfo& t)
{
    return b64(QJsonObject{{QStringLiteral("id"), QString::number(t.id)}, {QStringLiteral("name"), t.name}});
}

std::optional<qv::PickRequest> decodePick(const QByteArray& b64Text)
{
    const auto o = object(b64Text);
    qv::PickRequest r;
    if (!o || !text(*o, "title", &r.title, false) || !filters(*o, &r.filters)) return std::nullopt;
    return r;
}

std::optional<qv::SaveRequest> decodeSave(const QByteArray& b64Text)
{
    const auto o = object(b64Text);
    qv::SaveRequest r;
    if (!o || !text(*o, "title", &r.title, false) || !text(*o, "name", &r.name, false) || !filters(*o, &r.filters))
        return std::nullopt;
    return r;
}

std::optional<qv::PickedFile> decodePicked(const QByteArray& b64Text)
{
    const auto o = object(b64Text);
    qv::PickedFile f;
    QString size;
    if (!o || !decimalId(*o, &f.id) || !text(*o, "name", &f.name, true) || !text(*o, "size", &size, true))
        return std::nullopt;
    bool ok = false;
    f.size = size.toULongLong(&ok);
    if (!ok) return std::nullopt;
    return f;
}

std::optional<qv::SaveTargetInfo> decodeSaveTarget(const QByteArray& b64Text)
{
    const auto o = object(b64Text);
    qv::SaveTargetInfo t;
    if (!o || !decimalId(*o, &t.id) || !text(*o, "name", &t.name, true)) return std::nullopt;
    return t;
}

QByteArray encodePrompt(const qv::PromptRequest& r)
{
    QJsonArray fields;
    for (const qv::PromptField& f : r.fields)
        fields.append(QJsonObject{{QStringLiteral("field"), f.field},
                                  {QStringLiteral("label"), f.label},
                                  {QStringLiteral("confirm"), f.confirm},
                                  {QStringLiteral("maxBytes"), static_cast<qint64>(f.maxBytes)},
                                  {QStringLiteral("minBytes"), static_cast<qint64>(f.minBytes)}});
    return b64(QJsonObject{{QStringLiteral("title"), r.title},
                           {QStringLiteral("text"), r.text},
                           {QStringLiteral("fields"), fields}});
}

std::optional<qv::PromptRequest> decodePrompt(const QByteArray& b64Text)
{
    const auto o = object(b64Text);
    qv::PromptRequest r;
    if (!o || !text(*o, "title", &r.title, false) || !text(*o, "text", &r.text, false)) return std::nullopt;
    const QJsonValue fv = o->value(QStringLiteral("fields"));
    if (!fv.isArray() || fv.toArray().size() > 4) return std::nullopt;
    for (const QJsonValue& v : fv.toArray()) {
        if (!v.isObject()) return std::nullopt;
        const QJsonObject f = v.toObject();
        qv::PromptField field;
        if (!text(f, "field", &field.field, true) || !text(f, "label", &field.label, false)) return std::nullopt;
        const QJsonValue confirm = f.value(QStringLiteral("confirm"));
        if (!confirm.isUndefined() && !confirm.isBool()) return std::nullopt;
        field.confirm = confirm.toBool(false);
        if (!sizeAt(f, "maxBytes", &field.maxBytes) || !sizeAt(f, "minBytes", &field.minBytes)) return std::nullopt;
        r.fields.append(field);
    }
    return r;
}

std::vector<std::uint8_t> secretFrame(quint64 seq, const qv::SecretValues& values)
{
    std::size_t payload = 0;
    for (const auto& v : values) payload += 4 + v.size();
    const QByteArray header = QStringLiteral("HOST_SECRET:%1:%2\n").arg(seq).arg(payload).toLatin1();
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(header.size()) + payload);
    out.insert(out.end(), header.begin(), header.end());
    for (const auto& v : values) {
        const auto n = static_cast<std::uint32_t>(v.size());
        out.push_back(static_cast<std::uint8_t>(n >> 24));
        out.push_back(static_cast<std::uint8_t>(n >> 16));
        out.push_back(static_cast<std::uint8_t>(n >> 8));
        out.push_back(static_cast<std::uint8_t>(n));
        out.insert(out.end(), v.begin(), v.end());
    }
    return out;
}

bool decodeSecretPayload(const std::uint8_t* data, std::size_t size, std::size_t count, qv::SecretValues* out)
{
    std::size_t at = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (size - at < 4) return false;
        const std::uint32_t n = (std::uint32_t(data[at]) << 24) | (std::uint32_t(data[at + 1]) << 16) |
                                (std::uint32_t(data[at + 2]) << 8) | std::uint32_t(data[at + 3]);
        at += 4;
        if (n > static_cast<std::uint32_t>(kMaxSecretBytes) || size - at < n) return false;
        out->emplace_back(data + at, data + at + n);
        at += n;
    }
    return at == size;
}

void wipeBytes(void* data, std::size_t size)
{
    volatile auto* p = static_cast<volatile std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) p[i] = 0;
}

QString failedLine(quint64 seq, const qv::HostError& e)
{
    return QStringLiteral("HOST_FAILED:%1:%2:%3")
        .arg(seq)
        .arg(e.code, QString::fromLatin1(e.message.toUtf8().toBase64()));
}

bool splitSeq(const QString& rest, quint64* seq, QString* arg)
{
    const qsizetype colon = rest.indexOf(QLatin1Char(':'));
    bool ok = false;
    *seq = rest.left(colon < 0 ? rest.size() : colon).toULongLong(&ok);
    if (arg) *arg = colon < 0 ? QString() : rest.mid(colon + 1);
    return ok;
}

std::optional<qv::HostError> decodeFailed(const QString& rest, quint64* seq)
{
    QString arg;
    if (!splitSeq(rest, seq, &arg)) return std::nullopt;
    const qsizetype colon = arg.indexOf(QLatin1Char(':'));
    qv::HostError e;
    e.code = arg.left(colon < 0 ? arg.size() : colon);
    if (e.code.isEmpty()) return std::nullopt;
    if (colon >= 0) e.message = QString::fromUtf8(QByteArray::fromBase64(arg.mid(colon + 1).toLatin1()));
    return e;
}

Write writeWhole(int fd, const std::uint8_t* bytes, std::size_t size, int& waitLeftMs)
{
    if (fd < 0) return Write::Gone;
#ifdef MSG_NOSIGNAL
    constexpr int kFlags = MSG_NOSIGNAL;  // a closed host is Gone, never a SIGPIPE
#else
    constexpr int kFlags = 0;  // macOS: the shell and its tests ignore SIGPIPE
#endif
    std::size_t at = 0;
    while (at < size) {
        const ssize_t n = ::send(fd, bytes + at, size - at, kFlags);
        if (n > 0) {
            at += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (waitLeftMs <= 0) return Write::NoRoom;
            QElapsedTimer waited;
            waited.start();
            pollfd p{fd, POLLOUT, 0};
            ::poll(&p, 1, std::min(waitLeftMs, 100));
            // At least 1 ms a wait, so a budget always runs out.
            waitLeftMs -= static_cast<int>(std::max<qint64>(waited.elapsed(), 1));
            continue;
        }
        return Write::Gone;
    }
    return Write::Written;
}

}  // namespace frames

}  // namespace logos::views
