// tst_launcher_parts: small parts of the launcher that a whole start does not show (pure C++, no logosd).
#undef NDEBUG   // the rows are asserts, and some of them do the work

#include "AtException.h"
#include "OwnFolder.h"
#include "SystemText.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif

using logos::launcher::AtException;
using logos::launcher::environmentVariable;
using logos::launcher::ownFolder;
namespace fs = std::filesystem;

namespace {

// How often `end` ran for a scope that `body` leaves, and what came out of it.
template <class F>
std::string leave(F body, int& ran, bool endThrows = false) {
    try {
        const AtException guard([&] {
            ++ran;
            if (endThrows) throw std::runtime_error("the end's own");
        });
        body();
    } catch (const std::exception& e) {
        return e.what();
    }
    return "";
}

void test_at_exception() {
    int ran = 0;
    assert(leave([] {}, ran) == "" && ran == 0);
    assert(leave([] { throw std::runtime_error("one"); }, ran) == "one" && ran == 1);
    assert(leave([] { throw std::runtime_error("two"); }, ran, true) == "two" && ran == 2);

    // A scope that is left in order while an exception is on its way elsewhere.
    struct InADestructor {
        int& ran;
        ~InADestructor() { (void)leave([] {}, ran); }
    };
    int inside = 0;
    try {
        const InADestructor d{inside};
        throw std::runtime_error("elsewhere");
    } catch (const std::exception&) {
    }
    assert(inside == 0);
    std::cout << "[PASS] test_at_exception\n";
}

void set(const char* name, const std::string& value) {
#if defined(_WIN32)
    assert(::SetEnvironmentVariableW(logos::launcher::utf8ToWide(name).c_str(), logos::launcher::utf8ToWide(value).c_str()));
#else
    assert(::setenv(name, value.c_str(), 1) == 0);
#endif
}

void test_environment() {
    const char* const name = "LOGOS_TST_LAUNCHER_PARTS";
    assert(!environmentVariable(name));
    set(name, "");
    assert(environmentVariable(name) == std::string());
    set(name, "Jos\xc3\xa9 \xd0\x94\xd0\xb0\xd1\x80\xd1\x8c\xd1\x8f");
    assert(environmentVariable(name) == "Jos\xc3\xa9 \xd0\x94\xd0\xb0\xd1\x80\xd1\x8c\xd1\x8f");
    for (const std::size_t length : {254u, 255u, 256u, 257u, 5000u}) {   // around the first buffer's size, and far beyond
        const std::string value(length, 'x');
        set(name, value + "\xc3\xa9");
        assert(environmentVariable(name) == value + "\xc3\xa9");
    }
    std::cout << "[PASS] test_environment\n";
}

fs::path freshFolder(const char* name) {
    const fs::path dir = fs::temp_directory_path() / (std::string("logos-tst-launcher-parts-") + name);
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void write(const fs::path& file) { std::ofstream(file) << "something"; }

#if defined(_WIN32)
std::wstring numberOf(PSID sid) {
    LPWSTR text = nullptr;
    assert(::ConvertSidToStringSidW(sid, &text));
    const std::wstring out = text;
    ::LocalFree(text);
    return out;
}

std::wstring self() {
    const logos::launcher::OwnAccessList own;
    assert(own.valid);
    return numberOf(own.self.sid());
}

// Gives a folder or file the list that `sddl` describes; "D:NO_ACCESS_CONTROL" is none at all.
void give(const fs::path& p, const std::wstring& sddl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL list = nullptr;
    BOOL present = FALSE, byDefault = FALSE;
    assert(::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr));
    assert(::GetSecurityDescriptorDacl(sd, &present, &list, &byDefault) && present);
    std::wstring path = p.wstring();
    assert(::SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                   nullptr, nullptr, list, nullptr) == ERROR_SUCCESS);
    ::LocalFree(sd);
}

// The accounts that the list of a folder or file names, once each and followed by a space. Windows makes two entries of one that is
// for a folder and for what is made in it.
std::wstring named(const fs::path& p) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL list = nullptr;
    assert(::GetNamedSecurityInfoW(p.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &sd) == ERROR_SUCCESS);
    std::wstring out;
    for (DWORD i = 0; list && i < list->AceCount; ++i) {
        void* entry = nullptr;
        assert(::GetAce(list, i, &entry));
        const std::wstring account = numberOf(&static_cast<ACCESS_ALLOWED_ACE*>(entry)->SidStart) + L" ";
        if (out.find(account) == std::wstring::npos) out += account;
    }
    ::LocalFree(sd);
    return out;
}

