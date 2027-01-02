#include "json.hpp"

#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

#include <utility>

namespace mosa::mcp {

namespace {

void drain_json_children(JsonValue& value, std::vector<JsonValue>& trash) {
  if (value.is_array()) {
    for (JsonValue& item : value.as_array()) trash.push_back(std::move(item));
    value.as_array().clear();
  } else if (value.is_object()) {
    for (auto& [key, val] : value.as_object()) trash.push_back(std::move(val));
    value.as_object().clear();
  }
}

}  // namespace

// 深い証明木 JSON でも 1 MiB スタックで溢れないよう、コピーと破棄を反復で行う（ADR 0011, 0033）。
JsonValue::JsonValue(const JsonValue& other) {
  struct Task {
    const JsonValue* src;
    JsonValue* dst;
  };
  std::vector<Task> stack{{&other, this}};
  while (!stack.empty()) {
    const auto [src, dst] = stack.back();
    stack.pop_back();
    dst->kind_ = src->kind_;
    dst->bool_ = src->bool_;
    dst->int_ = src->int_;
    dst->double_ = src->double_;
    dst->string_ = src->string_;
    if (src->kind_ == Kind::Array) {
      dst->array_.resize(src->array_.size());
      for (std::size_t i = src->array_.size(); i-- > 0;) stack.push_back({&src->array_[i], &dst->array_[i]});
    } else if (src->kind_ == Kind::Object) {
      dst->object_.reserve(src->object_.size());
      for (const auto& [k, v] : src->object_) dst->object_.emplace_back(k, JsonValue{});
      for (std::size_t i = src->object_.size(); i-- > 0;) {
        stack.push_back({&src->object_[i].second, &dst->object_[i].second});
      }
    }
  }
}

JsonValue& JsonValue::operator=(const JsonValue& other) {
  if (this != &other) {
    JsonValue copy(other);
    *this = std::move(copy);
  }
  return *this;
}

JsonValue& JsonValue::operator=(JsonValue&& other) noexcept {
  if (this == &other) return *this;
  // 既存の子を反復で解放してからムーブ代入する。
  if (!array_.empty() || !object_.empty()) {
    JsonValue doomed;
    doomed.kind_ = kind_;
    doomed.array_.swap(array_);
    doomed.object_.swap(object_);
  }
  kind_ = other.kind_;
  bool_ = other.bool_;
  int_ = other.int_;
  double_ = other.double_;
  string_ = std::move(other.string_);
  array_ = std::move(other.array_);
  object_ = std::move(other.object_);
  other.kind_ = Kind::Null;
  return *this;
}

JsonValue::~JsonValue() {
  if (array_.empty() && object_.empty()) return;
  std::vector<JsonValue> trash;
  drain_json_children(*this, trash);
  while (!trash.empty()) {
    JsonValue cur = std::move(trash.back());
    trash.pop_back();
    drain_json_children(cur, trash);
  }
}

void JsonValue::push(JsonValue value) {
  if (kind_ == Kind::Null) kind_ = Kind::Array;
  assert(kind_ == Kind::Array);
  if (kind_ != Kind::Array) return;
  array_.push_back(std::move(value));
}

void JsonValue::set(std::string key, JsonValue value) {
  if (kind_ == Kind::Null) kind_ = Kind::Object;
  assert(kind_ == Kind::Object);
  if (kind_ != Kind::Object) return;
  for (auto& [existing, val] : object_) {
    if (existing == key) {
      val = std::move(value);
      return;
    }
  }
  object_.emplace_back(std::move(key), std::move(value));
}

const JsonValue* JsonValue::find(std::string_view key) const noexcept {
  if (kind_ != Kind::Object) return nullptr;
  for (const auto& [existing, val] : object_) {
    if (existing == key) return &val;
  }
  return nullptr;
}

std::optional<std::string_view> JsonValue::get_string(std::string_view key) const noexcept {
  const JsonValue* found = find(key);
  if (found == nullptr || !found->is_string()) return std::nullopt;
  return found->as_string();
}

std::optional<bool> JsonValue::get_bool(std::string_view key) const noexcept {
  const JsonValue* found = find(key);
  if (found == nullptr || !found->is_bool()) return std::nullopt;
  return found->as_bool();
}

std::optional<std::int64_t> JsonValue::get_int(std::string_view key) const noexcept {
  const JsonValue* found = find(key);
  if (found == nullptr || !found->is_int()) return std::nullopt;
  return found->as_int();
}

namespace {

constexpr int kMaxJsonDepth = 128;

bool is_ws(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

bool is_digit(char ch) noexcept { return ch >= '0' && ch <= '9'; }

int hex_value(char ch) noexcept {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  return -1;
}

void append_utf8(std::string& out, char32_t code) {
  if (code <= 0x7FU) {
    out.push_back(static_cast<char>(code));
  } else if (code <= 0x7FFU) {
    out.push_back(static_cast<char>(0xC0U | (code >> 6)));
    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
  } else if (code <= 0xFFFFU) {
    out.push_back(static_cast<char>(0xE0U | (code >> 12)));
    out.push_back(static_cast<char>(0x80U | ((code >> 6) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
  } else {
    out.push_back(static_cast<char>(0xF0U | (code >> 18)));
    out.push_back(static_cast<char>(0x80U | ((code >> 12) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | ((code >> 6) & 0x3FU)));
    out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
  }
}

bool valid_utf8_sequence(std::string_view text, std::size_t& pos) noexcept {
  const auto lead = static_cast<unsigned char>(text[pos]);
  if (lead <= 0x7FU) {
    ++pos;
    return true;
  }
  const auto cont = [&](std::size_t offset) noexcept -> int {
    if (pos + offset >= text.size()) return -1;
    const auto b = static_cast<unsigned char>(text[pos + offset]);
    return (b & 0xC0U) == 0x80U ? static_cast<int>(b & 0x3FU) : -1;
  };
  if (lead >= 0xC2U && lead <= 0xDFU && cont(1) >= 0) {
    pos += 2;
    return true;
  }
  if (lead >= 0xE0U && lead <= 0xEFU) {
    const int c1 = cont(1);
    const int c2 = cont(2);
    if (c1 < 0 || c2 < 0) return false;
    if ((lead == 0xE0U && c1 < 0x20) || (lead == 0xEDU && c1 >= 0x20)) return false;
    pos += 3;
    return true;
  }
  if (lead >= 0xF0U && lead <= 0xF4U) {
    const int c1 = cont(1);
    const int c2 = cont(2);
    const int c3 = cont(3);
    if (c1 < 0 || c2 < 0 || c3 < 0) return false;
    if ((lead == 0xF0U && c1 < 0x10) || (lead == 0xF4U && c1 >= 0x10)) return false;
    pos += 4;
    return true;
  }
  return false;
}

class Parser {
 public:
  explicit Parser(std::string_view text) : text_(text) {}

  JsonParseResult parse() {
    skip_ws();
    auto value = parse_value(0);
    if (!value) return {std::nullopt, error_};
    skip_ws();
    if (pos_ != text_.size()) return fail("trailing characters");
    return {std::move(value), {}};
  }

 private:
  JsonParseResult fail(std::string msg) {
    error_ = std::move(msg);
    return {std::nullopt, error_};
  }

  std::optional<JsonValue> err(std::string msg) {
    error_ = std::move(msg);
    return std::nullopt;
  }

  void skip_ws() noexcept {
    while (pos_ < text_.size() && is_ws(text_[pos_])) ++pos_;
  }

  bool consume_literal(std::string_view lit) noexcept {
    if (text_.substr(pos_, lit.size()) != lit) return false;
    pos_ += lit.size();
    return true;
  }

  bool parse_hex4(std::uint32_t& out) noexcept {
    if (pos_ + 4 > text_.size()) return false;
    std::uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
      const int digit = hex_value(text_[pos_ + static_cast<std::size_t>(i)]);
      if (digit < 0) return false;
      val = (val << 4) | static_cast<std::uint32_t>(digit);
    }
    pos_ += 4;
    out = val;
    return true;
  }

  bool parse_escape(std::string& out) {
    if (pos_ >= text_.size()) return error_ = "unterminated escape", false;
    const char ch = text_[pos_++];
    switch (ch) {
      case '"': out.push_back('"'); return true;
      case '\\': out.push_back('\\'); return true;
      case '/': out.push_back('/'); return true;
      case 'b': out.push_back('\b'); return true;
      case 'f': out.push_back('\f'); return true;
      case 'n': out.push_back('\n'); return true;
      case 'r': out.push_back('\r'); return true;
      case 't': out.push_back('\t'); return true;
      case 'u': return parse_unicode_escape(out);
      default: error_ = "invalid escape sequence"; return false;
    }
  }

  bool parse_unicode_escape(std::string& out) {
    std::uint32_t high = 0;
    if (!parse_hex4(high)) {
      error_ = "invalid unicode escape";
      return false;
    }
    if (high >= 0xDC00U && high <= 0xDFFFU) {
      error_ = "unexpected low surrogate";
      return false;
    }
    if (high >= 0xD800U && high <= 0xDBFFU) {
      if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
        error_ = "missing low surrogate";
        return false;
      }
      pos_ += 2;
      std::uint32_t low = 0;
      if (!parse_hex4(low) || low < 0xDC00U || low > 0xDFFFU) {
        error_ = "invalid low surrogate";
        return false;
      }
      high = 0x10000U + ((high - 0xD800U) << 10) + (low - 0xDC00U);
    }
    append_utf8(out, static_cast<char32_t>(high));
    return true;
  }

  std::optional<std::string> parse_string() {
    if (pos_ >= text_.size() || text_[pos_] != '"') {
      error_ = "expected string";
      return std::nullopt;
    }
    ++pos_;
    std::string out;
    while (pos_ < text_.size()) {
      const auto ch = static_cast<unsigned char>(text_[pos_]);
      if (ch == '"') {
        ++pos_;
        return out;
      }
      if (ch < 0x20U) {
        error_ = "control character in string";
        return std::nullopt;
      }
      if (ch == '\\') {
        ++pos_;
        if (!parse_escape(out)) return std::nullopt;
        continue;
      }
      const std::size_t start = pos_;
      if (!valid_utf8_sequence(text_, pos_)) {
        error_ = "invalid UTF-8 in string";
        return std::nullopt;
      }
      out.append(text_.substr(start, pos_ - start));
    }
    error_ = "unterminated string";
    return std::nullopt;
  }

  std::optional<JsonValue> parse_number() {
    const std::size_t start = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size()) return err("invalid number");
    if (text_[pos_] == '0') {
      ++pos_;
    } else if (is_digit(text_[pos_])) {
      while (pos_ < text_.size() && is_digit(text_[pos_])) ++pos_;
    } else {
      return err("invalid number");
    }
    bool is_float = false;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      is_float = true;
      ++pos_;
      if (pos_ >= text_.size() || !is_digit(text_[pos_])) return err("invalid fraction");
      while (pos_ < text_.size() && is_digit(text_[pos_])) ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      is_float = true;
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      if (pos_ >= text_.size() || !is_digit(text_[pos_])) return err("invalid exponent");
      while (pos_ < text_.size() && is_digit(text_[pos_])) ++pos_;
    }
    const std::string_view slice = text_.substr(start, pos_ - start);
    if (!is_float) {
      std::int64_t ival = 0;
      const auto res = std::from_chars(slice.data(), slice.data() + slice.size(), ival);
      if (res.ec == std::errc{} && res.ptr == slice.data() + slice.size()) return JsonValue(ival);
    }
    double dval = 0.0;
    const auto res = std::from_chars(slice.data(), slice.data() + slice.size(), dval);
    if (res.ec != std::errc{} || res.ptr != slice.data() + slice.size() || !std::isfinite(dval)) {
      return err("number out of range");
    }
    return JsonValue(dval);
  }

  std::optional<JsonValue> parse_array(int depth) {
    ++pos_;
    JsonValue arr = JsonValue::array();
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      return arr;
    }
    while (true) {
      auto item = parse_value(depth + 1);
      if (!item) return std::nullopt;
      arr.push(std::move(*item));
      skip_ws();
      if (pos_ >= text_.size()) return err("unterminated array");
      if (text_[pos_] == ']') {
        ++pos_;
        return arr;
      }
      if (text_[pos_] != ',') return err("expected ',' or ']' in array");
      ++pos_;
      skip_ws();
    }
  }

  std::optional<JsonValue> parse_object(int depth) {
    ++pos_;
    JsonValue obj = JsonValue::object();
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      return obj;
    }
    while (true) {
      auto key = parse_string();
      if (!key) return std::nullopt;
      skip_ws();
      if (pos_ >= text_.size() || text_[pos_] != ':') return err("expected ':' in object");
      ++pos_;
      skip_ws();
      auto val = parse_value(depth + 1);
      if (!val) return std::nullopt;
      obj.set(std::move(*key), std::move(*val));
      skip_ws();
      if (pos_ >= text_.size()) return err("unterminated object");
      if (text_[pos_] == '}') {
        ++pos_;
        return obj;
      }
      if (text_[pos_] != ',') return err("expected ',' or '}' in object");
      ++pos_;
      skip_ws();
    }
  }

