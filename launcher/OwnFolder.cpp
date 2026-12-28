#include "OwnFolder.h"

#include "SystemText.h"

#include <optional>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace logos::launcher {

#if defined(_WIN32)

OwnAccessList::OwnAccessList(bool withSystem) {
    PSID const account = self.sid();
    if (!account) return;

    std::vector<std::vector<std::byte>> known;   // the two accounts of the system
    std::vector<PSID> whose{account};
    for (const WELL_KNOWN_SID_TYPE type : {WinLocalSystemSid, WinBuiltinAdministratorsSid}) {
        if (!withSystem) break;
        DWORD size = SECURITY_MAX_SID_SIZE;
        known.emplace_back(size);
        if (!::CreateWellKnownSid(type, nullptr, known.back().data(), &size)) return;
        whose.push_back(known.back().data());
    }
    std::vector<EXPLICIT_ACCESS_W> entries;
    for (PSID const sid : whose) {
        EXPLICIT_ACCESS_W ea{};
        ea.grfAccessPermissions = GENERIC_ALL;
        ea.grfAccessMode = SET_ACCESS;
        ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = sid == account ? TRUSTEE_IS_USER : TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
        entries.push_back(ea);
    }
    if (::SetEntriesInAclW(static_cast<ULONG>(entries.size()), entries.data(), nullptr, &acl) != ERROR_SUCCESS) return;
    if (!::InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) return;
    // The owner by name: what an administrator's program makes would belong to the group.
    if (!::SetSecurityDescriptorOwner(&sd, account, FALSE)) return;
    if (!::SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE)) return;
    if (!::SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) return;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    valid = true;
}

OwnAccessList::~OwnAccessList() {
    if (acl) ::LocalFree(acl);
}

std::optional<bool> isLink(const fs::path& path) {
    const HANDLE h = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    FILE_ATTRIBUTE_TAG_INFO tag{};
    const BOOL said = ::GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof tag);
    ::CloseHandle(h);
    if (!said) return std::nullopt;
    return (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(tag.ReparseTag);
}

