// Windows `_WIN32` implementation of `lcn::view_kit::checkPaths` [WS6-4, Q5-C2].
// Paired with the portable scanner portion of `logos-qt-host/view-kit/src/QmlChecker.cpp`
// when cross-compiling `lcn-view-kit-windows` for Windows UCRT.

#include <lcn/view_kit/QmlChecker.hpp>

#include "ViewFiles.hpp"

#include <lcn/qt/ViewResources.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace lcn::view_kit {
namespace qr = lcn::qt::resources;

namespace {

std::string asciiLower(std::string_view s)
{
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool hasScannedExtension(std::string_view name)
{
    const std::string lower = asciiLower(name);
    auto endsWith = [&](std::string_view ext) {
        return lower.size() >= ext.size() && lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0;
    };
    return endsWith(".qml") || endsWith(".js") || endsWith(".mjs") || endsWith(".j\xc5\xbf") || endsWith(".mj\xc5\xbf");
}

bool isQmlExtension(std::string_view name)
{
    const std::string lower = asciiLower(name);
    return lower.size() >= 4u && lower.compare(lower.size() - 4u, 4u, ".qml") == 0;
}

std::wstring utf8ToWide(std::string_view s)
{
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(std::wstring_view w)
{
    if (w.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string winErrMsg(DWORD code)
{
    return "win32 error " + std::to_string(code);
}

struct ScopedHandle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit ScopedHandle(HANDLE handle = INVALID_HANDLE_VALUE) : h(handle) {}
    ~ScopedHandle()
    {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) ::CloseHandle(h);
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    bool valid() const { return h != INVALID_HANDLE_VALUE && h != nullptr; }
};

std::string stripExtendedPrefix(std::string p)
{
    if (p.rfind("\\\\?\\UNC\\", 0) == 0) {
        return "\\\\" + p.substr(8);
    }
    if (p.rfind("\\\\?\\", 0) == 0) {
        return p.substr(4);
    }
    return p;
}

bool getFinalCanonicalPath(HANDLE h, std::string& out, std::string& err)
{
    const DWORD needed = ::GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0) {
        err = winErrMsg(::GetLastError());
        return false;
    }
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD got = ::GetFinalPathNameByHandleW(h, buf.data(), needed, FILE_NAME_NORMALIZED);
    if (got == 0 || got >= needed) {
        err = winErrMsg(::GetLastError());
        return false;
    }
    buf.resize(static_cast<std::size_t>(got));
    out = stripExtendedPrefix(wideToUtf8(buf));
    return !out.empty();
}

bool readRegularFileNoFollowWin(
    const std::string& pathUtf8, std::size_t maxBytes, std::string& out, bool& isSymlink, std::string& err)
{
    isSymlink = false;
    const std::wstring wpath = utf8ToWide(pathUtf8);
    if (wpath.empty()) {
        err = "invalid UTF-8 path";
        return false;
    }
    ScopedHandle h(::CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!h.valid()) {
        err = winErrMsg(::GetLastError());
        return false;
    }
    if (::GetFileType(h.h) != FILE_TYPE_DISK) {
        err = "not a regular file";
        return false;
    }
    FILE_BASIC_INFO info{};
    if (!::GetFileInformationByHandleEx(h.h, FileBasicInfo, &info, sizeof(info))) {
        err = winErrMsg(::GetLastError());
        return false;
    }
    if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        isSymlink = true;
        err = "symbolic link is forbidden";
        return false;
    }
    if ((info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
        err = "not a regular file";
        return false;
    }
    out.clear();
    char buf[8192];
    for (;;) {
        DWORD n = 0;
        if (!::ReadFile(h.h, buf, sizeof(buf), &n, nullptr)) {
            err = winErrMsg(::GetLastError());
            return false;
        }
        if (n == 0) break;
        if (out.size() + static_cast<std::size_t>(n) > maxBytes) {
            err = "exceeds size bound";
            return false;
        }
        out.append(buf, static_cast<std::size_t>(n));
    }
    return true;
}

std::string joinPath(const std::string& a, const std::string& b)
{
    if (a.empty()) return b;
    if (a.back() == '/' || a.back() == '\\') return a + b;
    return a + "/" + b;
}

void walkTreeNoFollowWin(const std::string& dirPath, int depth, std::set<std::string>& appModules,
    std::vector<std::string>& filesToScan, std::vector<Finding>& findings, std::string& ioError)
{
    if (!ioError.empty()) return;
    if (depth > qr::kMaxDepth) {
        findings.push_back(Finding{dirPath, 1, 1, "resource", "directory exceeds maximum nesting depth"});
        return;
    }

    const std::wstring wdir = utf8ToWide(dirPath);
    if (wdir.empty()) {
        ioError = dirPath + ": invalid UTF-8 path";
        return;
    }
    std::wstring pattern = wdir;
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') pattern.push_back(L'\\');
    pattern.push_back(L'*');

    WIN32_FIND_DATAW fd{};
    HANDLE findH = ::FindFirstFileW(pattern.c_str(), &fd);
    if (findH == INVALID_HANDLE_VALUE) {
        const DWORD e = ::GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) return;
        ioError = dirPath + ": " + winErrMsg(e);
        return;
    }

    struct Entry {
        std::string name;
        DWORD attrs;
    };
    std::vector<Entry> entries;
    do {
        const std::wstring_view wn(fd.cFileName);
        if (wn == L"." || wn == L"..") continue;
        entries.push_back(Entry{wideToUtf8(wn), fd.dwFileAttributes});
    } while (::FindNextFileW(findH, &fd));
    const DWORD endErr = ::GetLastError();
    ::FindClose(findH);
    if (endErr != ERROR_NO_MORE_FILES) {
        ioError = dirPath + ": " + winErrMsg(endErr);
        return;
    }

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });

    for (const Entry& e : entries) {
        const std::string childPath = joinPath(dirPath, e.name);
        if ((e.attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            findings.push_back(Finding{childPath, 1, 1, "symlink", "symbolic link is forbidden in a view tree"});
            continue;
        }
        if ((e.attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            const std::wstring wchild = utf8ToWide(childPath);
            ScopedHandle sub(::CreateFileW(wchild.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!sub.valid()) {
                ioError = childPath + ": " + winErrMsg(::GetLastError());
                return;
            }
            FILE_BASIC_INFO subInfo{};
            if (!::GetFileInformationByHandleEx(sub.h, FileBasicInfo, &subInfo, sizeof(subInfo))) {
                ioError = childPath + ": " + winErrMsg(::GetLastError());
                return;
            }
            if ((subInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                findings.push_back(Finding{childPath, 1, 1, "symlink", "symbolic link is forbidden in a view tree"});
                continue;
            }
            walkTreeNoFollowWin(childPath, depth + 1, appModules, filesToScan, findings, ioError);
            if (!ioError.empty()) return;
            continue;
        }
        if ((e.attrs & FILE_ATTRIBUTE_DEVICE) != 0) continue;

        if (qr::isQt612UnregisterCrashName(e.name)) {
            findings.push_back(Finding{
                childPath, 1, 1, "filename", "filename has a Qt 6.12.1 type-unregistration crash pattern (G1165)"});
        }
        if (qr::isQmldir(e.name)) {
            std::string body;
            bool isSym = false;
            std::string readErr;
            if (!readRegularFileNoFollowWin(childPath, qr::kMaxQmldirBytes, body, isSym, readErr)) {
                if (isSym) {
                    findings.push_back(
                        Finding{childPath, 1, 1, "symlink", "symbolic link is forbidden in a view tree"});
                } else {
                    findings.push_back(Finding{childPath, 1, 1, "qmldir", "cannot read qmldir: " + readErr});
                }
                continue;
            }
            if (const auto prob = qr::qmldirProblem(body)) {
                findings.push_back(Finding{childPath, 1, 1, "qmldir", "qmldir " + *prob});
            }
            std::istringstream in(body);
            std::string line;
            int lineNo = 0;
            while (std::getline(in, line)) {
                ++lineNo;
                std::istringstream ls(line);
                std::string kw;
                std::string uri;
                if (ls >> kw >> uri && kw == "module") {
                    if (isReservedModuleUri(uri)) {
                        findings.push_back(Finding{
                            childPath, lineNo, 1, "qmldir", "qmldir cannot declare reserved module '" + uri + "'"});
                    } else {
                        appModules.insert(uri);
                    }
                }
            }
            continue;
        }
        if (hasScannedExtension(e.name)) {
            filesToScan.push_back(childPath);
        }
    }
}

}  // namespace

QmlCheckReport checkPaths(const std::vector<std::string>& roots, const QmlCheckOptions& opts)
{
    QmlCheckReport rep;
    std::set<std::string> appModules;
    for (const std::string& mod : opts.extraModules) {
        if (isReservedModuleUri(mod)) {
            rep.findings.push_back(
                Finding{"<cli>", 1, 1, "import", "--module cannot claim reserved module URI '" + mod + "'"});
        } else {
            appModules.insert(mod);
        }
    }

    std::vector<std::string> files;
    for (const std::string& root : roots) {
        const std::wstring wroot = utf8ToWide(root);
        if (wroot.empty()) {
            rep.ioError = root + ": invalid UTF-8 path";
            return rep;
        }
        ScopedHandle hRoot(::CreateFileW(wroot.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!hRoot.valid()) {
            rep.ioError = root + ": " + winErrMsg(::GetLastError());
            return rep;
        }
        FILE_BASIC_INFO info{};
        if (!::GetFileInformationByHandleEx(hRoot.h, FileBasicInfo, &info, sizeof(info))) {
            rep.ioError = root + ": " + winErrMsg(::GetLastError());
            return rep;
        }
        if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            rep.findings.push_back(Finding{root, 1, 1, "symlink", "root path is a symbolic link"});
            continue;
        }
        if ((info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            if ((info.FileAttributes & FILE_ATTRIBUTE_DEVICE) != 0 || ::GetFileType(hRoot.h) != FILE_TYPE_DISK) {
                rep.findings.push_back(
                    Finding{root, 1, 1, "resource", "path is neither a regular file nor a directory"});
                continue;
            }
            if (qr::isQt612UnregisterCrashName(root)) {
                rep.findings.push_back(Finding{
                    root, 1, 1, "filename", "filename has a Qt 6.12.1 type-unregistration crash pattern (G1165)"});
            }
            files.push_back(root);
            continue;
        }

        if (!opts.noResourceCheck) {
            qr::FolderRules rules;
            rules.exemptBackend = opts.exemptBackend;
            rules.developerFolder = false;
            const qr::FolderVerdict v = qr::checkFolder(root, rules);
            if (v.refused()) {
                std::string full = root;
                if (v.refusedPath.has_value() && !v.refusedPath->empty()) {
                    full.push_back('/');
                    full.append(*v.refusedPath);
                }
                std::string rule = "resource";
                if (v.reason == "is a link") {
                    rule = "symlink";
                } else if (v.reason.rfind("is a qmldir", 0) == 0) {
                    rule = "qmldir";
                }
                rep.findings.push_back(Finding{full, 1, 1, std::move(rule), v.reason});
            }
        }

        const std::string vcPath = joinPath(root, "view.cbor");
        const std::wstring wvc = utf8ToWide(vcPath);
        const DWORD vcAttrs = wvc.empty() ? INVALID_FILE_ATTRIBUTES : ::GetFileAttributesW(wvc.c_str());
        const bool hasViewCbor = (vcAttrs != INVALID_FILE_ATTRIBUTES);
        if (opts.isViewDir || hasViewCbor) {
            std::string canonical;
            std::string canonErr;
            if (!getFinalCanonicalPath(hRoot.h, canonical, canonErr)) {
                rep.findings.push_back(
                    Finding{root, 1, 1, "view-cbor", "cannot canonicalize view dir: " + canonErr});
            } else {
                const auto vr = lcn::qt_host::validateViewResourceFolder(canonical);
                if (!vr.ok()) {
                    rep.findings.push_back(Finding{vcPath, 1, 1, "view-cbor", vr.error});
                }
            }
        }

        walkTreeNoFollowWin(root, 0, appModules, files, rep.findings, rep.ioError);
        if (!rep.ioError.empty()) return rep;
    }

    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());

    constexpr std::size_t kMaxScannedFileBytes = std::size_t{16} * 1024u * 1024u;
    for (const std::string& f : files) {
        std::string body;
        bool isSym = false;
        std::string readErr;
        if (!readRegularFileNoFollowWin(f, kMaxScannedFileBytes, body, isSym, readErr)) {
            if (isSym) {
                rep.findings.push_back(Finding{f, 1, 1, "symlink", "symbolic link is forbidden"});
                continue;
            }
            rep.ioError = "cannot read " + f + ": " + readErr;
            return rep;
        }
        ++rep.filesScanned;
        scanSource(f, body, isQmlExtension(f), appModules, opts.tests, rep.findings);
    }

    std::stable_sort(rep.findings.begin(), rep.findings.end(), [](const Finding& a, const Finding& b) {
        return std::tie(a.path, a.line, a.col, a.rule, a.what) < std::tie(b.path, b.line, b.col, b.rule, b.what);
    });
    rep.findings.erase(std::unique(rep.findings.begin(), rep.findings.end(),
                           [](const Finding& a, const Finding& b) {
                               return a.path == b.path && a.line == b.line && a.col == b.col && a.rule == b.rule;
                           }),
        rep.findings.end());
    return rep;
}

}  // namespace lcn::view_kit