  std::optional<JsonValue> parse_value(int depth) {
    if (depth > kMaxJsonDepth) return err("nesting depth limit exceeded");
    if (pos_ >= text_.size()) return err("unexpected end of JSON");
    const char ch = text_[pos_];
    if (ch == 'n') return consume_literal("null") ? std::optional<JsonValue>(nullptr) : err("invalid literal");
    if (ch == 't') return consume_literal("true") ? std::optional<JsonValue>(true) : err("invalid literal");
    if (ch == 'f') return consume_literal("false") ? std::optional<JsonValue>(false) : err("invalid literal");
    if (ch == '"') {
      auto str = parse_string();
      return str ? std::optional<JsonValue>(std::move(*str)) : std::nullopt;
    }
    if (ch == '[') return parse_array(depth);
    if (ch == '{') return parse_object(depth);
    if (ch == '-' || is_digit(ch)) return parse_number();
    return err("unexpected token");
  }

  std::string_view text_;
  std::size_t pos_ = 0;
  std::string error_;
};

void dump_string(std::string& out, std::string_view text) {
  static constexpr std::string_view kHex = "0123456789abcdef";
  out.push_back('"');
  std::size_t pos = 0;
  while (pos < text.size()) {
    const auto ch = static_cast<unsigned char>(text[pos]);
    if (ch < 0x80U) {
      ++pos;
      switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (ch < 0x20U) {
            out += "\\u00";
            out.push_back(kHex[(ch >> 4) & 0x0FU]);
            out.push_back(kHex[ch & 0x0FU]);
          } else {
            out.push_back(static_cast<char>(ch));
          }
          break;
      }
      continue;
    }
    const std::size_t start = pos;
    // RFC 8259 に従い、妥当な UTF-8 以外は U+FFFD へ置換して JSON-RPC 出力の UTF-8 妥当性を保証する。
    if (valid_utf8_sequence(text, pos)) {
      out.append(text.substr(start, pos - start));
    } else {
      out += "\xEF\xBF\xBD";
      ++pos;
    }
  }
  out.push_back('"');
}

