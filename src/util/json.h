// A small JSON reader/writer: enough for IQ sidecar files, the virtual tuner's
// band files and the command line's --json report.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace hdrx {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), b_(b) {}
    Json(int v) : type_(Type::Number), n_(v) {}
    Json(long v) : type_(Type::Number), n_((double)v) {}
    Json(long long v) : type_(Type::Number), n_((double)v) {}
    Json(unsigned v) : type_(Type::Number), n_(v) {}
    Json(unsigned long v) : type_(Type::Number), n_((double)v) {}
    Json(unsigned long long v) : type_(Type::Number), n_((double)v) {}
    Json(double v) : type_(Type::Number), n_(v) {}
    Json(float v) : type_(Type::Number), n_(v) {}
    Json(const char *s) : type_(Type::String), s_(s ? s : "") {}
    Json(const std::string &s) : type_(Type::String), s_(s) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_object() const { return type_ == Type::Object; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_number() const { return type_ == Type::Number; }
    bool is_string() const { return type_ == Type::String; }

    double num(double def = 0) const { return type_ == Type::Number ? n_ : (type_ == Type::Bool ? (b_ ? 1 : 0) : def); }
    bool boolean(bool def = false) const { return type_ == Type::Bool ? b_ : (type_ == Type::Number ? n_ != 0 : def); }
    const std::string &str() const { return s_; }
    std::string str_or(const std::string &def) const { return type_ == Type::String ? s_ : def; }

    // Object access
    Json &operator[](const std::string &key);
    const Json &at(const std::string &key) const;  // returns a null Json if missing
    bool has(const std::string &key) const;
    const std::map<std::string, Json> &items() const { return obj_; }

    // Array access
    void push(const Json &v) { if (type_ != Type::Array) { *this = array(); } arr_.push_back(v); }
    size_t size() const { return type_ == Type::Array ? arr_.size() : obj_.size(); }
    const Json &operator[](size_t i) const { return arr_[i]; }
    const std::vector<Json> &elements() const { return arr_; }

    std::string dump(int indent = -1) const;
    static Json parse(const std::string &text, std::string *error = nullptr);
    static Json parse_file(const std::string &path, std::string *error = nullptr);

private:
    void dump_to(std::string &out, int indent, int level) const;
    Type type_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> arr_;
    std::map<std::string, Json> obj_;
};

std::string json_escape(const std::string &s);

}  // namespace hdrx
