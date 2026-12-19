#include "ViewPackageVerifier.h"

#include <lcn/stubcheck.h>
#include <lcn/view_kit/QmlChecker.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/sdk/cbor.hpp>

#include <cerrno>
#include <cstring>
#include <set>
#include <sstream>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

constexpr std::size_t kMaxCborFileBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxViewCborBytes = 4096u;
constexpr const char* kCommitmentModel = "logos.commitment-model.2026-10";
constexpr const char* kHashProfile = "logos.hash-profile.2026-08.choice-index";
constexpr const char* kHashSuite = "logos.hash-suite.blake3-256";

#if defined(_WIN32)
bool utf8ToWide(const std::string& utf8, std::wstring& out) {
    if (utf8.empty()) {
        out.clear();
        return true;
    }
    const int need = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                           utf8.data(), static_cast<int>(utf8.size()),
                                           nullptr, 0);
    if (need <= 0) return false;
    out.resize(static_cast<std::size_t>(need));
    const int wrote = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                            utf8.data(), static_cast<int>(utf8.size()),
                                            out.data(), need);
    return wrote == need;
}

bool checkDirNoReparseWin(const std::wstring& dirPath, std::string& err) {
    HANDLE h = ::CreateFileW(dirPath.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "cannot open directory (no-follow): Win32 error " + std::to_string(::GetLastError());
        return false;
    }
    FILE_BASIC_INFO binfo{};
    const BOOL ok = ::GetFileInformationByHandleEx(h, FileBasicInfo, &binfo, sizeof(binfo));
    ::CloseHandle(h);
    if (!ok) {
        err = "GetFileInformationByHandleEx failed on directory";
        return false;
    }
    if ((binfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        err = "refused NTFS reparse point in directory path";
        return false;
    }
    if ((binfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        err = "path component is not a directory";
        return false;
    }
    return true;
}

bool readFileNoFollowWin(const std::wstring& wpath,
                         const std::string& displayPath,
                         std::size_t maxBytes,
                         std::vector<std::uint8_t>& out,
                         std::string& err) {
    HANDLE h = ::CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "cannot open " + displayPath + " (no-follow): Win32 error " + std::to_string(::GetLastError());
        return false;
    }
    if (::GetFileType(h) != FILE_TYPE_DISK) {
        ::CloseHandle(h);
        err = displayPath + " is not a regular disk file";
        return false;
    }
    FILE_BASIC_INFO binfo{};
    if (!::GetFileInformationByHandleEx(h, FileBasicInfo, &binfo, sizeof(binfo)) ||
        (binfo.FileAttributes &
         (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
        ::CloseHandle(h);
        err = displayPath + " is a reparse point or non-regular file";
        return false;
    }
    LARGE_INTEGER fsize{};
    if (!::GetFileSizeEx(h, &fsize) || fsize.QuadPart < 0 ||
        static_cast<std::uint64_t>(fsize.QuadPart) > static_cast<std::uint64_t>(maxBytes)) {
        ::CloseHandle(h);
        err = displayPath + " exceeds maximum allowed size";
        return false;
    }
    out.resize(static_cast<std::size_t>(fsize.QuadPart));
    std::size_t off = 0;
    while (off < out.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(out.size() - off, 1u << 20));
        DWORD got = 0;
        if (!::ReadFile(h, out.data() + off, chunk, &got, nullptr)) {
            const DWORD e = ::GetLastError();
            ::CloseHandle(h);
            err = "ReadFile failed on " + displayPath + ": Win32 error " + std::to_string(e);
            return false;
        }
        if (got == 0) break;
        off += static_cast<std::size_t>(got);
    }
    ::CloseHandle(h);
    if (off != out.size()) {
        err = "short read on " + displayPath;
        return false;
    }
    return true;
}

bool readFileNoFollow(const std::string& path,
                      std::size_t maxBytes,
                      std::vector<std::uint8_t>& out,
                      std::string& err) {
    std::wstring wp;
    if (!utf8ToWide(path, wp)) {
        err = "invalid UTF-8 path: " + path;
        return false;
    }
    return readFileNoFollowWin(wp, path, maxBytes, out, err);
}

bool readRelativeNoFollow(const std::string& rootDir,
                          const std::string& relPath,
                          std::size_t maxBytes,
                          std::vector<std::uint8_t>& out,
                          std::string& err) {
    if (relPath.empty() || relPath[0] == '/' || relPath.find('\\') != std::string::npos ||
        relPath.find(':') != std::string::npos) {
        err = "invalid relative path: " + relPath;
        return false;
    }
    std::wstring cur;
    if (!utf8ToWide(rootDir, cur) || cur.empty()) {
        err = "invalid root directory: " + rootDir;
        return false;
    }
    if (!checkDirNoReparseWin(cur, err)) {
        return false;
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= relPath.size()) {
        const std::size_t slash = relPath.find('/', start);
        const std::string seg = (slash == std::string::npos)
            ? relPath.substr(start)
            : relPath.substr(start, slash - start);
        if (seg.empty() || seg == "." || seg == "..") {
            err = "unsafe path segment in " + relPath;
            return false;
        }
        parts.push_back(seg);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        std::wstring wseg;
        if (!utf8ToWide(parts[i], wseg)) {
            err = "invalid UTF-8 segment in " + relPath;
            return false;
        }
        if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/') cur.push_back(L'\\');
        cur += wseg;
        if (!checkDirNoReparseWin(cur, err)) {
            err = "path component " + parts[i] + " in " + relPath + ": " + err;
            return false;
        }
    }
    std::wstring wleaf;
    if (!utf8ToWide(parts.back(), wleaf)) {
        err = "invalid UTF-8 leaf in " + relPath;
        return false;
    }
    if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/') cur.push_back(L'\\');
    cur += wleaf;
    return readFileNoFollowWin(cur, relPath, maxBytes, out, err);
}
#else
bool readFileNoFollow(const std::string& path,
                      std::size_t maxBytes,
                      std::vector<std::uint8_t>& out,
                      std::string& err) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        err = "cannot open " + path + " (no-follow): " + std::strerror(errno);
        return false;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        err = "fstat failed on " + path + ": " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        err = path + " is not a regular file";
        ::close(fd);
        return false;
    }
    if (st.st_size < 0 || static_cast<std::size_t>(st.st_size) > maxBytes) {
        err = path + " exceeds maximum allowed size";
        ::close(fd);
        return false;
    }
    out.resize(static_cast<std::size_t>(st.st_size));
    std::size_t off = 0;
    while (off < out.size()) {
        const ssize_t n = ::read(fd, out.data() + off, out.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            err = "read failed on " + path + ": " + std::strerror(errno);
            ::close(fd);
            return false;
        }
        if (n == 0) break;
        off += static_cast<std::size_t>(n);
    }
    ::close(fd);
    if (off != out.size()) {
        err = "short read on " + path;
        return false;
    }
    return true;
}

