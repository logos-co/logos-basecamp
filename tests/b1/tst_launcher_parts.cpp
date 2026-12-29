// tst_launcher_parts: small parts of the launcher that a whole start does not show (pure C++, no logosd).
#undef NDEBUG   // the rows are asserts, and some of them do the work

#include "AtException.h"
#include "OwnFolder.h"
#include "SystemText.h"
#if defined(_WIN32)
#include "OwnPlace.h"
#endif

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <winioctl.h>
#endif

using logos::launcher::AtException;
using logos::launcher::environmentVariable;
using logos::launcher::holdsBasecampsData;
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

// The line of a refusal, run as cmd runs it: its last command's exit code.
int runTheLineOf(const std::string& why) {
    const std::size_t at = why.find("\nren ");
    assert(at != std::string::npos && why.find('\n', at + 1) == std::string::npos);
    const std::string line = "\"(" + why.substr(at + 1) + ") >nul 2>nul\"";   // cmd takes the outer quotation marks away
    return ::_wsystem(logos::launcher::utf8ToWide(line).c_str());
}

fs::path beside(fs::path dir) { return dir += "-before"; }

// And what was there stays beside it, and is removed here.
void runTheCommandsOf(const std::string& why, const fs::path& dir) {
    const int code = runTheLineOf(why);
    if (code != 1) std::cerr << "exit " << code << ": " << why << "\n";
    assert(code == 1);   // robocopy's: all that it should copy is copied
    const fs::path before = beside(dir);
    assert(fs::exists(before));
    fs::remove(before / "out");   // the link of a row: remove_all would remove what is behind it
    fs::remove_all(before);
}

bool says(const std::string& why, const std::string& part) {
    const bool there = why.find(part) != std::string::npos;
    if (!there) std::cerr << "not in it: \"" << part << "\"\n" << why << "\n";
    return there;
}

bool taken(const fs::path& dir) {
    const std::string why = ownFolder(dir);
    if (!why.empty()) std::cerr << why << "\n";
    return why.empty();
}

void linked(const wchar_t* how, const fs::path& link, const fs::path& to) {
    const std::wstring line = std::wstring(L"mklink ") + how + L" \"" + link.wstring() + L"\" \"" + to.wstring() + L"\" >nul";
    assert(::_wsystem(line.c_str()) == 0);
}

std::wstring ownerOf(const fs::path& p) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    PSID owner = nullptr;
    assert(::GetNamedSecurityInfoW(p.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) == ERROR_SUCCESS);
    const std::wstring out = numberOf(owner);
    ::LocalFree(sd);
    return out;
}

