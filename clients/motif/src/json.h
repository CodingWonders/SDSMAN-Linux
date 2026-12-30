// Small JSON value. Objects keep their order, so details show as the server sent them.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

class Json {
public:
    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : v_(v) {}
    Json(int v) : v_(int64_t(v)) {}
    Json(int64_t v) : v_(v) {}
    Json(double v) : v_(v) {}
    Json(const char *v) : v_(std::string(v)) {}
    Json(std::string v) : v_(std::move(v)) {}
    Json(Array v) : v_(std::move(v)) {}
    Json(const std::vector<std::string> &v) { Array a(v.begin(), v.end()); v_ = std::move(a); }
    static Json object(Object members = {}) { Json j; j.v_ = std::move(members); return j; }
    static Json array() { return Json(Array{}); }
    static Json parse(const std::string &text); // throws std::runtime_error
    // Null for empty text: the server treats null as "not given".
    static Json orNull(const std::string &text) { return text.empty() ? Json() : Json(text); }

    bool isNull() const { return std::holds_alternative<std::monostate>(v_); }
    bool isBool() const { return std::holds_alternative<bool>(v_); }
    bool isInt() const { return std::holds_alternative<int64_t>(v_); }
    bool isString() const { return std::holds_alternative<std::string>(v_); }
    bool isArray() const { return std::holds_alternative<Array>(v_); }
    bool isObject() const { return std::holds_alternative<Object>(v_); }

    const Array &items() const;
    const Object &members() const;
    size_t size() const { return isArray() ? items().size() : members().size(); }
    void push(Json v) { if (!isArray()) v_ = Array{}; std::get<Array>(v_).push_back(std::move(v)); }

    const Json &operator[](const std::string &name) const; // null when missing
    Json &set(const std::string &name, Json value);
    void remove(const std::string &name);
    bool has(const std::string &name) const { return !(*this)[name].isNull(); }

    std::string str(const std::string &name) const { return (*this)[name].text(); }
    int64_t num(const std::string &name, int64_t fallback = 0) const { return (*this)[name].integer(fallback); }
    bool flag(const std::string &name, bool fallback = false) const { const Json &j = (*this)[name]; return j.isBool() ? std::get<bool>(j.v_) : fallback; }
    std::vector<std::string> strings(const std::string &name) const;

    std::string text() const;                   // plain text of a scalar, "" for null
    int64_t integer(int64_t fallback = 0) const;
    std::string dump(int indent = -1) const;    // indent < 0: compact
    bool operator==(const Json &o) const { return v_ == o.v_; }

private:
    void write(std::string &out, int indent, int level) const;
    std::variant<std::monostate, bool, int64_t, double, std::string, Array, Object> v_;
};
