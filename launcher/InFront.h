#pragma once
// Windows lets a program put a window in front when the person's last click or key led to that program. That is this launcher, which
// they started. It is neither logosd nor the window's own program, which logosd starts: without help Basecamp's window comes up behind
// the one that they clicked in. So the launcher puts it in front itself, and hands that right to no other program [G1482].

#include <cstdint>

namespace logos::launcher {

// Puts the window of this process in front, out of the taskbar too; while it asks something, the question. False when Windows does not
// allow it: the person has gone on in another window meanwhile. True as well for a process without a window.
bool putInFront(std::uint32_t process);

}  // namespace logos::launcher
