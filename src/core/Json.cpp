#include "Json.h"
#include "Unicode.h"
#include <charconv>
#include <cmath>

namespace {

constexpr unsigned maxDepth = 128;

struct Parser {
    std::string_view s;
    size_t pos = 0;

    [[noreturn]] void fail() const {
        throw std::invalid_argument("Invalid JSON at byte " + std::to_string(pos));
    }

    void space() {
        while (pos < s.size() && std::string_view(" \n\t\r").contains(s[pos]))
            ++pos;
    }

    bool take(char c) {
        if (pos == s.size() || s[pos] != c)
            return false;
        ++pos;
        return true;
    }

    void expect(char c) {
        if (!take(c))
            fail();
    }

    char32_t hex() {
        if (s.size() - pos < 4)
            fail();
        unsigned n;
        auto p = s.data() + pos;
        auto [end, ec] = std::from_chars(p, p + 4, n, 16);
        if (ec != std::errc{} || end != p + 4)
            fail();
        pos += 4;
        return n;
    }

    std::string string() {
        expect('"');
        std::string out;
        while (pos < s.size()) {
            if (take('"'))
                return out;
            if (!take('\\')) {
                if (static_cast<unsigned char>(s[pos]) < 32)
                    fail();
                auto start = pos;
                unicode::next(s, pos);
                out.append(s.substr(start, pos - start));
                continue;
            }
            if (take('u')) {
                auto c = hex();
                if (c >= 0xd800 && c <= 0xdbff) {
                    expect('\\');
                    expect('u');
                    c = unicode::pair(c, hex());
                }
                unicode::append(out, c);
            } else {
                if (pos == s.size())
                    fail();
                auto i = std::string_view("\"\\/bfnrt").find(s[pos++]);
                if (i == std::string_view::npos)
                    fail();
                out += "\"\\/\b\f\n\r\t"[i];
            }
        }
        fail();
    }

    void digits() {
        auto start = pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9')
            ++pos;
        if (pos == start)
            fail();
    }

    Json number() {
        auto first = s.data() + pos;
        bool negative = take('-');
        if (!take('0'))
            digits();
        bool real = take('.');
        if (real)
            digits();
        if (take('e') || take('E')) {
            real = true;
            if (!take('+'))
                take('-');
            digits();
        }
        auto convert = [&](auto n) -> Json {
            auto last = s.data() + pos;
            auto [end, ec] = std::from_chars(first, last, n);
            if (ec != std::errc{} || end != last)
                fail();
            return n;
        };
        if (real)
            return convert(0.0);
        return negative ? convert(int64_t{}) : convert(uint64_t{});
    }

    Json read(unsigned depth = 0) {
        space();
        if (pos == s.size())
            fail();
        if (s[pos] == '[' || s[pos] == '{') {
            if (depth >= maxDepth)
                fail();
            bool object = s[pos++] == '{';
            char close = object ? '}' : ']';
            Json out = object ? Json::object() : Json::array();
            space();
            if (!take(close)) {
                do {
                    if (object) {
                        space();
                        auto key = string();
                        space();
                        expect(':');
                        out[key] = read(depth + 1);
                    } else
                        out.push_back(read(depth + 1));
                    space();
                } while (take(','));
                expect(close);
            }
            return out;
        }
        if (s[pos] == '"')
            return string();
        for (std::string_view word : {"null", "true", "false"}) {
            if (s.substr(pos).starts_with(word)) {
                pos += word.size();
                return word == "null" ? Json(nullptr) : Json(word == "true");
            }
        }
        return number();
    }
};

struct Writer {
    std::string out;
    int indent;
    bool replaceInvalid;

    void newline(unsigned depth) {
        if (indent >= 0) {
            out += '\n';
            out.append(size_t(indent) * depth, ' ');
        }
    }

    void quote(std::string_view s) {
        constexpr char hex[] = "0123456789abcdef";
        out += '"';
        for (size_t i = 0; i < s.size();) {
            unsigned char c = s[i];
            if (c >= 128) {
                auto start = i;
                try {
                    unicode::next(s, i);
                    out.append(s.substr(start, i - start));
                } catch (const std::invalid_argument &) {
                    if (!replaceInvalid)
                        throw;
                    unicode::append(out, 0xfffd);
                    ++i;
                }
                continue;
            }
            ++i;
            if (auto k = std::string_view("\"\\\b\f\n\r\t").find(c); k != std::string_view::npos) {
                out += '\\';
                out += "\"\\bfnrt"[k];
            } else if (c < 32) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else
                out += char(c);
        }
        out += '"';
    }

    void write(const Json &j, unsigned depth = 0) {
        if (j.is_null())
            out += "null";
        else if (j.is_boolean())
            out += j.get<bool>() ? "true" : "false";
        else if (j.is_string())
            quote(j.get<std::string>());
        else if (j.is_number_unsigned())
            out += std::to_string(j.get<uint64_t>());
        else if (j.is_number_integer())
            out += std::to_string(j.get<int64_t>());
        else if (j.is_number_float()) {
            auto n = j.get<double>();
            if (!std::isfinite(n)) {
                out += "null";
                return;
            }
            char buf[64];
            auto [end, ec] = std::to_chars(buf, buf + sizeof buf, n, std::chars_format::general);
            if (ec != std::errc{})
                throw std::invalid_argument("Cannot encode JSON number");
            out.append(buf, end);
            if (std::string_view(buf, end).find_first_of(".eE") == std::string_view::npos)
                out += ".0";
        } else {
            if (depth >= maxDepth)
                throw std::invalid_argument("JSON nesting too deep");
            bool first = true;
            auto separator = [&] {
                if (!first)
                    out += ',';
                first = false;
                newline(depth + 1);
            };
            out += j.is_object() ? '{' : '[';
            if (j.is_object()) {
                for (auto &[key, val] : j.items()) {
                    separator();
                    quote(key);
                    out += indent < 0 ? ":" : ": ";
                    write(val, depth + 1);
                }
            } else {
                for (auto &val : j) {
                    separator();
                    write(val, depth + 1);
                }
            }
            if (!first)
                newline(depth);
            out += j.is_object() ? '}' : ']';
        }
    }
};
} // namespace

Json Json::parse(std::string_view input) {
    Parser parser{input};
    if (input.starts_with("\xef\xbb\xbf"))
        parser.pos = 3;
    auto result = parser.read();
    parser.space();
    if (parser.pos != input.size())
        parser.fail();
    return result;
}

Json Json::tryParse(std::string_view input) {
    try {
        return parse(input);
    } catch (const std::invalid_argument &) {
        return nullptr;
    }
}

std::string Json::dump(int indent, bool replaceInvalid) const {
    Writer writer{{}, indent, replaceInvalid};
    writer.write(*this);
    return std::move(writer.out);
}

const Json &Json::at(const std::string &key) const {
    auto it = items().find(key);
    if (it == items().end())
        throw std::invalid_argument("Missing JSON field " + key);
    return it->second;
}
