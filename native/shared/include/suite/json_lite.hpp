#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace suite {

struct JsonValue {
  enum class Type { Null, Bool, Number, String, Array, Object };

  using Array = std::vector<JsonValue>;
  using Object = std::map<std::string, JsonValue, std::less<>>;

  Type type = Type::Null;
  bool boolVal = false;
  double numVal = 0.0;
  std::string strVal;
  Array arrVal;
  Object objVal;

  static JsonValue MakeNull() { return JsonValue{}; }
  static JsonValue MakeBool(bool b) {
    JsonValue v;
    v.type = Type::Bool;
    v.boolVal = b;
    return v;
  }
  static JsonValue MakeNumber(double n) {
    JsonValue v;
    v.type = Type::Number;
    v.numVal = n;
    return v;
  }
  static JsonValue MakeString(std::string s) {
    JsonValue v;
    v.type = Type::String;
    v.strVal = std::move(s);
    return v;
  }
  static JsonValue MakeArray(Array a = {}) {
    JsonValue v;
    v.type = Type::Array;
    v.arrVal = std::move(a);
    return v;
  }
  static JsonValue MakeObject(Object o = {}) {
    JsonValue v;
    v.type = Type::Object;
    v.objVal = std::move(o);
    return v;
  }

  bool IsNull() const { return type == Type::Null; }
  bool IsBool() const { return type == Type::Bool; }
  bool IsNumber() const { return type == Type::Number; }
  bool IsString() const { return type == Type::String; }
  bool IsArray() const { return type == Type::Array; }
  bool IsObject() const { return type == Type::Object; }

  const JsonValue* Find(std::string_view key) const {
    if (type != Type::Object) return nullptr;
    auto it = objVal.find(key);
    return it == objVal.end() ? nullptr : &it->second;
  }

  bool Has(std::string_view key) const { return Find(key) != nullptr; }

  std::string AsString(std::string_view fallback = "") const {
    return type == Type::String ? strVal : std::string(fallback);
  }

  double AsDouble(double fallback = 0.0) const {
    if (type == Type::Number) return numVal;
    if (type == Type::Bool) return boolVal ? 1.0 : 0.0;
    return fallback;
  }

  int AsInt(int fallback = 0) const {
    if (type == Type::Number) return static_cast<int>(numVal >= 0.0 ? numVal + 0.5 : numVal - 0.5);
    if (type == Type::Bool) return boolVal ? 1 : 0;
    return fallback;
  }

  bool AsBool(bool fallback = false) const {
    if (type == Type::Bool) return boolVal;
    if (type == Type::Number) return numVal != 0.0;
    return fallback;
  }

  std::string GetString(std::string_view key, std::string_view fallback = "") const {
    const JsonValue* v = Find(key);
    return v ? v->AsString(fallback) : std::string(fallback);
  }

  double GetDouble(std::string_view key, double fallback = 0.0) const {
    const JsonValue* v = Find(key);
    return v ? v->AsDouble(fallback) : fallback;
  }

  int GetInt(std::string_view key, int fallback = 0) const {
    const JsonValue* v = Find(key);
    return v ? v->AsInt(fallback) : fallback;
  }

  bool GetBool(std::string_view key, bool fallback = false) const {
    const JsonValue* v = Find(key);
    return v ? v->AsBool(fallback) : fallback;
  }
};

namespace detail {

inline void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7Fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FFu) {
    out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0xFFFFu) {
    out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp <= 0x10FFFFu) {
    out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
}

class JsonParser {
 public:
  explicit JsonParser(std::string_view src) : s_(src) {}

  bool ParseRoot(JsonValue& out) {
    SkipWs();
    if (!ParseValue(out, 0)) return false;
    SkipWs();
    return pos_ == s_.size();
  }

 private:
  static constexpr int kMaxDepth = 64;
  std::string_view s_;
  size_t pos_ = 0;

