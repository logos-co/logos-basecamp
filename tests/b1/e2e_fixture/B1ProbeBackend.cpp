#include "b1_probe_backend.hpp"

#include <mutex>
#include <string>

namespace {

class B1ProbeBackend final : public logos::module::B1ProbeBackendBase {
public:
    explicit B1ProbeBackend(const logos::sdk::ModuleInit&) {}

    void destroy() noexcept override {}

    logos::sdk::Result<::b1_probe_backend::Ping_response> ping(
        logos::sdk::Invocation&, const ::b1_probe_backend::Ping_request& req) override {
        std::lock_guard<std::mutex> lock(m_mu);
        ++m_pingCount;
        m_lastEcho = req.echo;
        ::b1_probe_backend::Ping_response out;
        out.reply = "pong:" + req.echo;
        return out;
    }

    logos::sdk::Result<::b1_probe_backend::Stats_response> stats(
        logos::sdk::Invocation&, const ::b1_probe_backend::Stats_request&) override {
        std::lock_guard<std::mutex> lock(m_mu);
        ::b1_probe_backend::Stats_response out;
        out.pings = m_pingCount;
        out.last_echo = m_lastEcho;
        return out;
    }

private:
    std::mutex m_mu;
    std::uint32_t m_pingCount = 0;
    std::string m_lastEcho;
};

}  // namespace

namespace logos {
namespace module LOGOS_SDK_HIDDEN {

logos::sdk::Result<std::unique_ptr<B1ProbeBackendBase>> create_b1_probe_backend(
    const logos::sdk::ModuleInit& init) {
    return std::unique_ptr<B1ProbeBackendBase>(new B1ProbeBackend(init));
}

}  // namespace module
}  // namespace logos
