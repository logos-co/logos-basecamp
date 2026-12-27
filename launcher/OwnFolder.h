#pragma once
// A folder that only the person's own account can use: the session, its parts and the person's data.

#include <filesystem>
#include <string>

#if defined(_WIN32)
#include "../app/lcn/OwnAccess.h"
#endif

namespace logos::launcher {

// Makes `dir`, with what is missing above it, and answers "" once only this account can use it. Else why not, for the person.
//
// Linux and macOS: mode 0700, also for a folder that was there. On Windows a folder's rights are a list of accounts, and what
// lies in a folder that others could write is not trusted by making the folder private now:
//   - one that others can write, or that belongs to another account, is made anew if it is empty, and refused if it is not;
//   - of any other one the list is narrowed to this account. With `takes` false only if it is empty: one that the person named
//     can have things in it that are not Basecamp's (holdsBasecampsData);
//   - one that is made is read back: on a disk without such lists (exFAT, FAT32) nothing stays, and that disk is refused.
// A link is followed: the account has to have both to itself, the link and the folder that it leads to.
// The system's own accounts (SYSTEM, Administrators) have every right anyway and do not count as others.
std::string ownFolder(const std::filesystem::path& dir, bool takes = true);

// Whether Basecamp, this one or 0.4, has kept its data there: by what a start of it leaves.
bool holdsBasecampsData(const std::filesystem::path& dir);

#if defined(_WIN32)
// The list for what is made: this account alone, and the same for all below it.
struct OwnAccessList {
    OwnAccessList();
    ~OwnAccessList();
    OwnAccessList(const OwnAccessList&) = delete;
    OwnAccessList& operator=(const OwnAccessList&) = delete;

    SECURITY_DESCRIPTOR sd{};
    SECURITY_ATTRIBUTES sa{};
    PACL acl = nullptr;
    access::Self self;
    bool valid = false;
};
#endif

}  // namespace logos::launcher
