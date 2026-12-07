#pragma once

#include <logos/installer/core/Semver.hpp>

#include <string>
#include <string_view>

namespace logos::semver {

inline int compare(std::string_view a, std::string_view b)
{
    return logos::installer::semver::compare(a, b);
}

namespace detail {

inline std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

inline bool satisfiesComparator(std::string_view version, std::string_view comp)
{
    comp = trim(comp);
    if (comp.empty() || comp == "*" || comp == "x" || comp == "X")
        return true;

    const auto parsedVer = logos::installer::semver::parse(version);

    if (comp.starts_with(">="))
        return compare(version, trim(comp.substr(2))) >= 0;
    if (comp.starts_with("<="))
        return compare(version, trim(comp.substr(2))) <= 0;
    if (comp.starts_with("!="))
        return compare(version, trim(comp.substr(2))) != 0;
    if (comp.starts_with("=="))
        return compare(version, trim(comp.substr(2))) == 0;
    if (comp.front() == '>')
        return compare(version, trim(comp.substr(1))) > 0;
    if (comp.front() == '<')
        return compare(version, trim(comp.substr(1))) < 0;
    if (comp.front() == '=')
        return compare(version, trim(comp.substr(1))) == 0;

    if (comp.front() == '^') {
        const std::string_view target = trim(comp.substr(1));
        const auto req = logos::installer::semver::parse(target);
        if (!parsedVer || !req)
            return compare(version, target) == 0;
        if (compare(version, target) < 0)
            return false;
        if (req->major > 0)
            return parsedVer->major == req->major;
        if (req->minor > 0)
            return parsedVer->major == 0 && parsedVer->minor == req->minor;
        return parsedVer->major == 0 && parsedVer->minor == 0 && parsedVer->patch == req->patch;
    }

    if (comp.front() == '~') {
        const std::string_view target = trim(comp.substr(1));
        const auto req = logos::installer::semver::parse(target);
        if (!parsedVer || !req)
            return compare(version, target) == 0;
        if (compare(version, target) < 0)
            return false;
        return parsedVer->major == req->major && parsedVer->minor == req->minor;
    }

    return compare(version, comp) == 0;
}

inline bool satisfiesAndClause(std::string_view version, std::string_view clause)
{
    clause = trim(clause);
    if (clause.empty() || clause == "*")
        return true;

    std::size_t pos = 0;
    while (pos < clause.size()) {
        while (pos < clause.size() && (clause[pos] == ' ' || clause[pos] == ',' || clause[pos] == '\t'))
            ++pos;
        if (pos >= clause.size())
            break;
        std::size_t end = pos;
        while (end < clause.size() && clause[end] != ' ' && clause[end] != ',' && clause[end] != '\t')
            ++end;
        std::string_view token = clause.substr(pos, end - pos);
        // Handle space between operator and version like ">= 1.0.0"
        if ((token == ">=" || token == "<=" || token == ">" || token == "<" || token == "=" || token == "^" || token == "~")
            && end < clause.size()) {
            std::size_t nextStart = end;
            while (nextStart < clause.size() && (clause[nextStart] == ' ' || clause[nextStart] == '\t'))
                ++nextStart;
            std::size_t nextEnd = nextStart;
            while (nextEnd < clause.size() && clause[nextEnd] != ' ' && clause[nextEnd] != ',' && clause[nextEnd] != '\t')
                ++nextEnd;
            const std::string combined = std::string(token) + std::string(clause.substr(nextStart, nextEnd - nextStart));
            if (!satisfiesComparator(version, combined))
                return false;
            pos = nextEnd;
            continue;
        }
        if (!satisfiesComparator(version, token))
            return false;
        pos = end;
    }
    return true;
}

}  // namespace detail

inline bool satisfies(std::string_view version, std::string_view range)
{
    range = detail::trim(range);
    if (range.empty() || range == "*")
        return true;
    if (version.empty())
        return false;

    std::size_t pos = 0;
    while (pos <= range.size()) {
        const std::size_t sep = range.find("||", pos);
        const std::string_view clause = (sep == std::string_view::npos)
            ? range.substr(pos)
            : range.substr(pos, sep - pos);
        if (detail::satisfiesAndClause(version, clause))
            return true;
        if (sep == std::string_view::npos)
            break;
        pos = sep + 2;
    }
    return false;
}

}  // namespace logos::semver
