// launcher/main.cpp: Lightweight, zero-Qt `LogosBasecamp` launcher (`G1260`, `G1263`, `B1-C1`, `B1-C3`, `B1-C5`).
//
// Responsibilities:
//   1. Resolve companion bundle files relative to our own binary (`logosd`, `logosctl`,
//      `logos-module-host`, `lcn-qt-host`, `lcn-qt-view-host`, `libbasecamp_shell.{so,dylib}`,
//      `share/logos-basecamp/shell-digest.json`, `share/logos-basecamp/contracts/*`).
//   2. Verify `libbasecamp_shell.{so,dylib}` BLAKE3-256 digest matches `shell-digest.json` (fail-closed).
//   3. In Managed mode, initialize `<session_dir>` (owner-only 0700) and start `logosd` if not already
//      running: by itself and not by `logosctl daemon start`, so that it knows the logosd it began
//      (`OwnDaemon`), and that one keeps an AppImage's mount. With `dc.ui_views` omitted, instance `"shell"`,
//      explicit `package_manager.readers`, and explicit `"shell"` / `lcn_call` CA rules.
//   4. Wait for `"shell"` window readiness (`wait_window`), deliver any cold-start `basecamp://` link
//      strictly over stdin (`logosctl call ... open_link url=@-`, NEVER `argv`), and exit 0 immediately!

#include "AtException.h"
#include "DaemonConfigBuilder.h"
#include "FileLock.h"
#include "Json.h"
#include "LinkDelivery.h"
#include "OwnDaemon.h"
#include "OwnFolder.h"
#if defined(_WIN32)
#include "InFront.h"
#include "OwnPlace.h"
#include "lcn/DaemonCtlClient.h"
#endif
#include "lcn/AppsComeBack.h"
#include "lcn/HiddenWindow.h"
#include "Progress.h"
#include "RenewSession.h"
#include "SessionCommands.h"
#include "StartupNotice.h"
#include "StillStarting.h"
#include "SystemText.h"

#include <lcn/stubcheck.h>
#include <lcn/viewstub.h>

extern "C" {
struct alignas(64) lcn_blake3_hasher_storage {
    unsigned char opaque[2048];
};
void blake3_hasher_init(lcn_blake3_hasher_storage* self);
void blake3_hasher_update(lcn_blake3_hasher_storage* self, const void* input, std::size_t input_len);
void blake3_hasher_finalize(const lcn_blake3_hasher_storage* self, std::uint8_t* out, std::size_t out_len);
}

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <random>
#include <set>
#include <thread>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(__APPLE__)
#include "macos_launcher.h"
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace {

#if defined(_WIN32)
using logos::launcher::utf8ToWide;
using logos::launcher::wideToUtf8;

using logos::launcher::OwnAccessList;

unsigned long currentPid() {
    return static_cast<unsigned long>(::GetCurrentProcessId());
}
#else
unsigned long currentPid() {
    return static_cast<unsigned long>(::getpid());
}
#endif

std::optional<std::string> selfExecutablePath() {
#if defined(__linux__)
    std::vector<char> buf(4096);
    const ssize_t n = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (n <= 0) return std::nullopt;
    buf[static_cast<std::size_t>(n)] = '\0';
    return std::string(buf.data());
#elif defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);
    std::vector<char> buf(sz + 1);
    if (_NSGetExecutablePath(buf.data(), &sz) != 0) return std::nullopt;
    return fs::canonical(buf.data()).string();
#elif defined(_WIN32)
    std::wstring buf(4096, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return std::nullopt;
        if (n < buf.size() - 1) {
            buf.resize(n);
            return wideToUtf8(buf);
        }
        if (buf.size() >= 32768) return std::nullopt;
        buf.resize(buf.size() * 2, L'\0');
    }
#else
    return std::nullopt;
#endif
}

std::optional<std::vector<std::uint8_t>> readFileBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>());
}

std::optional<std::string> readFileText(const fs::path& p) {
    std::ifstream in(p);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string generateUuidV4();

std::string fault;   // why the last folder is not used or the last file not written; logFailure tells it, once

// After a step that went on without a file that it could not write.
void forgetWriteFault() { fault.clear(); }

// [B1A-R6, WS6-4] Atomic owner-only file write:
//   - POSIX: O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC + fsync + rename.
//   - Windows: CreateFileW(CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT) + self-only DACL + FlushFileBuffers + MoveFileExW.
bool writeFileAtomic(const fs::path& p, const std::vector<std::uint8_t>& bytes, unsigned int mode) {
    const fs::path tmp = p.string() + ".tmp." + std::to_string(currentPid()) + "." + generateUuidV4().substr(0, 8);
#if defined(_WIN32)
    (void)mode;
    fault.clear();
    OwnAccessList sec;
    const std::wstring tmpW = utf8ToWide(tmp.string());
    const std::wstring dstW = utf8ToWide(p.string());
    HANDLE h = INVALID_HANDLE_VALUE;
    const auto failed = [&](const std::string& why) {
        if (h != INVALID_HANDLE_VALUE) ::CloseHandle(h);
        ::DeleteFileW(tmpW.c_str());
        fault = p.string() + " could not be written: " + why;
        return false;
    };
    const auto lastError = [] { return "Windows error " + std::to_string(::GetLastError()); };
    if (!sec.valid) return failed("Windows does not say which account this is");
    h = ::CreateFileW(tmpW.c_str(), GENERIC_WRITE, 0, &sec.sa, CREATE_NEW,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return failed(lastError());
    std::size_t off = 0;
    while (off < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - off, 1u << 20));
        DWORD wrote = 0;
        if (!::WriteFile(h, bytes.data() + off, chunk, &wrote, nullptr) || wrote == 0) return failed(lastError());
        off += static_cast<std::size_t>(wrote);
    }
    if (!::FlushFileBuffers(h)) return failed(lastError());
    if (!::CloseHandle(std::exchange(h, INVALID_HANDLE_VALUE))) return failed(lastError());
    // The former file cannot be replaced while a program has it open and does not share that: a virus scanner or an
    // indexer, for a moment. Any other error ends it at once.
    const ULONGLONG until = ::GetTickCount64() + 2000u;
    while (!::MoveFileExW(tmpW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = ::GetLastError();
        const bool held = error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED;
        if (held && ::GetTickCount64() < until) {
            ::Sleep(50);
            continue;
        }
        ::DeleteFileW(tmpW.c_str());
        fault = p.string() + " could not be replaced: " +
                     (held ? "another program has it open, or this account may not (Windows error " : "Windows error ") +
                     std::to_string(error) + (held ? ")" : "");
        return false;
    }
    return true;
#else
    fault.clear();
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, static_cast<mode_t>(mode));
    const auto failed = [&](int why) {
        if (fd >= 0) ::close(fd);
        ::unlink(tmp.c_str());
        fault = p.string() + " could not be written: " + std::strerror(why);
        return false;
    };
    if (fd < 0) return failed(errno);
    std::size_t off = 0;
    while (off < bytes.size()) {
        const ssize_t n = ::write(fd, bytes.data() + off, bytes.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return failed(errno);
        }
        off += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0) return failed(errno);
    if (::close(std::exchange(fd, -1)) != 0) return failed(errno);
    std::error_code ec;
    fs::rename(tmp, p, ec);
    if (ec) return failed(ec.value());
    return true;
#endif
}

std::optional<std::array<std::uint8_t, 32>> parseHex32(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    s = s.substr(start);
    if (s.size() != 64) return std::nullopt;
    std::array<std::uint8_t, 32> out{};
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (std::size_t i = 0; i < 32; ++i) {
        const int hi = hexVal(s[2 * i]);
        const int lo = hexVal(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

std::string toHex32(const std::array<std::uint8_t, 32>& h) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64, '0');
    for (std::size_t i = 0; i < 32; ++i) {
        out[2 * i] = kHex[(h[i] >> 4) & 0xf];
        out[2 * i + 1] = kHex[h[i] & 0xf];
    }
    return out;
}

std::array<std::uint8_t, 32> blake3Bytes(const std::vector<std::uint8_t>& bytes) {
    lcn_blake3_hasher_storage hasher{};
    blake3_hasher_init(&hasher);
    if (!bytes.empty()) {
        blake3_hasher_update(&hasher, bytes.data(), bytes.size());
    }
    std::array<std::uint8_t, 32> out{};
    blake3_hasher_finalize(&hasher, out.data(), out.size());
    return out;
}

std::string toHexLower(const std::array<std::uint8_t, 32>& h) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (std::uint8_t b : h) {
        out.push_back(kHex[(b >> 4) & 0xfu]);
        out.push_back(kHex[b & 0xfu]);
    }
    return out;
}

std::vector<std::uint8_t> buildEmptyCatalogCbor() {
    using logos::sdk::cbor::Entry;
    using logos::sdk::cbor::Value;
    return logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("entries"), Value::array({})},
        Entry{Value::text("format"), Value::text("logos-core-nim.catalog.v1")},
        Entry{Value::text("sequence"), Value::uint(1u)},
    }));
}

std::optional<std::array<std::uint8_t, 32>> blake3File(const fs::path& p) {
    auto bytes = readFileBytes(p);
    if (!bytes) return std::nullopt;
    return blake3Bytes(*bytes);
}

// Extracts `"key": "<64-hex>"` from a tiny generated JSON file (`shell-digest.json`,
// `basecamp_shell_link_meta.json`, `builtin.json`) without pulling in external JSON libraries.
std::optional<std::string> extractJsonStringField(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return std::nullopt;
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return std::nullopt;
    const std::size_t end = json.find('"', pos + 1);
    if (end == std::string::npos) return std::nullopt;
    return json.substr(pos + 1, end - pos - 1);
}

// What `logosctl --json module list` says of one instance, as JSON again; empty when it is not in the list.
std::string moduleIn(const std::string& list, const std::string& instance) {
    using logos::sdk::cbor::Kind;
    const auto said = logos::launcher::Json(list).whole();
    const auto* result = said ? said->find("result") : nullptr;
    const auto* modules = result ? result->find("modules") : nullptr;
    if (!modules || !modules->is(Kind::Array)) return {};
    for (const auto& m : modules->items())
        if (const auto* name = m.find("instance"); name && name->is(Kind::Text) && name->text_view() == instance)
            return logos::launcher::toJson(m);
    return {};
}

struct ParsedLcnbdContract {
    std::array<std::uint8_t, 32> root{};
    std::map<std::string, std::array<std::uint8_t, 32>> methods;
    std::map<std::string, std::array<std::uint8_t, 32>> events;
};

// Decodes a `.lcnbd` binding description and extracts the `"primary"` (or `"interface"` fallback)
// document's 32-byte contract root plus bare method & event subtree roots (never hand-typed!).
// The contracts of a module, by its description: its own, and the interfaces that it implements. logosd keeps no provider record
// for a module that declares none, and no route goes to it.
struct DeclaredContracts {
    std::array<std::uint8_t, 32> primary{};
    std::vector<std::array<std::uint8_t, 32>> interfaces;
};

