#include "unitedone/json.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace unitedone {

namespace {

constexpr int kMaxDepth = 64;

class Parser {
 public:
  explicit Parser(std::string_view text) : text_(text) {}

  Result<Json> parseDocument() {
    skipWhitespace();
    auto value = parseValue(0);
    if (!value) return value;
    skipWhitespace();
    if (pos_ != text_.size()) {
      return Result<Json>::failure(kInvalidJson, "trailing characters after JSON document");
    }
    return value;
  }

 private:
  Result<Json> parseValue(int depth) {
    if (depth > kMaxDepth) {
      return Result<Json>::failure(kInvalidJson, "JSON nesting too deep");
    }
    skipWhitespace();
    if (pos_ >= text_.size()) {
      return Result<Json>::failure(kInvalidJson, "unexpected end of JSON input");
    }
    const char ch = text_[pos_];
    switch (ch) {
      case '{':
        return parseObject(depth);
      case '[':
        return parseArray(depth);
      case '"':
        return parseStringValue();
      case 't':
        return parseLiteral("true", Json(true));
      case 'f':
        return parseLiteral("false", Json(false));
      case 'n':
        return parseLiteral("null", Json(nullptr));
      default:
        if (ch == '-' || (ch >= '0' && ch <= '9')) return parseNumber();
        return Result<Json>::failure(kInvalidJson,
                                     std::string("unexpected character '") + ch + "' in JSON");
    }
  }

  Result<Json> parseLiteral(std::string_view literal, Json value) {
    if (text_.substr(pos_, literal.size()) != literal) {
      return Result<Json>::failure(kInvalidJson, "invalid JSON literal");
    }
    pos_ += literal.size();
    return value;
  }

  Result<Json> parseObject(int depth) {
    ++pos_;
    Json object = Json::object();
    skipWhitespace();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      return object;
    }
    while (true) {
      skipWhitespace();
      if (pos_ >= text_.size() || text_[pos_] != '"') {
        return Result<Json>::failure(kInvalidJson, "expected string key in JSON object");
      }
      auto key = parseString();
      if (!key) return Result<Json>(key.error());
      skipWhitespace();
      if (pos_ >= text_.size() || text_[pos_] != ':') {
        return Result<Json>::failure(kInvalidJson, "expected ':' after JSON object key");
      }
      ++pos_;
      auto value = parseValue(depth + 1);
      if (!value) return value;
      object.set(std::move(key.value()), std::move(value.value()));
      skipWhitespace();
      if (pos_ >= text_.size()) {
        return Result<Json>::failure(kInvalidJson, "unterminated JSON object");
      }
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == '}') {
        ++pos_;
        return object;
      }
      return Result<Json>::failure(kInvalidJson, "expected ',' or '}' in JSON object");
    }
  }

  Result<Json> parseArray(int depth) {
    ++pos_;
    Json array = Json::array();
    skipWhitespace();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      return array;
    }
    while (true) {
      auto value = parseValue(depth + 1);
      if (!value) return value;
      array.push(std::move(value.value()));
      skipWhitespace();
      if (pos_ >= text_.size()) {
        return Result<Json>::failure(kInvalidJson, "unterminated JSON array");
      }
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == ']') {
        ++pos_;
        return array;
      }
      return Result<Json>::failure(kInvalidJson, "expected ',' or ']' in JSON array");
    }
  }

  Result<Json> parseStringValue() {
    auto string = parseString();
    if (!string) return Result<Json>(string.error());
    return Json(std::move(string.value()));
  }

  Result<std::string> parseString() {
    ++pos_;
    std::string out;
    while (pos_ < text_.size()) {
      const unsigned char ch = static_cast<unsigned char>(text_[pos_++]);
      if (ch == '"') return out;
      if (ch < 0x20) {
        return Result<std::string>::failure(kInvalidJson, "control character in JSON string");
      }
      if (ch != '\\') {
        out.push_back(static_cast<char>(ch));
        continue;
      }
      if (pos_ >= text_.size()) break;
      const char esc = text_[pos_++];
      switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (pos_ + 4 > text_.size()) {
            return Result<std::string>::failure(kInvalidJson, "truncated unicode escape");
          }
          uint32_t code = 0;
          for (int i = 0; i < 4; ++i) {
            const char hex = text_[pos_++];
            code <<= 4;
            if (hex >= '0' && hex <= '9') code |= static_cast<uint32_t>(hex - '0');
            else if (hex >= 'a' && hex <= 'f') code |= static_cast<uint32_t>(hex - 'a' + 10);
            else if (hex >= 'A' && hex <= 'F') code |= static_cast<uint32_t>(hex - 'A' + 10);
            else return Result<std::string>::failure(kInvalidJson, "invalid unicode escape");
          }
          if (code < 0x80) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          break;
        }
        default:
          return Result<std::string>::failure(kInvalidJson, "invalid escape in JSON string");
      }
    }
    return Result<std::string>::failure(kInvalidJson, "unterminated JSON string");
  }

  Result<Json> parseNumber() {
    const size_t start = pos_;
    if (text_[pos_] == '-') ++pos_;
    bool isFloat = false;
    while (pos_ < text_.size()) {
      const char ch = text_[pos_];
      if (ch >= '0' && ch <= '9') {
        ++pos_;
      } else if (ch == '.' || ch == 'e' || ch == 'E' || ch == '+' || ch == '-') {
        isFloat = true;
        ++pos_;
      } else {
        break;
      }
    }
    const std::string token(text_.substr(start, pos_ - start));
    if (token.empty() || token == "-") {
      return Result<Json>::failure(kInvalidJson, "invalid JSON number");
    }
    if (!isFloat) {
      errno = 0;
      char* end = nullptr;
      const unsigned long long value = std::strtoull(token.c_str(), &end, 10);
      if (errno == 0 && end && *end == '\0' && token[0] != '-') {
        return Json(static_cast<uint64_t>(value));
      }
    }
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(token.c_str(), &end);
    if (!end || *end != '\0' || errno == ERANGE) {
      return Result<Json>::failure(kInvalidJson, "invalid JSON number: " + token);
    }
    return Json(value);
  }

  void skipWhitespace() {
    while (pos_ < text_.size()) {
      const char ch = text_[pos_];
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  std::string_view text_;
  size_t pos_ = 0;
};

void escapeTo(std::string& out, std::string_view value) {
  out.push_back('"');
  for (const char ch : value) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(ch));
          out += buf;
        } else {
          out.push_back(ch);
        }
    }
  }
  out.push_back('"');
}

}  // namespace

