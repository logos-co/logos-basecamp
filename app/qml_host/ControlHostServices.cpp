#include "qml_host/ControlHostServices.h"

#include <lcn/qt/SandboxImages.h>
#include "views/HostControlFrames.h"

#include <logos/sdk/wipe.hpp>

#include <cerrno>
#include <cstring>
#include <unistd.h>

namespace logos::views {

namespace qv = logos::qt::view;

namespace {

qv::HostError unavailable(const QString& why) { return qv::HostError{QStringLiteral("UNAVAILABLE"), why}; }

// Room for the longest line and the longest secret frame, with its header, at once.
constexpr std::size_t kReaderCapacity = frames::kMaxLine + frames::kMaxSecretPayload + 64;

}  // namespace

ControlReader::ControlReader() : m_buf(kReaderCapacity, 0) {}

ControlReader::~ControlReader() { frames::wipeBytes(m_buf.data(), m_buf.size()); }

ControlReader::Read ControlReader::readFrom(int fd)
{
    if (m_len == m_buf.size()) return Read::Overflow;
    while (true) {
        const ssize_t n = ::read(fd, m_buf.data() + m_len, m_buf.size() - m_len);
        if (n > 0) {
            m_len += static_cast<std::size_t>(n);
            return Read::Some;
        }
        if (n == 0) return Read::End;
        if (errno == EINTR) continue;
        return Read::Nothing;
    }
}

ControlReader::Read ControlReader::feed(const char* data, std::size_t size)
{
    if (size > m_buf.size() - m_len) return Read::Overflow;
    std::memcpy(m_buf.data() + m_len, data, size);
    m_len += size;
    return Read::Some;
}

void ControlReader::consume(std::size_t n)
{
    std::memmove(m_buf.data(), m_buf.data() + n, m_len - n);
    // What the move left behind at the end, and the consumed bytes when nothing was moved over them.
    frames::wipeBytes(m_buf.data() + (m_len - n), n);
    m_len -= n;
}

bool ControlReader::drain(const OnLine& onLine, const OnSecret& onSecret)
{
    static const QByteArray kSecret("HOST_SECRET:");
    while (m_len > 0) {
        const auto* begin = m_buf.data();
        const auto* nl = static_cast<const std::uint8_t*>(std::memchr(begin, '\n', m_len));
        if (!nl) break;
        const std::size_t lineLen = static_cast<std::size_t>(nl - begin);
        const bool secret = lineLen >= static_cast<std::size_t>(kSecret.size()) &&
                            std::memcmp(begin, kSecret.constData(), static_cast<std::size_t>(kSecret.size())) == 0;
        if (!secret) {
            const QString line =
                QString::fromUtf8(reinterpret_cast<const char*>(begin), static_cast<qsizetype>(lineLen)).trimmed();
            consume(lineLen + 1);
            if (!line.isEmpty()) onLine(line);
            continue;
        }
        // HOST_SECRET:<seq>:<n> — the header has no secret in it.
        const QByteArray header(reinterpret_cast<const char*>(begin) + kSecret.size(),
                                static_cast<qsizetype>(lineLen) - kSecret.size());
        const QList<QByteArray> parts = header.split(':');
        bool okSeq = false, okSize = false;
        const quint64 seq = parts.size() == 2 ? parts[0].toULongLong(&okSeq) : 0;
        const quint64 size = parts.size() == 2 ? parts[1].toULongLong(&okSize) : 0;
        if (!okSeq || !okSize || size > static_cast<quint64>(frames::kMaxSecretPayload)) {
            frames::wipeBytes(m_buf.data(), m_buf.size());
            m_len = 0;
            return false;
        }
        if (m_len < lineLen + 1 + size) break;  // the rest is still on its way
        onSecret(seq, begin + lineLen + 1, static_cast<std::size_t>(size));
        consume(lineLen + 1 + static_cast<std::size_t>(size));
    }
    return true;
}

ControlHostServices::ControlHostServices(Send send, QObject* parent) : QObject(parent), m_send(std::move(send)) {}

ControlHostServices::~ControlHostServices() { failPending(QStringLiteral("the view host is closing")); }

void ControlHostServices::setImages(::lcn::qt::sandbox::SandboxImages* images) { m_images = images; }

void ControlHostServices::failPending(const QString& why)
{
    const QHash<quint64, Pending> pending = std::exchange(m_pending, {});
    for (const Pending& p : pending) {
        if (p.pick) p.pick(std::nullopt, unavailable(why));
        if (p.save) p.save(std::nullopt, unavailable(why));
        if (p.commit) p.commit(unavailable(why));
        if (p.prompt) p.prompt(nullptr, unavailable(why));
    }
}

void ControlHostServices::takeSecret(quint64 seq, const std::uint8_t* data, std::size_t size)
{
    const auto it = m_pending.find(seq);
    if (it == m_pending.end() || !it->prompt) return;
    const Pending p = it.value();
    m_pending.erase(it);
    qv::SecretValues values;
    values.reserve(p.fields);
    if (!frames::decodeSecretPayload(data, size, p.fields, &values)) {
        for (auto& v : values) ::logos::sdk::wipe(v);
        return p.prompt(nullptr, unavailable(QStringLiteral("the shell's secret frame was not understood")));
    }
    p.prompt(&values, {});
    for (auto& v : values) ::logos::sdk::wipe(v);
}

bool ControlHostServices::handleLine(const QString& line)
{
    static const QString kPicked = QStringLiteral("HOST_PICKED:");
    static const QString kTarget = QStringLiteral("HOST_SAVE_TARGET:");
    static const QString kCommitted = QStringLiteral("HOST_COMMITTED:");
    static const QString kFailed = QStringLiteral("HOST_FAILED:");

    quint64 seq = 0;
    QString arg;
    const auto take = [this, &seq]() -> std::optional<Pending> {
        const auto it = m_pending.find(seq);
        if (it == m_pending.end()) return std::nullopt;
        Pending p = it.value();
        m_pending.erase(it);
        return p;
    };
    const auto malformed = [](const Pending& p) {
        const qv::HostError e{QStringLiteral("UNAVAILABLE"), QStringLiteral("the shell's answer was not understood")};
        if (p.pick) p.pick(std::nullopt, e);
        if (p.save) p.save(std::nullopt, e);
        if (p.commit) p.commit(e);
        if (p.prompt) p.prompt(nullptr, e);
    };

    if (line.startsWith(kPicked)) {
        if (!frames::splitSeq(line.mid(kPicked.size()), &seq, &arg)) return true;
        const auto p = take();
        if (!p) return true;
        const auto f = frames::decodePicked(arg.toLatin1());
        if (!f || !p->pick) return malformed(*p), true;
        p->pick(*f, {});
        return true;
    }
    if (line.startsWith(kTarget)) {
        if (!frames::splitSeq(line.mid(kTarget.size()), &seq, &arg)) return true;
        const auto p = take();
        if (!p) return true;
        const auto t = frames::decodeSaveTarget(arg.toLatin1());
        if (!t || !p->save) return malformed(*p), true;
        p->save(*t, {});
        return true;
    }
    if (line.startsWith(kCommitted)) {
        if (!frames::splitSeq(line.mid(kCommitted.size()), &seq, nullptr)) return true;
        const auto p = take();
        if (!p) return true;
        if (!p->commit) return malformed(*p), true;
        p->commit({});
        return true;
    }
    if (line.startsWith(kFailed)) {
        const auto e = frames::decodeFailed(line.mid(kFailed.size()), &seq);
        if (!e) return true;
        const auto p = take();
        if (!p) return true;
        if (p->pick) p->pick(std::nullopt, *e);
        if (p->save) p->save(std::nullopt, *e);
        if (p->commit) p->commit(*e);
        if (p->prompt) p->prompt(nullptr, *e);
        return true;
    }
    return false;
}

void ControlHostServices::pickFile(const qv::PickRequest& request, PickDone done)
{
    const quint64 seq = next();
    m_pending.insert(seq, Pending{std::move(done), {}, {}, {}, 0});
    m_send(QStringLiteral("HOST_PICK:%1:%2").arg(seq).arg(QString::fromLatin1(frames::encodePick(request))));
}

void ControlHostServices::saveFile(const qv::SaveRequest& request, SaveDone done)
{
    const quint64 seq = next();
    m_pending.insert(seq, Pending{{}, std::move(done), {}, {}, 0});
    m_send(QStringLiteral("HOST_SAVE:%1:%2").arg(seq).arg(QString::fromLatin1(frames::encodeSave(request))));
}

void ControlHostServices::commitSave(std::uint64_t id, CommitDone done)
{
    const quint64 seq = next();
    m_pending.insert(seq, Pending{{}, {}, std::move(done), {}, 0});
    m_send(QStringLiteral("SAVED:%1:%2").arg(seq).arg(id));
}

void ControlHostServices::abortSave(std::uint64_t id) { m_send(QStringLiteral("SAVE_FAILED:%1:%2").arg(next()).arg(id)); }

void ControlHostServices::closeFile(std::uint64_t id) { m_send(QStringLiteral("HOST_CLOSE:%1:%2").arg(next()).arg(id)); }

void ControlHostServices::prompt(const qv::PromptRequest& request, PromptDone done)
{
    const quint64 seq = next();
    m_pending.insert(seq, Pending{{}, {}, {}, std::move(done), static_cast<std::size_t>(request.fields.size())});
    m_send(QStringLiteral("HOST_PROMPT:%1:%2").arg(seq).arg(QString::fromLatin1(frames::encodePrompt(request))));
}

QString ControlHostServices::imageSource(const QString& dataUrl)
{
    return m_images ? m_images->sourceFor(dataUrl) : QString();
}

void ControlHostServices::releaseImage(const QString& source)
{
    if (m_images) m_images->release(source);
}

}  // namespace logos::views
