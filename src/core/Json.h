#pragma once
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// Cardinal's JSON values. Object keys are ordered for deterministic output and comparisons.
class Json {
  public:
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json(std::nullptr_t = nullptr) : data(nullptr) {}

    Json(bool b) : data(b) {}

    template <std::signed_integral T> Json(T n) : data(int64_t(n)) {}

    template <std::unsigned_integral T> Json(T n) : data(uint64_t(n)) {
        if (std::in_range<int64_t>(n))
            data = int64_t(n);
    }

    Json(double n) : data(n) {}

    Json(const char *s) : data(std::string(s)) {}

    Json(std::string s) : data(std::move(s)) {}

    Json(std::string_view s) : data(std::string(s)) {}

    Json(Array a) : data(std::move(a)) {}

    Json(std::initializer_list<Object::value_type> fields) : data(Object(fields)) {}

    static Json object() { return Json(Object{}); }

    static Json array(Array a = {}) { return Json(std::move(a)); }

    static Json parse(std::string_view);
    static Json tryParse(std::string_view);
    std::string dump(int indent = -1, bool replaceInvalid = false) const;

    bool operator==(const Json &) const = default;

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }

    bool is_string() const { return std::holds_alternative<std::string>(data); }

    bool is_boolean() const { return std::holds_alternative<bool>(data); }

    bool is_number_integer() const { return std::holds_alternative<int64_t>(data) || is_number_unsigned(); }

    bool is_number_unsigned() const { return std::holds_alternative<uint64_t>(data); }

    bool is_number_float() const { return std::holds_alternative<double>(data); }

    bool is_object() const { return std::holds_alternative<Object>(data); }

    bool is_array() const { return std::holds_alternative<Array>(data); }

    template <class T> const T &get() const {
        if (auto *p = std::get_if<T>(&data))
            return *p;
        throw std::invalid_argument("Unexpected JSON value type");
    }

    const Object &items() const { return get<Object>(); }

    bool contains(const std::string &key) const { return is_object() && items().contains(key); }

    const Json &at(const std::string &key) const;

    Json &operator[](const std::string &key) { return edit<Object>()[key]; }

    const Json &operator[](size_t i) const { return get<Array>().at(i); }

    std::string value(const std::string &key, const char *fallback) const {
        return value(key, std::string(fallback));
    }

    template <class T> T value(const std::string &key, T fallback) const {
        auto it = items().find(key);
        if (it == items().end())
            return fallback;
        const auto &v = it->second;
        if constexpr (std::same_as<T, Json>)
            return v;
        else if constexpr (std::signed_integral<T>) {
            auto n = v.get<int64_t>();
            if (!std::in_range<T>(n))
                throw std::invalid_argument("Integer out of range");
            return T(n);
        } else
            return v.get<T>();
    }

    size_t size() const { return get<Array>().size(); }

    bool empty() const { return get<Array>().empty(); }

    void push_back(Json v) { edit<Array>().push_back(std::move(v)); }

    auto begin() const { return get<Array>().begin(); }

    auto end() const { return get<Array>().end(); }

    Array &elements() { return edit<Array>(); }

  private:
    explicit Json(Object obj) : data(std::move(obj)) {}

    std::variant<std::nullptr_t, bool, int64_t, uint64_t, double, Array, Object, std::string> data;

    template <class T> T &edit() {
        if (auto *p = std::get_if<T>(&data))
            return *p;
        throw std::invalid_argument("Unexpected JSON container type");
    }
};