Json Json::array(Array items) {
  Json json;
  json.type_ = Type::Array;
  json.array_ = std::move(items);
  return json;
}

Json Json::object(Object members) {
  Json json;
  json.type_ = Type::Object;
  json.object_ = std::move(members);
  return json;
}

bool Json::asBool(bool fallback) const {
  return type_ == Type::Bool ? bool_ : fallback;
}

bool Json::isInteger() const {
  return type_ == Type::Number && isInt_;
}

uint64_t Json::asUint(uint64_t fallback) const {
  if (type_ != Type::Number) return fallback;
  if (isInt_) return uint_;
  if (number_ < 0 || std::floor(number_) != number_) return fallback;
  if (number_ > static_cast<double>(std::numeric_limits<uint64_t>::max())) return fallback;
  return static_cast<uint64_t>(number_);
}

int64_t Json::asInt(int64_t fallback) const {
  if (type_ != Type::Number) return fallback;
  if (isInt_) return static_cast<int64_t>(uint_);
  if (std::floor(number_) != number_) return fallback;
  return static_cast<int64_t>(number_);
}

double Json::asDouble(double fallback) const {
  if (type_ != Type::Number) return fallback;
  return isInt_ ? static_cast<double>(uint_) : number_;
}

const std::string& Json::asString() const {
  static const std::string empty;
  return type_ == Type::String ? string_ : empty;
}

const Json::Array& Json::items() const {
  static const Array empty;
  return type_ == Type::Array ? array_ : empty;
}

const Json::Object& Json::members() const {
  static const Object empty;
  return type_ == Type::Object ? object_ : empty;
}

const Json* Json::find(std::string_view key) const {
  if (type_ != Type::Object) return nullptr;
  for (const auto& member : object_) {
    if (member.first == key) return &member.second;
  }
  return nullptr;
}

void Json::set(std::string key, Json value) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_.clear();
  }
  for (auto& member : object_) {
    if (member.first == key) {
      member.second = std::move(value);
      return;
    }
  }
  object_.emplace_back(std::move(key), std::move(value));
}

void Json::push(Json value) {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    array_.clear();
  }
  array_.push_back(std::move(value));
}

std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  return out;
}

void Json::dumpTo(std::string& out, int indent, int depth) const {
  const bool pretty = indent > 0;
  const auto newline = [&](int level) {
    if (!pretty) return;
    out.push_back('\n');
    out.append(static_cast<size_t>(indent * level), ' ');
  };
  switch (type_) {
    case Type::Null:
      out += "null";
      break;
    case Type::Bool:
      out += bool_ ? "true" : "false";
      break;
    case Type::Number:
      if (isInt_) {
        out += std::to_string(uint_);
      } else {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.17g", number_);
        out += buf;
      }
      break;
    case Type::String:
      escapeTo(out, string_);
      break;
    case Type::Array: {
      out.push_back('[');
      for (size_t i = 0; i < array_.size(); ++i) {
        if (i != 0) out.push_back(',');
        newline(depth + 1);
        array_[i].dumpTo(out, indent, depth + 1);
      }
      if (!array_.empty()) newline(depth);
      out.push_back(']');
      break;
    }
    case Type::Object: {
      out.push_back('{');
      for (size_t i = 0; i < object_.size(); ++i) {
        if (i != 0) out.push_back(',');
        newline(depth + 1);
        escapeTo(out, object_[i].first);
        out += pretty ? ": " : ":";
        object_[i].second.dumpTo(out, indent, depth + 1);
      }
      if (!object_.empty()) newline(depth);
      out.push_back('}');
      break;
    }
  }
}

Result<Json> Json::parse(std::string_view text) {
  Parser parser(text);
  return parser.parseDocument();
}

}  // namespace unitedone