bool readRelativeNoFollow(const std::string& rootDir,
                          const std::string& relPath,
                          std::size_t maxBytes,
                          std::vector<std::uint8_t>& out,
                          std::string& err) {
    if (relPath.empty() || relPath[0] == '/' || relPath.find('\\') != std::string::npos) {
        err = "invalid relative path: " + relPath;
        return false;
    }
    int cur = ::open(rootDir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (cur < 0) {
        err = "cannot open directory " + rootDir + ": " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= relPath.size()) {
        const std::size_t slash = relPath.find('/', start);
        const std::string seg = (slash == std::string::npos)
            ? relPath.substr(start)
            : relPath.substr(start, slash - start);
        if (seg.empty() || seg == "." || seg == "..") {
            ::close(cur);
            err = "unsafe path segment in " + relPath;
            return false;
        }
        parts.push_back(seg);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        const int next = ::openat(cur, parts[i].c_str(),
                                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        ::close(cur);
        if (next < 0) {
            err = "path component " + parts[i] + " in " + relPath +
                  " failed no-follow open: " + std::strerror(errno);
            return false;
        }
        cur = next;
    }
    const int fd = ::openat(cur, parts.back().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ::close(cur);
    if (fd < 0) {
        err = "file " + relPath + " failed no-follow open: " + std::strerror(errno);
        return false;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        err = "file " + relPath + " is not a regular file";
        return false;
    }
    if (st.st_size < 0 || static_cast<std::size_t>(st.st_size) > maxBytes) {
        ::close(fd);
        err = "file " + relPath + " exceeds maximum size";
        return false;
    }
    out.resize(static_cast<std::size_t>(st.st_size));
    std::size_t off = 0;
    while (off < out.size()) {
        const ssize_t n = ::read(fd, out.data() + off, out.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            err = "read failed on " + relPath;
            return false;
        }
        if (n == 0) break;
        off += static_cast<std::size_t>(n);
    }
    ::close(fd);
    return off == out.size();
}
#endif

bool bytesEqual(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) noexcept {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
}

bool isValidRecordId(std::string_view rid) noexcept {
    if (rid.size() != 32u) return false;
    for (char c : rid) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool isNonZero32(const std::array<std::uint8_t, 32>& a) noexcept {
    for (std::uint8_t b : a) {
        if (b != 0u) return true;
    }
    return false;
}

bool moduleRequiresRoot(const Value& modMap, const std::array<std::uint8_t, 32>& root) {
    const Value* reqs = modMap.find("requires");
    if (!reqs || !reqs->is(Kind::Array)) return false;
    for (const Value& req : reqs->items()) {
        if (!req.is(Kind::Map)) continue;
        const Value* c = req.find("contract");
        if (!c) continue;
        if (c->is(Kind::Bytes) && bytesEqual(c->data(), root)) {
            return true;
        }
        if (c->is(Kind::Map)) {
            if (const Value* sr = c->find("schema_root"); sr && sr->is(Kind::Bytes) &&
                bytesEqual(sr->data(), root)) {
                return true;
            }
        }
    }
    return false;
}

bool checkQtViewConfigDecl(const Value& modMap,
                           const std::string& modName,
                           const ViewPackageVerifyOptions& opts,
                           std::string& err) {
    // 1. Consumer-only: NO primary_contract, NO implements, NO extends.
    if (modMap.find("primary_contract") != nullptr) {
        err = "view module " + modName + " declares a primary_contract (must be consumer-only)";
        return false;
    }
    if (const Value* imp = modMap.find("implements"); imp != nullptr) {
        if (!imp->is(Kind::Array) || !imp->items().empty()) {
            err = "view module " + modName + " declares implements (must be consumer-only)";
            return false;
        }
    }
    if (modMap.find("extends") != nullptr) {
        err = "view module " + modName + " declares extends (must be consumer-only)";
        return false;
    }

    // 2. Protected configuration (`SPEC CONFIGURATION l.134`, `presentation-profile.md` §2.4):
    //    MUST declare `configuration`, MUST NOT declare `default_artifact` or `live_reconfiguration: true`,
    //    and MUST match `qt_view.config`'s pinned schema commitment!
    const Value* cfg = modMap.find("configuration");
    if (!cfg || !cfg->is(Kind::Map)) {
        err = "view module " + modName + " is missing its qt_view.config configuration declaration";
        return false;
    }
    if (cfg->find("default_artifact") != nullptr) {
        err = "view module " + modName + " declares a default_artifact for qt_view.config (refused by policy)";
        return false;
    }
    if (const Value* live = cfg->find("live_reconfiguration"); live != nullptr) {
        if (!live->is(Kind::Bool) || live->as_bool()) {
            err = "view module " + modName + " enables or misdeclares live_reconfiguration on qt_view.config (refused by policy)";
            return false;
        }
    }

    if (const Value* rootRule = cfg->find("root");
        !rootRule || !rootRule->is(Kind::Text) || rootRule->text_view() != "qt_view.config") {
        err = "view module " + modName + " configuration root must be qt_view.config";
        return false;
    }

    const Value* sc = cfg->find("schema_commitment");
    if (!sc || !sc->is(Kind::Map)) {
        err = "view module " + modName + " configuration is missing schema_commitment";
        return false;
    }
    const std::size_t scKeys = sc->entries().size();
    if (scKeys != 4u && scKeys != 5u) {
        err = "view module " + modName + " configuration schema_commitment has unexpected key count";
        return false;
    }
    const Value* cm = sc->find("commitment_model");
    const Value* hp = sc->find("hash_profile");
    const Value* hs = sc->find("hash_suite");
    const Value* sr = sc->find("schema_root");
    if (!cm || !cm->is(Kind::Text) || cm->text_view() != kCommitmentModel ||
        !hp || !hp->is(Kind::Text) || hp->text_view() != kHashProfile ||
        !hs || !hs->is(Kind::Text) || hs->text_view() != kHashSuite ||
        !sr || !sr->is(Kind::Bytes) || sr->data().size() != 32u) {
        err = "view module " + modName + " configuration has invalid schema_commitment metadata";
        return false;
    }
    if (!bytesEqual(sr->data(), opts.qtViewConfigSchemaRoot)) {
        err = "view module " + modName + " configuration schema_root does not match qt_view.config";
        return false;
    }
    // [SPEC PM §4, Q5-C1] Manifest `configuration.schema_commitment` is a 4-key
    // `logos.schema_commitment`; when a 5th key is present it MUST be a valid 32-byte
    // `schema_subtree_root` matching `opts.qtViewConfigSubtreeRoot` (no unknown keys).
    if (scKeys == 5u) {
        const Value* st = sc->find("schema_subtree_root");
        if (!st || !st->is(Kind::Bytes) || st->data().size() != 32u ||
            !bytesEqual(st->data(), opts.qtViewConfigSubtreeRoot)) {
            err = "view module " + modName + " configuration schema_subtree_root is invalid or does not match qt_view.config";
            return false;
        }
    }
    return true;
}

bool moduleLooksLikeView(const Value& modMap,
                         const std::string& modName,
                         const std::set<std::string>& artifactPaths,
                         const ViewPackageVerifyOptions& opts) {
    if (artifactPaths.count(modName + "/view.cbor") > 0u) {
        return true;
    }
    if (const Value* cfg = modMap.find("configuration"); cfg && cfg->is(Kind::Map)) {
        if (const Value* sc = cfg->find("schema_commitment"); sc && sc->is(Kind::Map)) {
            if (const Value* sr = sc->find("schema_root"); sr && sr->is(Kind::Bytes) &&
                isNonZero32(opts.qtViewConfigSchemaRoot) &&
                bytesEqual(sr->data(), opts.qtViewConfigSchemaRoot)) {
                return true;
            }
        }
        if (const Value* rootRule = cfg->find("root"); rootRule && rootRule->is(Kind::Text) &&
            rootRule->text_view() == "qt_view.config") {
            return true;
        }
    }
    return false;
}

}  // namespace

bool ViewPackageVerifier::loadQtViewConfigRootsFromDeclCbor(
    const std::string& declCborPath,
    std::array<std::uint8_t, 32>& outSchemaRoot,
    std::array<std::uint8_t, 32>& outSubtreeRoot,
    std::string* errorOut) {
    std::vector<std::uint8_t> raw;
    std::string err;
    if (!readFileNoFollow(declCborPath, kMaxCborFileBytes, raw, err)) {
        if (errorOut) *errorOut = err;
        return false;
    }
    auto dec = logos::sdk::cbor::decode(raw);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = "invalid configuration declaration CBOR";
        return false;
    }
    const Value* schema = dec->find("schema");
    if (!schema || !schema->is(Kind::Map)) {
        if (errorOut) *errorOut = "configuration declaration missing schema map";
        return false;
    }
    const Value* sc = schema->find("schema_commitment");
    if (!sc || !sc->is(Kind::Map)) {
        if (errorOut) *errorOut = "configuration declaration missing schema_commitment";
        return false;
    }
    const Value* sr = sc->find("schema_root");
    const Value* st = sc->find("schema_subtree_root");
    if (!sr || !sr->is(Kind::Bytes) || sr->data().size() != 32u ||
        !st || !st->is(Kind::Bytes) || st->data().size() != 32u) {
        if (errorOut) *errorOut = "configuration declaration missing 32-byte schema/subtree roots";
        return false;
    }
    std::memcpy(outSchemaRoot.data(), sr->data().data(), 32u);
    std::memcpy(outSubtreeRoot.data(), st->data().data(), 32u);
    return true;
}

ViewPackageVerificationResult ViewPackageVerifier::verifyInstalledPackage(
    const std::string& pmStateDir,
    const std::string& packageName,
    const std::string& packageVersion,
    std::span<const std::uint8_t> expectedManifestRoot,
    const ViewPackageVerifyOptions& opts) {
    ViewPackageVerificationResult out;
    if (pmStateDir.empty()) {
        out.error = "pm_state_dir is empty";
        return out;
    }

    const std::string installDir = pmStateDir + "/install";
    // Real PM layout (`logos_core/pm/store.nim` / `installed.cddl`): `<pm_state_dir>/install/index`
    // (fallback to `index.cbor` only if `index` does not exist, for legacy unit-test fixtures).
    std::string indexPath = installDir + "/index";
    std::vector<std::uint8_t> indexBytes;
    std::string firstErr;
    if (!readFileNoFollow(indexPath, kMaxCborFileBytes, indexBytes, firstErr)) {
        const std::string altIndexPath = installDir + "/index.cbor";
        std::string altErr;
        if (!readFileNoFollow(altIndexPath, kMaxCborFileBytes, indexBytes, altErr)) {
            out.error = firstErr;
            return out;
        }
        indexPath = altIndexPath;
    }
    auto indexVal = logos::sdk::cbor::decode(indexBytes);
    if (!indexVal || !indexVal->is(Kind::Map)) {
        out.error = "installed index is not a valid CBOR map";
        return out;
    }
    const Value* records = indexVal->find("records");
    if (!records || !records->is(Kind::Array)) {
        out.error = "installed index missing records array";
        return out;
    }

    std::string rid;
    std::uint64_t generation = 0u;
    for (const Value& item : records->items()) {
        if (!item.is(Kind::Map)) continue;
        const Value* r = item.find("rid");
        if (!r || !r->is(Kind::Text)) continue;
        // Real PM `lcn.pm_index_entry`: `{ rid, generation, package, version }`.
        // Also support nested `{ identity: { package, version }, rid }` for unit-test fixtures.
        const Value* p = item.find("package");
        const Value* v = item.find("version");
        if ((!p || !v)) {
            if (const Value* id = item.find("identity"); id && id->is(Kind::Map)) {
                p = id->find("package");
                v = id->find("version");
            }
        }
        if (p && p->is(Kind::Text) && v && v->is(Kind::Text) &&
            p->text_view() == packageName && v->text_view() == packageVersion) {
            rid = std::string(r->text_view());
            if (const Value* g = item.find("generation"); g && g->is(Kind::Uint) && g->arg() > 0u) {
                generation = g->arg();
            }
            break;
        }
    }
    if (rid.empty()) {
        out.error = packageName + "@" + packageVersion + " is not in the installed index";
        return out;
    }
    if (!isValidRecordId(rid)) {
        out.error = "invalid installed record id in index";
        return out;
    }

    const std::string recordDir = installDir + "/r/" + rid;
    out = verifyRecordDir(recordDir, packageName, packageVersion, expectedManifestRoot, opts, generation);
    out.recordId = rid;
    return out;
}

ViewPackageVerificationResult ViewPackageVerifier::verifyRecordDir(
    const std::string& recordDir,
    const std::string& packageName,
    const std::string& packageVersion,
    std::span<const std::uint8_t> expectedManifestRoot,
    const ViewPackageVerifyOptions& opts,
    std::uint64_t generation) {
    ViewPackageVerificationResult out;

    if (expectedManifestRoot.size() != 32u) {
        out.error = "expectedManifestRoot must be 32 bytes";
        return out;
    }
    if (!isNonZero32(opts.qtViewConfigSchemaRoot) || !isNonZero32(opts.qtViewConfigSubtreeRoot)) {
        out.error = "qt_view.config pinned schema_root and schema_subtree_root must be non-zero 32-byte roots";
        return out;
    }

    // 1. Read & verify installed record BEFORE touching anything inside `a/` (`B1-C6`).
    //    Real PM layout (`installed.cddl`): `m/record.<generation>` and `m/manifest.cbor`.
    std::string recordFilePath;
    std::string manifestFilePath;
    if (generation > 0u) {
        recordFilePath = recordDir + "/m/record." + std::to_string(generation);
        manifestFilePath = recordDir + "/m/manifest.cbor";
    } else {
        recordFilePath = recordDir + "/record.cbor";
        manifestFilePath = recordDir + "/manifest.cbor";
    }

    std::vector<std::uint8_t> recBytes;
    if (!readFileNoFollow(recordFilePath, kMaxCborFileBytes, recBytes, out.error)) {
        return out;
    }
    auto recVal = logos::sdk::cbor::decode(recBytes);
    if (!recVal || !recVal->is(Kind::Map)) {
        out.error = "installed record file is not a valid CBOR map";
        return out;
    }
    // Real PM `lcn.pm_installed_record` wraps `{ format: 1, record: bstr, generation, archive_digest }`.
    // Fixtures may wrap `{ record: map }` or be the `installed_package_record` map directly.
    std::optional<Value> decodedInnerRecord;
    const Value* rec = nullptr;
    if (const Value* recField = recVal->find("record"); recField != nullptr) {
        if (recField->is(Kind::Bytes)) {
            auto inner = logos::sdk::cbor::decode(recField->data());
            if (!inner || !inner->is(Kind::Map)) {
                out.error = "installed record inner CBOR bytes are not a valid map";
                return out;
            }
            decodedInnerRecord = std::move(*inner);
            rec = &(*decodedInnerRecord);
        } else if (recField->is(Kind::Map)) {
            rec = recField;
        } else {
            out.error = "installed record field has invalid CBOR type";
            return out;
        }
    } else {
        rec = &(*recVal);
    }

    const Value* ident = rec->find("identity");
    if (!ident || !ident->is(Kind::Map)) {
        out.error = "record.cbor missing identity";
        return out;
    }
    const Value* rPkg = ident->find("package");
    const Value* rVer = ident->find("version");
    if (!rPkg || !rPkg->is(Kind::Text) || rPkg->text_view() != packageName ||
        !rVer || !rVer->is(Kind::Text) || rVer->text_view() != packageVersion) {
        out.error = "record.cbor identity does not match approved package@version";
        return out;
    }

    const Value* mc = rec->find("manifest_commitment");
    if (!mc || !mc->is(Kind::Map)) {
        out.error = "record.cbor missing manifest_commitment";
        return out;
    }
    const Value* cm = mc->find("commitment_model");
    const Value* hp = mc->find("hash_profile");
    const Value* hs = mc->find("hash_suite");
    const Value* vr = mc->find("value_root");
    if (!cm || !cm->is(Kind::Text) || cm->text_view() != kCommitmentModel ||
        !hp || !hp->is(Kind::Text) || hp->text_view() != kHashProfile ||
        !hs || !hs->is(Kind::Text) || hs->text_view() != kHashSuite ||
        !vr || !vr->is(Kind::Bytes) || !bytesEqual(vr->data(), expectedManifestRoot)) {
        out.error = "record.cbor manifest_commitment does not match InstallPlan.approved";
        return out;
    }

    // 2. Read `manifest.cbor` to inspect module declarations (`configuration`, `default_artifact`,
    //    `live_reconfiguration`, `requires`) and variant artifacts.
    std::vector<std::uint8_t> manBytes;
    if (!readFileNoFollow(manifestFilePath, kMaxCborFileBytes, manBytes, out.error)) {
        return out;
    }
    auto manVal = logos::sdk::cbor::decode(manBytes);
    if (!manVal || !manVal->is(Kind::Map)) {
        out.error = "manifest.cbor is not a valid CBOR map";
        return out;
    }

    // Collect installed artifacts from `installed_package_record`.
    // Real PM uses `local_path` (relative to `a/`); fixtures may use `path`.
    struct ArtInfo {
        std::string id;
        std::string kind;
        std::string path;
        std::array<std::uint8_t, 32> hash{};
        bool hasHash = false;
    };
    std::vector<ArtInfo> artifacts;
    std::set<std::string> artifactPaths;
    const Value* recArts = rec->find("artifacts");
    if (!recArts || !recArts->is(Kind::Array)) {
        out.error = "installed record missing artifacts array";
        return out;
    }
    for (const Value& a : recArts->items()) {
        if (!a.is(Kind::Map)) continue;
        ArtInfo ai;
        if (const Value* v = a.find("id"); v && v->is(Kind::Text)) ai.id = std::string(v->text_view());
        if (const Value* v = a.find("kind"); v && v->is(Kind::Text)) ai.kind = std::string(v->text_view());
        if (const Value* v = a.find("local_path"); v && v->is(Kind::Text)) {
            ai.path = std::string(v->text_view());
        } else if (const Value* v = a.find("path"); v && v->is(Kind::Text)) {
            ai.path = std::string(v->text_view());
        }
        if (const Value* h = a.find("hash"); h && h->is(Kind::Bytes) && h->data().size() == 32u) {
            std::memcpy(ai.hash.data(), h->data().data(), 32u);
            ai.hasHash = true;
        } else if (const Value* hmap = a.find("hash"); hmap && hmap->is(Kind::Map)) {
            const Value* s = hmap->find("hash_suite");
            const Value* d = hmap->find("digest");
            if (s && s->is(Kind::Text) && s->text_view() == kHashSuite &&
                d && d->is(Kind::Bytes) && d->data().size() == 32u) {
                std::memcpy(ai.hash.data(), d->data().data(), 32u);
                ai.hasHash = true;
            }
        }
        artifactPaths.insert(ai.path);
        artifacts.push_back(std::move(ai));
    }

    // Collect module declarations from `manifest.cbor` (preferring top-level `modules` or variant's).
    const Value* modulesArr = manVal->find("modules");
    if (!modulesArr || !modulesArr->is(Kind::Array)) {
        modulesArr = rec->find("modules");
    }
    if (!modulesArr || !modulesArr->is(Kind::Array)) {
        out.error = "manifest.cbor missing modules array";
        return out;
    }

    const std::string aDir = recordDir + "/a";
    out.artifactsDir = aDir;

    for (const Value& mod : modulesArr->items()) {
        if (!mod.is(Kind::Map)) continue;
        const Value* nameVal = mod.find("module");
        if (!nameVal || !nameVal->is(Kind::Text) || nameVal->text_view().empty()) {
            out.error = "manifest contains module declaration with missing name";
            return out;
        }
        const std::string modName(nameVal->text_view());
        const bool reqConsent = opts.consentPromptRoot.has_value() &&
                                moduleRequiresRoot(mod, *opts.consentPromptRoot);
        const bool reqIntents = opts.intentsModuleRoot.has_value() &&
                                moduleRequiresRoot(mod, *opts.intentsModuleRoot);

        if (!moduleLooksLikeView(mod, modName, artifactPaths, opts)) {
            VerifiedBackendModule bm;
            bm.moduleName = modName;
            bm.requiresConsentPrompt = reqConsent;
            bm.requiresIntentsModule = reqIntents;
            out.backendModules.push_back(std::move(bm));
            continue;
        }

        // 3a. No `qt_view.config` default / no `live_reconfiguration` / consumer-only check.
        if (!checkQtViewConfigDecl(mod, modName, opts, out.error)) {
            return out;
        }

        // 3b. Zero `module-binary` artifacts inside `<modName>/` (`D1-3` precondition)
        //     and locate this view module's `module-binary` stub artifact.
        const std::string segPrefix = modName + "/";
        const ArtInfo* stubArt = nullptr;
        for (const ArtInfo& a : artifacts) {
            if (a.path == modName) {
                out.error = "view module " + modName + " resource path collides with a file artifact";
                return out;
            }
            if (a.path.rfind(segPrefix, 0) == 0 && a.kind == "module-binary") {
                out.error = "view resource folder " + modName + "/ contains module-binary artifact " + a.id;
                return out;
            }
            if (a.kind == "module-binary" && a.id == modName) {
                stubArt = &a;
            }
        }
        if (!stubArt) {
            // Also check `artifact` field on the module declaration.
            if (const Value* artRef = mod.find("artifact"); artRef && artRef->is(Kind::Text)) {
                for (const ArtInfo& a : artifacts) {
                    if (a.kind == "module-binary" && a.id == artRef->text_view()) {
                        stubArt = &a;
                        break;
                    }
                }
            }
        }
        if (!stubArt || !stubArt->hasHash || stubArt->path.empty()) {
            out.error = "view module " + modName + " has no verifiable module-binary stub artifact";
            return out;
        }

        // 3c. Read `<modName>/view.cbor` (O_NOFOLLOW) and check `stub_format` explicitly.
        std::vector<std::uint8_t> viewCborBytes;
        if (!readRelativeNoFollow(aDir, modName + "/view.cbor", kMaxViewCborBytes, viewCborBytes, out.error)) {
            out.error = "view module " + modName + ": " + out.error;
            return out;
        }
        auto viewMeta = logos::sdk::cbor::decode(viewCborBytes);
        if (!viewMeta || !viewMeta->is(Kind::Map)) {
            out.error = "view module " + modName + "/view.cbor is not a valid CBOR map";
            return out;
        }
        std::uint64_t stubFmt = 1u;
        if (const Value* sf = viewMeta->find("stub_format"); sf && sf->is(Kind::Uint)) {
            stubFmt = sf->arg();
        }
        if (stubFmt > 1u) {
            out.error = "This app requires a newer version of Logos Basecamp (unsupported view stub format " +
                        std::to_string(stubFmt) + ").";
            return out;
        }
        if (stubFmt != 1u) {
            out.error = "view module " + modName + " declares invalid stub_format 0";
            return out;
        }

        // 3d. Stub format & byte-exact BLAKE3-256 digest check (`liblcn_stubcheck` + on-disk hash).
        if (opts.checkStubDigest) {
            lcn_sc_kind kind = LCN_SC_TRUSTED_NATIVE;
            char reason[256] = {};
            const int rc = lcn_sc_check(nullptr, modName.c_str(), LCN_SC_HASH_SUITE,
                                        stubArt->hash.data(), stubArt->hash.size(),
                                        &kind, reason, sizeof(reason));
            if (rc != 0 || kind != LCN_SC_STUB) {
                out.error = "view module " + modName + " stub digest rejected by liblcn_stubcheck: " +
                            std::string(reason[0] ? reason : "digest mismatch");
                return out;
            }
        }

        // Verify actual on-disk installed stub bytes match the manifest digest (`O_NOFOLLOW`).
        std::vector<std::uint8_t> stubBytes;
        if (!readRelativeNoFollow(aDir, stubArt->path, kMaxCborFileBytes, stubBytes, out.error)) {
            out.error = "view module " + modName + " stub file: " + out.error;
            return out;
        }
        const auto actualDigest = logos::installer::hash::blake3_256(
            std::span<const std::uint8_t>(stubBytes.data(), stubBytes.size()));
        if (!bytesEqual(actualDigest, stubArt->hash)) {
            out.error = "view module " + modName + " on-disk stub bytes do not match manifest BLAKE3-256 digest";
            return out;
        }

        // 3e. Full QML resource, folder, `view.cbor`, icon, and AST security checks (`lcn_view_kit_core`).
        const std::string viewDir = aDir + "/" + modName;
        if (opts.checkViewResources) {
            ::lcn::view_kit::QmlCheckOptions qOpts;
            qOpts.isViewDir = true;
            const auto report = ::lcn::view_kit::checkPaths({viewDir}, qOpts);
            if (!report.ok()) {
                if (!report.ioError.empty()) {
                    out.error = "view module " + modName + " resource check I/O error: " + report.ioError;
                } else {
                    const auto& f = report.findings.front();
                    out.error = "view module " + modName + " refused [" + f.rule + "] at " +
                                f.path + ":" + std::to_string(f.line) + ": " + f.what;
                }
                return out;
            }
        }

        VerifiedViewModule vm;
        vm.moduleName = modName;
        vm.resourceSubdir = modName;
        vm.stubFormat = static_cast<std::uint8_t>(stubFmt);
        vm.stubDigest = stubArt->hash;
        vm.requiresConsentPrompt = reqConsent;
        if (const Value* e = viewMeta->find("entry"); e && e->is(Kind::Text)) {
            vm.entryPath = std::string(e->text_view());
        }
        if (const Value* t = viewMeta->find("title"); t && t->is(Kind::Text)) {
            vm.title = std::string(t->text_view());
        }
        out.viewModules.push_back(std::move(vm));
    }

    out.ok = true;
    return out;
}

std::optional<ValidatedQ5ViewMeta> ViewPackageVerifier::inspectVerifiedViewFolder(
    const std::string& viewModule,
    const std::string& resourceDir,
    std::string* errorOut) {
    auto fail = [&](const std::string& why) -> std::optional<ValidatedQ5ViewMeta> {
        if (errorOut) *errorOut = why;
        return std::nullopt;
    };
    if (viewModule.empty() || resourceDir.empty()) {
        return fail("viewModule and resourceDir must be non-empty");
    }

    // 1. Validate folder, view.cbor, entry, PNG icon, and QML rules via `lcn_view_kit_core`
    //    (`ViewResources::checkFolder` + `validateViewResourceFolder` `O_NOFOLLOW` + `QmlChecker`).
    ::lcn::view_kit::QmlCheckOptions qOpts;
    qOpts.isViewDir = true;
    const auto report = ::lcn::view_kit::checkPaths({resourceDir}, qOpts);
    if (!report.ok()) {
        if (!report.ioError.empty()) {
            return fail("view resource check I/O error: " + report.ioError);
        }
        const auto& f = report.findings.front();
        return fail("view resource refused [" + f.rule + "] at " + f.path + ":" +
                    std::to_string(f.line) + ": " + f.what);
    }

    // 2. Read `<resourceDir>/view.cbor` with `O_NOFOLLOW` to extract verified entry/title/icon.
    std::vector<std::uint8_t> raw;
    std::string ioErr;
    if (!readFileNoFollow(resourceDir + "/view.cbor", kMaxViewCborBytes, raw, ioErr)) {
        return fail(ioErr);
    }
    const auto meta = logos::sdk::cbor::decode(raw);
    if (!meta || !meta->is(Kind::Map)) {
        return fail("view.cbor is not a valid CBOR map");
    }
    const Value* entryV = meta->find("entry");
    const Value* titleV = meta->find("title");
    if (!entryV || !entryV->is(Kind::Text) || entryV->text_view().empty() ||
        !titleV || !titleV->is(Kind::Text) || titleV->text_view().empty()) {
        return fail("view.cbor missing required entry or title");
    }

    ValidatedQ5ViewMeta out;
    out.viewModule = viewModule;
    out.resourceDir = resourceDir;
    out.entry = std::string(entryV->text_view());
    out.title = std::string(titleV->text_view());
    if (const Value* iconV = meta->find("icon"); iconV && iconV->is(Kind::Text)) {
        out.icon = std::string(iconV->text_view());
    }
    return out;
}

}  // namespace logos::lcn
