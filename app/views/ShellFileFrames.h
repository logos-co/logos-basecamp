#pragma once
// The shell's side of `Host` over an out-of-process view host's control descriptor
// (views/HostControlFrames.h): each request goes to the view's ShellViewHost, which decides.
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace logos::views {

class ShellViewHost;

// The shell's side: takes the view host's lines and answers them through `send`, with `host` deciding.
class ShellFileFrames {
public:
    using Send = std::function<void(const QString& line)>;
    // Writes a whole `HOST_SECRET` frame from the buffer it is given; the frames wipe it afterwards.
    using SendSecret = std::function<void(const std::vector<std::uint8_t>& frame)>;
    ShellFileFrames(ShellViewHost* host, Send send, SendSecret sendSecret = {});

    // True when `line` was one of these frames (taken or refused); false leaves it to the caller.
    bool handle(const QString& line);

    // For tests (§7, "wiped at both ends"): the buffer the last secret frame was built in. It keeps
    // that frame's size, and after the send every byte of it is zero.
    const std::vector<std::uint8_t>& lastSecretFrame() const { return *m_secretFrame; }

private:
    ShellViewHost* m_host;
    Send m_send;
    SendSecret m_sendSecret;
    // Shared with a prompt still open, which may answer after these frames are gone.
    std::shared_ptr<std::vector<std::uint8_t>> m_secretFrame = std::make_shared<std::vector<std::uint8_t>>();
};

}  // namespace logos::views
