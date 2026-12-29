#include "OwnPlace.h"

#include "OwnFolder.h"
#include "SystemText.h"

#include <cwchar>
#include <system_error>

extern "C" {
#include "sock_win.h"   // the core's
}
#include <winioctl.h>

namespace fs = std::filesystem;

namespace logos::launcher {

namespace {

std::string text(const fs::path& p) { return wideToUtf8(p.wstring()); }

// The core's answer about `dir` and all above it: "" or its words.
std::string refused(const fs::path& dir, bool mayAdd) {
    char why[1024] = "";
    if (lcn_win_check_ancestors(text(dir).c_str(), mayAdd ? 1 : 0, why, sizeof why) >= 0) return "";
    return *why ? why : "no reason given";
}

// From the top of the disk down to `dir`.
std::vector<fs::path> downTo(const fs::path& dir) {
    std::vector<fs::path> out{dir};
    while (out.front().has_relative_path()) out.insert(out.begin(), out.front().parent_path());
    return out;
}

// A link, or what another program has marked. Of the marks of OneDrive and its like Windows tells an ordinary program nothing.
bool isMarked(const fs::path& p) {
    const DWORD is = ::GetFileAttributesW(p.c_str());
    return is != INVALID_FILE_ATTRIBUTES && (is & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool startsLong(const std::wstring& p) { return p.starts_with(L"\\\\?\\") || p.starts_with(L"\\\\.\\"); }

// By Windows' own rules: std::filesystem here takes "\\computer\share" for a folder at the top of the current disk.
fs::path whole(const fs::path& given) {
    std::wstring out(32768, L'\0');
    const DWORD n = ::GetFullPathNameW(given.c_str(), static_cast<DWORD>(out.size()), out.data(), nullptr);
    if (n == 0 || n >= out.size()) return given;
    out.resize(n);
    if (startsLong(out) && out.size() > 6 && out[5] == L':') out.erase(0, 4);   // the long form of "C:\a"
    while (out.size() > 3 && out.back() == L'\\') out.pop_back();
    return out;
}

bool isElsewhere(const fs::path& p) {
    return p.native().starts_with(L"\\\\?\\UNC\\") || (p.native().starts_with(L"\\\\") && !startsLong(p.native()));
}

std::string noDrive(const fs::path& dir) {
    const std::wstring& is = dir.native();   // a disk has other names, by its number say, and nobody types them
    if (is.size() < 3 || is[1] != L':' || is[2] != L'\\') return text(dir) + " does not begin with the letter of a drive.";
    if (::GetDriveTypeW(dir.root_path().c_str()) != DRIVE_NO_ROOT_DIR) return "";
    return text(dir) + " is on a drive that is not there, " + text(dir.root_name()) + ".";
}

constexpr const char* kNoLists = " is on a disk that does not keep whose a file is, as with exFAT and FAT32, so every account could change what is in it.";
constexpr const char* kElsewhere = " is a folder of another computer.";
constexpr const char* kMounted = " is where a disk comes in that has no letter. Give the disk a letter, or ";
constexpr const char* kMarked = " carries a mark of another program, and Basecamp does not look behind it.";
constexpr const char* kCopyIt = " Or copy the folder into your own user folder and start it there. Do not move it: a moved folder keeps its rights.";

// A folder of `dir`'s way, `at`, is `real` in truth: `dir`'s real name.
fs::path realOf(const fs::path& dir, const fs::path& at, const fs::path& real) {
    const fs::path rest = dir.lexically_relative(at);
    return rest.empty() || rest == "." ? real : real / rest;
}

// Whether `link` names its end itself. If not, another link is on the way, and nobody has asked who can change that one.
bool namesItsEnd(const fs::path& link, const fs::path& end) {
    const HANDLE h = ::CreateFileW(link.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    // In units of 16 bits: 0 the kind, 4 where the name begins, 5 its length, both in bytes, 8 a symbolic link's flags, then the names.
    std::vector<wchar_t> is(MAXIMUM_REPARSE_DATA_BUFFER_SIZE / sizeof(wchar_t));
    DWORD got = 0;
    const BOOL said = ::DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, is.data(), MAXIMUM_REPARSE_DATA_BUFFER_SIZE, &got, nullptr);
    ::CloseHandle(h);
    const DWORD kind = is[0] | static_cast<DWORD>(is[1]) << 16;
    const bool symbolic = kind == IO_REPARSE_TAG_SYMLINK;
    const std::size_t from = (symbolic ? 10 : 8) + is[4] / sizeof(wchar_t), length = is[5] / sizeof(wchar_t);
    if (!said || (!symbolic && kind != IO_REPARSE_TAG_MOUNT_POINT) || from + length > got / sizeof(wchar_t)) return false;
    std::wstring name(is.data() + from, length);
    if (name.starts_with(L"\\??\\")) name[1] = L'\\';   // so the system writes "\\?\"
    fs::path to = whole(symbolic && (is[8] & 1) ? link.parent_path() / name : fs::path(name));   // 1: from the folder that the link lies in
    if (isElsewhere(to)) return true;   // what is on the way there is that computer's matter
    // A letter can stand for a folder: of another computer, or by `subst` of this one. Nobody but this account and administrators gives it out.
    if (const std::wstring letter = to.root_name().native(); !letter.empty()) {
        if (::GetDriveTypeW((letter + L"\\").c_str()) == DRIVE_REMOTE) return true;
        std::wstring stands(32768, L'\0');
        stands.resize(::QueryDosDeviceW(letter.c_str(), stands.data(), static_cast<DWORD>(stands.size())) ? std::wcslen(stands.c_str()) : 0);
        if (stands.starts_with(L"\\??\\")) to = fs::path(stands.substr(4)) / to.relative_path();   // of a disk it is "\Device\..."
    }
    return liesIn(to, end) && liesIn(end, to);
}

std::string mayBeOthers(const fs::path& which) { return "Other accounts of this computer may be able to change " + text(which); }

}  // namespace

Place placeOf(const fs::path& given, bool mayAdd) {
    const fs::path dir = whole(given);
    Place out;
    out.said = refused(dir, mayAdd);
    if (out.said.empty()) return out;
    if (isElsewhere(dir)) return {Place::Elsewhere, dir, {}, out.said};

    // A share of the network has no folders above that could be asked, and a link that cannot be followed no other end.
    DWORD error = ERROR_SUCCESS;
    out.real = endOf(dir, error);
    const bool local = !out.real.empty() && !isElsewhere(out.real);
    const std::vector<fs::path> way = downTo(local ? out.real : dir);
    for (const fs::path& p : way) {
        if (refused(p, mayAdd && p == way.back()).empty()) continue;
        out.which = p;
        if (isLink(p).value_or(false)) out.kind = local ? Place::Mounted : Place::Link;   // a real name has no link in it
        else if (isElsewhere(out.real)) out.kind = Place::Elsewhere;
        else if (isMarked(p)) out.kind = Place::Marked;
        else out.kind = isOnDiskWithoutLists(p) ? Place::NoLists : Place::Others;
        return out;
    }
    out.kind = Place::Link;
    for (const fs::path& p : downTo(dir))
        if (out.which.empty() && isLink(p).value_or(false)) out.which = p;
    if (out.which.empty()) out.which = dir.root_path();   // a letter of `subst` that names a folder behind one
    return out;
}

std::string packageFault(const fs::path& given, const std::vector<std::string>& programs, bool alsoHolds) {
    const fs::path top = whole(given);
    const Place place = placeOf(top, true);
    const std::string cannot = "Basecamp cannot start from " + text(top) + ". ";
    const std::string stays = alsoHolds ? "" : " Your apps and data are in another place and stay.";
    if (const std::string none = isElsewhere(top) ? "" : noDrive(top); !none.empty())
        return cannot + none + " Start it by the folder's usual name, C:\\... say, or copy it into your own user folder and start it there.";
    switch (place.kind) {
    case Place::Own: break;
    case Place::Mounted: return cannot + text(place.which) + kMounted + "copy the folder to a disk that has one and start it there." + stays;
    case Place::Marked: return cannot + text(place.which) + kMarked + " Copy the folder into your own user folder and start it there." + stays + " (" + place.said + ")";
    case Place::Link:
        return "Basecamp cannot start through the link " + text(place.which) + ". " +
               (place.real.empty() ? "Start it from the folder that the link leads to." : "Start it from the real folder: " + text(place.real) + ".");
    case Place::Elsewhere:
        return cannot + "It" + kElsewhere + " Copy it into your own user folder and start it there.";
    case Place::NoLists:
        return cannot + "It" + kNoLists + " Run the setup program again and keep the folder that it suggests." + stays;
    case Place::Others:
        return cannot + mayBeOthers(place.which) + ", and with it Basecamp's programs. Run the setup program again and keep the folder that it suggests; " +
               "you can delete the former one afterwards." + kCopyIt + stays + " (" + place.said + ")";
    }
    for (const std::string& program : programs) {
        char why[1024] = "";
        if (::GetFileAttributesW(utf8ToWide(program).c_str()) == INVALID_FILE_ATTRIBUTES) continue;   // not there
        if (lcn_win_check_program_file(program.c_str(), why, sizeof why) >= 0) continue;
        if (isMarked(utf8ToWide(program)))
            return cannot + "One of its programs, " + program + ", is a link or carries another program's mark, and logosd runs none that does. "
                   "Copy the folder into your own user folder and start it there." + stays + " (" + why + ")";
        return cannot + "Other accounts of this computer may be able to change one of its programs, " + program + ". Delete the folder and install "
               "Basecamp again." + stays + " (" + why + ")";
    }
    return "";
}

namespace {

// `isEnd`: the end of a link, with no other link on its way.
std::string faultOf(const Kept& kept, bool isEnd) {
    const fs::path dir = whole(kept.dir), named = whole(kept.named);
    const std::string cannot = "Basecamp cannot keep its " + kept.what + " in " + text(dir) + ". ";
    const std::string another = " Choose another folder with " + kept.option + ", one in your own user folder say.";
    if (isElsewhere(dir)) return kept.forLogosd ? cannot + "It" + kElsewhere + another : "";
    if (const std::string none = noDrive(dir); !none.empty()) return none + another;
    std::error_code ec;
    fs::path above = dir.parent_path();
    while (above.has_relative_path() && !fs::exists(above, ec)) above = above.parent_path();
    const Place place = placeOf(above, false);
    switch (place.kind) {
    case Place::Own: break;
    case Place::Marked: return cannot + text(place.which) + kMarked + another + " (" + place.said + ")";
    case Place::Mounted: return cannot + text(place.which) + kMounted + "choose a folder on a disk that has one with " + kept.option + ".";
    case Place::Link:
        return cannot + text(place.which) + " is a link. " +
               (place.real.empty() ? "Name the folder that it leads to with " + kept.option + "."
                                   : "Name the real folder: " + kept.option + " \"" + text(realOf(named, above, place.real)) + "\"");
    case Place::Elsewhere:
        if (kept.forLogosd) return cannot + "It" + kElsewhere + another;
        break;
    case Place::NoLists: return cannot + "It" + kNoLists + another;
    case Place::Others: return cannot + mayBeOthers(place.which) + ", and could take the folder away." + another + " (" + place.said + ")";
    }
    char why[1024] = "";
    if (kept.forLogosd && lcn_win_check_volume(text(above).c_str(), why, sizeof why) < 0)
        return cannot + "It has to be on a disk of this computer that keeps whose a file is, as with NTFS." + another + " (" + why + ")";
    // The folder itself may be a link of the person's own (ownFolder). Then the folders above its end count as well, and it has to name that
    // end itself. An end that is a link all the same is where a disk without a letter comes in. How names are written does not count here:
    // Windows gives that one with a backslash at the end.
    if (!isLink(dir).value_or(false)) return "";
    if (isEnd) return cannot + text(dir) + kMounted + "choose a folder on a disk that has one with " + kept.option + ".";
    DWORD error = ERROR_SUCCESS;
    const fs::path end = endOf(dir, error);
    if (const std::string why = end.empty() ? "" : faultOf({end, kept.what, kept.option, end, kept.forLogosd}, true); !why.empty()) return why;
    if (kept.forLogosd)
        return cannot + text(dir) + " is a link, and logosd keeps no session behind one. " +
               (end.has_filename() ? "Name the real folder: --session-dir \"" + text(end) + "\"" : "Name another folder with --session-dir.");
    if (end.empty()) return "";
    if (!end.has_filename() || namesItsEnd(dir, end)) return "";   // of the top of a disk ownFolder has the words
    return cannot + text(dir) + " is a link, and the place that it names only leads on to another one, by a second link say. Let it name " + text(end) +
           " itself, or " + (dir == named ? "give that name" : "choose another folder") + " with " + kept.option + ".";
}

}  // namespace

std::string folderFault(const Kept& kept) { return faultOf(kept, false); }

bool liesIn(const fs::path& p, const fs::path& top) {
    const std::wstring is = whole(p).native(), in = whole(top).native();
    const int length = static_cast<int>(in.size());
    return is.size() >= in.size() && ::CompareStringOrdinal(is.c_str(), length, in.c_str(), length, TRUE) == CSTR_EQUAL &&
           (is.size() == in.size() || in.ends_with(L'\\') || is[in.size()] == L'\\');
}

std::string setupFault(const fs::path& given, bool makes, std::vector<fs::path>& missing) {
    missing.clear();
    const fs::path dir = whole(given);
    const std::string cannot = "Basecamp cannot be installed in " + text(dir) + ". ", another = " Choose another folder, or keep the one that was suggested.";
    if (isElsewhere(dir)) return cannot + "It" + kElsewhere + another;
    if (const std::string none = noDrive(dir); !none.empty()) return none + another;
    std::error_code ec;
    const bool there = fs::exists(dir, ec);
    if (there && !fs::is_directory(dir, ec)) return cannot + "It is there and is not a folder." + another;
    fs::path from = dir;
    while (from.has_relative_path() && !fs::exists(from, ec)) missing.insert(missing.begin(), from), from = from.parent_path();
    const Place place = placeOf(from, there);
    switch (place.kind) {
    case Place::Own: break;
    case Place::Marked: return cannot + text(place.which) + kMarked + another;
    case Place::Mounted: return cannot + text(place.which) + kMounted + "choose a folder on a disk that has one.";
    case Place::Link:
        return cannot + text(place.which) + " is a link. " +
               (place.real.empty() ? "Choose the folder that it leads to." : "Choose the real folder: " + text(realOf(dir, from, place.real)));
    case Place::Elsewhere: return cannot + "It" + kElsewhere + another;
    case Place::NoLists: return cannot + "It" + kNoLists + another;
    case Place::Others: return cannot + mayBeOthers(place.which) + ", and with it Basecamp's programs." + another + " (" + place.said + ")";
    }
    if (makes) {
        const OwnAccessList own(true);
        if (!own.valid) return cannot + "Windows does not say which account this is.";
        for (std::size_t i = 0; i < missing.size(); ++i) {
            const Made made = make(missing[i], own);
            const DWORD error = ::GetLastError();
            if (made == Made::Yes) continue;
            while (i > 0) ::RemoveDirectoryW(missing[--i].c_str());
            return cannot + (made == Made::Open ? "It" + std::string(kNoLists) + another : "Windows does not make it: " + because(error));
        }
    }
    if (!missing.empty()) missing.pop_back();   // `dir` itself
    return "";
}

}  // namespace logos::launcher
