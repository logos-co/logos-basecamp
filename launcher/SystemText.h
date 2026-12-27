#pragma once
// What the system hands to the launcher as text, always as UTF-8. On Windows `argv` and `std::getenv` have it in the
// system's code page, where the letters of a person's name are other bytes or cannot be written at all (G1464).

#include <optional>
#include <string>
#include <vector>

namespace logos::launcher {

// The arguments, without the program's own name.
std::vector<std::string> programArguments(int argc, char** argv);

// A variable of the environment; nothing where it is not set.
std::optional<std::string> environmentVariable(const char* name);

#if defined(_WIN32)
std::wstring utf8ToWide(const std::string& s);
std::string wideToUtf8(const std::wstring& w);
#endif

}  // namespace logos::launcher
