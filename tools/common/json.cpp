#include "json.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "toolkit.h"

namespace tk {

bool Json::has(std::string_view k) const { return find(k) != nullptr; }

const Json* Json::find(std::string_view k) const {
    if (type != Obj) return nullptr;
    for (auto& kv : o)
        if (kv.first == k) return &kv.second;
    return nullptr;
}

Json* Json::find(std::string_view k) {
    if (type != Obj) return nullptr;
    for (auto& kv : o)
        if (kv.first == k) return &kv.second;
    return nullptr;
}

const Json& Json::operator[](std::string_view k) const {
    static const Json none;
    const Json* j = find(k);
    return j ? *j : none;
}

Json& Json::operator[](std::string_view k) {
    if (type != Obj) { *this = object(); }
    if (Json* j = find(k)) return *j;
    o.emplace_back(std::string(k), Json());
    return o.back().second;
}

bool Json::truthy() const {
    switch (type) {
    case Null: return false;
    case Bool: return b;
    case Num: return n != 0;
    case Str: return !s.empty();
    case Arr: return !a.empty();
    case Obj: return !o.empty();
    }
    return false;
}

namespace {

struct Parser {
    std::string_view t;
    size_t i = 0;
    void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i; }
    [[noreturn]] void bad(const char* what) { fail("JSON: %s at byte %zu", what, i); }
    void expect(char c) {
        ws();
        if (i >= t.size() || t[i] != c) bad("unexpected character");
        ++i;
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 63)); out += (char)(0x80 | (cp & 63)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 63)); out += (char)(0x80 | ((cp >> 6) & 63)); out += (char)(0x80 | (cp & 63)); }
    }
    unsigned hex4() {
        if (i + 4 > t.size()) bad("short \\u escape");
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = t[i++];
            v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : (bad("bad hex"), 0));
        }
        return v;
    }
    std::string string() {
        expect('"');
        std::string out;
        while (true) {
            if (i >= t.size()) bad("unterminated string");
            char c = t[i++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            char e = t[i++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp = hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                    i += 2;
                    unsigned lo = hex4();
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(out, cp);
                break;
            }
            default: bad("bad escape");
            }
        }
        return out;
    }
    Json value() {
        ws();
        if (i >= t.size()) bad("unexpected end");
        char c = t[i];
        if (c == '{') {
            ++i;
            Json j = Json::object();
            ws();
            if (i < t.size() && t[i] == '}') { ++i; return j; }
            while (true) {
                ws();
                std::string k = string();
                expect(':');
                j.o.emplace_back(std::move(k), value());
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                expect('}');
                return j;
            }
        }
        if (c == '[') {
            ++i;
            Json j = Json::array();
            ws();
            if (i < t.size() && t[i] == ']') { ++i; return j; }
            while (true) {
                j.a.push_back(value());
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                expect(']');
                return j;
            }
        }
        if (c == '"') return Json(string());
        if (t.substr(i, 4) == "true") { i += 4; return Json(true); }
        if (t.substr(i, 5) == "false") { i += 5; return Json(false); }
        if (t.substr(i, 4) == "null") { i += 4; return Json(); }
        if (t.substr(i, 3) == "NaN") { i += 3; return Json(std::nan("")); }
        size_t s = i;
        if (t[i] == '-') ++i;
        bool isInt = true;
        while (i < t.size() && ((t[i] >= '0' && t[i] <= '9') || t[i] == '.' || t[i] == 'e' || t[i] == 'E' || t[i] == '+' || t[i] == '-')) {
            if (t[i] == '.' || t[i] == 'e' || t[i] == 'E') isInt = false;
            ++i;
        }
        if (s == i) bad("unexpected character");
        Json j(toDouble(t.substr(s, i - s)));
        j.isInt = isInt;
        return j;
    }
};

}  // namespace

// Python's repr() of a float: the shortest digits that read back exactly, fixed notation for exponents -4..15.
std::string pyFloat(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "Infinity" : "-Infinity";
    if (v == 0) return std::signbit(v) ? "-0.0" : "0.0";
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);
    std::string s(buf, r.ptr), sign, digits;
    size_t i = 0;
    if (s[0] == '-') sign = "-", i = 1;
    size_t e = s.find('e');
    for (size_t k = i; k < e; ++k)
        if (s[k] != '.') digits += s[k];
    const int X = std::atoi(s.c_str() + e + 1);
    std::string out = sign;
    if (X >= -4 && X < 16) {
        if (X >= 0) {
            std::string ip = digits.substr(0, std::min<size_t>(digits.size(), X + 1));
            while ((int)ip.size() < X + 1) ip += '0';
            std::string fp = digits.size() > (size_t)X + 1 ? digits.substr(X + 1) : "0";
            out += ip + "." + fp;
        } else {
            out += "0." + std::string(-X - 1, '0') + digits;
        }
    } else {
        out += digits.substr(0, 1);
        if (digits.size() > 1) out += "." + digits.substr(1);
        char eb[16];
        std::snprintf(eb, sizeof eb, "e%c%02d", X < 0 ? '-' : '+', std::abs(X));
        out += eb;
    }
    return out;
}

// Python's round(x, n): the correctly rounded decimal, read back.
double pyRound(double x, int n) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", n, x);
    return std::strtod(buf, nullptr);
}

namespace {

void writeNum(std::string& out, const Json& j) {
    if (j.isInt && std::fabs(j.n) < 9.007199254740992e15) {
        out += std::to_string((long long)j.n);
        return;
    }
    out += pyFloat(j.n);
}

void writeStr(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                out += b;
            } else {
                out += (char)c;
            }
        }
    }
    out += '"';
}

void dumpTo(std::string& out, const Json& j, int indent, int depth) {
    auto nl = [&](int d) {
        if (indent < 0) return;
        out += '\n';
        out.append((size_t)indent * d, ' ');
    };
    switch (j.type) {
    case Json::Null: out += "null"; break;
    case Json::Bool: out += j.b ? "true" : "false"; break;
    case Json::Num: writeNum(out, j); break;
    case Json::Str: writeStr(out, j.s); break;
    case Json::Arr:
        if (j.a.empty()) { out += "[]"; break; }
        out += '[';
        for (size_t k = 0; k < j.a.size(); ++k) {
            if (k) out += indent < 0 ? "," : ",";
            nl(depth + 1);
            dumpTo(out, j.a[k], indent, depth + 1);
        }
        nl(depth);
        out += ']';
        break;
    case Json::Obj:
        if (j.o.empty()) { out += "{}"; break; }
        out += '{';
        for (size_t k = 0; k < j.o.size(); ++k) {
            if (k) out += ",";
            nl(depth + 1);
            writeStr(out, j.o[k].first);
            out += indent < 0 ? ":" : ": ";
            dumpTo(out, j.o[k].second, indent, depth + 1);
        }
        nl(depth);
        out += '}';
        break;
    }
}

}  // namespace

Json Json::parse(std::string_view text) {
    Parser p{text};
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) p.i = 3;
    Json j = p.value();
    return j;
}

std::string Json::dump(int indent) const {
    std::string out;
    dumpTo(out, *this, indent, 0);
    return out;
}

Json loadJson(const std::string& path) { return Json::parse(readText(path)); }

}  // namespace tk
