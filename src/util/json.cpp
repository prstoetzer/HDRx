#include "util/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace hdrx {

Json &Json::operator[](const std::string &key)
{
    if (type_ != Type::Object) *this = object();
    return obj_[key];
}

const Json &Json::at(const std::string &key) const
{
    static const Json null_json;
    if (type_ != Type::Object) return null_json;
    auto it = obj_.find(key);
    return it == obj_.end() ? null_json : it->second;
}

bool Json::has(const std::string &key) const
{
    return type_ == Type::Object && obj_.count(key) != 0;
}

std::string json_escape(const std::string &s)
{
    std::string out;
    out.reserve(s.size() + 2);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += (char)c;
            }
        }
    }
    return out;
}

void Json::dump_to(std::string &out, int indent, int level) const
{
    auto nl = [&](int lv) {
        if (indent >= 0) {
            out += '\n';
            out.append((size_t)(indent * lv), ' ');
        }
    };
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += b_ ? "true" : "false"; break;
    case Type::Number: {
        if (!std::isfinite(n_)) { out += "null"; break; }
        char buf[40];
        if (n_ == std::floor(n_) && std::fabs(n_) < 1e15)
            snprintf(buf, sizeof buf, "%.0f", n_);
        else
            snprintf(buf, sizeof buf, "%.10g", n_);
        out += buf;
        break;
    }
    case Type::String: out += '"'; out += json_escape(s_); out += '"'; break;
    case Type::Array: {
        out += '[';
        for (size_t i = 0; i < arr_.size(); i++) {
            if (i) out += ',';
            nl(level + 1);
            arr_[i].dump_to(out, indent, level + 1);
        }
        if (!arr_.empty()) nl(level);
        out += ']';
        break;
    }
    case Type::Object: {
        out += '{';
        bool first = true;
        for (auto &kv : obj_) {
            if (!first) out += ',';
            first = false;
            nl(level + 1);
            out += '"';
            out += json_escape(kv.first);
            out += indent >= 0 ? "\": " : "\":";
            kv.second.dump_to(out, indent, level + 1);
        }
        if (!obj_.empty()) nl(level);
        out += '}';
        break;
    }
    }
}

std::string Json::dump(int indent) const
{
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

namespace {

struct Parser {
    const std::string &s;
    size_t i = 0;
    std::string err;

    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) i++; }
    bool fail(const char *m) { if (err.empty()) err = std::string(m) + " at offset " + std::to_string(i); return false; }

    static void put_utf8(std::string &out, unsigned cp)
    {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    }

    bool string(std::string &out)
    {
        if (s[i] != '"') return fail("expected string");
        i++;
        while (i < s.size() && s[i] != '"') {
            char c = s[i++];
            if (c == '\\') {
                if (i >= s.size()) return fail("bad escape");
                char e = s[i++];
                switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (i + 4 > s.size()) return fail("bad \\u");
                    unsigned cp = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        unsigned lo = (unsigned)strtoul(s.substr(i + 2, 4).c_str(), nullptr, 16);
                        i += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    put_utf8(out, cp);
                    break;
                }
                default: out += e;
                }
            } else {
                out += c;
            }
        }
        if (i >= s.size()) return fail("unterminated string");
        i++;
        return true;
    }

    bool value(Json &v, int depth)
    {
        if (depth > 64) return fail("too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            i++;
            v = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') { i++; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!string(key)) return false;
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                i++;
                Json item;
                if (!value(item, depth + 1)) return false;
                v[key] = item;
                ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == '}') { i++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            i++;
            v = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') { i++; return true; }
            for (;;) {
                Json item;
                if (!value(item, depth + 1)) return false;
                v.push(item);
                ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == ']') { i++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            std::string str;
            if (!string(str)) return false;
            v = Json(str);
            return true;
        }
        if (s.compare(i, 4, "true") == 0) { i += 4; v = Json(true); return true; }
        if (s.compare(i, 5, "false") == 0) { i += 5; v = Json(false); return true; }
        if (s.compare(i, 4, "null") == 0) { i += 4; v = Json(); return true; }
        const char *start = s.c_str() + i;
        char *end = nullptr;
        double d = strtod(start, &end);
        if (end == start) return fail("unexpected character");
        i += (size_t)(end - start);
        v = Json(d);
        return true;
    }
};

}  // namespace

Json Json::parse(const std::string &text, std::string *error)
{
    Parser p{text};
    Json v;
    if (!p.value(v, 0)) {
        if (error) *error = p.err;
        return Json();
    }
    if (error) error->clear();
    return v;
}

Json Json::parse_file(const std::string &path, std::string *error)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return Json();
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return parse(ss.str(), error);
}

}  // namespace hdrx
