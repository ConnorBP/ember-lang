// json_lite: a small test-only JSON reader (objects, arrays, strings, doubles, true/false/null). Not for production use:
// no \u escapes beyond ASCII, no error recovery beyond a flag. Numbers are doubles (integers up to 2^53 are exact).
#pragma once
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jl {

struct Value {
  enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Value> a;
  std::map<std::string, Value> o;
  const Value& at(const std::string& k) const {
    static const Value none;
    auto it = o.find(k);
    return it == o.end() ? none : it->second;
  }
  const Value& at(size_t i) const {
    static const Value none;
    return i < a.size() ? a[i] : none;
  }
  bool has(const std::string& k) const { return o.count(k) != 0; }
  size_t size() const { return kind == Arr ? a.size() : o.size(); }
  int i() const { return (int)n; }
};

class Parser {
 public:
  explicit Parser(const std::string& t) : t_(t) {}
  bool parse(Value& v) {
    ws();
    if (!value(v)) return false;
    ws();
    return ok_ && p_ == t_.size();
  }

 private:
  const std::string& t_;
  size_t p_ = 0;
  bool ok_ = true;
  void ws() { while (p_ < t_.size() && (t_[p_] == ' ' || t_[p_] == '\n' || t_[p_] == '\t' || t_[p_] == '\r')) ++p_; }
  bool lit(const char* w) {
    size_t n = 0;
    while (w[n]) ++n;
    if (t_.compare(p_, n, w) != 0) return ok_ = false;
    p_ += n;
    return true;
  }
  bool str(std::string& out) {
    if (p_ >= t_.size() || t_[p_] != '"') return ok_ = false;
    ++p_;
    while (p_ < t_.size() && t_[p_] != '"') {
      char c = t_[p_++];
      if (c == '\\' && p_ < t_.size()) {
        char e = t_[p_++];
        switch (e) {
          case 'n': c = '\n'; break;
          case 't': c = '\t'; break;
          case 'r': c = '\r'; break;
          case 'u': c = (char)std::strtol(t_.substr(p_, 4).c_str(), nullptr, 16); p_ += 4; break;
          default: c = e;
        }
      }
      out += c;
    }
    if (p_ >= t_.size()) return ok_ = false;
    ++p_;
    return true;
  }
  bool value(Value& v) {
    if (p_ >= t_.size()) return ok_ = false;
    char c = t_[p_];
    if (c == '{') {
      v.kind = Value::Obj;
      ++p_; ws();
      if (p_ < t_.size() && t_[p_] == '}') { ++p_; return true; }
      for (;;) {
        ws();
        std::string k;
        if (!str(k)) return false;
        ws();
        if (p_ >= t_.size() || t_[p_++] != ':') return ok_ = false;
        ws();
        if (!value(v.o[k])) return false;
        ws();
        if (p_ >= t_.size()) return ok_ = false;
        if (t_[p_] == ',') { ++p_; continue; }
        if (t_[p_] == '}') { ++p_; return true; }
        return ok_ = false;
      }
    }
    if (c == '[') {
      v.kind = Value::Arr;
      ++p_; ws();
      if (p_ < t_.size() && t_[p_] == ']') { ++p_; return true; }
      for (;;) {
        ws();
        v.a.emplace_back();
        if (!value(v.a.back())) return false;
        ws();
        if (p_ >= t_.size()) return ok_ = false;
        if (t_[p_] == ',') { ++p_; continue; }
        if (t_[p_] == ']') { ++p_; return true; }
        return ok_ = false;
      }
    }
    if (c == '"') { v.kind = Value::Str; return str(v.s); }
    if (c == 't') { v.kind = Value::Bool; v.b = true; return lit("true"); }
    if (c == 'f') { v.kind = Value::Bool; v.b = false; return lit("false"); }
    if (c == 'n') { v.kind = Value::Null; return lit("null"); }
    char* end = nullptr;
    v.n = std::strtod(t_.c_str() + p_, &end);
    if (end == t_.c_str() + p_) return ok_ = false;
    v.kind = Value::Num;
    p_ = (size_t)(end - t_.c_str());
    return true;
  }
};

inline bool parse(const std::string& text, Value& out) { return Parser(text).parse(out); }

}  // namespace jl
