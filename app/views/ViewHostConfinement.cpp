#include "views/ViewHostConfinement.h"

#include <QtGlobal>

#ifdef BASECAMP_HAS_VIEW_HOST_SANDBOX
#include <lcn/view_host_sandbox.h>
static_assert(LCN_VIEW_HOST_SANDBOX_VERSION == 1, "core's view-host entry changed: read its header again");
#endif

namespace logos::views {

int viewHostProbe() {
#ifdef BASECAMP_HAS_VIEW_HOST_SANDBOX
    static const int abi = lcn_view_host_probe();
    return abi;
#else
    return 0;
#endif
}

bool viewHostCanRun() {
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
    return viewHostProbe() >= kViewHostAbiFloor;
#else
    return false;
#endif
}

}  // namespace logos::views
