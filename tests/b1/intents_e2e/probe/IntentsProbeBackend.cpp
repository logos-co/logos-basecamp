#include "intents_probe_backend.hpp"

#include "consent_prompt_client.hpp"
#include "intents_module_client.hpp"

#include <logos/sdk/cbor.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using logos::sdk::cbor::Value;
using Consent = logos::client::ConsentPromptClient;
using Intents = logos::client::IntentsModuleClient;
using Roots = std::vector<std::array<std::uint8_t, 32>>;

const std::map<std::string, std::array<std::uint8_t, 32>>& methodRoots() {
    static const std::map<std::string, std::array<std::uint8_t, 32>> roots{
        {"invoke_intent", Intents::method_root_invoke_intent},
        {"confirm_install", Intents::method_root_confirm_install},
        {"register_handler", Intents::method_root_register_handler},
        {"register_presenter", Intents::method_root_register_presenter},
        {"prompt_secret", Consent::method_root_prompt_secret},
    };
    return roots;
}

Value paramsFor(const std::string& method, const std::string& intent) {
    if (method == "invoke_intent") return Value::map({{Value::text("intent"), Value::text(intent)}});
    if (method == "confirm_install") {
        return Value::map({{Value::text("version"), Value::text("1.0.0")},
                           {Value::text("signer_kid"), Value::text("anyone")},
                           {Value::text("package_name"), Value::text("openmetrics-ui")}});
    }
    if (method == "prompt_secret") {
        return Value::map({{Value::text("message"), Value::text("A secret for the test")},
                           {Value::text("purpose"), Value::text("unlock")}});
    }
    if (method == "register_handler") {
        return Value::map({{Value::text("uses"), Value::array({Value::text(intent)})},
                           {Value::text("provides"), Value::array({})},
                           {Value::text("module_name"), Value::text("intents_probe_backend")},
                           {Value::text("display_name"), Value::text("Intents Probe")}});
    }
    return Value::map({{Value::text("display_name"), Value::text("Intents Probe")}});
}

std::string printable(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    for (std::uint8_t b : bytes) out += (b >= 0x20 && b < 0x7f) ? static_cast<char>(b) : ' ';
    return out;
}

std::string wordsOf(const logos::sdk::Failure& f) {
    return std::string(logos::sdk::name(f.code)) + (f.message ? ": " + *f.message : std::string());
}

class IntentsProbeBackend final : public logos::module::IntentsProbeBackendBase {
public:
    explicit IntentsProbeBackend(const logos::sdk::ModuleInit& init)
        : m_services(init.services), m_routes(logos::sdk::RouteSet::create(init.services)) {}

    void destroy() noexcept override {
        if (m_asker.joinable()) m_asker.join();
        m_routes.close();
    }

    logos::sdk::Result<::intents_probe_backend::Ask_response> ask(
        logos::sdk::Invocation&, const ::intents_probe_backend::Ask_request& req) override {
        std::lock_guard<std::mutex> lock(m_mu);
        if (isBusy()) return logos::sdk::unexpected(busy());
        if (m_asker.joinable()) m_asker.join();
        ++m_number;
        m_done = false;
        m_stage.clear();
        m_text.clear();
        m_asker = std::thread([this, method = req.method, intent = req.intent.value_or(std::string())] {
            askOnce(method, intent);
        });
        ::intents_probe_backend::Ask_response out;
        out.number = m_number;
        return out;
    }

    logos::sdk::Result<::intents_probe_backend::Answer_response> answer(
        logos::sdk::Invocation&, const ::intents_probe_backend::Answer_request&) override {
        std::lock_guard<std::mutex> lock(m_mu);
        ::intents_probe_backend::Answer_response out;
        out.number = m_number;
        out.done = m_done;
        out.stage = m_stage;
        out.text = m_text;
        return out;
    }

    logos::sdk::Result<::intents_probe_backend::Ask_for_file_response> ask_for_file(
        logos::sdk::Invocation&, const ::intents_probe_backend::Ask_for_file_request&) override {
        ::intents_probe_backend::File_wanted_event wanted;
        {
            std::lock_guard<std::mutex> lock(m_mu);
            if (isBusy()) return logos::sdk::unexpected(busy());
            wanted.number = ++m_number;
            m_done = false;
            m_stage = "file";
            m_text.clear();
        }
        if (auto told = m_services.publish("intents_probe_backend.file_wanted_event", wanted); !told) {
            return logos::sdk::unexpected(told.error());
        }
        ::intents_probe_backend::Ask_for_file_response out;
        out.number = wanted.number;
        return out;
    }

    logos::sdk::Result<::intents_probe_backend::File_answered_response> file_answered(
        logos::sdk::Invocation&, const ::intents_probe_backend::File_answered_request& req) override {
        std::lock_guard<std::mutex> lock(m_mu);
        ::intents_probe_backend::File_answered_response out;
        out.counted = m_stage == "file" && !m_done && req.number == m_number;
        if (out.counted) {
            m_text = req.outcome;
            m_done = true;
        }
        return out;
    }

#ifdef INTENTS_PROBE_MORE
    logos::sdk::Result<::intents_probe_backend::More_response> more(
        logos::sdk::Invocation&, const ::intents_probe_backend::More_request&) override {
        return ::intents_probe_backend::More_response{};
    }
#endif

private:
    bool isBusy() const { return m_number != 0 && !m_done && m_stage != "file"; }

    static logos::sdk::Failure busy() { return {logos::sdk::ErrorCode::NotReady, "one question at a time"}; }

    void askOnce(const std::string& method, const std::string& intent) {
        const auto root = methodRoots().find(method);
        if (root == methodRoots().end()) return settle("", "the probe has no such method");
        logos::sdk::RouteRequest req = method == "prompt_secret" ? Consent::route_request() : Intents::route_request();
        req.access.methods = Roots{root->second};
        req.access.publish_events = Roots{};
        req.access.subscribe_events = Roots{};
        auto opened = m_routes.open_route(req);
        if (!opened) return settle("route", wordsOf(opened.error()));
        if (opened->routes.empty()) return settle("route", "no provider");
        auto& route = opened->routes.front().route;
        if (!route) return settle("route", wordsOf(route.error()));
        const auto answered = route->call_raw(method, logos::sdk::cbor::encode(paramsFor(method, intent)));
        if (!answered) return settle("call", wordsOf(answered.error()));
        settle("answer", printable(*answered));
    }

    void settle(std::string stage, const std::string& text) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_stage = std::move(stage);
        m_text = text.substr(0, 512);
        m_done = true;
    }

    logos::sdk::Services m_services;
    logos::sdk::RouteSet m_routes;
    std::thread m_asker;
    std::mutex m_mu;
    std::uint32_t m_number = 0;
    bool m_done = false;
    std::string m_stage;
    std::string m_text;
};

}  // namespace

namespace logos {
namespace module LOGOS_SDK_HIDDEN {

logos::sdk::Result<std::unique_ptr<IntentsProbeBackendBase>> create_intents_probe_backend(
    const logos::sdk::ModuleInit& init) {
    return std::unique_ptr<IntentsProbeBackendBase>(new IntentsProbeBackend(init));
}

}  // namespace module
}  // namespace logos
