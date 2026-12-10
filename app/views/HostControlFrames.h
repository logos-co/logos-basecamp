#pragma once
// `Host` over the control descriptor of an out-of-process view host (QML surface design §3.1, §3.8;
// step 1). Lines, each `<VERB>:<seq>[:<arg>]`, payloads base64 JSON; the answer names the request's seq.
//
//   view host -> shell                         shell -> view host
//   HOST_PICK:<seq>:<{title, filters}>         HOST_PICKED:<seq>:<{id, name, size}>
//   HOST_SAVE:<seq>:<{title, name, filters}>   HOST_SAVE_TARGET:<seq>:<{id, name}>
//   SAVED:<seq>:<id>                           HOST_COMMITTED:<seq>
//   SAVE_FAILED:<seq>:<id>                     (none: the shell removes the new file)
//   HOST_CLOSE:<seq>:<id>                      (none)
//   HOST_PROMPT:<seq>:<{title, text, fields}>  HOST_SECRET:<seq>:<n>\n<n raw bytes>
//                                              HOST_FAILED:<seq>:<code>:<base64 message>
//                                              ACTIVE:<0|1>  (Host.active, for the view to show)
//                                              DENSITY:<name>  (the person's density, for Theme)
//
// `HOST_SECRET` is the one binary frame (§3.9, point 4): after its header line come n bytes, for each
// value a 4-byte big-endian length and its UTF-8 bytes. Each end reads and writes it from a buffer it
// owns and wipes; it never becomes a Qt string or a base64 text.
//
// `id`s are decimal text. The shell decides everything that matters here: whether the view is in front
// and busy, the shape (checked again), which ids are its saves. The view host only passes requests on,
// so a forged frame can ask for no more than the view's own Host could. Today's `PICK`/`PICKED` lines
// stay for the old bridge's pick intent until it goes; these are the design's "same frames" for the
// new surface, named apart so neither side can take one for the other.
#include <logos/qt/view/host.hpp>

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace logos::views {

namespace frames {

// The longest control line either side takes [IMPL]; the largest valid request is under 4 KiB.
constexpr int kMaxLine = 16 * 1024;
// The most bytes one secret may have [IMPL]: a passphrase, with room. A field that declares more is
// held to this; one that declares less, to its own.
constexpr int kMaxSecretBytes = 4096;
// The longest `HOST_SECRET` payload: 4 values at most.
constexpr int kMaxSecretPayload = 4 * (4 + kMaxSecretBytes);

QByteArray encodePick(const logos::qt::view::PickRequest& r);
QByteArray encodeSave(const logos::qt::view::SaveRequest& r);
QByteArray encodePicked(const logos::qt::view::PickedFile& f);
QByteArray encodeSaveTarget(const logos::qt::view::SaveTargetInfo& t);
std::optional<logos::qt::view::PickRequest> decodePick(const QByteArray& b64);
std::optional<logos::qt::view::SaveRequest> decodeSave(const QByteArray& b64);
std::optional<logos::qt::view::PickedFile> decodePicked(const QByteArray& b64);
std::optional<logos::qt::view::SaveTargetInfo> decodeSaveTarget(const QByteArray& b64);

QByteArray encodePrompt(const logos::qt::view::PromptRequest& r);
std::optional<logos::qt::view::PromptRequest> decodePrompt(const QByteArray& b64);
// The whole `HOST_SECRET` frame, header line included, in a buffer the caller wipes.
std::vector<std::uint8_t> secretFrame(quint64 seq, const logos::qt::view::SecretValues& values);
// The payload's values, into buffers the caller wipes; false when it is not `count` well-formed values.
bool decodeSecretPayload(const std::uint8_t* data, std::size_t size, std::size_t count,
                         logos::qt::view::SecretValues* out);
// Overwrites `size` bytes so the compiler keeps the stores.
void wipeBytes(void* data, std::size_t size);

QString failedLine(quint64 seq, const logos::qt::view::HostError& e);
// `HOST_FAILED:<seq>:<code>:<b64 message>` -> the error; nullopt when `rest` (after the verb) is not one.
std::optional<logos::qt::view::HostError> decodeFailed(const QString& rest, quint64* seq);

// `<seq>:<arg>` -> seq and arg; false when seq is not a number.
bool splitSeq(const QString& rest, quint64* seq, QString* arg);

// The one writer of the shell's control descriptor (Q3, Fable's step-1 review): a line and the secret
// frame both go through it, whole. The descriptor does not block, so a full socket is waited on for
// room, out of `waitLeftMs`, which it lowers by the time it waited: only waiting counts. The caller
// keeps one budget for a view host's whole run (W1 of Fable's Q3/Q9 addendum), so a host that takes a
// line just before each wait ends cannot make every line wait anew and hold the shell's window.
//   Written: all of it.
//   NoRoom:  the budget ran out before the view host took it. Part of it may be in the socket, so
//            nothing may follow it there: the caller stops the view host.
//   Gone:    the view host's end is closed (or the descriptor failed); nothing more can be written.
enum class Write { Written, NoRoom, Gone };
Write writeWhole(int fd, const std::uint8_t* bytes, std::size_t size, int& waitLeftMs);
// How long the shell waits for room in all, over one view host's run [IMPL]: the 2 s the secret frame
// waited (Q3), now for the run, not for each line (W1).
constexpr int kWriteWaitMs = 2000;

}  // namespace frames

}  // namespace logos::views
