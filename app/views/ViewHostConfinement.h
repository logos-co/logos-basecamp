#pragma once
// Whether a view host can run here (view-host confinement plan, planning workspace
// tier5-plans/view-host-confinement-plan.md §2.6; G1064).
//
// The view host always confines itself through core's entry (`lcn_view_host_confine`, G1060) and
// exits when it cannot, so a host that cannot confine counts as no host. Core's probe answers "can
// the host run?": the Landlock ABI when it reaches the sandbox's floor and seccomp is there, else 0.
// It does not answer whether an app the operator did not state may open in one: that is
// WaylandProcessQmlSurface::confinementAvailable(), true only after the gate (§5.2, G1065).

namespace logos::views {

// The sandbox's floor (G996): Landlock ABI 3, the first with truncation handled.
inline constexpr int kViewHostAbiFloor = 3;

// Core's lcn_view_host_probe(), asked once per process. 0 where Basecamp is built without core's
// entry (macOS, Windows): there is no confined placement there.
int viewHostProbe();

// "Can the host run?": Linux, with the compositor built in, and the probe at the floor. Elsewhere
// (macOS, Windows, a Linux kernel below 6.2, Landlock off) the shell takes macOS's path: an app
// the operator stated opens in the shell's process, and others are refused.
bool viewHostCanRun();

}  // namespace logos::views
