// The setup program's own small program [G1480]: may Basecamp be unpacked into this folder?
//
//   install-folder ask|make <file for the answer> <folder>
//
// `ask` changes nothing, `make` makes the folder and what is missing above it. The answer is one line of UTF-16, as NSIS reads it.
// Exit code 0: yes. The file then names, after `ask`, the folders above that are to be made, for the person; after `make` the highest one
// that was made above, for the uninstaller; or it is empty. 1: no, and the file says why, for the person. Every other end, one of
// Windows' own too, is no answer.

#include "OwnPlace.h"
#include "SystemText.h"

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace {

bool write(const wchar_t* file, const std::wstring& text) {
    const HANDLE h = ::CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    DWORD wrote = 0;
    const BOOL done = ::WriteFile(h, text.data(), size, &wrote, nullptr);
    return ::CloseHandle(h) && done && wrote == size;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring how = argc == 4 ? argv[1] : L"";
    if (how != L"ask" && how != L"make") return 2;
    try {
        std::vector<std::filesystem::path> above;   // the highest one first
        const std::string why = logos::launcher::setupFault(argv[3], how == L"make", above);
        if (how == L"make" && above.size() > 1u) above.resize(1u);
        std::wstring text = logos::launcher::utf8ToWide(why);
        if (why.empty())
            for (const std::filesystem::path& p : above) text += (text.empty() ? L"" : L", ") + p.wstring();
        return !write(argv[2], text) ? 3 : why.empty() ? 0 : 1;
    } catch (...) {
        return 4;
    }
}