std::optional<DeclaredContracts> declaredContracts(const fs::path& lcnbdPath) {
    const auto bytes = readFileBytes(lcnbdPath);
    if (!bytes) return std::nullopt;
    const auto description = logos::sdk::cbor::decode(*bytes);
    const auto* docs = description && description->is(logos::sdk::cbor::Kind::Map) ? description->find("documents") : nullptr;
    if (!docs || !docs->is(logos::sdk::cbor::Kind::Array)) return std::nullopt;
    DeclaredContracts out;
    bool primary = false;
    for (const auto& doc : docs->items()) {
        if (!doc.is(logos::sdk::cbor::Kind::Map)) continue;
        const auto* place = doc.find("place");
        const auto* root = doc.find("root");
        if (!place || !place->is(logos::sdk::cbor::Kind::Text) || !root || !root->is(logos::sdk::cbor::Kind::Bytes) ||
            root->data().size() != 32) {
            continue;
        }
        std::array<std::uint8_t, 32> r{};
        std::memcpy(r.data(), root->data().data(), 32);
        if (place->text_view() == "primary") {
            out.primary = r;
            primary = true;
        } else if (place->text_view() == "interface") {
            out.interfaces.push_back(r);
        }
    }
    if (!primary || out.interfaces.empty()) return std::nullopt;
    return out;
}

std::optional<ParsedLcnbdContract> parseLcnbdContract(const fs::path& lcnbdPath) {
    auto bytes = readFileBytes(lcnbdPath);
    if (!bytes) return std::nullopt;
    auto descVal = logos::sdk::cbor::decode(*bytes);
    if (!descVal || !descVal->is(logos::sdk::cbor::Kind::Map)) return std::nullopt;
    const auto* docs = descVal->find("documents");
    if (!docs || !docs->is(logos::sdk::cbor::Kind::Array)) return std::nullopt;

    const logos::sdk::cbor::Value* targetDoc = nullptr;
    for (const auto& doc : docs->items()) {
        if (!doc.is(logos::sdk::cbor::Kind::Map)) continue;
        const auto* place = doc.find("place");
        if (!place || !place->is(logos::sdk::cbor::Kind::Text)) continue;
        if (place->text_view() == "primary") {
            targetDoc = &doc;
            break;
        }
        if (!targetDoc && place->text_view() == "interface") {
            targetDoc = &doc;
        }
    }
    if (!targetDoc) return std::nullopt;

    const auto* rootV = targetDoc->find("root");
    const auto* nsV = targetDoc->find("namespace");
    const auto* declsV = targetDoc->find("declarations");
    if (!rootV || !rootV->is(logos::sdk::cbor::Kind::Bytes) || rootV->data().size() != 32 ||
        !nsV || !nsV->is(logos::sdk::cbor::Kind::Text) ||
        !declsV || !declsV->is(logos::sdk::cbor::Kind::Array)) {
        return std::nullopt;
    }

    ParsedLcnbdContract out;
    std::memcpy(out.root.data(), rootV->data().data(), 32);
    const std::string nsPrefix = std::string(nsV->text_view()) + ".";
    for (const auto& d : declsV->items()) {
        if (!d.is(logos::sdk::cbor::Kind::Map)) continue;
        const auto* kindV = d.find("kind");
        const auto* nameV = d.find("name");
        const auto* subV = d.find("subtree");
        if (!kindV || !kindV->is(logos::sdk::cbor::Kind::Text) ||
            !nameV || !nameV->is(logos::sdk::cbor::Kind::Text) ||
            !subV || !subV->is(logos::sdk::cbor::Kind::Bytes) ||
            subV->data().size() != 32) {
            continue;
        }
        const std::string full(nameV->text_view());
        if (full.rfind(nsPrefix, 0) != 0) continue;
        const std::string bare = full.substr(nsPrefix.size());
        std::array<std::uint8_t, 32> sr{};
        std::memcpy(sr.data(), subV->data().data(), 32);
        if (kindV->text_view() == "method") {
            out.methods[bare] = sr;
        } else if (kindV->text_view() == "event") {
            out.events[bare] = sr;
        }
    }
    return out;
}