fs::path endOf(const fs::path& link, DWORD& error) {
    const HANDLE h = ::CreateFileW(link.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    error = h == INVALID_HANDLE_VALUE ? ::GetLastError() : ERROR_SUCCESS;
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring out(32768, L'\0');
    const DWORD n = ::GetFinalPathNameByHandleW(h, out.data(), static_cast<DWORD>(out.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0) error = ::GetLastError();
    if (n >= out.size()) error = ERROR_FILENAME_EXCED_RANGE;
    ::CloseHandle(h);
    if (n == 0 || n >= out.size()) return {};
    out.resize(n);
    if (out.starts_with(L"\\\\?\\UNC\\")) return L"\\\\" + out.substr(8);
    return out.starts_with(L"\\\\?\\") ? out.substr(4) : out;
}

std::string because(DWORD error) { return std::error_code(static_cast<int>(error), std::system_category()).message(); }

bool isOnDiskWithoutLists(const fs::path& dir) {
    std::wstring root(32768, L'\0');
    DWORD flags = 0;
    return ::GetVolumePathNameW(dir.c_str(), root.data(), static_cast<DWORD>(root.size())) &&
           ::GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) && !(flags & FILE_PERSISTENT_ACLS);
}

Made make(const fs::path& dir, const OwnAccessList& own) {
    SECURITY_ATTRIBUTES attributes = own.sa;
    if (!::CreateDirectoryW(dir.c_str(), &attributes)) return Made::No;
    const access::Access now = access::accessOf(dir, own.self.sid());
    if (now.error == ERROR_SUCCESS && !now.othersCanChange() && now.alone == (own.acl->AceCount == 1)) return Made::Yes;
    ::RemoveDirectoryW(dir.c_str());
    return Made::Open;
}

namespace {

constexpr const char* kAnother = "Choose another folder: --user-dir for Basecamp's data, --session-dir for the session.";

std::string keepsNoList(const std::string& name) {
    return name + " is on a disk that does not keep whose a folder is, as with exFAT and FAT32, so every account could change what is in it. "
                  "Choose a folder on a disk with NTFS: --user-dir for Basecamp's data, --session-dir for the session.";
}

// What gives the person a folder of their own with all that is in this one. It is shown and never run: only the person knows whose
// the things are. It copies, since `icacls /T` goes through a link in the folder, also with /L, and would change owner and rights
// of what is behind it. A copy leaves links out, belongs to who makes it, and asks for no more than the right to read. It is one
// line that ends at the first failure: `ren` fails while a file in the folder is open, and `icacls` would then narrow the folder
// that is there, with all that others put into it.
std::string commands(const fs::path& dir, PSID self) {
    const std::string name = wideToUtf8(dir.wstring());
    std::error_code ec;
    fs::path before = dir;
    before += "-before";
    for (int i = 2; fs::exists(before, ec); ++i) before = dir, before += "-before-" + std::to_string(i);
    return "\nren \"" + name + "\" \"" + wideToUtf8(before.filename().wstring()) + "\" && "
           "mkdir \"" + name + "\" && "
           "icacls \"" + name + "\" /inheritance:r /grant:r \"*" + access::sidText(self) + ":(OI)(CI)F\" && "
           "robocopy \"" + wideToUtf8(before.wstring()) + "\" \"" + name + "\" /E /XJ /R:0";
}
constexpr const char* kCopy = " run this line in a command prompt, not as an administrator, and start again. It copies what is there, without links that are "
                              "in it, into a folder of your own; the one that is there now stays beside it:";

}  // namespace

std::string ownFolder(const fs::path& given, bool takes) {
    const fs::path dir = given.has_filename() ? given : given.parent_path();   // "C:\a\" is "C:\a"
    const std::string name = wideToUtf8(dir.wstring());
    std::error_code ec;
    const OwnAccessList own;
    if (!own.valid) return name + " cannot be protected: Windows does not say which account this is";
    std::vector<fs::path> missing{dir};   // the lowest first
    for (fs::path p = dir.parent_path(); p.has_filename() && !fs::exists(p, ec); p = p.parent_path()) missing.push_back(p);
    Made made = Made::No;
    DWORD error = ERROR_SUCCESS;
    for (auto p = missing.rbegin(); p != missing.rend(); ++p) {
        made = make(*p, own);
        error = ::GetLastError();
        if (made == Made::Open) {
            while (p != missing.rbegin()) ::RemoveDirectoryW((--p)->c_str());
            return keepsNoList(name);
        }
        if (made == Made::No && *p != dir && error != ERROR_ALREADY_EXISTS) return name + " cannot be made: " + because(error);
    }
    if (made == Made::Yes) return "";
    const DWORD there = ::GetFileAttributesW(dir.c_str());
    if (there == INVALID_FILE_ATTRIBUTES) return name + " cannot be made: " + because(error);
    const std::optional<bool> link = isLink(dir);
    if (!link && isOnDiskWithoutLists(dir)) return keepsNoList(name);   // exFAT has no links, and no answer to that question
    if (!link) return "Windows does not say whether " + name + " is a link. " + kAnother;
    if (!*link && !fs::is_directory(dir, ec)) return name + " is there and is not a folder";

    PSID const self = own.self.sid();
    const access::Access now = access::accessOf(dir, self);
    if (now.error != ERROR_SUCCESS) return "the rights of " + name + " cannot be read: " + because(now.error) + ". " + kAnother;
    if (*link) {
        // The rights above are the link's own: who may let it lead elsewhere. Those of the folder behind it count as well.
        if (now.othersCanChange())
            return name + " is a link that another account (" + now.who() + ") can change. " + kAnother;
        DWORD unopened = ERROR_SUCCESS;
        const fs::path end = endOf(dir, unopened);
        if (end.empty()) return name + " is a link, and what it leads to cannot be opened: " + because(unopened) + ". " + kAnother;
        const std::optional<bool> again = isLink(end);
        if (end.has_filename() && !again && !isOnDiskWithoutLists(end))
            return "Windows does not say whether " + wideToUtf8(end.wstring()) + " is a link. " + kAnother;
        if (!end.has_filename() || again.value_or(false)) return name + " leads to the top of another disk. Choose a folder on that disk.";
        return ownFolder(end, takes);
    }
    if (now.othersCanChange()) {
        if (isOnDiskWithoutLists(dir)) return keepsNoList(name);
        // Only an empty one can be removed, so nothing of anybody else's gets into the new one.
        if (::RemoveDirectoryW(dir.c_str())) {
            const Made anew = make(dir, own);
            return anew == Made::Yes ? "" : anew == Made::Open ? keepsNoList(name) : name + " cannot be made: " + because(::GetLastError());
        }
        return name + (now.owner.empty() ? " can be changed by another account (" + now.writer + "), and something is in it already. "
                                         : " belongs to another account (" + now.owner + "), which can change what is in it. ") +
               kAnother + " Or, if everything in it is yours," + kCopy + commands(dir, self);
    }
    if (now.alone) return "";
    if (!takes && !fs::is_empty(dir, ec))
        return name + " has things in it that are not Basecamp's, and Basecamp takes away the rights of all other accounts on its folder and what is "
               "in it. Name a folder for Basecamp alone, " + wideToUtf8((dir / "LogosBasecamp").wstring()) + " say. Or, if all of it is Basecamp's data," +
               kCopy + commands(dir, self);
    std::wstring path = dir.wstring();
    const DWORD set = ::SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                              nullptr, nullptr, own.acl, nullptr);
    return set == ERROR_SUCCESS ? "" : name + " cannot be protected: " + because(set) + ". " + kAnother + " Or, if everything in it is yours," + kCopy + commands(dir, self);
}

#else

std::string ownFolder(const fs::path& dir, bool) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return dir.string() + " cannot be made: " + ec.message();
    ::chmod(dir.c_str(), 0700);
    return "";
}

#endif

bool holdsBasecampsData(const fs::path& dir) {
    std::error_code ec;
    for (const char* name : {"session/daemon-config.cbor", "module_data", "onboarding.ini", "recently-closed.ini", "built-in-parts.ini", "own-rules.ini"})
        if (fs::exists(dir / name, ec)) return true;
    for (fs::directory_iterator it(dir / "logs", ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename().native().starts_with(fs::path("basecamp_").native())) return true;
    return false;
}

}  // namespace logos::launcher
