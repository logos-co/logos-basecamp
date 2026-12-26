#pragma once
// BasecampShellModule.h: `basecamp_shell` Logos C++ module running inside `lcn-qt-host`
// (`G1260`, `G1261`, `G1264`, `G1265`, `B1-C1`, `B1-C2`, `B1-C5`, `B2-C2`).
//
// Invariants:
//   - Single-image `LcnQt::guard_widgets` & `Logos::DesignSystem`: NEVER links `LcnQt::guard`,
//     `LcnQt::guard_widgets`, or `Logos::DesignSystem` statically (`shell-single-image-gate`).
//   - Calls `lcn_trusted_qt_host_v1()` at init; fails closed if NULL, wrong version, or missing
//     `trust_dialog`.
//   - Never makes synchronous Runtime Control calls inside `_MODULE_init` (`H-25`) or on Qt GUI thread.
//   - Implements `basecamp_shell`, `basecamp_shell_link` (`open_link`, `wait_window`, `other_version_started`, `session_renewed`), and
//     `consent_prompt` (`prompt_secret`, `_sensitive`, refused in remote mode & for system services).
//   - Linux Form A (`B1-A`): embeds sandboxed Q5 view modules over C2 `"surface"` channel via
//     `FormAViewManager` (`FormACompositor` + `FormAChannelHost` + `FormAFileService`).
//   - Intercepts `QEvent::Quit` / Ctrl+Q / window close: routes to `B1-C5` async view stop ->
//     `shutdown_runtime` (Managed mode) or `stop_module("shell")` (External/Remote mode), NEVER
//     exiting `lcn-qt-host` directly!

#include "basecamp_shell.hpp"

#include <lcn/trusted_qt_host.h>

#include <functional>
#include <memory>

namespace logos::shell {

class ShellRuntimeAdapter;
class ShellWindowController;

class BasecampShellModule final : public logos::module::BasecampShellBase {
public:
    BasecampShellModule(const logos::sdk::ModuleInit& init,
                        const ::basecamp_shell_config::Config& config,
                        const lcn_trusted_qt_host_v1_t* hostTable);
    ~BasecampShellModule() override;

    void destroy() noexcept override;

    logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Open_link_response>> open_link(
        logos::sdk::Invocation inv, ::basecamp_shell_link::Open_link_request req) override;

    logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Other_version_started_response>> other_version_started(
        logos::sdk::Invocation inv, ::basecamp_shell_link::Other_version_started_request req) override;

    logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Session_renewed_response>> session_renewed(
        logos::sdk::Invocation inv, ::basecamp_shell_link::Session_renewed_request req) override;

    logos::sdk::Task<logos::sdk::Result<::consent_prompt::Prompt_secret_response>> prompt_secret(
        logos::sdk::Invocation inv, ::consent_prompt::Prompt_secret_request req) override;

    logos::sdk::Task<logos::sdk::Result<::basecamp_shell::Shell_status_response>> shell_status(
        logos::sdk::Invocation inv, ::basecamp_shell::Shell_status_request req) override;

    logos::sdk::Task<logos::sdk::Result<::basecamp_shell_link::Wait_window_response>> wait_window(
        logos::sdk::Invocation inv, ::basecamp_shell_link::Wait_window_request req) override;

private:
    logos::sdk::Task<bool> inWindow(std::function<bool(ShellWindowController&)> show);

    logos::sdk::Services m_services;
    ::basecamp_shell_config::Config m_config;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    std::unique_ptr<ShellWindowController> m_controller;
};

}  // namespace logos::shell
