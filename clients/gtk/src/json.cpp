// SPDX-License-Identifier: GPL-3.0-or-later
#include "json.hpp"
#include <json-glib/json-glib.h>
#include <stdexcept>

namespace sds {

static Json from_node(JsonNode *n) {
    switch (n ? json_node_get_node_type(n) : JSON_NODE_NULL) {
    case JSON_NODE_OBJECT: {
        Json::Object o;
        JsonObject *obj = json_node_get_object(n);
        GList *names = json_object_get_members(obj);
        for (GList *i = names; i; i = i->next) {
            auto *name = static_cast<const char *>(i->data);
            o.emplace_back(name, from_node(json_object_get_member(obj, name)));
        }
        g_list_free(names);
        return Json::object(std::move(o));
    }
    case JSON_NODE_ARRAY: {
        Json::Array a;
        JsonArray *arr = json_node_get_array(n);
        for (guint i = 0; i < json_array_get_length(arr); i++) a.push_back(from_node(json_array_get_element(arr, i)));
        return a;
    }
    case JSON_NODE_VALUE: {
        GType t = json_node_get_value_type(n);
        if (t == G_TYPE_BOOLEAN) return json_node_get_boolean(n) != FALSE;
        if (t == G_TYPE_INT64) return int64_t{json_node_get_int(n)};
        if (t == G_TYPE_DOUBLE) return json_node_get_double(n);
        return json_node_get_string(n);
    }
    default: return nullptr;
    }
}

static JsonNode *to_node(const Json &j) {
    JsonNode *n = json_node_alloc();
    if (j.is_object()) {
        JsonObject *o = json_object_new();
        for (auto &[k, v] : j.obj()) json_object_set_member(o, k.c_str(), to_node(v));
        json_node_init_object(n, o);
        json_object_unref(o);
    } else if (j.is_array()) {
        JsonArray *a = json_array_new();
        for (auto &v : j.arr()) json_array_add_element(a, to_node(v));
        json_node_init_array(n, a);
        json_array_unref(a);
    } else if (j.is_string()) json_node_init_string(n, j.str().c_str());
    else if (j.is_bool()) json_node_init_boolean(n, j.b());
    else if (j.is_number()) {
        if (double d = j.num(); d == double(j.i64())) json_node_init_int(n, j.i64());
        else json_node_init_double(n, d);
    } else json_node_init_null(n);
    return n;
}

Json Json::array(const std::vector<std::string> &items) {
    Array a;
    for (auto &i : items) a.emplace_back(i);
    return a;
}

Json Json::parse(const std::string &text) {
    JsonParser *p = json_parser_new();
    GError *e = nullptr;
    if (!json_parser_load_from_data(p, text.data(), gssize(text.size()), &e)) {
        std::string m = e->message;
        g_error_free(e);
        g_object_unref(p);
        throw std::runtime_error(m);
    }
    Json j = from_node(json_parser_get_root(p));
    g_object_unref(p);
    return j;
}

const Json &Json::operator[](std::string_view key) const {
    static const Json none;
    if (auto *o = std::get_if<Object>(&v_))
        for (auto &m : *o)
            if (m.first == key) return m.second;
    return none;
}

std::string Json::str(std::string_view fallback) const {
    if (auto *s = std::get_if<std::string>(&v_)) return *s;
    if (auto *i = std::get_if<int64_t>(&v_)) return std::to_string(*i);
    if (auto *b = std::get_if<bool>(&v_)) return *b ? "true" : "false";
    if (auto *d = std::get_if<double>(&v_)) {
        char buf[G_ASCII_DTOSTR_BUF_SIZE];
        return g_ascii_dtostr(buf, sizeof buf, *d);
    }
    return std::string(fallback);
}

int64_t Json::i64(int64_t f) const {
    if (auto *i = std::get_if<int64_t>(&v_)) return *i;
    if (auto *d = std::get_if<double>(&v_)) return int64_t(*d);
    return f;
}
double Json::num(double f) const {
    if (auto *i = std::get_if<int64_t>(&v_)) return double(*i);
    if (auto *d = std::get_if<double>(&v_)) return *d;
    return f;
}
bool Json::b(bool f) const {
    auto *b = std::get_if<bool>(&v_);
    return b ? *b : f;
}
const Json::Array &Json::arr() const & {
    static const Array none;
    auto *a = std::get_if<Array>(&v_);
    return a ? *a : none;
}
const Json::Object &Json::obj() const {
    static const Object none;
    auto *o = std::get_if<Object>(&v_);
    return o ? *o : none;
}
std::vector<std::string> Json::strings() const {
    std::vector<std::string> r;
    for (auto &i : arr()) r.push_back(i.str());
    return r;
}

Json &Json::set(const std::string &key, Json value) {
    if (!is_object()) v_ = Object{};
    auto &o = std::get<Object>(v_);
    for (auto &m : o)
        if (m.first == key) { m.second = std::move(value); return *this; }
    o.emplace_back(key, std::move(value));
    return *this;
}
void Json::erase(std::string_view key) {
    if (auto *o = std::get_if<Object>(&v_)) std::erase_if(*o, [&](auto &m) { return m.first == key; });
}
void Json::push(Json value) {
    if (!is_array()) v_ = Array{};
    std::get<Array>(v_).push_back(std::move(value));
}

std::string Json::dump(bool pretty) const {
    JsonNode *n = to_node(*this);
    char *s = json_to_string(n, pretty);
    std::string r = s;
    g_free(s);
    json_node_unref(n);
    return r;
}

} // namespace sds