void test_own_folder() {
    const std::wstring me = self(), alone = me + L" ", mine = L"(A;OICI;FA;;;" + me + L")";
    const std::wstring system = L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    const fs::path top = freshFolder("own-Jos\u00e9");

    // One that is not there, two levels down. What is made in it later has the same list, and what is made above it.
    const fs::path made = top / "a" / "b";
    assert(taken(made) && named(made) == alone && ownerOf(made) == me && named(made.parent_path()) == alone);
    write(made / "file");
    assert(named(made / "file") == alone);
    assert(taken(made) && taken(made / "") && fs::exists(made / "file"));

    // One of the person's own, as below a user's folder: narrowed, and what is in it stays and follows.
    const fs::path home = top / "home";
    fs::create_directories(home);
    give(home, L"D:" + mine + system);
    write(home / "file");
    // A link in it: what is behind it keeps its list.
    const fs::path behind = top / "behind";
    fs::create_directories(behind);
    write(behind / "file");
    linked(L"/J", home / "out", behind);
    const std::wstring list = named(behind) + named(behind / "file");
    assert(list.find(L"S-1-5-18") != std::wstring::npos);   // SYSTEM's, from the folders above
    assert(taken(home) && named(home) == alone && named(home / "file") == alone);
    assert(named(behind) + named(behind / "file") == list);
    fs::remove(home / "out");

    // Others may read it: nobody can have put anything in, so the same.
    give(home, L"D:" + mine + L"(A;OICI;FRFX;;;BU)");
    assert(taken(home) && named(home) == alone && fs::exists(home / "file"));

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
        assert(taken(open) && named(open) == alone);
        write(open / "file");
        give(open, list);
        give(open / "file", L"D:" + mine);   // without a list for the folder Windows leaves the file one that lets nobody read it
        const std::wstring before = named(open);
        const std::string why = ownFolder(open);
        assert(says(why, "something is in it already"));
        assert(named(open) == before && fs::exists(open / "file"));

        runTheCommandsOf(why, open);
        assert(named(open) == alone && named(open / "file") == alone);
        assert(taken(open) && fs::exists(open / "file"));
        fs::remove_all(open);
    }

    // A file in it is open, and the others have their right from the folder above, as on a second disk: the line changes nothing.
    const fs::path shared = top / "shared", data = shared / "data";
    fs::create_directories(shared);
    give(shared, L"D:" + mine + L"(A;OICI;0x1301bf;;;AU)");
    fs::create_directories(data);
    write(data / "file");
    {
        const std::ifstream open(data / "file");
        const std::wstring list = named(data);
        const std::string why = ownFolder(data);
        assert(open && says(why, "something is in it already") && runTheLineOf(why) != 0);
        assert(named(data) == list && fs::exists(data / "file") && !fs::exists(beside(data)));
    }
    runTheCommandsOf(ownFolder(data), data);
    assert(taken(data) && named(data / "file") == alone);
    fs::remove_all(shared);

    // Another account's, as in a profile that somebody else copied. Only an administrator can give a folder away, so a usual account
    // has no such row.
    const fs::path copied = top / "copied";
    fs::create_directories(copied);
    const std::wstring away = L"icacls \"" + copied.wstring() + L"\" /setowner *S-1-5-19 /T >nul 2>nul";
    give(copied, L"D:" + mine);
    if (::_wsystem(away.c_str()) != 0) {
        std::cout << "[LEFT OUT] a folder of another account: this account cannot give one away\n";
    } else {
        assert(taken(copied) && ownerOf(copied) == me);   // empty
        // In it a link to a folder of the person's elsewhere, and a second name of a file there.
        const fs::path elsewhere = top / "elsewhere";
        fs::create_directories(elsewhere);
        write(copied / "file");
        assert(::_wsystem(away.c_str()) == 0 && ownerOf(copied / "file") == L"S-1-5-19");
        write(elsewhere / "one");
        write(elsewhere / "two");
        linked(L"/J", copied / "out", elsewhere);
        linked(L"/H", copied / "two", elsewhere / "two");
        const auto rights = [&] {
            std::wstring all;
            for (const fs::path& p : {elsewhere, elsewhere / "one", elsewhere / "two"}) all += ownerOf(p) + L":" + named(p) + L"|";
            return all;
        };
        // Lists of their own, so a reset would be seen. With /L icacls changes only what is in the folder behind the link.
        give(elsewhere, L"D:" + mine + L"(A;OICI;FR;;;LS)");
        give(elsewhere / "one", L"D:" + mine + L"(A;;FR;;;LS)(A;;FR;;;NS)");
        const std::wstring asBefore = rights();
        assert(asBefore.find(L"S-1-5-19") != std::wstring::npos);
        const std::string why = ownFolder(copied);
        assert(says(why, "belongs to another account") && ownerOf(copied) == L"S-1-5-19");
        runTheCommandsOf(why, copied);
        assert(fs::exists(copied / "file") && fs::exists(copied / "two") && !fs::exists(copied / "out"));
        assert(ownerOf(copied / "file") != L"S-1-5-19" && named(copied / "file") == alone && named(copied / "two") == alone);
        assert(taken(copied) && fs::exists(elsewhere / "one") && rights() == asBefore);
        fs::remove_all(elsewhere);
    }
    fs::remove_all(copied);

    // One that the person named, with things in it that are not Basecamp's: left as it is. Empty, or with the commands, it is taken.
    const fs::path documents = top / "documents";
    fs::create_directories(documents);
    give(documents, L"D:" + mine + system);
    assert(ownFolder(documents, false).empty() && named(documents) == alone);
    write(documents / "letter");
    assert(ownFolder(documents, false).empty());   // it is this account's alone already
    give(documents, L"D:" + mine + system);
    const std::wstring before = named(documents);
    const std::string why = ownFolder(documents, false);
    assert(says(why, "things in it that are not Basecamp's") && named(documents) == before);
    assert(says(why, logos::launcher::wideToUtf8((documents / "LogosBasecamp").wstring())));
    runTheCommandsOf(why, documents);
    assert(ownFolder(documents, false).empty() && named(documents / "letter") == alone);

    // Its owner may not change the list, or not even read it. An administrator over SSH may, by the right to restore files.
    const fs::path locked = top / "locked";
    for (const auto& [list, words] : {std::pair<const wchar_t*, const char*>{L";;;OW)(A;OICI;0x1301bf;;;", "cannot be protected"},
                                     std::pair<const wchar_t*, const char*>{L";;;OW)(A;OICI;0x1101bf;;;", "cannot be read"}}) {
        fs::create_directories(locked);
        give(locked, std::wstring(L"D:(A;;0x1") + list + me + L")(A;OICI;0x1;;;BU)");
        const std::string said = ownFolder(locked);
        if (said.empty()) std::cout << "[LEFT OUT] \"" << words << "\": this account may do it all the same\n";
        else assert(says(said, words));
        fs::remove_all(locked);
    }

    // A folder on a disk without access lists. Nothing of it stays, and nothing of what was missing above it.
    if (const auto disk = environmentVariable("LOGOS_TST_DISK_WITHOUT_LISTS")) {
        const fs::path there = fs::path(logos::launcher::utf8ToWide(*disk)) / "logos-basecamp-tst-launcher-parts";
        assert(!fs::exists(there));   // what is on the disk is not this test's
        for (const fs::path& p : {there / "new", there / "a" / "b"})
            assert(says(ownFolder(p), "on a disk that does not keep whose a folder is") && !fs::exists(there));
        fs::create_directories(there / "old");
        assert(says(ownFolder(there / "old"), "on a disk that does not keep") && fs::exists(there / "old"));
        write(there / "old" / "file");
        assert(says(ownFolder(there / "old"), "on a disk that does not keep") && fs::exists(there / "old" / "file"));
        fs::remove_all(there);
    } else {
        std::cout << "[LEFT OUT] a disk without access lists: LOGOS_TST_DISK_WITHOUT_LISTS names none\n";
    }

    // A link of one's own: the folder that it leads to is what counts, and the link stays one.
    const fs::path target = top / "target", link = top / "link";
    fs::create_directories(target);
    const std::wstring junction = L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    assert(::_wsystem(junction.c_str()) == 0);
    const auto stillALink = [&] { return (::GetFileAttributesW(link.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0; };
    // What runs below Windows' SSH service may follow no link that a usual account made; a program of the desktop may.
    const HANDLE through = ::CreateFileW(link.c_str(), FILE_READ_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    const DWORD shutOff = through == INVALID_HANDLE_VALUE ? ::GetLastError() : ERROR_SUCCESS;
    if (through != INVALID_HANDLE_VALUE) ::CloseHandle(through);
    if (shutOff == 448) {   // ERROR_UNTRUSTED_MOUNT_POINT
        std::cout << "[LEFT OUT] a link of one's own: Windows lets nothing below the SSH service follow it\n";
        assert(says(ownFolder(link), "cannot be opened") && stillALink());
    } else {
        assert(shutOff == ERROR_SUCCESS);
        give(target, L"D:" + mine + L"(A;OICI;FRFX;;;BU)");
        assert(taken(link) && named(target) == alone && stillALink());
        give(target, lists[0]);   // others can write it, and it is empty
        assert(taken(link) && named(target) == alone && stillALink());
        write(target / "file");
        give(target, lists[0]);
        assert(says(ownFolder(link), "something is in it already") && stillALink());
        // The same where this account may pass through the folder above and may not list it.
        fs::create_directories(top / "shut");
        const fs::path inside = top / "shut" / "link";
        const std::wstring second = L"mklink /J \"" + inside.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
        assert(::_wsystem(second.c_str()) == 0);
        const std::wstring shut = L"icacls \"" + (top / "shut").wstring() + L"\" /deny *S-1-1-0:(RD) >nul";
        assert(::_wsystem(shut.c_str()) == 0);
        assert(says(ownFolder(inside), "something is in it already"));
        const std::wstring again = L"icacls \"" + (top / "shut").wstring() + L"\" /remove:d *S-1-1-0 >nul";
        assert(::_wsystem(again.c_str()) == 0);
        fs::remove(inside);
    }
    fs::remove_all(target);
    assert(says(ownFolder(link), "cannot be opened"));
    // One that others can let lead elsewhere.
    fs::create_directories(target);
    const std::wstring open = L"icacls \"" + link.wstring() + L"\" /grant *S-1-5-11:(M) /L >nul";
    assert(::_wsystem(open.c_str()) == 0);
    assert(says(ownFolder(link), "is a link that another account"));

    write(top / "file");
    assert(says(ownFolder(top / "file"), "not a folder"));
    assert(says(ownFolder(top / "file" / "below"), "cannot be made"));
    fs::remove(link);
    fs::remove_all(top);
    std::cout << "[PASS] test_own_folder\n";
}

std::string utf8(const fs::path& p) { return logos::launcher::wideToUtf8(p.wstring()); }

// A folder with a mark that is no link, and that Windows does not hide as it does OneDrive's. The bit 0x10000000 lets it have things in it.
bool marked(const fs::path& dir) {
    const HANDLE h = ::CreateFileW(dir.c_str(), GENERIC_WRITE, 7, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    REPARSE_GUID_DATA_BUFFER mark{};
    mark.ReparseTag = 0x10001234;
    mark.ReparseGuid = {0x5b2d0f3a, 0x71c4, 0x4a7e, {0x9d, 0x11, 0x2c, 0x5e, 0x8f, 0x60, 0x3b, 0xa7}};
    DWORD got = 0;
    const BOOL done = ::DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, &mark, REPARSE_GUID_DATA_BUFFER_HEADER_SIZE, nullptr, 0, &got, nullptr);
    ::CloseHandle(h);
    return done;
}

// [G1480] The places of the package, the session, the data, and what the setup program makes.
void test_own_place() {
    using logos::launcher::folderFault;
    using logos::launcher::packageFault;
    using logos::launcher::setupFault;
    const std::wstring me = self(), mine = L"(A;OICI;FA;;;" + me + L")";
    const std::wstring closed = L"D:" + mine + L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", open = closed + L"(A;OICI;0x1301bf;;;AU)";   // as directly under C:
    const fs::path top = freshFolder("place-Jos\u00e9"), tools = top / "tools", package = tools / "Logos Basecamp", program = package / "bin" / "logosd.exe";
    fs::create_directories(program.parent_path());
    write(program);
    give(top, closed);
    const std::vector<std::string> programs{utf8(program), utf8(package / "bin" / "not-there.exe")};
    const auto fault = [&](const fs::path& p) { return packageFault(p, programs, false); };
    if (const std::string why = fault(package); !why.empty()) {
        std::cerr << "This test wants a TEMP that others cannot change: " << why << "\n";
        assert(false);
    }

    // Open from above; private itself, below one that others can change; the package's own folder. The first from the top is named.
    give(tools, open);
    for (int i = 0; i < 2; ++i) {
        const std::string why = fault(package);
        assert(says(why, "Basecamp cannot start from " + utf8(package) + ". ") && says(why, "able to change " + utf8(tools) + ","));
        assert(says(why, "Do not move it") && says(why, "stay. (") && says(why, "writable by others"));
        assert(packageFault(package, programs, true).find("stay. (") == std::string::npos);
        give(package, closed);
    }
    give(tools, closed);
    assert(fault(package).empty() && fault(package / "").empty());
    give(package, open);
    assert(says(fault(package), "able to change " + utf8(package) + ","));
    // Others may put something into it, no more. Of a folder above that does not count: so it is at the top of C:\\.
    give(package, closed + L"(A;;0x2;;;BU)");
    assert(says(fault(package), "able to change " + utf8(package) + ","));
    give(package, closed);
    give(tools, closed + L"(A;;0x6;;;BU)");
    assert(fault(package).empty());
    give(tools, closed);

    // One program that was moved in with its rights, say.
    give(program, open);
    assert(says(fault(package), "one of its programs, " + utf8(program) + "."));
    give(program, closed);
    assert(fault(package).empty());

    // One that is marked itself, and one that is a link: the rights are not the cause there.
    const fs::path aside = package / "bin" / "aside.exe";
    fs::rename(program, aside);
    write(program);
    assert(marked(program) && says(fault(package), "One of its programs, " + utf8(program) + ", is a link or carries another program's mark"));
    assert(::DeleteFileW(program.c_str()));
    if (::CreateSymbolicLinkW(program.c_str(), aside.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        assert(says(fault(package), "One of its programs, " + utf8(program) + ", is a link or carries another program's mark"));
        assert(::DeleteFileW(program.c_str()));
    } else {
        std::cout << "[LEFT OUT] a program that is a link: this account may not make one\n";
    }
    fs::rename(aside, program);
    assert(fault(package).empty());

    // By a link, and by a letter of `subst`: the words have the real folder.
    const fs::path link = top / "link";
    linked(L"/J", link, tools);
    DWORD shutOff = ERROR_SUCCESS;
    const bool follows = !logos::launcher::endOf(link, shutOff).empty();
    assert(follows || shutOff == 448);   // ERROR_UNTRUSTED_MOUNT_POINT: below Windows' SSH service, see above
    const std::string byLink = fault(link / "Logos Basecamp");
    assert(says(byLink, "cannot start through the link " + utf8(link) + "."));
    assert(says(byLink, follows ? "from the real folder: " + utf8(package) + "." : "from the folder that the link leads to."));
    const auto session = [&](const fs::path& p) { return folderFault({p, "session", "--session-dir", p, true}); };
    const auto data = [&](const fs::path& p) { return folderFault({p, "data", "--user-dir", p, false}); };
    assert(says(session(link / "s"), utf8(link) + " is a link."));
    if (follows) {
        assert(says(session(link / "a" / "s"), "--session-dir \"" + utf8(tools / "a" / "s") + "\""));
        // The session of --user-dir, which is a link itself.
        assert(says(folderFault({link / "session", "session", "--user-dir", link, true}), "--user-dir \"" + utf8(tools) + "\""));
        assert(says(data(link / "a" / "d"), utf8(link) + " is a link. Name the real folder: --user-dir \"" + utf8(tools / "a" / "d") + "\""));
        give(tools, open);
        assert(says(fault(link / "Logos Basecamp"), "able to change " + utf8(tools) + ",") && says(data(link / "d"), "able to change " + utf8(tools) + ","));
        give(tools, closed);
    } else {
        std::cout << "[LEFT OUT] what is behind a link: Windows lets nothing below the SSH service follow it\n";
    }
    fs::remove(link);
    wchar_t letter = L'Z';
    while (letter > L'D' && (::GetLogicalDrives() >> (letter - L'A') & 1u)) --letter;
    const std::wstring drive = std::wstring(1, letter) + L":";
    assert(says(session(fs::path(drive + L"\\") / "a" / "s"), "on a drive that is not there"));
    std::vector<fs::path> above;
    assert(says(setupFault(fs::path(drive + L"\\") / "a", false, above), "on a drive that is not there"));
    assert(::_wsystem((L"subst " + drive + L" \"" + tools.wstring() + L"\"").c_str()) == 0);
    const std::string closedBySubst = fault(fs::path(drive + L"\\") / "Logos Basecamp");
    give(tools, open);
    const std::string openBySubst = fault(fs::path(drive + L"\\") / "Logos Basecamp");
    assert(::_wsystem((L"subst " + drive + L" /d").c_str()) == 0);
    assert(closedBySubst.empty() && says(openBySubst, "able to change " + utf8(tools) + ","));

    // Windows' long form of a name is the same folder.
    for (const wchar_t* start : {L"\\\\?\\", L"\\\\.\\"})
        assert(says(session(fs::path(start + (tools / "s").wstring())), "able to change " + utf8(tools) + ","));

    // On another computer. Its name is of the kind that no computer has, and nothing is asked over the network.
    const fs::path share = L"\\\\computer.invalid\\share\\folder";
    assert(data(share).empty() && says(session(share), "Basecamp cannot keep its session in " + utf8(share) + ". It is a folder of another computer."));
    assert(says(fault(share), "is a folder of another computer. Copy it") && says(setupFault(share, true, above), "is a folder of another computer."));
    // By a letter that stands for one: this computer by its own network name, which only an administrator can open.
    const std::wstring drives = L"\\\\localhost\\" + top.wstring().substr(0, 1) + L"$";
    assert(::DefineDosDeviceW(0, drive.c_str(), drives.c_str()));
    const fs::path overThere = fs::path(drive + L"\\") / top.relative_path();
    std::error_code unreachable;
    if (fs::exists(overThere, unreachable)) {
        const std::string why = session(overThere / "s"), ofData = data(overThere / "d");
        const std::string inOpen = session(overThere / "tools" / "s"), dataInOpen = data(overThere / "tools" / "d");
        assert(::DefineDosDeviceW(DDD_REMOVE_DEFINITION, drive.c_str(), nullptr));
        assert(says(why, "It has to be on a disk of this computer") && ofData.empty());
        assert(says(inOpen, "is a folder of another computer.") && dataInOpen.empty());
    } else {
        assert(::DefineDosDeviceW(DDD_REMOVE_DEFINITION, drive.c_str(), nullptr));
        std::cout << "[LEFT OUT] a letter for a folder of another computer: this account cannot open this computer's own over the network\n";
    }

    // The session's and the data's folders above. Nothing is made for a question.
    for (const fs::path& p : {tools / "s", tools / "a" / "s"}) {
        assert(says(session(p), "able to change " + utf8(tools) + ",") && says(session(p), "with --session-dir"));
        assert(says(data(p), "with --user-dir") && !fs::exists(p) && !fs::exists(tools / "a"));
    }
    give(tools, closed);
    assert(session(tools / "a" / "s").empty() && data(tools / "a" / "s").empty());
    for (const wchar_t* start : {L"\\\\?\\", L"\\\\.\\"}) assert(session(fs::path(start + (tools / "s").wstring())).empty());

    // A folder with a mark that is no link. Whoever can change a folder can mark it, and nobody asks the folders in it then.
    const fs::path cloud = top / "cloud", inIt = cloud / "in";
    fs::create_directories(inIt);
    give(cloud, open);
    assert(marked(cloud));
    const std::string mark = utf8(cloud) + " carries a mark of another program";
    assert(says(fault(cloud), mark) && says(fault(inIt), mark) && says(setupFault(cloud, false, above), mark) && says(setupFault(inIt / "new", true, above), mark));
    assert(says(session(cloud / "s"), mark) && says(session(cloud / "s"), "with --session-dir") && says(data(inIt / "d"), mark) && says(data(inIt / "d"), "with --user-dir"));
    assert(!fs::exists(inIt / "new"));
    assert(::RemoveDirectoryW(inIt.c_str()) && ::RemoveDirectoryW(cloud.c_str()));

    // The person's folder is a link itself: the folders above its end count as well.
    if (follows) {
        const fs::path own = top / "own", end = tools / "end";
        fs::create_directories(end);
        linked(L"/J", own, end);
        const std::string noLink = " is a link, and logosd keeps no session behind one. Name the real folder: --session-dir \"" + utf8(end) + "\"";
        assert(data(own).empty() && says(session(own), utf8(own) + noLink));
        // The one below --user-dir: that option cannot name it.
        assert(says(folderFault({own, "session", "--user-dir", top, true}), utf8(own) + noLink));
        give(tools, open);
        assert(says(data(own), "able to change " + utf8(tools) + ",") && says(data(own), "with --user-dir") && says(session(own), "able to change " + utf8(tools) + ","));
        give(tools, closed);
        // By another link: whoever can change that one can let the person's lead elsewhere.
        const fs::path hall = top / "hall", second = hall / "second", first = top / "first";
        fs::create_directories(hall);
        linked(L"/J", second, end);
        linked(L"/J", first, second);
        give(hall, open);
        assert(says(data(first), utf8(first) + " is a link, and the place that it names only leads on") && says(data(first), "Let it name " + utf8(end) + " itself, or give that name with --user-dir."));
        assert(says(session(first), utf8(first) + noLink));
        // The same end by a symbolic link: straight, from the folder that it is in, and through the second one.
        const fs::path symbolic = top / "symbolic";
        for (const auto& [to, straight] : {std::pair{end, true}, {fs::path(L"tools\\..\\tools\\END"), true}, {second, false}, {fs::path(L"hall\\second"), false}}) {
            if (!::CreateSymbolicLinkW(symbolic.c_str(), to.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
                std::cout << "[LEFT OUT] a folder's symbolic link: this account may not make one\n";
                break;
            }
            assert(data(symbolic).empty() == straight && says(session(symbolic), utf8(symbolic) + noLink));
            assert(::RemoveDirectoryW(symbolic.c_str()));
        }
        // One to a folder of another computer names it too. What is on the way there is that computer's matter.
        const fs::path afar = L"\\\\localhost\\" + top.wstring().substr(0, 1) + L"$" + end.wstring().substr(2);
        DWORD unopened = ERROR_SUCCESS;
        if (::CreateSymbolicLinkW(symbolic.c_str(), afar.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) &&
            !logos::launcher::endOf(symbolic, unopened).empty()) {
            assert(data(symbolic).empty() && says(session(symbolic), "is a folder of another computer."));
        } else {
            std::cout << "[LEFT OUT] a link to a folder of another computer: this account cannot make or open one\n";
        }
        ::RemoveDirectoryW(symbolic.c_str());
        // By a letter, which only this account gave out: for a folder of this computer, for one of another computer, and for a second link.
        fs::remove(second);
        linked(L"/J", second, tools);
        const std::string itself = "Let it name " + utf8(end) + " itself";
        struct { fs::path place; std::string ofData, ofSession; } const letters[] = {
            {tools, "", noLink}, {afar.parent_path(), "", "is a folder of another computer."}, {second, itself, noLink}};
        for (const auto& [place, ofData, ofSession] : letters) {
            assert(::DefineDosDeviceW(0, drive.c_str(), place.c_str()));
            const bool made = ::CreateSymbolicLinkW(symbolic.c_str(), (drive + L"\\end").c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) &&
                              !logos::launcher::endOf(symbolic, unopened).empty();
            const std::string saidOfData = data(symbolic), saidOfSession = session(symbolic);
            ::RemoveDirectoryW(symbolic.c_str());
            assert(::DefineDosDeviceW(DDD_REMOVE_DEFINITION, drive.c_str(), nullptr));
            if (!made) {
                std::cout << "[LEFT OUT] a link to a letter for " << utf8(place) << ": this account cannot make or open one\n";
                continue;
            }
            assert(ofData.empty() ? saidOfData.empty() : says(saidOfData, ofData));
            assert(says(saidOfSession, ofSession));
        }
        fs::remove(first);
        fs::remove(second);
        fs::remove(own);
        fs::remove(end);
    }

    // A name by the number of the disk.
    wchar_t number[64] = L"";
    assert(::GetVolumeNameForVolumeMountPointW(top.root_path().c_str(), number, 64));
    const std::string letterless = " does not begin with the letter of a drive.";
    for (const std::wstring& start : {std::wstring(number), L"\\\\.\\" + std::wstring(number + 4), std::wstring(L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\")}) {
        const fs::path p = start + tools.relative_path().wstring();
        assert(says(fault(p), letterless) && says(fault(p), "copy it into your own user folder"));
        assert(says(session(p / "s"), letterless) && says(data(p / "d"), letterless) && says(setupFault(p / "new", true, above), letterless));
    }
    assert(!fs::exists(tools / "new"));

    // The setup program. A question makes nothing.
    const fs::path chosen = tools / "Programs" / "Logos Basecamp";
    fs::remove_all(tools / "Programs");
    assert(setupFault(chosen, false, above).empty() && above == std::vector<fs::path>{tools / "Programs"} && !fs::exists(tools / "Programs"));
    give(tools, open);
    assert(says(setupFault(chosen, true, above), "able to change " + utf8(tools) + ",") && !fs::exists(tools / "Programs"));
    give(tools, closed);
    assert(setupFault(chosen, true, above).empty() && above.size() == 1);
    for (const fs::path& p : {chosen.parent_path(), chosen}) {
        const std::wstring is = named(p);
        std::size_t accounts = 0;
        for (const std::wstring& a : {me + L" ", std::wstring(L"S-1-5-18 "), std::wstring(L"S-1-5-32-544 ")}) assert(is.find(a) != std::wstring::npos), accounts += a.size();
        assert(is.size() == accounts && ownerOf(p) == me);
    }
    write(chosen / "file");
    assert(named(chosen / "file") == named(chosen) && setupFault(chosen, true, above).empty() && above.empty() && fs::exists(chosen / "file"));
    assert(packageFault(chosen, {utf8(chosen / "file")}, false).empty());
    // One that is there keeps its rights, and is not taken when others can change it.
    give(chosen, open);
    const std::wstring before = named(chosen);
    assert(says(setupFault(chosen, true, above), "able to change " + utf8(chosen) + ",") && named(chosen) == before && fs::exists(chosen / "file"));
    give(chosen, closed + L"(A;;0x2;;;BU)");   // no more than put something into it
    assert(says(setupFault(chosen, true, above), "able to change " + utf8(chosen) + ","));
    assert(says(setupFault(chosen / "file", true, above), "is not a folder"));

    if (const auto disk = environmentVariable("LOGOS_TST_DISK_WITHOUT_LISTS")) {
        const fs::path there = fs::path(logos::launcher::utf8ToWide(*disk)) / "logos-basecamp-tst-launcher-parts";
        assert(!fs::exists(there));
        const std::string words = "on a disk that does not keep whose a file is";
        assert(says(session(there), words) && says(data(there), words) && says(setupFault(there, true, above), words) && !fs::exists(there));
        fs::create_directories(there);
        assert(says(fault(there), words) && says(setupFault(there, true, above), words));
        fs::remove_all(there);
    }
    // A disk without a letter: its folder's real name goes through the one where it comes in.
    if (const auto disk = environmentVariable("LOGOS_TST_DISK_AT_A_FOLDER")) {
        const fs::path there = logos::launcher::utf8ToWide(*disk);
        const std::string words = utf8(there) + " is where a disk comes in that has no letter. Give the disk a letter";
        assert(says(session(there / "s"), words) && says(data(there / "d"), words) && says(setupFault(there / "p", true, above), words));
        assert(says(fault(there), words) && !fs::exists(there / "p"));
        // The folder itself, whose real name Windows gives with a backslash at the end, and a link that leads to it.
        assert(says(session(there), words) && says(data(there), words));
        if (follows) {
            const fs::path to = top / "to-the-disk";
            linked(L"/J", to, there);
            assert(says(session(to), words) && says(data(to), words) && says(data(to), "with --user-dir"));
            fs::remove(to);
        }
    } else {
        std::cout << "[LEFT OUT] a disk without a letter: LOGOS_TST_DISK_AT_A_FOLDER names none\n";
    }
    assert(logos::launcher::liesIn(package / "s", package) && logos::launcher::liesIn(L"C:\\Tools\\", L"c:\\tools") && logos::launcher::liesIn(L"C:\\a", L"C:\\"));
    assert(!logos::launcher::liesIn(L"C:\\Tools-2", L"C:\\Tools") && !logos::launcher::liesIn(tools, package));
    fs::remove_all(top);
    std::cout << "[PASS] test_own_place\n";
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

void test_whose_data() {
    const fs::path top = freshFolder("data");
    write(top / "letter");
    fs::create_directories(top / "logs");
    write(top / "logs" / "other.log");
    assert(!holdsBasecampsData(top) && !holdsBasecampsData(top / "none") && !holdsBasecampsData(top / "letter"));
    for (const char* name : {"session/daemon-config.cbor", "module_data/package_manager/x", "onboarding.ini", "recently-closed.ini", "built-in-parts.ini",
                             "own-rules.ini", "logs/basecamp_20260909_163832.log"}) {
        fs::create_directories((top / name).parent_path());
        write(top / name);
        assert(holdsBasecampsData(top));
        fs::remove_all(top / (std::string(name).starts_with("logs") ? name : *fs::path(name).begin()));
        assert(!holdsBasecampsData(top));
    }
    fs::remove_all(top);
    std::cout << "[PASS] test_whose_data\n";
}

}  // namespace

int main() {
    test_at_exception();
    test_environment();
    test_own_folder();
#if defined(_WIN32)
    test_own_place();
#endif
    test_whose_data();
    std::cout << "tst_launcher_parts: ALL PASSED\n";
    return 0;
}
