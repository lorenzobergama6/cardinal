#include "Json.h"
#include "Unicode.h"
#include <limits>
#include <stdexcept>

#define CHECK(test)                                                                                          \
    do {                                                                                                     \
        if (!(test))                                                                                         \
            throw std::runtime_error(#test);                                                                 \
    } while (false)

static void reject(std::string_view text) {
    try {
        Json::parse(text);
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error("Expected invalid JSON");
}

int main() {
    using namespace std::string_literals;
    const auto doc = Json::parse(R"({"a":[{},[],null,true,false,-17,0.5,2e+2],"b":"\u00e9\ud83d\ude00"})");
    CHECK(doc.at("b").get<std::string>() == "é😀");
    CHECK(doc.at("a")[7].get<double>() == 200);
    CHECK(Json::parse(doc.dump()) == doc);
    CHECK(Json::parse(doc.dump(2)) == doc);
    CHECK(Json::parse("\xef\xbb\xbf [ ]") == Json::array());
    CHECK(Json::parse(R"({"k":0,"k":1})").at("k") == 1);
    const auto escaped = R"("\/\b\f\n\r\t\\\"\u0000")";
    CHECK(Json::parse(escaped) == "/\b\f\n\r\t\\\"\0"s);
    CHECK(Json::parse("-9223372036854775808").get<int64_t>() == INT64_MIN);
    CHECK(Json::parse("18446744073709551615").get<uint64_t>() == UINT64_MAX);
    CHECK(Json::parse("9223372036854775807").get<int64_t>() == INT64_MAX);
    for (double n :
         {1.0, -0.5, 1e-40, std::numeric_limits<double>::max(), std::numeric_limits<double>::denorm_min()})
        CHECK(Json::parse(Json(n).dump()).get<double>() == n);
    for (auto s : {"",
                   " ",
                   "[]x",
                   "[1,]",
                   "[,]",
                   "{1:2}",
                   "{\"a\":}",
                   "{\"a\":0,}",
                   "tru",
                   "00",
                   "-01",
                   "1.",
                   ".2",
                   "1e",
                   "1e+-1",
                   "1e400",
                   "+1",
                   "NaN",
                   "Infinity",
                   "18446744073709551616",
                   "-9223372036854775809",
                   "\"\n\"",
                   "\"abc",
                   R"("\x")",
                   R"("\u123")",
                   R"("\uD800")",
                   R"("\udfff")",
                   R"("\ud800\u1234")"})
        reject(s);
    for (auto bytes : {"\x80", "\xc0\x80", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf0\x90"}) {
        reject("\""s + bytes + "\"");
        CHECK(Json::parse(Json(bytes).dump(-1, true)).is_string());
    }
    auto nested = std::string(128, '[') + std::string(128, ']');
    CHECK(Json::parse(nested).dump() == nested);
    reject("[" + nested + "]");
    for (char32_t c = 0; c <= 0x10ffff; ++c) {
        if (!unicode::scalar(c))
            continue;
        std::string text;
        unicode::append(text, c);
        size_t pos = 0;
        CHECK(unicode::next(text, pos) == c && pos == text.size());
    }
}