void dump_double(std::string& out, double value) {
  if (!std::isfinite(value)) {
    out += "null";
    return;
  }
  std::array<char, 64> buf{};
  const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
  if (res.ec == std::errc{}) out.append(buf.data(), static_cast<std::size_t>(res.ptr - buf.data()));
  else out += "0";
}

void dump_scalar(std::string& out, const JsonValue& value) {
  switch (value.kind()) {
    case JsonValue::Kind::Null: out += "null"; return;
    case JsonValue::Kind::Bool: out += value.as_bool() ? "true" : "false"; return;
    case JsonValue::Kind::Int: out += std::to_string(value.as_int()); return;
    case JsonValue::Kind::Double: dump_double(out, value.as_double()); return;
    case JsonValue::Kind::String: dump_string(out, value.as_string()); return;
    case JsonValue::Kind::Array:
    case JsonValue::Kind::Object: return;
  }
}

void dump_value(std::string& out, const JsonValue& root) {
  struct Frame {
    const JsonValue* value;
    std::size_t index = 0;
    bool opened = false;
  };
  std::vector<Frame> stack{{&root, 0, false}};
  while (!stack.empty()) {
    Frame& top = stack.back();
    const JsonValue& value = *top.value;
    if (value.is_array()) {
      if (!top.opened) {
        out.push_back('[');
        top.opened = true;
      }
      const auto& items = value.as_array();
      if (top.index < items.size()) {
        if (top.index != 0) out.push_back(',');
        const JsonValue* next = &items[top.index++];
        stack.push_back(Frame{next, 0, false});
      } else {
        out.push_back(']');
        stack.pop_back();
      }
      continue;
    }
    if (value.is_object()) {
      if (!top.opened) {
        out.push_back('{');
        top.opened = true;
      }
      const auto& members = value.as_object();
      if (top.index < members.size()) {
        if (top.index != 0) out.push_back(',');
        dump_string(out, members[top.index].first);
        out.push_back(':');
        const JsonValue* next = &members[top.index++].second;
        stack.push_back(Frame{next, 0, false});
      } else {
        out.push_back('}');
        stack.pop_back();
      }
      continue;
    }
    dump_scalar(out, value);
    stack.pop_back();
  }
}

}  // namespace

JsonParseResult parse_json(std::string_view text) { return Parser(text).parse(); }

std::string dump_json(const JsonValue& value) {
  std::string out;
  dump_value(out, value);
  return out;
}

}  // namespace mosa::mcp
