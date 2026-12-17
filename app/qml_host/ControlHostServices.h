#pragma once
// The out-of-process view host's `Host` services (QML surface design §3.1, §3.8; step 1): every file
// request goes to the shell over the control descriptor (views/HostControlFrames.h) and the shell's
// answer comes back by seq. This side decides nothing: whether the view is in front, busy, or asking
// for a valid shape is the shell's to say. Images stay here, in the view's own engine.
#include <logos/qt/view/host.hpp>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>
#include <vector>

namespace lcn::qt::sandbox { class SandboxImages; }

namespace logos::views {

// The view host's reader of the control descriptor: reads straight into one buffer it owns and never
// grows past its capacity, hands out text lines, and hands a `HOST_SECRET` frame's bytes out in place,
// then wipes them (§3.9, point 4). Every byte it drops is overwritten, the moved tail too.
class ControlReader {
public:
    ControlReader();
    ~ControlReader();
    ControlReader(const ControlReader&) = delete;
    ControlReader& operator=(const ControlReader&) = delete;

    enum class Read { Some, Nothing, End, Overflow };
    // One read() into the free space; Overflow when the buffer is full with no whole frame in it.
    Read readFrom(int fd);
    // For tests: as readFrom, from bytes in memory.
    Read feed(const char* data, std::size_t size);

    using OnLine = std::function<void(const QString& line)>;
    using OnSecret = std::function<void(quint64 seq, const std::uint8_t* data, std::size_t size)>;
    // Takes every whole line and secret frame, in order. False on a secret header it cannot take
    // (bad numbers, a payload over frames::kMaxSecretPayload): the buffer is wiped and emptied.
    bool drain(const OnLine& onLine, const OnSecret& onSecret);

    // For tests.
    std::size_t buffered() const { return m_len; }
    const std::vector<std::uint8_t>& raw() const { return m_buf; }

private:
    void consume(std::size_t n);

    std::vector<std::uint8_t> m_buf;
    std::size_t m_len = 0;
};

class ControlHostServices final : public QObject, public logos::qt::view::HostServices {
    Q_OBJECT

public:
    using Send = std::function<void(const QString& line)>;
    explicit ControlHostServices(Send send, QObject* parent = nullptr);
    // Each request still waiting is answered UNAVAILABLE: the control descriptor is going.
    ~ControlHostServices() override;

    void setImages(::lcn::qt::sandbox::SandboxImages* images);

    // True when `line` was an answer to one of these requests (taken or dropped as unknown).
    bool handleLine(const QString& line);
    // The control descriptor ended: every request still waiting is answered UNAVAILABLE.
    void failPending(const QString& why);
    // A `HOST_SECRET` frame's payload for prompt `seq`, read in place: the values go to the view's
    // call and are wiped after it returns. The caller wipes `data`.
    void takeSecret(quint64 seq, const std::uint8_t* data, std::size_t size);

    void pickFile(const logos::qt::view::PickRequest& request, PickDone done) override;
    void saveFile(const logos::qt::view::SaveRequest& request, SaveDone done) override;
    void commitSave(std::uint64_t id, CommitDone done) override;
    void abortSave(std::uint64_t id) override;
    void closeFile(std::uint64_t id) override;
    void prompt(const logos::qt::view::PromptRequest& request, PromptDone done) override;
    QString imageSource(const QString& dataUrl) override;
    void releaseImage(const QString& source) override;

private:
    struct Pending {
        PickDone pick;
        SaveDone save;
        CommitDone commit;
        PromptDone prompt;
        std::size_t fields = 0;
    };
    quint64 next() { return ++m_seq; }

    Send m_send;
    QPointer<::lcn::qt::sandbox::SandboxImages> m_images;
    quint64 m_seq = 0;
    QHash<quint64, Pending> m_pending;
};

}  // namespace logos::views
