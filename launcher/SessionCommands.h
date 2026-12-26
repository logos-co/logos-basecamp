#pragma once
// How the launcher writes into a session, and what a command says when it fails.

#include "LinkDelivery.h"
#include "SessionRenewal.h"

#include <filesystem>
#include <functional>
#include <string>

namespace logos::launcher {

struct SessionFiles {
    std::function<bool(const std::filesystem::path&, const Bytes&)> write;   // whole or not at all, for this account alone
    std::function<bool(const std::filesystem::path&)> folder;                // made for this account alone
};

inline std::string saidBy(const ProcessResult& r) {
    std::string s = r.stdErr.empty() ? r.stdOut : r.stdErr;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s.empty() ? "exit status " + std::to_string(r.exitCode) : messageOf(s);
}

}  // namespace logos::launcher
