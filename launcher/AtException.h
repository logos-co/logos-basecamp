#pragma once
// Runs `end` when an exception leaves the scope that this is in: not at a return, and what `end` throws goes no further.

#include <exception>
#include <functional>
#include <utility>

namespace logos::launcher {

class AtException {
public:
    explicit AtException(std::function<void()> end) : end_(std::move(end)) {}
    ~AtException() {
        if (std::uncaught_exceptions() <= before_) return;
        try { end_(); } catch (...) {}
    }
    AtException(const AtException&) = delete;
    AtException& operator=(const AtException&) = delete;

private:
    std::function<void()> end_;
    const int before_ = std::uncaught_exceptions();
};

}  // namespace logos::launcher