std::string generateUuidV4() {
    std::array<std::uint8_t, 16> b{};
#if defined(_WIN32)
    if (::BCryptGenRandom(nullptr, b.data(), static_cast<ULONG>(b.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        std::random_device rd;
        for (auto& x : b) x = static_cast<std::uint8_t>(rd() & 0xffu);
    }
#else
    std::random_device rd;
    for (auto& x : b) x = static_cast<std::uint8_t>(rd() & 0xffu);
#endif
    b[6] = static_cast<std::uint8_t>((b[6] & 0x0fu) | 0x40u);
    b[8] = static_cast<std::uint8_t>((b[8] & 0x3fu) | 0x80u);
    char buf[37];
    std::snprintf(buf, sizeof(buf),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                  b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return std::string(buf);
}

bool ensureDir0700(const fs::path& dir) {
    fault = logos::launcher::ownFolder(dir);
    return fault.empty();
}

std::string envOr(const char* name, const std::string& fallback) {
    const auto v = logos::launcher::environmentVariable(name);
    return v && !v->empty() ? *v : fallback;
}

// What a start did, for the person: in the terminal and in the session's logs.
void logLines(const fs::path& logsDir, const std::vector<std::string>& lines) {
    if (lines.empty()) return;
    std::ofstream out;
    if (logos::launcher::ownFolder(logsDir).empty()) out.open(logsDir / "launcher.log", std::ios::app);
    char when[32] = "";
    const std::time_t now = std::time(nullptr);
    if (const std::tm* utc = std::gmtime(&now)) std::strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ ", utc);
    for (const std::string& line : lines) {
        std::cerr << "LogosBasecamp: " << line << "\n";
        out << when << line << "\n";
    }
}

// logosd-starting-<number>.log, which a start leaves behind when it is killed.
void removeStartLogs(const fs::path& logsDir) {
    std::error_code ec;
    std::vector<fs::path> old;
    for (fs::directory_iterator it(logsDir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind("logosd-starting-", 0) == 0) old.push_back(it->path());
    }
    for (const fs::path& p : old) fs::remove(p, ec);
}

// What the person is told in a window at the end: see main().
logos::launcher::Notice notice;

void logFailure(const fs::path& sessionDir, std::string msg, bool allowGuiAlert = true,
                const char* title = "Logos Basecamp could not start") {
    if (!fault.empty()) msg += "\n" + fault;
    fault.clear();
    std::cerr << "LogosBasecamp: " << msg << "\n";
    // Only into a session that is one: a directory with nothing but a log could not become one any more.
    std::error_code ec;
    if (!sessionDir.empty() && fs::exists(sessionDir / "state" / "store" / "runtime-state.cbor", ec)) {
        std::ofstream out;
        if (logos::launcher::ownFolder(sessionDir / "logs").empty()) out.open(sessionDir / "logs" / "launcher-error.log", std::ios::app);
        if (out.is_open()) out << msg << "\n";
    }
    if (allowGuiAlert) notice = {title, msg};
}

// The session of this start, as soon as it is known, and the log of the logosd that an exception ended.
std::string startedSession;
std::string endedDaemonsLog;

// An exception that nothing took: a start never ends without a word. Into a log only where the folder for logs is there: that
// is a session, as above, and it needs no look at the store, which may be what cannot be read.
void tellUnexpected(const std::string& what) {
    const std::string msg = "an unexpected error ended the start: " + what +
                            (endedDaemonsLog.empty() ? "" : "\nlogosd's log: " + endedDaemonsLog);
    const fs::path logsDir = fs::path(startedSession) / "logs";
    std::error_code ec;
    if (!startedSession.empty() && fs::is_directory(logsDir, ec)) logLines(logsDir, {msg});
    else std::cerr << "LogosBasecamp: " << msg << "\n";
    notice = {"Logos Basecamp could not start", msg};
}

const char* packageVersion() {
#ifdef BASECAMP_VERSION
    if (*BASECAMP_VERSION != '\0') return BASECAMP_VERSION;
#endif
    return "a development build";
}

void printUsage() {
    std::cout
        << "Usage: LogosBasecamp [options] [basecamp://...]\n"
        << "Options:\n"
        << "  --session-dir <dir>         logosd session directory\n"
        << "  --user-dir <dir>            Basecamp user data directory\n"
        << "  --node-mode, --mode <managed|external|remote>\n"
        << "  --remote-endpoint <addr>    Remote node endpoint (remote mode)\n"
        << "  --remote-node-name <name>   Remote node name (remote mode)\n"
        << "  --remote-runtime-id <id>    Remote runtime UUID (remote mode)\n"
        << "  --development-trust, --dev-trust  Initialize trust.cbor with development=true\n"
        << "  --uri <basecamp://...>      Deliver a basecamp:// link\n"
        << "  --new-instance              Start an isolated instance session\n"
        << "  --intents-attention <mode>  bundled | interactive | immediate\n"
        << "  --width <px>                Initial shell window width\n"
        << "  --height <px>               Initial shell window height\n"
        << "  --timeout-ms <ms>           How long a start waits while nothing gets on (default 180000)\n"
        << "  --no-wait-window            Skip wait_window RPC after daemon ready\n"
        << "  --start-fresh <module>      Give up the former state of this built-in part, when an update cannot find it\n"
        << "  --config-only               Write daemon-config.cbor & trust.cbor and exit 0\n"
        << "  --help, -h                  Show this help\n";
}

constexpr const char* kSessionInUse = "the session is in use, and what uses it neither answers nor ends";

// The log's last line, for a message.
std::string lastLine(const fs::path& log) {
    std::ifstream in(log);
    std::string line, last;
    while (std::getline(in, line)) {
        line.erase(std::remove_if(line.begin(), line.end(),
                                  [](unsigned char c) { return c < 0x20u || c == 0x7fu; }),
                   line.end());
        if (!line.empty()) last = line.substr(0, 400);
    }
    return last;
}

}  // namespace

static int startBasecamp(const std::vector<std::string>& args) {
    const auto clicked = std::chrono::steady_clock::now();
#if !defined(_WIN32)
    std::signal(SIGCHLD, SIG_DFL);   // ignored, as some programs leave it: no command's end could be read
#endif
#if defined(_WIN32)
    const std::string localAppData = envOr("LOCALAPPDATA", envOr("USERPROFILE", envOr("TEMP", "C:\\Temp")));
    const std::string stateBase = localAppData + "\\lcn-bc";
    std::string sessionDir = stateBase + "\\s";
    std::string userDir = localAppData + "\\LogosBasecamp";
#else
    const std::string home = envOr("HOME", "/tmp");
    const std::string xdgState = envOr("XDG_STATE_HOME", home + "/.local/state");
    const std::string xdgData = envOr("XDG_DATA_HOME", home + "/.local/share");

    const std::string stateBase = xdgState + "/logos-basecamp";
    std::string sessionDir = stateBase + "/session";
    std::string userDir = xdgData + "/logos-basecamp";
#endif
    bool sessionDirExplicit = false;
    bool userDirExplicit = false;
    std::string nodeMode = "managed";
    std::optional<std::string> remoteEndpoint;
    std::optional<std::string> remoteNodeName;
    std::optional<std::string> remoteRuntimeId;
    std::optional<std::string> intentsAttention;
    std::optional<std::uint32_t> windowWidth;
    std::optional<std::uint32_t> windowHeight;
    bool devTrust = false;
    bool newInstance = false;
    bool noWaitWindow = false;
    bool configOnly = false;
    std::uint32_t timeoutMs = logos::launcher::kLongestStepMs;
    std::vector<std::string> links;
    std::set<std::string> startFresh;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string arg = args[i];
        auto needNext = [&](const char* flag) -> std::string {
            if (i + 1 >= args.size()) {
                std::cerr << "LogosBasecamp: missing value for " << flag << "\n";
                std::_Exit(2);   // not the main thread, on macOS
            }
            return args[++i];
        };
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else if (arg == "--session-dir") {
            sessionDir = needNext("--session-dir");
            sessionDirExplicit = true;
        } else if (arg == "--user-dir") {
            userDir = needNext("--user-dir");
            userDirExplicit = true;
        } else if (arg == "--mode" || arg == "--node-mode") {
            nodeMode = needNext(arg.c_str());
        } else if (arg == "--remote-endpoint") {
            remoteEndpoint = needNext("--remote-endpoint");
        } else if (arg == "--remote-node-name") {
            remoteNodeName = needNext("--remote-node-name");
        } else if (arg == "--remote-runtime-id") {
            remoteRuntimeId = needNext("--remote-runtime-id");
        } else if (arg == "--dev-trust" || arg == "--development-trust") {
            devTrust = true;
        } else if (arg == "--new-instance") {
            newInstance = true;
        } else if (arg == "--uri") {
            links = {needNext("--uri")};
        } else if (arg == "--intents-attention") {
            const std::string mode = needNext("--intents-attention");
            if (mode != "bundled" && mode != "interactive" && mode != "immediate") {
                std::cerr << "LogosBasecamp: --intents-attention must be bundled, interactive, or immediate\n";
                return 2;
            }
            intentsAttention = mode;
        } else if (arg == "--width") {
            windowWidth = static_cast<std::uint32_t>(std::strtoul(needNext("--width").c_str(), nullptr, 10));
        } else if (arg == "--height") {
            windowHeight = static_cast<std::uint32_t>(std::strtoul(needNext("--height").c_str(), nullptr, 10));
        } else if (arg == "--no-wait-window") {
            noWaitWindow = true;
        } else if (arg == "--start-fresh") {
            startFresh.insert(needNext("--start-fresh"));
        } else if (arg == "--config-only") {
            configOnly = true;
        } else if (arg == "--timeout-ms") {
            timeoutMs = static_cast<std::uint32_t>(std::strtoul(needNext("--timeout-ms").c_str(), nullptr, 10));
        } else if (arg.rfind("-psn_", 0) == 0) {
            // macOS LaunchServices passes `-psn_0_...` when launched from Finder/Dock.
            continue;
        } else if (arg.rfind("basecamp://", 0) == 0) {
            links = {arg};
        } else if (!arg.empty() && arg[0] != '-') {
            links = {arg};
        } else {
            std::cerr << "LogosBasecamp: unknown option: " << arg << "\n";
            return 2;
        }
    }

#if defined(__APPLE__)
    // [B1-B, G1269] The link that a person opened comes as an event, right after the start. Others can come while it waits.
    if (links.empty() && !configOnly) links = logos::launcher::takeMacLinks(150);
#endif

    if (!sessionDirExplicit && userDirExplicit) {
        sessionDir = (fs::path(userDir) / "session").string();
    } else if (!sessionDirExplicit && newInstance) {
        sessionDir = (fs::path(stateBase) / ("session-" + std::to_string(currentPid()))).string();
    }

    if (nodeMode != "managed" && nodeMode != "external" && nodeMode != "remote") {
        std::cerr << "LogosBasecamp: --node-mode must be managed, external, or remote\n";
        return 2;
    }

    startedSession = sessionDir;
    const auto exeOpt = selfExecutablePath();
    if (!exeOpt) {
        logFailure(sessionDir, "unable to determine LogosBasecamp executable path");
        return 1;
    }
    const fs::path binDir = fs::path(*exeOpt).parent_path();
    const fs::path prefix = binDir.parent_path();

#if defined(_WIN32)
    constexpr const char* kExeExt = ".exe";
#else
    constexpr const char* kExeExt = "";
#endif
    const fs::path logosdPath = binDir / (std::string("logosd") + kExeExt);
    const fs::path logosctlPath = binDir / (std::string("logosctl") + kExeExt);
    // [B1A-R2] Prefer canonical `libexec/logos-core/logos-module-host` matching `nix/app.nix`;
    // fall back to `bin/logos-module-host` only if absent.
    fs::path moduleHostPath = prefix / "libexec" / "logos-core" / (std::string("logos-module-host") + kExeExt);
    if (!fs::exists(moduleHostPath) && fs::exists(binDir / (std::string("logos-module-host") + kExeExt))) {
        moduleHostPath = binDir / (std::string("logos-module-host") + kExeExt);
    }
    const fs::path qtHostPath = binDir / (std::string("lcn-qt-host") + kExeExt);
    const fs::path qtViewHostPath = binDir / (std::string("lcn-qt-view-host") + kExeExt);

#if defined(_WIN32)
    fs::path shellLibPath = prefix / "lib" / "logos-core" / "libbasecamp_shell.dll";
    if (!fs::exists(shellLibPath) && fs::exists(prefix / "lib" / "logos-core" / "basecamp_shell.dll")) {
        shellLibPath = prefix / "lib" / "logos-core" / "basecamp_shell.dll";
    }
#elif defined(__APPLE__)
    const fs::path shellLibPath = prefix / "lib" / "logos-core" / "libbasecamp_shell.dylib";
#else
    const fs::path shellLibPath = prefix / "lib" / "logos-core" / "libbasecamp_shell.so";
#endif

    // [B1B-R3a] Inside macOS `.app`, non-code data lives under `Contents/Resources/share/` so
    // `codesign --strict` (TN2206) seals it cleanly; Linux & dev builds use `<prefix>/share/`.
    auto resolveShareRoot = [](const fs::path& basePrefix) -> fs::path {
        std::error_code ec;
        const fs::path resShare = basePrefix / "Resources" / "share";
        if (fs::is_directory(resShare, ec)) return resShare;
        return basePrefix / "share";
    };
    const fs::path shareRoot = resolveShareRoot(prefix);
    const fs::path shareDir = shareRoot / "logos-basecamp";
    const fs::path contractsDir = shareDir / "contracts";

#if defined(__APPLE__)
    // Inside `LogosBasecamp.app/Contents/MacOS/LogosBasecamp`, `shell-digest.json` lives in
    // `Contents/Resources/shell-digest.json` (sealed by sign-hash-write-sign `[G1270]`),
    // falling back to `share/logos-basecamp/shell-digest.json` for non-bundle dev builds.
    fs::path shellDigestPath = prefix / "Resources" / "shell-digest.json";
    if (!fs::exists(shellDigestPath)) {
        shellDigestPath = shareDir / "shell-digest.json";
    }
#else
    const fs::path shellDigestPath = shareDir / "shell-digest.json";
#endif

    // Fail-closed verification of companion metadata & shell binary hash.
    auto checkFile = [&](const fs::path& p, const char* label) -> bool {
        if (!fs::exists(p)) {
            logFailure(sessionDir, std::string("missing companion ") + label + ": " + p.string(), !configOnly);
            return false;
        }
        return true;
    };

    if (!checkFile(logosctlPath, "logosctl") ||
        !checkFile(moduleHostPath, "logos-module-host") ||
        !checkFile(qtHostPath, "lcn-qt-host") ||
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
        !checkFile(qtViewHostPath, "lcn-qt-view-host") ||
#endif
        !checkFile(shellLibPath, "libbasecamp_shell") ||
        !checkFile(shellDigestPath, "shell-digest.json") ||
        !checkFile(contractsDir / "basecamp_shell.root", "basecamp_shell.root") ||
        !checkFile(contractsDir / "consent_prompt.root", "consent_prompt.root") ||
        !checkFile(contractsDir / "basecamp_shell.configuration-declaration.cbor", "shell config decl") ||
        !checkFile(contractsDir / "basecamp_shell_link_meta.json", "basecamp_shell_link_meta.json")) {
        return 1;
    }

#if defined(_WIN32)
    // [G1480] logosd runs no program that another account could change, and says so of a program, in the words of its settings.
    // Asked before one of them runs.
    if (nodeMode == "managed") {
        std::vector<std::string> programs;
        for (const fs::path& p : {logosdPath, logosctlPath, moduleHostPath, qtHostPath, binDir / "own-rules-reader.exe"}) programs.push_back(p.string());
        const bool holdsMore = logos::launcher::liesIn(sessionDir, prefix) || logos::launcher::liesIn(userDir, prefix);
        if (const std::string why = logos::launcher::packageFault(prefix, programs, holdsMore); !why.empty()) {
            logFailure(sessionDir, why, !configOnly);
            return 1;
        }
    }
#endif

    const auto digestJson = readFileText(shellDigestPath);
    const auto expectedHex = digestJson ? extractJsonStringField(*digestJson, "digest") : std::nullopt;
    const auto expectedHash = expectedHex ? parseHex32(*expectedHex) : std::nullopt;
    const auto actualHash = blake3File(shellLibPath);
    if (!expectedHash || !actualHash || *expectedHash != *actualHash) {
        logFailure(sessionDir, "shell binary BLAKE3-256 digest mismatch against shell-digest.json", !configOnly);
        return 1;
    }

    const auto primaryRootTxt = readFileText(contractsDir / "basecamp_shell.root");
    const auto consentRootTxt = readFileText(contractsDir / "consent_prompt.root");
    const auto linkMetaTxt = readFileText(contractsDir / "basecamp_shell_link_meta.json");
    const auto configDeclBytes = readFileBytes(contractsDir / "basecamp_shell.configuration-declaration.cbor");

    const auto primaryRoot = primaryRootTxt ? parseHex32(*primaryRootTxt) : std::nullopt;
    const auto consentRoot = consentRootTxt ? parseHex32(*consentRootTxt) : std::nullopt;
    const auto linkRootHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "contract_root") : std::nullopt;
    const auto openLinkHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "open_link") : std::nullopt;
    const auto waitWindowHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "wait_window") : std::nullopt;
    const auto otherVersionHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "other_version_started") : std::nullopt;
    const auto renewedHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "session_renewed") : std::nullopt;
    const auto unmarkedRootHex = linkMetaTxt ? extractJsonStringField(*linkMetaTxt, "unmarked_root") : std::nullopt;

    const auto linkRoot = linkRootHex ? parseHex32(*linkRootHex) : std::nullopt;
    const auto openLinkRoot = openLinkHex ? parseHex32(*openLinkHex) : std::nullopt;
    const auto waitWindowRoot = waitWindowHex ? parseHex32(*waitWindowHex) : std::nullopt;
    const auto otherVersionRoot = otherVersionHex ? parseHex32(*otherVersionHex) : std::nullopt;
    const auto renewedRoot = renewedHex ? parseHex32(*renewedHex) : std::nullopt;

    if (!primaryRoot || !consentRoot || !linkRoot || !openLinkRoot || !waitWindowRoot || !otherVersionRoot ||
        !renewedRoot || !unmarkedRootHex || !configDeclBytes || configDeclBytes->empty()) {
        logFailure(sessionDir, "failed to parse basecamp_shell contract metadata in share/logos-basecamp/contracts/");
        return 1;
    }

    const fs::path sessPath(sessionDir);
    const fs::path runDir = sessPath / "run";
    const fs::path stateDir = sessPath / "state";
    const fs::path pmStateDir = stateDir / "modules" / "pm";
    const fs::path storeStatePath = stateDir / "store" / "runtime-state.cbor";

