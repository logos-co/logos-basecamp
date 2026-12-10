#include "views/ShellFileFrames.h"

#include "views/HostControlFrames.h"
#include "views/ShellViewHost.h"

namespace logos::views {

namespace qv = logos::qt::view;

ShellFileFrames::ShellFileFrames(ShellViewHost* host, Send send, SendSecret sendSecret)
    : m_host(host), m_send(std::move(send)), m_sendSecret(std::move(sendSecret))
{
}

bool ShellFileFrames::handle(const QString& line)
{
    static const QString kPick = QStringLiteral("HOST_PICK:");
    static const QString kSave = QStringLiteral("HOST_SAVE:");
    static const QString kSaved = QStringLiteral("SAVED:");
    static const QString kSaveFailed = QStringLiteral("SAVE_FAILED:");
    static const QString kClose = QStringLiteral("HOST_CLOSE:");
    static const QString kPrompt = QStringLiteral("HOST_PROMPT:");

    const auto restAfter = [&line](const QString& verb) { return line.mid(verb.size()); };
    quint64 seq = 0;
    QString arg;
    const auto invalid = [this, &seq](const QString& why) {
        m_send(frames::failedLine(seq, qv::HostError{QStringLiteral("INVALID_PARAMS"), why}));
    };
    // A dialog that ends after the host is gone answers nobody: the host's own guard drops it.
    const Send send = m_send;

    if (line.startsWith(kPick)) {
        if (!frames::splitSeq(restAfter(kPick), &seq, &arg)) return true;
        const auto request = frames::decodePick(arg.toLatin1());
        if (!request) return invalid(QStringLiteral("a pick request that is not {title, filters}")), true;
        m_host->pickFile(*request, [send, seq](std::optional<qv::PickedFile> f, qv::HostError e) {
            if (!f) return send(frames::failedLine(seq, e));
            send(QStringLiteral("HOST_PICKED:%1:%2").arg(seq).arg(QString::fromLatin1(frames::encodePicked(*f))));
        });
        return true;
    }
    if (line.startsWith(kSave)) {
        if (!frames::splitSeq(restAfter(kSave), &seq, &arg)) return true;
        const auto request = frames::decodeSave(arg.toLatin1());
        if (!request) return invalid(QStringLiteral("a save request that is not {title, name, filters}")), true;
        m_host->saveFile(*request, [send, seq](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            if (!t) return send(frames::failedLine(seq, e));
            send(QStringLiteral("HOST_SAVE_TARGET:%1:%2").arg(seq).arg(QString::fromLatin1(frames::encodeSaveTarget(*t))));
        });
        return true;
    }
    if (line.startsWith(kPrompt)) {
        if (!frames::splitSeq(restAfter(kPrompt), &seq, &arg)) return true;
        const auto request = frames::decodePrompt(arg.toLatin1());
        if (!request) return invalid(QStringLiteral("a prompt that is not {title, text, fields}")), true;
        const SendSecret sendSecret = m_sendSecret;
        const std::shared_ptr<std::vector<std::uint8_t>> buffer = m_secretFrame;
        m_host->prompt(*request, [send, sendSecret, buffer, seq](qv::SecretValues* values, qv::HostError e) {
            if (!values) return send(frames::failedLine(seq, e));
            if (!sendSecret)
                return send(frames::failedLine(seq, qv::HostError{QStringLiteral("UNAVAILABLE"), QStringLiteral("no secret frame")}));
            // The previous frame's storage was wiped after its send; this one is wiped after its own.
            *buffer = frames::secretFrame(seq, *values);
            sendSecret(*buffer);
            frames::wipeBytes(buffer->data(), buffer->size());
        });
        return true;
    }
    const auto idArg = [&](const QString& verb, std::uint64_t* id) {
        if (!frames::splitSeq(restAfter(verb), &seq, &arg)) return false;
        bool ok = false;
        *id = arg.toULongLong(&ok);
        return ok;
    };
    std::uint64_t id = 0;
    if (line.startsWith(kSaved)) {
        if (!idArg(kSaved, &id)) return invalid(QStringLiteral("SAVED names no id")), true;
        m_host->commitSave(id, [send, seq](qv::HostError e) {
            send(e.isError() ? frames::failedLine(seq, e) : QStringLiteral("HOST_COMMITTED:%1").arg(seq));
        });
        return true;
    }
    if (line.startsWith(kSaveFailed)) {
        if (idArg(kSaveFailed, &id)) m_host->abortSave(id);
        return true;
    }
    if (line.startsWith(kClose)) {
        if (idArg(kClose, &id)) m_host->closeFile(id);
        return true;
    }
    return false;
}

}  // namespace logos::views
