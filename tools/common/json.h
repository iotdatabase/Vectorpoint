// A small JSON value for the asset tools: parses files (object keys keep their order, like Python's json) and writes
// them back out (numbers in the shortest form that reads back exactly, like Python's repr).
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tk {

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Null;
    bool b = false;
    double n = 0;
    bool isInt = false;  // written without a fraction (Python int)
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : type(Bool), b(v) {}
    Json(int v) : type(Num), n(v), isInt(true) {}
    Json(long long v) : type(Num), n((double)v), isInt(true) {}
    Json(size_t v) : type(Num), n((double)v), isInt(true) {}
    Json(unsigned v) : type(Num), n(v), isInt(true) {}
    Json(double v) : type(Num), n(v) {}
    Json(float v) : type(Num), n(v) {}
    Json(const char* v) : type(Str), s(v) {}
    Json(std::string v) : type(Str), s(std::move(v)) {}
    static Json array() { Json j; j.type = Arr; return j; }
    static Json object() { Json j; j.type = Obj; return j; }

    bool isNull() const { return type == Null; }
    bool has(std::string_view k) const;
    const Json* find(std::string_view k) const;
    Json* find(std::string_view k);
    const Json& operator[](std::string_view k) const;  // a null value when missing
    Json& operator[](std::string_view k);              // adds the key (makes this an object)
    const Json& operator[](size_t i) const { return a[i]; }
    Json& push(Json v) { type = Arr; a.push_back(std::move(v)); return a.back(); }
    size_t size() const { return type == Arr ? a.size() : type == Obj ? o.size() : 0; }

    double num(double fallback = 0) const { return type == Num ? n : type == Bool ? (b ? 1 : 0) : fallback; }
    long long integer(long long fallback = 0) const { return type == Num ? (long long)n : fallback; }
    const std::string& str() const { return s; }
    bool truthy() const;  // Python truthiness

    static Json parse(std::string_view text);  // fails (exits) on a syntax error
    std::string dump(int indent = -1) const;   // -1: compact like json.dumps(separators=(',', ':'))
};

Json loadJson(const std::string& path);
std::string pyFloat(double v);   // Python's repr() of a float
double pyRound(double x, int n); // Python's round(x, n)

}  // namespace tk