#if defined(_WIN32)
    // [G1480] The folders above, before anything is made in them. A session in the person's folder has to wait for that one, which
    // may be made anew.
    const bool sessionInside = logos::launcher::liesIn(sessPath, userDir);
    const auto sessionsPlace = [&] {
        const bool byUserDir = userDirExplicit && !sessionDirExplicit;
        return nodeMode != "managed" ? "" : logos::launcher::folderFault(
            {sessPath, "session", byUserDir ? "--user-dir" : "--session-dir", byUserDir ? fs::path(userDir) : sessPath, true});
    };
    const auto datasPlace = [&] { return logos::launcher::folderFault({userDir, "data", "--user-dir", userDir, false}); };
    std::string place = datasPlace();
    if (place.empty() && !sessionInside) place = sessionsPlace();
    if (!place.empty()) {
        logFailure(sessionDir, place, !configOnly);
        return 1;
    }
#endif
    fault = logos::launcher::ownFolder(userDir, !userDirExplicit || logos::launcher::holdsBasecampsData(userDir));
    if (!fault.empty()) {
        logFailure(sessionDir, "failed to create owner-only user directory");
        return 1;
    }
#if defined(_WIN32)
    // Once more, since another account could have made a folder above it in between. Of the session's logosd says it.
    place = datasPlace();
    if (place.empty() && sessionInside) place = sessionsPlace();
    if (!place.empty()) {
        logFailure(sessionDir, place, !configOnly);
        return 1;
    }
    // Of a session that was copied to another place the person is told once, by its top folder: a start looks at others in it too.
    if (nodeMode == "managed" && fs::exists(storeStatePath) && !ensureDir0700(sessPath)) {
        logFailure(sessionDir, "failed to protect session directory " + sessPath.string());
        return 1;
    }
#endif

    const std::string placeholderRtId = generateUuidV4();

    logos::launcher::DaemonConfigSpec spec;
    spec.runtimeInstanceId = placeholderRtId;
    spec.runDir = runDir.string();
    spec.moduleHostPath = moduleHostPath.string();
    spec.qtHostPath = qtHostPath.string();
#if defined(__linux__)
#if defined(LOGOS_LINUX_FORM_B)
    spec.qtViewHostPath.clear();
    spec.isLinux = true;
    spec.isWindows = false;
    spec.useFormBGroup = true;
    spec.disclaimResponsibility = false;
    spec.forwardLdLibraryPathToQtHost = true;
#else
    spec.qtViewHostPath = qtViewHostPath.string();
    spec.isLinux = true;
    spec.isWindows = false;
    spec.useFormBGroup = false;
    spec.disclaimResponsibility = false;
    spec.forwardLdLibraryPathToQtHost = true;
#endif
#elif defined(_WIN32)
    spec.isLinux = false;
    spec.isWindows = true;
    spec.useFormBGroup = true;
    spec.disclaimResponsibility = false;
    spec.forwardLdLibraryPathToQtHost = false;
#else
    spec.isLinux = false;
    spec.isWindows = false;
    spec.useFormBGroup = true;
#if defined(__APPLE__)
    spec.disclaimResponsibility = true;
#else
    spec.disclaimResponsibility = false;
#endif
    spec.forwardLdLibraryPathToQtHost = false;
#endif

    // Resolve companion module shared library (`lib<stem>.{so,dylib}` on POSIX; `<stem>.dll` or
    // `lib<stem>.dll` on Windows, since `logosd-nim` ships `lcn_call.dll` without a `lib` prefix).
#if defined(_WIN32)
    const char* kLibExt = ".dll";
    auto resolveCompanionLib = [&](const std::string& stem) -> fs::path {
        const fs::path bare = prefix / "lib" / "logos-core" / (stem + kLibExt);
        if (fs::exists(bare)) return bare;
        return prefix / "lib" / "logos-core" / ("lib" + stem + kLibExt);
    };
#elif defined(__APPLE__)
    const char* kLibExt = ".dylib";
    auto resolveCompanionLib = [&](const std::string& stem) -> fs::path {
        return prefix / "lib" / "logos-core" / ("lib" + stem + kLibExt);
    };
#else
    const char* kLibExt = ".so";
    auto resolveCompanionLib = [&](const std::string& stem) -> fs::path {
        return prefix / "lib" / "logos-core" / ("lib" + stem + kLibExt);
    };