  void SkipWs() {
    while (pos_ < s_.size()) {
      unsigned char ch = static_cast<unsigned char>(s_[pos_]);
      if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool Match(char c) {
    if (pos_ < s_.size() && s_[pos_] == c) {
      ++pos_;
      return true;
    }
    return false;
  }

  bool ParseValue(JsonValue& out, int depth) {
    if (depth > kMaxDepth) return false;
    SkipWs();
    if (pos_ >= s_.size()) return false;
    char ch = s_[pos_];
    if (ch == '{') return ParseObject(out, depth + 1);
    if (ch == '[') return ParseArray(out, depth + 1);
    if (ch == '"') {
      std::string str;
      if (!ParseString(str)) return false;
      out = JsonValue::MakeString(std::move(str));
      return true;
    }
    if (ch == 't') {
      if (s_.substr(pos_, 4) == "true") {
        pos_ += 4;
        out = JsonValue::MakeBool(true);
        return true;
      }
      return false;
    }
    if (ch == 'f') {
      if (s_.substr(pos_, 5) == "false") {
        pos_ += 5;
        out = JsonValue::MakeBool(false);
        return true;
      }
      return false;
    }
    if (ch == 'n') {
      if (s_.substr(pos_, 4) == "null") {
        pos_ += 4;
        out = JsonValue::MakeNull();
        return true;
      }
      return false;
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
      return ParseNumber(out);
    }
    return false;
  }

  bool ParseHex4(uint32_t& code) {
    if (pos_ + 4 > s_.size()) return false;
    code = 0;
    for (int i = 0; i < 4; ++i) {
      char c = s_[pos_++];
      code <<= 4;
      if (c >= '0' && c <= '9') code |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') code |= static_cast<uint32_t>(10 + c - 'a');
      else if (c >= 'A' && c <= 'F') code |= static_cast<uint32_t>(10 + c - 'A');
      else return false;
    }
    return true;
  }

  bool ParseString(std::string& out) {
    if (!Match('"')) return false;
    out.clear();
    while (pos_ < s_.size()) {
      char c = s_[pos_++];
      if (c == '"') return true;
      if (static_cast<unsigned char>(c) < 0x20) return false;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (pos_ >= s_.size()) return false;
      char esc = s_[pos_++];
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
          uint32_t cp = 0;
          if (!ParseHex4(cp)) return false;
          if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= s_.size() &&
              s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
            pos_ += 2;
            uint32_t low = 0;
            if (!ParseHex4(low)) return false;
            if (low >= 0xDC00u && low <= 0xDFFFu) {
              cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
            }
          }
          AppendUtf8(out, cp);
          break;
        }
        default:
          return false;
      }
    }
    return false;
  }

  bool ParseNumber(JsonValue& out) {
    size_t start = pos_;
    if (s_[pos_] == '-') ++pos_;
    if (pos_ >= s_.size()) return false;
    if (s_[pos_] == '0') {
      ++pos_;
    } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
    } else {
      return false;
    }
    if (pos_ < s_.size() && s_[pos_] == '.') {
      ++pos_;
      if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
    }
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
      if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
    }
    std::string token(s_.substr(start, pos_ - start));
    char* endPtr = nullptr;
    double val = std::strtod(token.c_str(), &endPtr);
    if (!endPtr || endPtr != token.c_str() + token.size()) return false;
    out = JsonValue::MakeNumber(val);
    return true;
  }

  bool ParseArray(JsonValue& out, int depth) {
    if (!Match('[')) return false;
    JsonValue::Array arr;
    SkipWs();
    if (Match(']')) {
      out = JsonValue::MakeArray(std::move(arr));
      return true;
    }
    while (true) {
      JsonValue item;
      if (!ParseValue(item, depth)) return false;
      arr.push_back(std::move(item));
      SkipWs();
      if (Match(']')) {
        out = JsonValue::MakeArray(std::move(arr));
        return true;
      }
      if (!Match(',')) return false;
    }
  }

  bool ParseObject(JsonValue& out, int depth) {
    if (!Match('{')) return false;
    JsonValue::Object obj;
    SkipWs();
    if (Match('}')) {
      out = JsonValue::MakeObject(std::move(obj));
      return true;
    }
    while (true) {
      SkipWs();
      std::string key;
      if (!ParseString(key)) return false;
      SkipWs();
      if (!Match(':')) return false;
      JsonValue val;
      if (!ParseValue(val, depth)) return false;
      obj[std::move(key)] = std::move(val);
      SkipWs();
      if (Match('}')) {
        out = JsonValue::MakeObject(std::move(obj));
        return true;
      }
      if (!Match(',')) return false;
    }
  }
};

}  // namespace detail

inline bool ParseJson(std::string_view src, JsonValue& out) {
  detail::JsonParser parser(src);
  return parser.ParseRoot(out);
}

inline std::string JsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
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
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return out;
}

}  // namespace suite
