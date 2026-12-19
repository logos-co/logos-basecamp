#include "views/ViewHostConfinement.h"

namespace logos::views {

// [G1321, WS6-6 Stage R-A] Legacy `view-host-sandbox` (`lcn_view_host_probe`) was retired from
// `logos-core-nim` in Stage R-A (replaced by `lcn-qt-view-host` on Linux Form A and Form B
// shared host group `"ui"` on macOS). Stage-2 `app-stage2` keeps this symbol until Stage R-B
// and runs its built-in views in-process.
int viewHostProbe() {
    return 0;
}

bool viewHostCanRun() {
    return false;
}

}  // namespace logos::views