#endif
    const fs::path cliLibPath = resolveCompanionLib("lcn_call");
    if (fs::exists(cliLibPath)) {
        if (auto h = blake3File(cliLibPath)) {
            spec.cliLibPath = cliLibPath.string();
            spec.cliLibHash = *h;
        }
    }

    // Optional companion `lcn_local_store` + `logos_package_manager` (`B1-C3`, `D1`).
    // Roots are decoded directly from `share/logos-core/lcn_local_store/lcn_local_store.lcnbd`
    // (never hand-typed!).
    const fs::path localStoreDir = stateDir / "local-store";
    const std::vector<std::uint8_t> emptyCatalogCbor = buildEmptyCatalogCbor();
    const std::array<std::uint8_t, 32> emptyCatalogHash = blake3Bytes(emptyCatalogCbor);
    bool wiredLocalStore = false;
    {
        const fs::path lsLib = resolveCompanionLib("lcn_local_store");
        const fs::path pmLib = resolveCompanionLib("logos_package_manager");
        const fs::path lsShare = shareRoot / "logos-core" / "lcn_local_store";
        const fs::path lsDeclPath = lsShare / "configuration-declaration.cbor";
        const fs::path lsDescPath = lsShare / "lcn_local_store.lcnbd";
        if (fs::exists(lsLib) && fs::exists(lsDeclPath) && fs::exists(lsDescPath)) {
            auto lsHash = blake3File(lsLib);
            auto lsDecl = readFileBytes(lsDeclPath);
            auto lsContracts = declaredContracts(lsDescPath);
            if (lsHash && lsDecl && lsContracts) {
                logos::launcher::CompanionModuleSpec ls;
                ls.instance = "local_store";
                ls.module = "lcn_local_store";
                ls.libPath = lsLib.string();
                ls.blake3Hash = *lsHash;
                ls.placement = "process";
                ls.autoStart = true;
                ls.stateAssignment = "local_store";
                ls.primaryContract = lsContracts->primary;
                ls.implements = std::move(lsContracts->interfaces);
                ls.configDeclaration = std::move(*lsDecl);
                ls.provisioned = [root = localStoreDir.string()](const logos::builtin::InstanceNames&) {
                    return logos::sdk::cbor::Value::map({
                        logos::sdk::cbor::Entry{logos::sdk::cbor::Value::text("root"),
                                                logos::sdk::cbor::Value::text(root)},
                    });
                };
                spec.extraModules.push_back(std::move(ls));
                wiredLocalStore = true;

                logos::launcher::PackageManagerSpec pm;
                pm.state = "pm";
                pm.storageName = "local";
                pm.storageInstance = "local_store";
                pm.catalogDigest = emptyCatalogHash;
                pm.allowRuntimePins = true;
                if (fs::exists(pmLib)) {
                    if (auto pmHash = blake3File(pmLib)) {
                        pm.libPath = pmLib.string();
                        pm.libHash = *pmHash;
                    }
                }
                spec.packageManager = std::move(pm);
            }
        }
    }

    // [B1A-R11] Optional companion `https_fetch_module` (`instance: "https_fetch"`):
    // staged in `lib/logos-core/` by `nix/app-b1.nix` and wired into `package_manager.storage`
    // as binding `"https"` so online HTTPS package installs work in cut-over B1-A sessions.
    bool wiredHttpsFetch = false;
    {
        const fs::path hfLib = resolveCompanionLib("logos_https_fetch_module");
        const fs::path hfDeclPath = prefix / "lib" / "logos-core" / "logos_https_fetch_module.configuration-declaration.cbor";
        const fs::path hfDescPath = prefix / "lib" / "logos-core" / "logos_https_fetch_module.lcnbd";
        if (fs::exists(hfLib)) {
            auto hfDecl = fs::exists(hfDeclPath) ? readFileBytes(hfDeclPath) : std::nullopt;
            if (!hfDecl || hfDecl->empty()) {   // the module would fail at its first use, long after the start
                logFailure(sessionDir, "cannot read the configuration declaration of https_fetch_module: " + hfDeclPath.string());
                return 1;
            }
            auto hfContracts = declaredContracts(hfDescPath);
            if (!hfContracts) {   // it would run, and the Package Manager would find nobody to ask
                logFailure(sessionDir, "cannot read the description of https_fetch_module: " + hfDescPath.string());
                return 1;
            }
            if (auto hfHash = blake3File(hfLib)) {
                logos::launcher::CompanionModuleSpec hf;
                hf.instance = "https_fetch";
                hf.module = "https_fetch_module";
                hf.libPath = hfLib.string();
                hf.blake3Hash = *hfHash;
                hf.placement = "process";
                hf.autoStart = true;   // nothing starts it at its first use, and the Package Manager's routes to it are refused till it runs
                hf.stateAssignment = "https_fetch";
                hf.primaryContract = hfContracts->primary;
                hf.implements = std::move(hfContracts->interfaces);
                hf.configDeclaration = std::move(*hfDecl);
                // Every setting has a default. An empty one has to be there all the same.
                hf.provisioned = [](const logos::builtin::InstanceNames&) { return logos::sdk::cbor::Value::map({}); };
                spec.extraModules.push_back(std::move(hf));
                if (spec.packageManager.has_value()) {
                    spec.packageManager->extraStorageBindings.emplace_back("https", "https_fetch");
                }
                wiredHttpsFetch = true;
            }
        }
    }

    // [B2 Wave 3, B2-C4] Discover built-in Q5 system apps (`package_manager_ui`, `app_manager_ui`)
    // staged under `share/logos-basecamp/builtins/<appId>/builtin.json`. Fail closed if any
    // format-1 view stub fails `liblcn_stubcheck` (`NC-B2-1`)!
    std::vector<std::string> builtInConfirmRequesters;
    std::vector<std::string> builtInPmReaders;
    bool hasBuiltInAppManager = false;
    // The view libraries that the package does not have. The signed macOS app has none: their bytes are fixed by module, format
    // and system, so they cannot have our certificate's signature, and Apple refuses an app with a library that has not. The
    // launcher makes them, each under its digest, so that a path that a running logosd names never changes its content.
    struct MadeView {
        std::string module;
        std::array<std::uint8_t, 32> digest;
        fs::path file;
    };
    std::vector<MadeView> madeViews;
    {
        const fs::path builtinsDir = shareDir / "builtins";
        const fs::path qtViewDeclPath = contractsDir / "qt_view_config.configuration-declaration.cbor";
        const auto qtViewDeclBytes = fs::exists(qtViewDeclPath) ? readFileBytes(qtViewDeclPath) : std::nullopt;
        if (fs::is_directory(builtinsDir) && qtViewDeclBytes && !qtViewDeclBytes->empty()) {
            std::vector<fs::path> entries;
            for (const auto& de : fs::directory_iterator(builtinsDir)) {
                if (de.is_directory()) entries.push_back(de.path());
            }
            std::sort(entries.begin(), entries.end());
            for (const auto& appDir : entries) {
                const fs::path metaPath = appDir / "builtin.json";
                if (!fs::exists(metaPath)) continue;
                const auto metaTxt = readFileText(metaPath);
                if (!metaTxt) {
                    logFailure(sessionDir, "cannot read built-in Q5 app metadata: " + metaPath.string());
                    return 1;
                }
                const auto appId = extractJsonStringField(*metaTxt, "app");
                const auto backendMod = extractJsonStringField(*metaTxt, "backend");
                const auto viewMod = extractJsonStringField(*metaTxt, "view");
                const auto stubFile = extractJsonStringField(*metaTxt, "stub");
                const auto stubDigest = extractJsonStringField(*metaTxt, "stub_digest");
                if (!appId || !backendMod || !viewMod || !stubFile ||
                    appId->empty() || backendMod->empty() || viewMod->empty() || stubFile->empty() ||
                    fs::path(*stubFile).filename() != fs::path(*stubFile)) {   // a name, since the launcher may write that file
                    logFailure(sessionDir, "incomplete built-in Q5 app metadata: " + metaPath.string());
                    return 1;
                }
                const fs::path backLib = resolveCompanionLib(*backendMod);
                const fs::path backDeclPath =
                    prefix / "lib" / "logos-core" / (*backendMod + ".configuration-declaration.cbor");
                const fs::path viewDir = appDir / *viewMod;
                const fs::path stubPath = appDir / *stubFile;
                const fs::path backLcnbdPath = viewDir / "backend.lcnbd";

                auto backHash = blake3File(backLib);
                const bool packed = fs::exists(stubPath);
                auto stubHash = packed ? blake3File(stubPath) : std::make_optional<std::array<std::uint8_t, 32>>();
                if (!packed && lcn_vs_digest(viewMod->c_str(), LCN_VS_FORMAT_1, lcn_vs_host_platform(), stubHash->data(), nullptr, 0) != 0)
                    stubHash.reset();
                auto backContract = parseLcnbdContract(backLcnbdPath);
                if (!backHash || !stubHash || !backContract || !fs::is_directory(viewDir) ||
                    !fs::exists(viewDir / "view.cbor")) {
                    logFailure(sessionDir, "built-in Q5 app " + *appId + " is missing required artifacts");
                    return 1;
                }

                // [NC-B2-1] Fail-closed format-1 stub check BEFORE writing daemon-config.cbor!
                lcn_sc_kind scKind = LCN_SC_TRUSTED_NATIVE;
                char scReason[256] = {};
                const int scRc = lcn_sc_check(nullptr, viewMod->c_str(), LCN_SC_HASH_SUITE,
                                              stubHash->data(), stubHash->size(),
                                              &scKind, scReason, sizeof(scReason));
                if (scRc != 0 || scKind != LCN_SC_STUB) {
                    logFailure(sessionDir,
                               "built-in Q5 view stub " + *viewMod + " rejected by liblcn_stubcheck: " +
                                   std::string(scReason[0] ? scReason : "digest mismatch"));
                    return 1;
                }
                if (stubDigest.value_or("") != toHexLower(*stubHash)) {
                    logFailure(sessionDir, "built-in Q5 app " + *appId + " names another view library: " + metaPath.string());
                    return 1;
                }

                logos::launcher::CompanionModuleSpec bm;
                bm.instance = *backendMod;
                bm.module = *backendMod;
                bm.libPath = backLib.string();
                bm.blake3Hash = *backHash;
                bm.placement = "process";
                bm.autoStart = false;
                bm.primaryContract = backContract->root;
                bm.pmReader = true;
                if (fs::exists(backDeclPath)) {
                    if (auto declBytes = readFileBytes(backDeclPath); declBytes && !declBytes->empty()) {
                        bm.configDeclaration = std::move(*declBytes);
                        bm.provisioned = [](const logos::builtin::InstanceNames& names) {
                            return logos::sdk::cbor::Value::map({
                                logos::sdk::cbor::Entry{logos::sdk::cbor::Value::text("intents"),
                                                        logos::sdk::cbor::Value::text(names.present("intents"))},
                            });
                        };
                    }
                }
                spec.extraModules.push_back(std::move(bm));

                std::error_code stubEc;
                fs::path canonStub = packed ? fs::canonical(stubPath, stubEc) : fs::weakly_canonical(sessPath, stubEc);
                if (!packed) {   // the same text at every start, also before there is a session: another one would renew it
                    canonStub = canonStub / "built-in-views" / toHexLower(*stubHash) / *stubFile;
                    madeViews.push_back({*viewMod, *stubHash, canonStub});
                }
                std::error_code viewEc;
                const fs::path canonViewDir = fs::canonical(viewDir, viewEc);
                if (stubEc || viewEc) {
                    logFailure(sessionDir,
                               "built-in Q5 app " + *appId + " has invalid/unresolvable bundle path: " +
                                   (stubEc ? stubEc.message() : viewEc.message()),
                               !configOnly);
                    return 1;
                }

                logos::launcher::BuiltInQ5ViewSpec bv;
                bv.appId = *appId;
                bv.backendInstance = *backendMod;
                bv.viewModule = *viewMod;
                bv.viewInstance = *viewMod;
                bv.stubPath = canonStub.string();
                bv.stubHash = *stubHash;
                bv.resourceDir = canonViewDir.string();
                bv.qtViewConfigDecl = *qtViewDeclBytes;
                bv.backendContractRoot = backContract->root;
                spec.builtInQ5Views.push_back(std::move(bv));

                builtInConfirmRequesters.push_back(*backendMod);
                builtInPmReaders.push_back(*backendMod);
                if (*appId == "app_manager_ui") hasBuiltInAppManager = true;
            }
        }
    }
    std::sort(builtInConfirmRequesters.begin(), builtInConfirmRequesters.end());
    std::sort(builtInPmReaders.begin(), builtInPmReaders.end());

    // [B2-C4] Read-only S22-equivalent `logos_package_manager` & `lcn.storage_fetch` CA policies
    // decoded strictly from mirrored `.lcnbd` descriptions (NEVER hand-typed, NEVER write/remove!).
    auto collectRoots = [](const std::map<std::string, std::array<std::uint8_t, 32>>& tbl,
                           std::initializer_list<const char*> names)
        -> std::optional<std::vector<std::array<std::uint8_t, 32>>> {
        std::vector<std::array<std::uint8_t, 32>> out;
        for (const char* n : names) {
            const auto it = tbl.find(n);
            if (it == tbl.end()) return std::nullopt;
            out.push_back(it->second);
        }
        return out;
    };

    // What a line of the person's own access rules can name of the contracts here.
    logos::launcher::RenewSession::ForOwnRules ownRules;
    if (const fs::path reader = binDir / (std::string("own-rules-reader") + kExeExt); fs::exists(reader)) ownRules.reader = reader.string();
    for (const auto& [name, file] : std::vector<std::pair<std::string, fs::path>>{
             {"basecamp_shell", contractsDir / "basecamp_shell.lcnbd"},
             {"basecamp_shell_link", contractsDir / "basecamp_shell_link.lcnbd"},
             {"intents_module", prefix / "lib" / "logos-core" / "logos_intents_module.lcnbd"},
             {"lcn.storage_fetch", contractsDir / "lcn_NS_storage_fetch.lcnbd"},
             {"lcn_local_store", shareRoot / "logos-core" / "lcn_local_store" / "lcn_local_store.lcnbd"},
             {"logos_package_manager", contractsDir / "logos_package_manager.lcnbd"},
         })
        if (fs::exists(file)) ownRules.contracts[name] = file;
    for (const auto& app : spec.builtInQ5Views)
        ownRules.contracts[app.backendInstance] = fs::path(app.resourceDir) / "backend.lcnbd";

    std::string packageManagerRoot;   // hex; the package names it only for its managers' screens
    if (!builtInPmReaders.empty() && spec.packageManager.has_value()) {
        const fs::path pmLcnbdPath = contractsDir / "logos_package_manager.lcnbd";
        auto pmDesc = parseLcnbdContract(pmLcnbdPath);
        if (pmDesc) packageManagerRoot = toHexLower(pmDesc->root);
        if (!pmDesc) {
            logFailure(sessionDir,
                       "missing or unreadable required built-in contract description: " + pmLcnbdPath.string(),
                       !configOnly);
            return 1;
        }
        auto pmReadM = collectRoots(pmDesc->methods,
                                    {"inspect_package", "list_installed_packages",
                                     "list_packages", "watch_installed_packages"});
        auto pmReadE = collectRoots(pmDesc->events, {"installed_packages_changed_event"});
        if (!pmReadM || !pmReadE) {
            logFailure(sessionDir,
                       "logos_package_manager.lcnbd missing required read-only methods/events",
                       !configOnly);
            return 1;
        }
        logos::launcher::PmReadPolicySpec pmPol;
        pmPol.instance = "package_manager";
        pmPol.contractRoot = pmDesc->root;
        pmPol.readMethods = std::move(*pmReadM);
        pmPol.readEvents = std::move(*pmReadE);
        pmPol.readers = builtInPmReaders;
        spec.pmReadPolicy = std::move(pmPol);

        const fs::path sfLcnbdPath = contractsDir / "lcn_NS_storage_fetch.lcnbd";
        auto sfDesc = parseLcnbdContract(sfLcnbdPath);
        if (!sfDesc) {
            logFailure(sessionDir,
                       "missing or unreadable required built-in contract description: " + sfLcnbdPath.string(),
                       !configOnly);
            return 1;
        }
        auto sfReadM = collectRoots(sfDesc->methods, {"read_object", "stat_object"});
        if (!sfReadM) {
            logFailure(sessionDir,
                       "lcn_NS_storage_fetch.lcnbd missing required read_object/stat_object methods",
                       !configOnly);
            return 1;
        }
        logos::launcher::StorageFetchReadPolicySpec sfPol;
        sfPol.contractRoot = sfDesc->root;
        sfPol.readMethods = std::move(*sfReadM);
        sfPol.providers.push_back("local_store");
        if (wiredHttpsFetch) sfPol.providers.push_back("https_fetch");
        sfPol.readers = builtInPmReaders;
        spec.storageFetchReadPolicy = std::move(sfPol);
    }

    // [B1A-R11] Optional companion `intents_module` (`instance: "intents"`):
    // decode staged `logos_intents_module.{configuration-declaration.cbor,lcnbd,root}`
    // (failing closed if primary root != root file) and populate `spec.intentsPolicy` +
    // provisioned config (`presenter: "shell"`, `confirm_requesters`, `restricted_intents`).
    {
        const fs::path imLib = resolveCompanionLib("logos_intents_module");
        const fs::path imDeclPath =
            prefix / "lib" / "logos-core" / "logos_intents_module.configuration-declaration.cbor";
        const fs::path imDescPath =
            prefix / "lib" / "logos-core" / "logos_intents_module.lcnbd";
        const fs::path imRootPath =
            prefix / "lib" / "logos-core" / "logos_intents_module.root";
        if (fs::exists(imLib) && fs::exists(imDeclPath) && fs::exists(imDescPath) && fs::exists(imRootPath)) {
            auto imHash = blake3File(imLib);
            auto imDecl = readFileBytes(imDeclPath);
            auto imRootTxt = readFileText(imRootPath);
            auto imExpectedRoot = imRootTxt ? parseHex32(*imRootTxt) : std::nullopt;
            auto imDesc = parseLcnbdContract(imDescPath);
            if (imHash && imDecl && imExpectedRoot && imDesc && imDesc->root == *imExpectedRoot) {
                // `register_handler` is the shell's alone: the module lets any caller register itself (G1459).
                auto presM = collectRoots(imDesc->methods, {"register_presenter", "register_handler",
                                                            "list_pending_intents", "respond_intent"});
                auto presE = collectRoots(imDesc->events, {"intent_requested_event", "intent_resolved_event"});
                auto shellReqM = collectRoots(imDesc->methods, {"invoke_intent", "get_intent_result", "cancel_intent"});
                auto backReqM = collectRoots(imDesc->methods, {"confirm_install", "confirm_upgrade", "confirm_uninstall",
                                                               "get_intent_result", "cancel_intent"});
                if (presM && presE && shellReqM && backReqM) {
                    logos::launcher::CompanionModuleSpec im;
                    im.instance = "intents";
                    im.module = "intents_module";
                    im.libPath = imLib.string();
                    im.blake3Hash = *imHash;
                    im.placement = "process";
                    im.autoStart = true;
                    im.stateAssignment = "intents";
                    im.primaryContract = imDesc->root;
                    im.configDeclaration = std::move(*imDecl);

                    im.provisioned = [requesters = builtInConfirmRequesters,
                                      hasBuiltInAppManager](const logos::builtin::InstanceNames& names) {
                        std::vector<std::string> present;
                        for (const auto& r : requesters) present.push_back(names.present(r));
                        std::sort(present.begin(), present.end());
                        std::vector<logos::sdk::cbor::Value> reqArr;
                        for (const auto& r : present) reqArr.push_back(logos::sdk::cbor::Value::text(r));
                        std::vector<logos::sdk::cbor::Entry> cfgEntries;
                        cfgEntries.push_back(logos::sdk::cbor::Entry{
                            logos::sdk::cbor::Value::text("confirm_requesters"),
                            logos::sdk::cbor::Value::array(std::move(reqArr)),
                        });
                        cfgEntries.push_back(logos::sdk::cbor::Entry{
                            logos::sdk::cbor::Value::text("presenter"),
                            logos::sdk::cbor::Value::text(names.present("shell")),
                        });
                        if (hasBuiltInAppManager) {
                            cfgEntries.push_back(logos::sdk::cbor::Entry{
                                logos::sdk::cbor::Value::text("restricted_intents"),
                                logos::sdk::cbor::Value::array({logos::sdk::cbor::Value::map({
                                    logos::sdk::cbor::Entry{logos::sdk::cbor::Value::text("intent"),
                                                            logos::sdk::cbor::Value::text("basecamp.apps.launch")},
                                    logos::sdk::cbor::Entry{
                                        logos::sdk::cbor::Value::text("requesters"),
                                        logos::sdk::cbor::Value::array({
                                            logos::sdk::cbor::Value::text(names.present("app_manager_ui_backend")),
                                        })},
                                })}),
                            });
                        }
                        return logos::sdk::cbor::Value::map(std::move(cfgEntries));
                    };
                    spec.extraModules.push_back(std::move(im));

                    logos::launcher::IntentsPolicySpec ip;
                    ip.instance = "intents";
                    ip.contractRoot = imDesc->root;
                    ip.presenterMethods = std::move(*presM);
                    ip.presenterEvents = std::move(*presE);
                    ip.shellRequesterMethods = std::move(*shellReqM);
                    ip.backendRequesterMethods = std::move(*backReqM);
                    if (auto it = imDesc->methods.find("invoke_intent"); it != imDesc->methods.end()) {
                        ip.invokeIntentMethodRoot = it->second;
                    }
                    ip.invokeIntentCallers = builtInConfirmRequesters;
                    spec.intentsPolicy = std::move(ip);
                }
            }
        }
    }

    spec.shell.libPath = shellLibPath.string();
    spec.shell.blake3Hash = *actualHash;
    spec.shell.primaryRoot = *primaryRoot;
    spec.shell.consentRoot = *consentRoot;
    spec.shell.linkRoot = *linkRoot;
    spec.shell.openLinkRoot = *openLinkRoot;
    spec.shell.waitWindowRoot = *waitWindowRoot;
    spec.shell.otherVersionRoot = *otherVersionRoot;
    spec.shell.renewedRoot = *renewedRoot;
    spec.shell.configDeclaration = *configDeclBytes;

    spec.shellConfig.ctlSocket = (runDir / "logosctl.sock").string();
    spec.shellConfig.cliSocket = (runDir / "lcn_call.sock").string();
    spec.shellConfig.userDir = userDir;
    spec.shellConfig.sessionDir = sessPath.string();
    spec.shellConfig.pmStateDir = pmStateDir.string();
    spec.shellConfig.nodeMode = nodeMode;
    spec.shellConfig.remoteEndpoint = remoteEndpoint;
    spec.shellConfig.remoteNodeName = remoteNodeName;
    spec.shellConfig.remoteRuntimeId = remoteRuntimeId;
    spec.shellConfig.intentsAttention = intentsAttention;
    spec.shellConfig.builtInBackends = builtInConfirmRequesters;
    spec.shellConfig.windowWidth = windowWidth;
    spec.shellConfig.windowHeight = windowHeight;
    if (devTrust) spec.shellConfig.developmentTrust = true;

    // Once the session is there; at each start, since a file can go or be damaged.
    const auto viewsAreThere = [&] {
        for (const MadeView& view : madeViews) {
            if (blake3File(view.file) == view.digest) continue;
            std::vector<std::uint8_t> bytes(LCN_VS_MAX_SIZE);
            std::size_t size = 0;
            char why[256] = {};
            const bool made = lcn_vs_emit(view.module.c_str(), LCN_VS_FORMAT_1, lcn_vs_host_platform(), bytes.data(), bytes.size(),
                                          &size, why, sizeof why) == 0;
            bytes.resize(made ? size : 0);
            const fs::path folder = view.file.parent_path();
            std::string cannot;
            if (!made) cannot = "no view library for " + view.module + ": " + why;
            else if (!ensureDir0700(folder.parent_path()) || !ensureDir0700(folder) || !writeFileAtomic(view.file, bytes, 0600))
                cannot = "The session's folder cannot be written: " + sessPath.string();
            else if (blake3File(view.file) != view.digest)
                cannot = "The view library of " + view.module + " was written and reads otherwise: " + view.file.string();
            if (!cannot.empty()) {
                logFailure(sessionDir, cannot, !configOnly);
                return false;
            }
        }
        return true;
    };

    const auto daemonCfgCbor = logos::launcher::DaemonConfigBuilder::buildCbor(spec);
    if (configOnly) {
        if (!ensureDir0700(sessPath) || !ensureDir0700(runDir) || !ensureDir0700(stateDir)) {
            logFailure(sessionDir, "failed to create owner-only session directories");
            return 1;
        }
        if (!writeFileAtomic(sessPath / "daemon-config.cbor", daemonCfgCbor, 0600)) {
            logFailure(sessionDir, "failed to write daemon-config.cbor");
            return 1;
        }
        if (!fs::exists(sessPath / "trust.cbor")) {
            const auto trustCbor = logos::launcher::DaemonConfigBuilder::buildInitialTrustCbor(devTrust);
            if (!writeFileAtomic(sessPath / "trust.cbor", trustCbor, 0600)) {
                logFailure(sessionDir, "failed to write initial trust.cbor");
                return 1;
            }
        }
        return viewsAreThere() ? 0 : 1;
    }

    // From here on Ctrl+C, SIGTERM and a closed terminal end the start in order, and so does each failure:
    // the logosd that this start began ends with it. One that ran before, or that another start began at
    // the same moment, stays.
    logos::launcher::watchStopRequests();
    logos::launcher::OwnDaemon ownDaemon;
    // Sessions can share the person's folder, so each has a file of its own there, named after its path.
    const auto startingFile = [&] {
        std::error_code ec;
        const std::string path = fs::weakly_canonical(runDir, ec).string();   // of a folder in it: the same before it is made
        return fs::path(userDir) / ("basecamp-starting-" + toHexLower(blake3Bytes({path.begin(), path.end()})).substr(0, 12) + ".lock");
    };
    logos::launcher::StillStarting stillStarting(binDir, startingFile(), clicked + logos::launcher::StillStarting::kAfter);
    bool isUp = false;   // the window: from then on its apps may take their time to end
    const auto endOwnDaemon = [&]() {
        if (!ownDaemon.running()) return;
        std::cerr << "LogosBasecamp: stopping logosd\n";
        if (!ownDaemon.stop(logosctlPath.string(), sessPath.string(), std::chrono::milliseconds(isUp ? 0u : std::min(timeoutMs, 90000u))))
            std::cerr << "LogosBasecamp: logosd has not ended in time; it goes on stopping by itself\n";
    };
    // Until its logosd answers, it writes to a file of this start's own: the log of a session that runs stays.
    const fs::path logsDir = sessPath / "logs";
    const fs::path startLog = logsDir / ("logosd-starting-" + std::to_string(currentPid()) + ".log");
    const auto keepStartLog = [&](const char* name) {
        std::error_code ec;
        fs::rename(startLog, logsDir / name, ec);
        return !ec;
    };
    const auto stopped = [] { return logos::launcher::stopRequest().times > 0; };
    const auto noStep = [&](const std::string& state) {
        return "logosd runs, but has taken no step for " + std::to_string((timeoutMs + 999u) / 1000u) + " s, " + state;
    };
    const auto endStopped = [&]() {
        stillStarting.end();
        endOwnDaemon();
        keepStartLog("logosd-starting.log");
        return 128 + static_cast<int>(logos::launcher::stopRequest().signal);
    };
    // `anothers`: it failed under a logosd that is not this start's. That one's log tells why, and this start's own has
    // no more than that the session was held.
    const auto endFailed = [&](std::string msg, bool anothers = false) {
        stillStarting.end();
        if (stopped()) return endStopped();   // what failed was ended by the same request
        endOwnDaemon();
        const char* const log = anothers ? "logosd.log" : "logosd-starting.log";
        std::error_code ec;
        if (anothers ? fs::remove(startLog, ec) || fs::exists(logsDir / log, ec) : keepStartLog(log))
            msg += "\nlogosd's log: " + (logsDir / log).string();
        logFailure(sessionDir, msg);
        return 1;
    };

    // Initialize brand-new session via `logosctl init` (creates runtime-state.cbor,
    // evidence key + binding, trust.cbor + mark, and daemon-config.cbor).
    // Never delete a non-empty uninitialized session directory, and never clobber an
    // existing initialized session's `daemon-config.cbor` (which may hold D1 installs).
    // One start at a time makes one. That lock is not in the session's folder, which has to be empty before.
    logos::launcher::Progress progress(sessPath, std::chrono::milliseconds(timeoutMs));
    logos::launcher::FileLock making;
    while (!making.lock(fs::path(userDir) / "basecamp-first-start.lock")) {
        if (stopped()) return endStopped();
        if (progress.over()) return endFailed(kSessionInUse);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!fs::exists(storeStatePath)) {
        if (nodeMode != "managed") {
            logFailure(sessionDir,
                       "session is not initialized (" + storeStatePath.string() +
                           " missing) in " + nodeMode + " mode");
            return 1;
        }
        std::error_code ec;
        if (fs::exists(sessPath, ec)) {
            if (!fs::is_directory(sessPath, ec) || !fs::is_empty(sessPath, ec)) {
                logFailure(sessionDir, "session directory " + sessPath.string() +
                                           " holds files but no runtime state (state/store/runtime-state.cbor); "
                                           "refusing to delete it.");
                return 1;
            }
            if (!ensureDir0700(sessPath)) {
                logFailure(sessionDir, "failed to protect session directory " + sessPath.string());
                return 1;
            }
        }
        // [B1A-R6] Write temporary init config strictly inside the 0700 `userDir` (never `/tmp`).
        const fs::path tmpCfg =
            fs::path(userDir) / (".lcn-bc-init-" + placeholderRtId.substr(0, 12) + ".cbor");
        if (!writeFileAtomic(tmpCfg, daemonCfgCbor, 0600)) {
            logFailure(sessionDir, "failed to write temporary init config " + tmpCfg.string());
            return 1;
        }
        logos::launcher::ProcessCommand initCmd;
        initCmd.program = logosctlPath.string();
        initCmd.args = {
            "--session-dir",
            sessPath.string(),
            "init",
            "--config",
            "@" + tmpCfg.string(),
        };
        if (devTrust) {
            initCmd.args.push_back("--development");
        }
        initCmd.finish = true;   // half a session could not be started again
        const auto initRes = logos::launcher::runPosixProcess(initCmd);
        fs::remove(tmpCfg, ec);
        if (initRes.exitCode != 0) {
            logFailure(sessionDir, "logosctl init failed (exit " + std::to_string(initRes.exitCode) + "): stderr=" +
                                       initRes.stdErr + " stdout=" + initRes.stdOut);
            return 1;
        }
    }

    making.unlock();

    // Ensure local content-addressed store directory and empty catalog object exist (0700 / 0600).
    if (wiredLocalStore) {
        if (!ensureDir0700(localStoreDir)) {
            logFailure(sessionDir, "failed to create 0700 local-store directory");
            return 1;
        }
        const fs::path catObj = localStoreDir / toHexLower(emptyCatalogHash);
        if (!fs::exists(catObj)) {
            if (!writeFileAtomic(catObj, emptyCatalogCbor, 0600)) {
                logFailure(sessionDir, "failed to write empty catalog object");
                return 1;
            }
        }
    }

    if (!viewsAreThere()) return 1;

    // Check if logosd is already running for this session (`logosctl status`, not `daemon status`).
    logos::launcher::ProcessCommand statusCmd;
    statusCmd.program = logosctlPath.string();
    statusCmd.args = {"--session-dir", sessPath.string(), "status"};
    // What a logosd that hangs never answers ends with this start's patience.
    const auto ask = [&](logos::launcher::ProcessCommand cmd) {
        cmd.over = [&progress] { return progress.over(); };
        return logos::launcher::runPosixProcess(cmd);
    };
    auto statusRes = ask(statusCmd);

    if (stopped()) return endStopped();

    // One start at a time gives the session this package's configuration and begins its logosd. Another start, a logosd
    // that is just ending and an offline command of logosctl are waited for.
    logos::launcher::RenewSession renewal(sessPath, logosctlPath.string(), {
        [](const fs::path& p, const std::vector<std::uint8_t>& bytes) { return writeFileAtomic(p, bytes, 0600); },
        ensureDir0700,
    });
    // main() tells it. After `renewal`, so that logosd has ended before another start may go on.
    const logos::launcher::AtException atException([&] {
        endOwnDaemon();
        if (keepStartLog("logosd-starting.log")) endedDaemonsLog = (logsDir / "logosd-starting.log").string();
    });
    logos::launcher::ShellAddress shell;
    const auto findShell = [&] {
        const auto mark = renewal.mark();
        shell = mark ? logos::launcher::ShellAddress{mark->linkRoot, mark->names.present("shell")}
                     : logos::launcher::ShellAddress{*linkRootHex, "shell"};
        return mark;
    };

    const auto startShell = [&] {
        logos::launcher::ProcessCommand cmd;
        cmd.program = logosctlPath.string();
        cmd.args = {"--session-dir", sessPath.string(), "module", "start", "basecamp_shell", "--instance", shell.instance};
        return ask(cmd);
    };
    const auto listModules = [&] {
        logos::launcher::ProcessCommand cmd;
        cmd.program = logosctlPath.string();
        cmd.args = {"--session-dir", sessPath.string(), "--json", "module", "list"};
        return ask(cmd);
    };
    const auto askForWindow = [&](std::string* why) {
        return logos::launcher::waitShellWindow(logosctlPath.string(), sessPath.string(), shell, 30000u, why, ask);
    };

    bool attached = false;        // to a logosd that this start did not begin
    bool anothersShell = false;   // and another package did
    std::uint32_t parts = 0;      // what this start renewed
    std::uint32_t leftOut = 0;    // and what of the person's did not come along
    while (!attached) {
        if (statusRes.exitCode == 0) {
            // A session that runs, of whichever package: its window comes up, and nothing is written.
            renewal.unlock();
            const auto mark = findShell();
            anothersShell = mark && logos::launcher::anotherPackages(*mark, spec, packageVersion());
            // It may still be starting, by another start. Or it is on its way out, since the person has just quit it: then this
            // start waits for its end, and goes on as with a session that does not run. Both take as long as logosd gets on.
            // What fails for another reason fails soon.
            using logos::launcher::Window;
            constexpr auto soon = std::chrono::seconds(5);
            auto giveUp = std::chrono::steady_clock::now() + soon;
            for (;;) {
                const auto began = startShell();   // it may have been stopped
                if (stopped()) return endStopped();
                std::string why;
                const Window window = noWaitWindow ? Window::There : askForWindow(&why);
                if (window == Window::There) {
                    attached = true;
                    break;
                }
                if (stopped()) return endStopped();
                if (why.find("has no contract") != std::string::npos) {
                    if (!mark && shell.linkRootHex != *unmarkedRootHex) {
                        // From before the marks: all those shells answer to the same link contract.
                        shell.linkRootHex = *unmarkedRootHex;
                        anothersShell = true;
                        continue;
                    }
                    return endFailed("Logos Basecamp is running already, from a package that this one cannot reach. Quit it "
                                     "there, then start this one." + std::string(links.empty() ? "" : " The link was not opened."),
                                     true);
                }
                // Before the next question: that one would be cut off too, as if no session ran.
                const auto noWindow = [&] {
                    return endFailed("shell window did not become ready: " + logos::launcher::messageOf(why), true);
                };
                if (progress.over()) return noWindow();
                statusRes = ask(statusCmd);
                if (stopped()) return endStopped();
                if (statusRes.exitCode != 0) break;
                const auto saysOf = [&](const char* words) { return (began.stdOut + began.stdErr).find(words) != std::string::npos; };
                const bool ending = saysOf("shutting down");
                // Ended by a stop that is not this start's: a try that came at the wrong moment, and not a failure [G1500].
                const bool begun = began.exitCode == 0 || began.exitCode == logos::launcher::kNoAnswer || saysOf("a stop ended this start");
                const bool starting = window == Window::NotReady && begun &&
                                      moduleIn(listModules().stdOut, shell.instance).find("\"state\":\"error\"") == std::string::npos;
                const auto now = std::chrono::steady_clock::now();
                if (window == Window::None || ending || starting) giveUp = now + soon;
                if (now > giveUp || progress.over()) return noWindow();
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            continue;
        }
        if (nodeMode != "managed") {
            logFailure(sessionDir, "daemon is not running in " + nodeMode + " mode: " + statusRes.stdErr);
            return 1;
        }
        logos::launcher::RenewSession::Outcome renewed;
        renewed.busy = !renewal.lock();
        if (!renewed.busy) {
            // Another start may have been here while this one waited.
            statusRes = ask(statusCmd);
            if (stopped()) return endStopped();
            if (statusRes.exitCode == 0) continue;
            logos::launcher::RenewalInput package;
            package.package = &spec;
            package.version = packageVersion();
            package.linkRoot = *linkRootHex;
            package.packageManagerRoot = packageManagerRoot;
            package.startFresh = startFresh;
            renewed = renewal.renew(std::move(package), ownRules);
        }
        if (stopped()) return endStopped();
        if (!renewed.busy && !renewed.refused.empty()) {
            logLines(logsDir, renewed.said);
            logFailure(sessionDir, renewed.refused);
            return 1;
        }
        if (!renewed.busy) {
            forgetWriteFault();
            logLines(logsDir, renewed.said);
            parts = renewed.parts;
            leftOut = renewed.leftOut;
            (void)findShell();
            break;
        }
        if (progress.over()) return endFailed(kSessionInUse, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!attached) {
        if (!fs::exists(logosdPath)) {
            logFailure(sessionDir, "logosd executable not found at " + logosdPath.string());
            return 1;
        }
        if (!ensureDir0700(logsDir)) {
            logFailure(sessionDir, "failed to create owner-only logs directory " + logsDir.string());
            return 1;
        }
        removeStartLogs(logsDir);   // of launchers that were killed: with the lock, no other start has one
        // Spawn `logosd` directly (detached, `setsid`, 0600 log) with strictly the allowlisted
        // env vars required by `module_host_env` + `host_programs["qt-host"].env`.
        // `logosd` in turn filters every child host strictly to its declared `env`
        // (`qt-view-host` has no `env` key -> zero forwarded vars, never `LD_LIBRARY_PATH`).
        // [B1A-R5] Never forward plugin-hijack / view-widening vars (`QT_QPA_PLATFORMTHEME`,
        // `QT_PLUGIN_PATH`, `LCN_QT_QML_DIR`, `LCN_QT_PLUGINS_DIR`). `QT_FORCE_STDERR_LOGGING` may
        // pass: it chooses where Qt writes its messages, so that they come into the session's log, and
        // loads nothing.
#if defined(_WIN32)
        std::vector<std::string> daemonEnvAllow = {
            "SYSTEMROOT",
            "WINDIR",
            "TEMP",
            "TMP",
            "LOCALAPPDATA",
            "APPDATA",
            "USERPROFILE",
            "QT_QPA_PLATFORM",
            "QT_SCALE_FACTOR",
            "QT_AUTO_SCREEN_SCALE_FACTOR",
            "QT_SCREEN_SCALE_FACTORS",
            "QT_FORCE_STDERR_LOGGING",
            "SSL_CERT_FILE",
            "SSL_CERT_DIR",
            "HOME",
        };
#else
        std::vector<std::string> daemonEnvAllow = {
            "HOME",
            "DISPLAY",
            "XDG_RUNTIME_DIR",
            "XDG_SESSION_TYPE",
            "QT_SCALE_FACTOR",
            "QT_AUTO_SCREEN_SCALE_FACTOR",
            "QT_SCREEN_SCALE_FACTORS",
            "QT_FORCE_STDERR_LOGGING",
            "XAUTHORITY",
            "XKB_CONFIG_ROOT",   // the AppImage's own keyboard files, for the shell: data, loads nothing
            "DBUS_SESSION_BUS_ADDRESS",
            "SSL_CERT_FILE",
            "SSL_CERT_DIR",
        };
#if defined(__linux__) && defined(LOGOS_LINUX_FORM_B)
        // [LFB-C3] Linux Form B ships ZERO Wayland plugins: omit WAYLAND_DISPLAY, and omit
        // ambient QT_QPA_PLATFORM when it asks strictly for wayland without an xcb/offscreen
        // fallback so Qt picks XCB/XWayland cleanly instead of qFatal on missing libqwayland.
        {
            bool forwardQpa = true;
            if (const auto qpa = logos::launcher::environmentVariable("QT_QPA_PLATFORM")) {
                std::string low = *qpa;
                for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (low.rfind("wayland", 0) == 0 &&
                    low.find("xcb") == std::string::npos &&
                    low.find("offscreen") == std::string::npos) {
                    forwardQpa = false;
                }
            }
            if (forwardQpa) {
                daemonEnvAllow.push_back("QT_QPA_PLATFORM");
            }
        }
#else
        daemonEnvAllow.push_back("WAYLAND_DISPLAY");
        daemonEnvAllow.push_back("QT_QPA_PLATFORM");
#endif
#if defined(__linux__)
        daemonEnvAllow.push_back("LD_LIBRARY_PATH");
        // Dead keys and the Compose key: the AppImage's keyboard library looks for X's files of them in the Nix store. The machine's own
        // libX11, without which the shell does not start, has them here.
        if (std::error_code none; envOr("XLOCALEDIR", "").empty() && fs::is_directory("/usr/share/X11/locale", none))
            ::setenv("XLOCALEDIR", "/usr/share/X11/locale", 1);
        daemonEnvAllow.push_back("XLOCALEDIR");
        // Which of these tables: by the language of the person's letters, as `setlocale` finds it. Not the whole of LANG: numbers and dates
        // in the window are as they were.
        for (const char* name : {"LC_ALL", "LC_CTYPE", "LANG"}) {
            const std::string language = envOr(name, "");
            if (language.empty()) continue;
            ::setenv("LC_CTYPE", language.c_str(), 1);
            break;
        }
        daemonEnvAllow.push_back("LC_CTYPE");
#endif
#endif
        std::string spawnErr;
        const auto begin = [&] {
            return ownDaemon.start(logosdPath.string(), {"--session-dir", sessPath.string()}, sessPath.string(),
                                   startLog.string(), daemonEnvAllow, &spawnErr);
        };
        if (stopped()) return endStopped();
        logos::lcn::forgetHidden(sessPath);
        logos::lcn::forgetAppsCameBack(sessPath);
        if (!begin()) return endFailed("failed to start logosd: " + spawnErr);

        // Wait until logosd answers `module list` and `"shell"` is ready (or fails), as long as it gets on.
        auto begun = std::chrono::steady_clock::now();
        progress.again();
        bool shellReady = false;
        std::string shellIs, notStarted;
        while (!progress.over()) {
            if (stopped()) return endStopped();
            const auto stRes = listModules();
            if (stRes.exitCode == 0) {
                renewal.answered();
                forgetWriteFault();
                renewal.unlock();
                if (const std::string slice = moduleIn(stRes.stdOut, shell.instance); !slice.empty()) {
                    shellIs = extractJsonStringField(slice, "state").value_or("");
                    if (slice.find("\"state\":\"ready\"") != std::string::npos) {
                        shellReady = true;
                        break;
                    }
                    // Stopped by command when the last logosd ended, as in the moment between the end of the window and
                    // its new start: no logosd starts it by itself.
                    if (slice.find("\"intent\":\"stopped\"") != std::string::npos) {
                        const auto began = startShell();
                        notStarted = began.exitCode != 0 ? logos::launcher::saidBy(began) : std::string();
                    }
                    // After a crash or a power cut the shell's record says so until the orchestrator has started it
                    // again: that error is the last logosd's, not this one's.
                    if (slice.find("\"state\":\"error\"") != std::string::npos &&
                        slice.find("the Runtime ended without completing shutdown") == std::string::npos) {
                        return endFailed("shell module entered error state: " + slice,
                                         !ownDaemon.answers(sessPath.string()));
                    }
                }
            } else if (!ownDaemon.running()) {
                // Another logosd holds the session: that of a start which was quicker, and it answers soon, or one that
                // is just ending. Then this start's takes its place.
                const std::string why = lastLine(startLog);
                if (why.find("holds this session") == std::string::npos) {
                    const std::string back = renewal.goBack(why);
                    forgetWriteFault();
                    return endFailed("logosd ended (" + ownDaemon.ended() + "): " + why + back);
                }
                const auto now = std::chrono::steady_clock::now();
                if (now - begun > std::chrono::seconds(1)) {
                    begun = now;
                    if (!begin()) return endFailed("failed to start logosd: " + spawnErr);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!shellReady) {
            // A logosd that began within the limit has not hung for so long: another one holds the session, and this one was about to
            // find that out.
            if (!ownDaemon.running() || std::chrono::steady_clock::now() - begun < std::chrono::milliseconds(timeoutMs)) {
                return endFailed(kSessionInUse, true);
            }
            return endFailed(noStep(shellIs.empty() ? "and has not answered yet" : "and the shell is " + shellIs) +
                             (notStarted.empty() ? std::string() : ". The shell was not started: " + notStarted));
        }
        // Which of two logosd answers: this start's may be about to find the session held.
        while (ownDaemon.running() && !ownDaemon.answers(sessPath.string()) && !stopped() && !progress.over()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (ownDaemon.running()) {
            (void)keepStartLog("logosd.log");   // where a file in use cannot be renamed, it stays under its own name
        } else {
            std::error_code ec;
            fs::remove(startLog, ec);
        }
    }

    if (!attached && !noWaitWindow) {
        using logos::launcher::Window;
        for (std::string why;; std::this_thread::sleep_for(std::chrono::milliseconds(200))) {
            const Window window = askForWindow(&why);
            if (window == Window::There) break;
            if (stopped()) return endStopped();
            if (progress.over()) return endFailed(noStep("and there is no window: ") + logos::launcher::messageOf(why));
            // A shell that has crashed comes again, or is in "error" then.
            if (window == Window::Refused || (!ownDaemon.running() && ask(statusCmd).exitCode != 0) ||
                moduleIn(listModules().stdOut, shell.instance).find("\"state\":\"error\"") != std::string::npos) {
                return endFailed("shell window did not become ready: " + logos::launcher::messageOf(why));
            }
        }
    }
    if (stopped()) return endStopped();
    if (attached && !noWaitWindow) {   // the window may be hidden, or in the taskbar alone
        std::string why;
        if (!logos::launcher::deliverOpenLink(logosctlPath.string(), sessPath.string(), shell, "basecamp://", &why, ask))
            logLines(logsDir, {"Basecamp runs already, and its window could not be brought back: " + logos::launcher::messageOf(why)});
        if (stopped()) return endStopped();
    }
#if defined(_WIN32)
    // Before the notice below goes, which may be what the person has in front.
    if (const auto groups = noWaitWindow ? std::nullopt : logos::lcn::DaemonCtlClient(sessPath.string() + "/run/logosctl.sock").hostGroups()) {
        for (const auto& group : groups->groups) {
            const bool shells = std::any_of(group.live_members.begin(), group.live_members.end(),
                                            [&](const auto& m) { return m.instance == shell.instance; });
            if (shells && group.host_pid && !logos::launcher::putInFront(*group.host_pid))
                logLines(logsDir, {"Windows leaves another window in front of Basecamp's"});
        }
    }
#endif
    isUp = true;
    stillStarting.end();
    progress.again();   // for what is asked from here on

    if (parts + leftOut > 0u && !noWaitWindow)   // the log has it too
        (void)logos::launcher::tellRenewed(logosctlPath.string(), sessPath.string(), shell, packageVersion(), parts, leftOut, ask);

    // The window is there: a link that cannot be delivered is told, and takes nothing away.
    int result = 0;
    for (;;) {
#if defined(__APPLE__)
        for (std::string& link : logos::launcher::takeMacLinks()) links.push_back(std::move(link));
#endif
        if (links.empty()) break;
        for (const std::string& link : std::exchange(links, {})) {
            std::string linkErr;
            if (logos::launcher::deliverOpenLink(logosctlPath.string(), sessPath.string(), shell, link, &linkErr, ask)) continue;
            if (stopped()) return endStopped();
            if (progress.over()) linkErr = noStep("and has not answered");
            logFailure(sessionDir, "failed to deliver basecamp:// link: " + logos::launcher::messageOf(linkErr), true, "The link could not be opened");
            result = 1;
        }
    }
    if (anothersShell && !logos::launcher::tellOtherVersion(logosctlPath.string(), sessPath.string(), shell, packageVersion(), ask)) {
        notice = {"Another version of Logos Basecamp is running", "Quit it there, then start this one."};
        logLines(logsDir, {notice.title + ". " + notice.text});
    }

    // In an AppImage the launcher stays in its terminal while the logosd that it began runs, so that Ctrl+C there
    // ends the session. The mount does not need it: the AppImage's runtime unmounts once nobody holds its pipe any
    // more, and logosd inherits that pipe. So a closed terminal ends the launcher alone, and the session goes on.
    if (ownDaemon.running() && !envOr("APPIMAGE", "").empty()) {
        logos::launcher::leaveHangupAlone();
        notice = {};   // of a link: the window is there, and at the session's end it would come too late
        while (!stopped() && ownDaemon.running()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        endOwnDaemon();
        return result;
    }
    if (stopped()) return endStopped();

    // Outside FUSE AppImage, launcher exits immediately; logosd + lcn-qt-host + basecamp_shell stay alive!
    return result;
}

int main(int argc, char** argv) {
    const std::vector<std::string> args = logos::launcher::programArguments(argc, argv);
    const auto start = [&args] {
        try {
            return startBasecamp(args);
        } catch (const std::exception& e) {
            tellUnexpected(e.what());
        } catch (...) {
            tellUnexpected("nothing more is known");
        }
        return 1;
    };
#if defined(__APPLE__)
    const auto has = [&args](const char* arg) { return std::find(args.begin(), args.end(), arg) != args.end(); };
    const bool alone = has("--config-only") || has("--help") || has("-h") || logos::launcher::environmentVariable("LOGOS_LAUNCHER_NO_AE");
    const int code = alone ? start() : logos::launcher::runMacStart(start);
#else
    const int code = start();
#endif
    // Only now, while nothing is held any more: another start need not wait until the person has read it.
    const auto self = selfExecutablePath();
    logos::launcher::showNotice(notice, self ? fs::path(*self).parent_path() : fs::path());
    return code;
}
