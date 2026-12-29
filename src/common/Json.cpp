#include "common/Json.h"

#include <windows.h>

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <sstream>

namespace mf::json {
namespace {

constexpr size_t kMaxDepth = 64;

struct Parser {
  const char* p;
  const char* end;
  int line = 1;
  int col = 1;
  std::string err;

  bool Fail(const char* msg) {
    if (err.empty()) {
      char buf[128]{};
      _snprintf_s(buf, _TRUNCATE, "line %d col %d: %s", line, col, msg);
      err = buf;
    }
    return false;
  }

  void Advance() {
    if (p < end) {
      if (*p == '\n') { ++line; col = 1; } else { ++col; }
      ++p;
    }
  }

  void SkipWs() {
    while (p < end) {
      char c = *p;
      if (c == ' ' || c == '\t' || c == '\r') { Advance(); continue; }
      if (c == '\n') { Advance(); continue; }
      break;
    }
  }

  bool Eof() const { return p >= end; }
  char Peek() const { return p < end ? *p : '\0'; }

  bool ParseValue(Value* out, int depth) {
    if (depth > (int)kMaxDepth) return Fail("nesting too deep");
    SkipWs();
    if (Eof()) return Fail("unexpected end of input");
    char c = Peek();
    if (c == '{') return ParseObject(out, depth);
    if (c == '[') return ParseArray(out, depth);
    if (c == '"') {
      std::string s;
      if (!ParseString(&s)) return false;
      *out = Value(std::move(s));
      return true;
    }
    if (c == 't' || c == 'f') return ParseBool(out);
    if (c == 'n') return ParseNull(out);
    if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
    return Fail("unexpected token");
  }

  bool ParseObject(Value* out, int depth) {
    Advance();  // {
    Object o;
    SkipWs();
    if (Peek() == '}') { Advance(); *out = Value(std::move(o)); return true; }
    for (;;) {
      SkipWs();
      if (Peek() != '"') return Fail("expected object key");
      std::string key;
      if (!ParseString(&key)) return false;
      SkipWs();
      if (Peek() != ':') return Fail("expected ':'");
      Advance();
      Value v;
      if (!ParseValue(&v, depth + 1)) return false;
      o[key] = std::move(v);
      SkipWs();
      char c = Peek();
      if (c == ',') { Advance(); continue; }
      if (c == '}') { Advance(); break; }
      return Fail("expected ',' or '}'");
    }
    *out = Value(std::move(o));
    return true;
  }

  bool ParseArray(Value* out, int depth) {
    Advance();  // [
    Array a;
    SkipWs();
    if (Peek() == ']') { Advance(); *out = Value(std::move(a)); return true; }
    for (;;) {
      Value v;
      if (!ParseValue(&v, depth + 1)) return false;
      a.push_back(std::move(v));
      SkipWs();
      char c = Peek();
      if (c == ',') { Advance(); continue; }
      if (c == ']') { Advance(); break; }
      return Fail("expected ',' or ']'");
    }
    *out = Value(std::move(a));
    return true;
  }

  bool ParseString(std::string* out) {
    Advance();  // "
    out->clear();
    while (p < end) {
      unsigned char c = (unsigned char)*p;
      if (c == '"') { Advance(); return true; }
      if (c == '\\') {
        Advance();
        if (Eof()) return Fail("unterminated escape");
        char e = *p;
        Advance();
        switch (e) {
          case '"': out->push_back('"'); break;
          case '\\': out->push_back('\\'); break;
          case '/': out->push_back('/'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'u': {
            unsigned cp = 0;
            for (int i = 0; i < 4; ++i) {
              if (Eof()) return Fail("truncated \\u escape");
              char h = *p;
              Advance();
              cp <<= 4;
              if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
              else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
              else return Fail("bad hex in \\u escape");
            }
            // 代理对
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (p + 1 >= end || p[0] != '\\' || p[1] != 'u') return Fail("lone high surrogate");
              Advance();
              Advance();
              unsigned lo = 0;
              for (int i = 0; i < 4; ++i) {
                if (Eof()) return Fail("truncated surrogate");
                char h = *p;
                Advance();
                lo <<= 4;
                if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                else return Fail("bad hex in surrogate");
              }
              if (lo < 0xDC00 || lo > 0xDFFF) return Fail("bad low surrogate");
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              return Fail("lone low surrogate");
            }
            // 编码为 UTF-8
            if (cp < 0x80) {
              out->push_back((char)cp);
            } else if (cp < 0x800) {
              out->push_back((char)(0xC0 | (cp >> 6)));
              out->push_back((char)(0x80 | (cp & 0x3F)));
            } else if (cp < 0x10000) {
              out->push_back((char)(0xE0 | (cp >> 12)));
              out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
              out->push_back((char)(0x80 | (cp & 0x3F)));
            } else {
              out->push_back((char)(0xF0 | (cp >> 18)));
              out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
              out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
              out->push_back((char)(0x80 | (cp & 0x3F)));
            }
            break;
          }
          default: return Fail("bad escape");
        }
        continue;
      }
      // 控制字符必须转义（严格模式）
      if (c < 0x20) return Fail("control char in string");
      out->push_back((char)c);
      Advance();
    }
    return Fail("unterminated string");
  }

