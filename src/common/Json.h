#pragma once
// MacFolder · common/Json.h
// B1：自研最小 JSON 读写器（设计-v4 §8「零第三方依赖」）。
// 能力边界（刻意收窄，避免半成品）：
//   · 只支持 object / array / string / number / bool / null；
//   · string 支持 \uXXXX 与常见转义；number 只按 double 存（B1 的配置全是整数坐标/小数强度）；
//   · 解析失败返回 false 并给出错误位置，**绝不猜**；
//   · 写出为紧凑单行 + 2 空格缩进二选一，UTF-8 无 BOM。

#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mf::json {

class Value;
using Object = std::map<std::string, Value>;
using Array = std::vector<Value>;

class Value {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Value() = default;
  Value(std::nullptr_t) {}
  Value(bool b) : type_(Type::Bool), b_(b) {}
  Value(double n) : type_(Type::Number), n_(n) {}
  Value(int n) : type_(Type::Number), n_(n) {}
  Value(unsigned n) : type_(Type::Number), n_(n) {}
  Value(unsigned long long n) : type_(Type::Number), n_(double(n)) {}
  Value(const char* s) : type_(Type::String), s_(s) {}
  Value(std::string s) : type_(Type::String), s_(std::move(s)) {}
  Value(std::wstring s);   // 以 UTF-8 存入
  Value(Array a) : type_(Type::Array), a_(std::move(a)) {}
  Value(Object o) : type_(Type::Object), o_(std::move(o)) {}

  Type type() const { return type_; }
  bool IsNull() const { return type_ == Type::Null; }
  bool IsBool() const { return type_ == Type::Bool; }
  bool IsNumber() const { return type_ == Type::Number; }
  bool IsString() const { return type_ == Type::String; }
  bool IsArray() const { return type_ == Type::Array; }
  bool IsObject() const { return type_ == Type::Object; }

  // 取错类型不抛，返回默认值（调用方用 IsXxx 判定更严谨）
  bool AsBool(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
  double AsNumber(double def = 0.0) const { return type_ == Type::Number ? n_ : def; }
  // 2026-10-25（P2）：`(long long)n_` 对 NaN/Inf/超出 long long 的有限值是 UB。
  //   这里对非有限值返回 def，超范围按端点钳制（宁可给保守值，也不能触发 UB）。
  long long AsInt(long long def = 0) const {
    if (type_ != Type::Number || !std::isfinite(n_)) return def;
    const double lo = (double)std::numeric_limits<long long>::min();
    const double hi = (double)std::numeric_limits<long long>::max();
    if (n_ <= lo) return std::numeric_limits<long long>::min();
    if (n_ >= hi) return std::numeric_limits<long long>::max();
    return (long long)n_;
  }
  const std::string& AsString(std::string* def = nullptr) const {
    static const std::string kEmpty;
    return type_ == Type::String ? s_ : (def ? *def : kEmpty);
  }
  const Array& AsArray() const { return a_; }
  const Object& AsObject() const { return o_; }

  // object 访问：不存在返回 nullptr
  const Value* Find(std::string_view key) const;
  // object 访问：不存在则插入默认值并返回（用于构造配置）
  Value& operator[](std::string_view key);
  Value& operator[](size_t idx);

  std::string Dump(bool pretty = true) const;

 private:
  void DumpTo(std::string& out, int indent, int depth) const;

  Type type_ = Type::Null;
  bool b_ = false;
  double n_ = 0.0;
  std::string s_;
  Array a_;
  Object o_;

  friend bool Parse(std::string_view text, Value* out, std::string* err);
};

// 解析；成功返回 true。失败时 err 形如 "line 3 col 12: unexpected token"
bool Parse(std::string_view text, Value* out, std::string* err = nullptr);

// UTF-8 <-> wstring
std::wstring ToWide(const std::string& utf8);
std::string ToUtf8(const std::wstring& w);

}  // namespace mf::json
