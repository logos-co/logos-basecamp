#pragma once
// Windows: whether other accounts of the computer can change Basecamp's programs, or take a folder of the person's away, by the
// place that these lie in [G1480]. A new folder directly under C:\, and usually on a second disk, lets every account do so.
//
// Who may do what is asked of the core's own functions, as logosd asks them (G744, G1466). No rule is made up here, except which
// folders count: those of the package and of the person's data, of which the core says nothing.

#include <filesystem>
#include <string>
#include <vector>

namespace logos::launcher {

// The first folder, from the top of the disk down to `dir`, that the core does not accept, and why.
struct Place {
    enum Kind {
        Own,        // nobody else can change it
        Others,     // `which` can be changed by others, or belongs to another account
        Link,       // `which` leads elsewhere; without it the place is in order, at `real`
        Mounted,    // at `which` a disk comes in that has no letter, so there is no name without it
        Marked,     // `which` carries a mark of another program and is no link. The core does not look into it, and whoever can change a
                    // folder can mark it, so it is refused as one that others can change
        NoLists,    // the disk does not keep whose a file is
        Elsewhere,  // on another computer: "\\computer\share", or a letter that stands for it
    };
    Kind kind = Own;
    std::filesystem::path which;
    std::filesystem::path real;
    std::string said;   // the core's own words
};

// `mayAdd`: whether others may put something into `dir` counts too. Above it that never counts: everybody may at the top of C:\.
Place placeOf(const std::filesystem::path& dir, bool mayAdd);

// The package in `top`: "" if Basecamp can start from there, else why not, for the person. The folder stands for what is in it, since
// unpacking and copying give each file the rights of the place; of `programs`, by the very names that logosd gets, each is asked
// that is there.
// `alsoHolds`: the session or the data lie in it too.
std::string packageFault(const std::filesystem::path& top, const std::vector<std::string>& programs, bool alsoHolds);

// One of the person's folders: the session or the data.
struct Kept {
    std::filesystem::path dir;
    std::string what;               // "session", "data"
    std::string option;             // that names it, or
    std::filesystem::path named;    // the folder that it lies in: --user-dir alone names the session's too
    // logosd's: it takes no session on another computer, nor one that is a link itself. The data may be either: who may change what on
    // another computer is that computer's matter.
    // Behind a link neither may: whoever can change the link could show it other data.
    bool forLogosd = true;
};
// The folders above it, and above its end if it is a link, which has to name that end itself: "", or why Basecamp does not keep it there.
// The folder itself is ownFolder's.
std::string folderFault(const Kept& kept);

// Whether `p` is `top` or below it, by the names.
bool liesIn(const std::filesystem::path& p, const std::filesystem::path& top);

// For the setup program, before it unpacks into `dir`: "" or why not. `missing`: what it would have to make above it, the highest
// first. With `makes` it makes them and `dir`, each for this account and the system's from its first moment.
std::string setupFault(const std::filesystem::path& dir, bool makes, std::vector<std::filesystem::path>& missing);

}  // namespace logos::launcher