  bool ParseBool(Value* out) {
    if (end - p >= 4 && strncmp(p, "true", 4) == 0) {
      for (int i = 0; i < 4; ++i) Advance();
      *out = Value(true);
      return true;
    }
    if (end - p >= 5 && strncmp(p, "false", 5) == 0) {
      for (int i = 0; i < 5; ++i) Advance();
      *out = Value(false);
      return true;
    }
    return Fail("invalid literal");
  }

  bool ParseNull(Value* out) {
    if (end - p >= 4 && strncmp(p, "null", 4) == 0) {
      for (int i = 0; i < 4; ++i) Advance();
      *out = Value(nullptr);
      return true;
    }
    return Fail("invalid literal");
  }

  bool ParseNumber(Value* out) {
    const char* start = p;
    const auto digit = [&] { return p < end && *p >= '0' && *p <= '9'; };
    if (Peek() == '-') Advance();
    if (!digit()) return Fail("expected integer");
    if (Peek() == '0') {
      Advance();
      if (digit()) return Fail("leading zero");
    } else {
      while (digit()) Advance();
    }
    if (Peek() == '.') {
      Advance();
      if (!digit()) return Fail("expected fraction digits");
      while (digit()) Advance();
    }
    if (Peek() == 'e' || Peek() == 'E') {
      Advance();
      if (Peek() == '+' || Peek() == '-') Advance();
      if (!digit()) return Fail("expected exponent digits");
      while (digit()) Advance();
    }
    std::string num(start, p);
    try {
      size_t idx = 0;
      double d = std::stod(num, &idx);
      if (idx != num.size() || !std::isfinite(d)) return Fail("invalid number");
      *out = Value(d);
      return true;
    } catch (...) {
      return Fail("number out of range");
    }
  }
};

void EscapeTo(std::string& out, const std::string& s) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          _snprintf_s(buf, _TRUNCATE, "\\u%04x", c);
          out += buf;
        } else {
          out.push_back((char)c);
        }
    }
  }
  out.push_back('"');
}

}  // namespace

const Value* Value::Find(std::string_view key) const {
  if (type_ != Type::Object) return nullptr;
  auto it = o_.find(std::string(key));
  return it == o_.end() ? nullptr : &it->second;
}

Value& Value::operator[](std::string_view key) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    o_.clear();
  }
  return o_[std::string(key)];
}

Value& Value::operator[](size_t idx) {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    a_.clear();
  }
  if (a_.size() <= idx) a_.resize(idx + 1);
  return a_[idx];
}

void Value::DumpTo(std::string& out, int indent, int depth) const {
  auto nl = [&](int d) {
    if (indent > 0) {
      out.push_back('\n');
      for (int i = 0; i < d * indent; ++i) out.push_back(' ');
    }
  };
  switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += (b_ ? "true" : "false"); break;
    case Type::Number: {
      if (!std::isfinite(n_)) {
        out += "null";
        break;
      }
      // 整数不带小数点，避免 2 被写成 2.0；但先确认 double 在 long long 范围内，
      // 避免对 1e300 等超范围的值执行整型转换。
      const double lo = (double)std::numeric_limits<long long>::min();
      const double hi = (double)std::numeric_limits<long long>::max();
      if (n_ > lo && n_ < hi && n_ == (double)(long long)n_ &&
          n_ > -1e15 && n_ < 1e15) {
        char buf[32];
        _snprintf_s(buf, _TRUNCATE, "%lld", (long long)n_);
        out += buf;
      } else {
        char buf[64];
        const auto res = std::to_chars(buf, buf + sizeof(buf), n_, std::chars_format::general);
        if (res.ec == std::errc{}) {
          out.append(buf, static_cast<size_t>(res.ptr - buf));
        } else {
          _snprintf_s(buf, _TRUNCATE, "%.17g", n_);
          out += buf;
        }
      }
      break;
    }
    case Type::String: EscapeTo(out, s_); break;
    case Type::Array: {
      if (a_.empty()) { out += "[]"; break; }
      out.push_back('[');
      for (size_t i = 0; i < a_.size(); ++i) {
        if (i) { out.push_back(','); nl(depth + 1); }
        else { nl(depth + 1); }
        a_[i].DumpTo(out, indent, depth + 1);
      }
      nl(depth);
      out.push_back(']');
      break;
    }
    case Type::Object: {
      if (o_.empty()) { out += "{}"; break; }
      out.push_back('{');
      bool first = true;
      for (auto& [k, v] : o_) {
        if (!first) out.push_back(',');
        first = false;
        nl(depth + 1);
        EscapeTo(out, k);
        out.push_back(':');
        if (indent > 0) out.push_back(' ');
        v.DumpTo(out, indent, depth + 1);
      }
      nl(depth);
      out.push_back('}');
      break;
    }
  }
}

std::string Value::Dump(bool pretty) const {
  std::string out;
  DumpTo(out, pretty ? 2 : 0, 0);
  return out;
}

bool Parse(std::string_view text, Value* out, std::string* err) {
  if (!out) return false;
  Parser ps{text.data(), text.data() + text.size()};
  if (!ps.ParseValue(out, 0)) {
    if (err) *err = ps.err.empty() ? "parse failed" : ps.err;
    return false;
  }
  ps.SkipWs();
  if (!ps.Eof()) {
    if (err) *err = "trailing content after JSON value";
    return false;
  }
  return true;
}

std::wstring ToWide(const std::string& utf8) {
  if (utf8.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), w.data(), n);
  return w;
}

std::string ToUtf8(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

}  // namespace mf::json