void test_own_folder() {
    const std::wstring me = self(), alone = me + L" ", mine = L"(A;OICI;FA;;;" + me + L")";
    const std::wstring system = L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    const fs::path top = freshFolder("own-Jos\u00e9");

    // One that is not there, two levels down. What is made in it later has the same list.
    const fs::path made = top / "a" / "b";
    assert(ownFolder(made).empty() && named(made) == alone);
    write(made / "file");
    assert(named(made / "file") == alone);
    assert(ownFolder(made).empty() && ownFolder(made / "").empty() && fs::exists(made / "file"));

    // One of the person's own, as below a user's folder: narrowed, and what is in it stays and follows.
    const fs::path home = top / "home";
    fs::create_directories(home);
    give(home, L"D:" + mine + system);
    write(home / "file");
    assert(ownFolder(home).empty() && named(home) == alone && named(home / "file") == alone);

    // Others may read it: nobody can have put anything in, so the same.
    give(home, L"D:" + mine + L"(A;OICI;FRFX;;;BU)");
    assert(ownFolder(home).empty() && named(home) == alone && fs::exists(home / "file"));

    // Others may write it. An empty one is made anew, one with something in it is refused and left as it is.
    const std::wstring lists[] = {
        L"D:" + mine + L"(A;OICI;0x1301bf;;;AU)",        // as below C:\\, "Modify"
        L"D:" + mine + L"(A;;0x2;;;BU)",                 // files into this folder
        L"D:" + mine + L"(A;OICIIO;GA;;;WD)",            // only what is made in it
        L"D:" + mine + L"(A;;WD;;;BU)",                  // its list
        L"D:NO_ACCESS_CONTROL",
        L"D:" + mine + L"(XA;OICI;FA;;;BU;(Member_of {SID(BU)}))",
    };
    for (const std::wstring& list : lists) {
        const fs::path open = top / "open";
        fs::create_directories(open);
        give(open, list);
        assert(ownFolder(open).empty() && named(open) == alone);
        write(open / "file");
        give(open, list);
        const std::wstring before = named(open);
        const std::string why = ownFolder(open);
        assert(why.find("something is in it already") != std::string::npos);
        assert(named(open) == before && fs::exists(open / "file"));

        // The two commands of the message do what it says.
        std::size_t at = why.find("\nicacls ");
        for (int i = 0; i < 2; ++i) {
            assert(at != std::string::npos);
            const std::size_t end = why.find('\n', at + 1);
            // cmd takes the outer quotation marks away
            const std::string line = "\"" + why.substr(at + 1, end == std::string::npos ? end : end - at - 1) + " >nul\"";
            assert(::_wsystem(logos::launcher::utf8ToWide(line).c_str()) == 0);
            at = end;
        }
        assert(named(open) == alone && named(open / "file") == alone);
        assert(ownFolder(open).empty() && fs::exists(open / "file"));
        fs::remove_all(open);
    }

    // A link of one's own: the folder that it leads to is what counts, and the link stays one.
    const fs::path target = top / "target", link = top / "link";
    fs::create_directories(target);
    const std::wstring junction = L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    assert(::_wsystem(junction.c_str()) == 0);
    const auto stillALink = [&] { return (::GetFileAttributesW(link.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0; };
    give(target, L"D:" + mine + L"(A;OICI;FRFX;;;BU)");
    assert(ownFolder(link).empty() && named(target) == alone && stillALink());
    give(target, lists[0]);   // others can write it, and it is empty
    assert(ownFolder(link).empty() && named(target) == alone && stillALink());
    write(target / "file");
    give(target, lists[0]);
    assert(ownFolder(link).find("something is in it already") != std::string::npos && stillALink());
    // The same where this account may pass through the folder above and may not list it.
    fs::create_directories(top / "shut");
    const fs::path inside = top / "shut" / "link";
    const std::wstring second = L"mklink /J \"" + inside.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    assert(::_wsystem(second.c_str()) == 0);
    const std::wstring shut = L"icacls \"" + (top / "shut").wstring() + L"\" /deny *S-1-1-0:(RD) >nul";
    assert(::_wsystem(shut.c_str()) == 0);
    assert(ownFolder(inside).find("something is in it already") != std::string::npos);
    const std::wstring again = L"icacls \"" + (top / "shut").wstring() + L"\" /remove:d *S-1-1-0 >nul";
    assert(::_wsystem(again.c_str()) == 0);
    fs::remove(inside);
    fs::remove_all(target);
    assert(ownFolder(link).find("cannot be opened") != std::string::npos);
    // One that others can let lead elsewhere.
    fs::create_directories(target);
    const std::wstring open = L"icacls \"" + link.wstring() + L"\" /grant *S-1-5-11:(M) /L >nul";
    assert(::_wsystem(open.c_str()) == 0);
    assert(ownFolder(link).find("is a link that another account") != std::string::npos);

    write(top / "file");
    assert(ownFolder(top / "file").find("not a folder") != std::string::npos);
    assert(ownFolder(top / "file" / "below").find("cannot be made") != std::string::npos);
    fs::remove(link);
    fs::remove_all(top);
    std::cout << "[PASS] test_own_folder\n";
}
#else
void test_own_folder() {
    const fs::path top = freshFolder("own");
    const auto mode = [](const fs::path& p) { return static_cast<unsigned>(fs::status(p).permissions()); };
    assert(ownFolder(top / "a" / "b").empty() && mode(top / "a" / "b") == 0700u);
    fs::permissions(top, fs::perms(0755));
    write(top / "file");
    assert(ownFolder(top).empty() && mode(top) == 0700u && fs::exists(top / "file"));
    assert(ownFolder(top / "file" / "below").find("cannot be made") != std::string::npos);
    fs::remove_all(top);
    std::cout << "[PASS] test_own_folder\n";
}
#endif

}  // namespace

int main() {
    test_at_exception();
    test_environment();
    test_own_folder();
    std::cout << "tst_launcher_parts: ALL PASSED\n";
    return 0;
}
