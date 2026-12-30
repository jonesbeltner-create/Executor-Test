#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "unitedone/status.hpp"

namespace unitedone {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Array = std::vector<Json>;
  using Member = std::pair<std::string, Json>;
  using Object = std::vector<Member>;

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool value) : type_(Type::Bool), bool_(value) {}
  Json(int value) : type_(Type::Number), isInt_(true), uint_(static_cast<uint64_t>(value)) {}
  Json(int64_t value) : type_(Type::Number), isInt_(true), uint_(static_cast<uint64_t>(value)) {}
  Json(uint64_t value) : type_(Type::Number), isInt_(true), uint_(value) {}
  Json(double value) : type_(Type::Number), isInt_(false), number_(value) {}
  Json(const char* value) : type_(Type::String), string_(value ? value : "") {}
  Json(std::string value) : type_(Type::String), string_(std::move(value)) {}
  Json(std::string_view value) : type_(Type::String), string_(value) {}

  static Json array(Array items = {});
  static Json object(Object members = {});

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool fallback = false) const;
  bool isInteger() const;
  uint64_t asUint(uint64_t fallback = 0) const;
  int64_t asInt(int64_t fallback = 0) const;
  double asDouble(double fallback = 0.0) const;
  const std::string& asString() const;
  const Array& items() const;
  const Object& members() const;

  const Json* find(std::string_view key) const;
  void set(std::string key, Json value);
  void push(Json value);

  std::string dump(int indent = 2) const;
  static Result<Json> parse(std::string_view text);

 private:
  void dumpTo(std::string& out, int indent, int depth) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  bool isInt_ = false;
  uint64_t uint_ = 0;
  double number_ = 0.0;
  std::string string_;
  Array array_;
  Object object_;
};

}  // namespace unitedone
