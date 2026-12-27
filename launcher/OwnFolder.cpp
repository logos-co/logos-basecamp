#include "OwnFolder.h"

#include "SystemText.h"

#include <optional>
#include <system_error>

#if defined(_WIN32)
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace logos::launcher {

#if defined(_WIN32)

OwnAccessList::OwnAccessList() {
    PSID const account = self.sid();
    if (!account) return;

    EXPLICIT_ACCESS_W ea{};
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(account);
    if (::SetEntriesInAclW(1, &ea, nullptr, &acl) != ERROR_SUCCESS) return;
    if (!::InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) return;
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

namespace {

// Whether the name stands for another place: a symbolic link, a junction, or where another disk comes in. A folder that
// OneDrive keeps has a mark too, and is itself. Asked of the name itself, so nobody has to be allowed to list the folder above.
// nullopt: Windows does not say.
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

// The place that a link stands for, with no other link in it. Empty when it is not there.
fs::path endOf(const fs::path& link) {
    const HANDLE h = ::CreateFileW(link.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring out(32768, L'\0');
    const DWORD n = ::GetFinalPathNameByHandleW(h, out.data(), static_cast<DWORD>(out.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    ::CloseHandle(h);
    if (n == 0 || n >= out.size()) return {};
    out.resize(n);
    if (out.starts_with(L"\\\\?\\UNC\\")) return L"\\\\" + out.substr(8);
    return out.starts_with(L"\\\\?\\") ? out.substr(4) : out;
}

std::string because(DWORD error) { return std::error_code(static_cast<int>(error), std::system_category()).message(); }

}  // namespace

std::string ownFolder(const fs::path& given) {
    const fs::path dir = given.has_filename() ? given : given.parent_path();   // "C:\a\" is "C:\a"
    const std::string name = wideToUtf8(dir.wstring());
    std::error_code ec;
    if (const fs::path above = dir.parent_path(); !above.empty()) fs::create_directories(above, ec);
    if (ec) return name + " cannot be made: " + ec.message();

    const OwnAccessList own;
    if (!own.valid) return name + " cannot be protected: Windows does not say which account this is";
    SECURITY_ATTRIBUTES attributes = own.sa;
    if (::CreateDirectoryW(dir.c_str(), &attributes)) return "";
    const DWORD error = ::GetLastError();
    const DWORD there = ::GetFileAttributesW(dir.c_str());
    if (there == INVALID_FILE_ATTRIBUTES) return name + " cannot be made: " + because(error);
    const std::optional<bool> link = isLink(dir);
    if (!link) return "Windows does not say whether " + name + " is a link. Choose another folder.";
    if (!*link && !fs::is_directory(dir, ec)) return name + " is there and is not a folder";

    PSID const self = own.self.sid();
    const access::Access now = access::accessOf(dir, self);
    if (now.error != ERROR_SUCCESS) return "the rights of " + name + " cannot be read: " + because(now.error);
    if (*link) {
        // The rights above are the link's own: who may let it lead elsewhere. Those of the folder behind it count as well.
        if (now.othersCanChange())
            return name + " is a link that another account (" + now.who() + ") can change. Choose another folder.";
        const fs::path end = endOf(dir);
        if (end.empty()) return name + " is a link, and what it leads to cannot be opened. Choose another folder.";
        if (!end.has_filename() || isLink(end).value_or(true)) return name + " leads to the top of another disk. Choose a folder on that disk.";
        return ownFolder(end);
    }
    if (now.othersCanChange()) {
        // Only an empty one can be removed, so nothing of anybody else's gets into the new one.
        if (::RemoveDirectoryW(dir.c_str()) && ::CreateDirectoryW(dir.c_str(), &attributes))
            return "";
        if (!now.owner.empty())
            return name + " belongs to another account (" + now.owner + "), which can change what is in it. Choose another folder.";
        return name + " can be changed by another account (" + now.writer + "), and something is in it already. Choose another folder. "
               "Or, if everything in it is yours, run these two commands and start again:\n"
               "icacls \"" + name + "\" /reset /T /Q\n"
               "icacls \"" + name + "\" /inheritance:r /grant:r \"*" + access::sidText(self) + ":(OI)(CI)F\"";
    }
    if (now.alone) return "";
    std::wstring path = dir.wstring();
    const DWORD set = ::SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                              nullptr, nullptr, own.acl, nullptr);
    return set == ERROR_SUCCESS ? "" : name + " cannot be protected: " + because(set);
}

#else

std::string ownFolder(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return dir.string() + " cannot be made: " + ec.message();
    ::chmod(dir.c_str(), 0700);
    return "";
}

#endif

}  // namespace logos::launcher
