#pragma once
// Windows: who else can do something with a folder or a file. The launcher asks it about the folders of a session
// (launcher/OwnFolder.h), and launcher and shell ask it about the files that decide what the person's own access rules do
// (OwnRulesFiles.h). On the other systems the owner and the mode say it.

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace logos::access {

// The account of this process.
class Self {
public:
    Self() {
        HANDLE token = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) return;
        DWORD needed = 0;
        ::GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        m_user.resize(needed);
        if (needed == 0 || !::GetTokenInformation(token, TokenUser, m_user.data(), needed, &needed)) m_user.clear();
        ::CloseHandle(token);
    }
    // nullptr: Windows does not say.
    PSID sid() const { return m_user.empty() ? nullptr : reinterpret_cast<const TOKEN_USER*>(m_user.data())->User.Sid; }

private:
    std::vector<std::uint8_t> m_user;
};

inline std::string utf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(size > 0 ? static_cast<std::size_t>(size) : 1u, '\0');
    if (size > 0) ::WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}

inline std::string sidText(PSID sid) {
    LPWSTR text = nullptr;
    if (!::ConvertSidToStringSidW(sid, &text)) return "an unknown account";
    const std::string out = utf8(text);
    ::LocalFree(text);
    return out;
}

// As a person knows it, "BUILTIN\Users"; else its number.
inline std::string accountName(PSID sid) {
    wchar_t name[256], domain[256];
    DWORD n = 256, d = 256;
    SID_NAME_USE use;
    if (!::LookupAccountSidW(nullptr, sid, name, &n, domain, &d, &use)) return sidText(sid);
    const std::string in = utf8(domain);
    return in.empty() ? utf8(name) : in + "\\" + utf8(name);
}

// SYSTEM, Administrators and TrustedInstaller have every right on this computer anyway.
inline bool ofTheSystem(PSID sid) {
    const std::string s = sidText(sid);
    return s == "S-1-5-18" || s == "S-1-5-32-544" || s == "S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464";
}

struct Access {
    DWORD error = ERROR_SUCCESS;   // the rights could not be read
    std::string owner;             // another account that it belongs to
    std::string writer;            // another account that can change it, put something into it, or change its rights
    bool alone = true;             // the list names this account only

    bool othersCanChange() const { return !owner.empty() || !writer.empty(); }
    const std::string& who() const { return owner.empty() ? writer : owner; }
};

inline Access judged(PSID owner, PACL list, PSID self) {
    Access out;
    const auto other = [self](PSID sid) { return !::EqualSid(sid, self) && !ofTheSystem(sid); };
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
    return out;
}

constexpr SECURITY_INFORMATION kOwnerAndList = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;

// Of a link: the link's own, not those of what it leads to.
inline Access accessOf(const std::filesystem::path& path, PSID self) {
    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD error = ::GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, kOwnerAndList, &owner, nullptr, &list, nullptr, &sd);
    if (error != ERROR_SUCCESS) return {error, {}, {}, false};
    const Access out = judged(owner, list, self);
    ::LocalFree(sd);
    return out;
}
// Of what is open, with the right to read its list (READ_CONTROL).
inline Access accessOf(HANDLE open, PSID self) {
    PSID owner = nullptr;
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD error = ::GetSecurityInfo(open, SE_FILE_OBJECT, kOwnerAndList, &owner, nullptr, &list, nullptr, &sd);
    if (error != ERROR_SUCCESS) return {error, {}, {}, false};
    const Access out = judged(owner, list, self);
    ::LocalFree(sd);
    return out;
}

}  // namespace logos::access
#endif
