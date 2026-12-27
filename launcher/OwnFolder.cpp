#include "OwnFolder.h"

#include "SystemText.h"

#include <system_error>

#if defined(_WIN32)
#include <aclapi.h>
#include <sddl.h>
#else
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;

namespace logos::launcher {

#if defined(_WIN32)

OwnAccessList::OwnAccessList() {
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return;
    DWORD needed = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    account.resize(needed);
    const bool told = needed != 0 && ::GetTokenInformation(token, TokenUser, account.data(), needed, &needed);
    ::CloseHandle(token);
    if (!told) return;

    EXPLICIT_ACCESS_W ea{};
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(account.data())->User.Sid);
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

std::string sidText(PSID sid) {
    LPWSTR text = nullptr;
    if (!::ConvertSidToStringSidW(sid, &text)) return "an unknown account";
    const std::string out = wideToUtf8(text);
    ::LocalFree(text);
    return out;
}

// As a person knows it, "BUILTIN\Users"; else its number.
std::string accountName(PSID sid) {
    wchar_t name[256], domain[256];
    DWORD n = 256, d = 256;
    SID_NAME_USE use;
    if (!::LookupAccountSidW(nullptr, sid, name, &n, domain, &d, &use)) return sidText(sid);
    const std::string in = wideToUtf8(domain);
    return in.empty() ? wideToUtf8(name) : in + "\\" + wideToUtf8(name);
}

// SYSTEM, Administrators and TrustedInstaller have every right on this computer anyway.
bool ofTheSystem(PSID sid) {
    const std::string s = sidText(sid);
    return s == "S-1-5-18" || s == "S-1-5-32-544" ||
           s == "S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";
}

// Who else can do something with a folder.
struct Access {
    DWORD error = ERROR_SUCCESS;   // its rights could not be read
    std::string owner;             // another account that it belongs to
    std::string writer;            // another account that can put something into it, or change its rights
    bool alone = true;             // the list names this account only
};

Access accessOf(const fs::path& dir, PSID self) {
    Access out;
    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    out.error = ::GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                        &owner, nullptr, &list, nullptr, &sd);
    if (out.error != ERROR_SUCCESS) return out;
    const auto other = [&](PSID sid) { return !::EqualSid(sid, self) && !ofTheSystem(sid); };
    if (!owner || other(owner)) out.owner = owner ? accountName(owner) : "an unknown account";

    constexpr ACCESS_MASK kReads = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE | GENERIC_READ | GENERIC_EXECUTE;
    if (!list) out.writer = "every account";   // no list at all lets everybody in
    for (DWORD i = 0; list && i < list->AceCount; ++i) {
        void* entry = nullptr;
        const auto* head = ::GetAce(list, i, &entry) ? static_cast<const ACE_HEADER*>(entry) : nullptr;
        if (head && head->AceType == ACCESS_DENIED_ACE_TYPE) continue;
        if (!head || head->AceType != ACCESS_ALLOWED_ACE_TYPE) {   // one with a condition, say
            out.writer = "an account that its list names under a condition";
            continue;
        }
        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        PSID sid = &allowed->SidStart;
        if (!::EqualSid(sid, self)) out.alone = false;
        if (other(sid) && (allowed->Mask & ~kReads) != 0) out.writer = accountName(sid);
    }
    if (!out.writer.empty()) out.alone = false;
    ::LocalFree(sd);
    return out;
}

// Whether the name stands for another place: a symbolic link, a junction, or where another disk comes in. A folder that
// OneDrive keeps has a mark too, and is itself.
bool isLink(const fs::path& path) {
    WIN32_FIND_DATAW found{};
    const HANDLE h = ::FindFirstFileW(path.c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return false;
    ::FindClose(h);
    return (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(found.dwReserved0);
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
    if (!fs::is_directory(dir, ec)) return name + " is there and is not a folder";

    PSID const self = reinterpret_cast<const TOKEN_USER*>(own.account.data())->User.Sid;
    const Access now = accessOf(dir, self);
    if (now.error != ERROR_SUCCESS) return "the rights of " + name + " cannot be read: " + because(now.error);
    if (isLink(dir)) {
        // The rights above are the link's own: who may let it lead elsewhere. Those of the folder behind it count as well.
        if (!now.owner.empty() || !now.writer.empty())
            return name + " is a link that another account (" + (now.owner.empty() ? now.writer : now.owner) + ") can change. Choose another folder.";
        const fs::path end = endOf(dir);
        if (end.empty()) return name + " is a link, and what it leads to cannot be opened. Choose another folder.";
        if (!end.has_filename() || isLink(end)) return name + " leads to the top of another disk. Choose a folder on that disk.";
        return ownFolder(end);
    }
    if (!now.owner.empty() || !now.writer.empty()) {
        // Only an empty one can be removed, so nothing of anybody else's gets into the new one.
        if (::RemoveDirectoryW(dir.c_str()) && ::CreateDirectoryW(dir.c_str(), &attributes))
            return "";
        if (!now.owner.empty())
            return name + " belongs to another account (" + now.owner + "), which can change what is in it. Choose another folder.";
        return name + " can be changed by another account (" + now.writer + "), and something is in it already. Choose another folder. "
               "Or, if everything in it is yours, run these two commands and start again:\n"
               "icacls \"" + name + "\" /reset /T /Q\n"
               "icacls \"" + name + "\" /inheritance:r /grant:r \"*" + sidText(self) + ":(OI)(CI)F\"";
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
