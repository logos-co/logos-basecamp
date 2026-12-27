// tst_launcher_parts: small parts of the launcher that a whole start does not show (pure C++, no logosd).
#undef NDEBUG   // the rows are asserts, and some of them do the work

#include "AtException.h"
#include "SystemText.h"

#include <cassert>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using logos::launcher::AtException;
using logos::launcher::environmentVariable;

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

}  // namespace

int main() {
    test_at_exception();
    test_environment();
    std::cout << "tst_launcher_parts: ALL PASSED\n";
    return 0;
}
