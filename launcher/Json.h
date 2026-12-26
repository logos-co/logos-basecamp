#pragma once
// JSON as logosctl and the reader of `own-changes` write it, into the values that the rest of the launcher uses, and back.

#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logos::launcher {

inline std::string toHex(const std::vector<std::uint8_t>& bytes) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : bytes) (out += digits[b >> 4u]) += digits[b & 15u];
    return out;
}

inline std::optional<std::vector<std::uint8_t>> fromHex(std::string_view hex) {
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    if (hex.size() % 2u != 0u) return std::nullopt;
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < hex.size(); i += 2u) {
        const int high = digit(hex[i]), low = digit(hex[i + 1u]);
        if (high < 0 || low < 0) return std::nullopt;
        out.push_back(static_cast<std::uint8_t>(high * 16 + low));
    }
    return out;
}

// Reads one. A number that is not a plain count is not needed and reads as 0.
class Json {
    using Entry = logos::sdk::cbor::Entry;
    using Value = logos::sdk::cbor::Value;

public:
    explicit Json(std::string_view text) : m_text(text) {}
    std::optional<Value> whole() {
        auto v = value(0);
        skip();
        return v && m_at == m_text.size() ? v : std::nullopt;
    }

private:
    void skip() {
        while (m_at < m_text.size() && std::string_view(" \t\r\n").find(m_text[m_at]) != std::string_view::npos) ++m_at;
    }
    bool take(char c) {
        skip();
        if (m_at >= m_text.size() || m_text[m_at] != c) return false;
        ++m_at;
        return true;
    }
    bool word(std::string_view w) {
        if (m_text.substr(m_at, w.size()) != w) return false;
        m_at += w.size();
        return true;
    }
    std::optional<std::string> string() {
        if (!take('"')) return std::nullopt;
        std::string out;
        while (m_at < m_text.size()) {
            const char c = m_text[m_at++];
            if (c == '"') return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (m_at >= m_text.size()) break;
            const char e = m_text[m_at++];
            constexpr std::string_view from = "\"\\/bfnrt", to = "\"\\/\b\f\n\r\t";
            if (const auto i = from.find(e); i != std::string_view::npos) {
                out.push_back(to[i]);
            } else if (e == 'u' && m_at + 4 <= m_text.size()) {
                m_at += 4;
                out.push_back('?');   // no name that is looked for here has one
            } else {
                break;
            }
        }
        return std::nullopt;
    }
    std::optional<Value> value(int depth) {
        skip();
        if (depth > 32 || m_at >= m_text.size()) return std::nullopt;
        const char c = m_text[m_at];
        if (c == '"') {
            auto s = string();
            return s ? std::optional(Value::text(*s)) : std::nullopt;
        }
        if (c == '[') {
            ++m_at;
            std::vector<Value> items;
            if (take(']')) return Value::array({});
            do {
                auto item = value(depth + 1);
                if (!item) return std::nullopt;
                items.push_back(std::move(*item));
            } while (take(','));
            return take(']') ? std::optional(Value::array(std::move(items))) : std::nullopt;
        }
        if (c == '{') {
            ++m_at;
            std::vector<Entry> entries;
            if (take('}')) return Value::map({});
            do {
                auto key = string();
                if (!key || !take(':')) return std::nullopt;
                auto item = value(depth + 1);
                if (!item) return std::nullopt;
                entries.push_back(Entry{Value::text(*key), std::move(*item)});
            } while (take(','));
            return take('}') ? std::optional(Value::map(std::move(entries))) : std::nullopt;
        }
        if (word("true")) return Value::boolean(true);
        if (word("false")) return Value::boolean(false);
        if (word("null")) return Value::text("");
        const std::size_t begin = m_at;
        while (m_at < m_text.size() && std::string_view("+-.eE0123456789").find(m_text[m_at]) != std::string_view::npos)
            ++m_at;
        std::uint64_t n = 0u;
        for (const char d : m_text.substr(begin, m_at - begin)) {
            if (d < '0' || d > '9' || n > UINT64_MAX / 100u) return Value::uint(0u);
            n = n * 10u + static_cast<std::uint64_t>(d - '0');
        }
        return m_at > begin ? std::optional(Value::uint(n)) : std::nullopt;
    }

    std::string_view m_text;
    std::size_t m_at = 0;
};

// CBOR as it is used here has no null: this value stands for it in toJson().
inline logos::sdk::cbor::Value jsonNull() { return logos::sdk::cbor::Value::nint(0u); }

// Maps with text keys, lists, texts, counts and booleans; bytes as hex. An empty text stays one.
inline std::string toJson(const logos::sdk::cbor::Value& v) {
    using logos::sdk::cbor::Kind;
    const auto quoted = [](std::string_view s) {
        std::string out = "\"";
        for (const char c : s) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20u) {
                constexpr std::string_view hex = "0123456789abcdef";
                out += std::string("\\u00") + hex[static_cast<unsigned char>(c) >> 4u] + hex[static_cast<unsigned char>(c) & 15u];
            } else {
                out += c;
            }
        }
        return out + "\"";
    };
    std::string out;
    if (v.is(Kind::Map)) {
        for (const auto& e : v.entries()) out += (out.empty() ? "" : ",") + quoted(e.key.text_view()) + ":" + toJson(e.value);
        return "{" + out + "}";
    }
    if (v.is(Kind::Array)) {
        for (const auto& item : v.items()) out += (out.empty() ? "" : ",") + toJson(item);
        return "[" + out + "]";
    }
    if (v.is(Kind::Text)) return quoted(v.text_view());
    if (v.is(Kind::Bytes)) return quoted(toHex({v.data().begin(), v.data().end()}));
    if (v.is(Kind::Bool)) return v.as_bool() ? "true" : "false";
    return v.is(Kind::Uint) ? std::to_string(v.arg()) : "null";
}

}  // namespace logos::launcher
