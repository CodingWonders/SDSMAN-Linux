// SPDX-License-Identifier: GPL-3.0-or-later
// A small JSON value. The API models are used as they come: a member that is not there reads as
// null, so a field or enum value added on the server does not break the client.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace sds {

class Json {
public:
    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : v_(v) {}
    Json(int v) : v_(int64_t{v}) {}
    Json(int64_t v) : v_(v) {}
    Json(double v) : v_(v) {}
    Json(std::string v) : v_(std::move(v)) {}
    Json(const char *v) : v_(std::string(v)) {}
    Json(Array v) : v_(std::move(v)) {}
    static Json object(Object o = {}) { Json j; j.v_ = std::move(o); return j; }
    static Json array(const std::vector<std::string> &items);
    static Json parse(const std::string &text); // throws std::runtime_error

    bool null() const { return std::holds_alternative<std::monostate>(v_); }
    bool is_string() const { return std::holds_alternative<std::string>(v_); }
    bool is_bool() const { return std::holds_alternative<bool>(v_); }
    bool is_object() const { return std::holds_alternative<Object>(v_); }
    bool is_array() const { return std::holds_alternative<Array>(v_); }
    bool is_number() const { return std::holds_alternative<int64_t>(v_) || std::holds_alternative<double>(v_); }

    const Json &operator[](std::string_view key) const;
    std::string str(std::string_view fallback = "") const; // numbers and booleans as text
    int64_t i64(int64_t fallback = 0) const;
    double num(double fallback = 0) const;
    bool b(bool fallback = false) const;
    const Array &arr() const &;
    Array arr() && { return std::as_const(*this).arr(); } // of a temporary: a copy that lives on
    const Object &obj() const;
    std::vector<std::string> strings() const;

    Json &set(const std::string &key, Json value); // turns null into an object
    void erase(std::string_view key);
    void push(Json value);

    std::string dump(bool pretty = false) const;
    bool operator==(const Json &) const = default;

private:
    std::variant<std::monostate, bool, int64_t, double, std::string, Array, Object> v_;
};

// The value, or null when the text is empty: "leave it to the server".
inline Json or_null(const std::string &s) { return s.empty() ? Json() : Json(s); }

} // namespace sds
