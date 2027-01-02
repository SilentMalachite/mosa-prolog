#pragma once

// 外部依存ゼロの RFC 8259 JSON 値・パーサ・シリアライザ（mosa-mcp 専用、ADR 0033）。

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mosa::mcp {

class JsonValue {
 public:
  enum class Kind { Null, Bool, Int, Double, String, Array, Object };

  using Array = std::vector<JsonValue>;
  using Object = std::vector<std::pair<std::string, JsonValue>>;

  JsonValue() = default;
  JsonValue(const JsonValue& other);
  JsonValue& operator=(const JsonValue& other);
  JsonValue(JsonValue&& other) noexcept = default;
  JsonValue& operator=(JsonValue&& other) noexcept;
  ~JsonValue();
  JsonValue(std::nullptr_t) noexcept : kind_(Kind::Null) {}
  JsonValue(bool value) noexcept : kind_(Kind::Bool), bool_(value) {}
  JsonValue(std::int64_t value) noexcept : kind_(Kind::Int), int_(value) {}
  JsonValue(double value) noexcept : kind_(Kind::Double), double_(value) {}
  JsonValue(std::string value) : kind_(Kind::String), string_(std::move(value)) {}
  JsonValue(std::string_view value) : kind_(Kind::String), string_(value) {}
  JsonValue(const char* value) : kind_(Kind::String), string_(value == nullptr ? "" : value) {}
  JsonValue(Array value) : kind_(Kind::Array), array_(std::move(value)) {}
  JsonValue(Object value) : kind_(Kind::Object), object_(std::move(value)) {}

  [[nodiscard]] static JsonValue object() { return JsonValue(Object{}); }
  [[nodiscard]] static JsonValue array() { return JsonValue(Array{}); }

  [[nodiscard]] Kind kind() const noexcept { return kind_; }
  [[nodiscard]] bool is_null() const noexcept { return kind_ == Kind::Null; }
  [[nodiscard]] bool is_bool() const noexcept { return kind_ == Kind::Bool; }
  [[nodiscard]] bool is_int() const noexcept { return kind_ == Kind::Int; }
  [[nodiscard]] bool is_double() const noexcept { return kind_ == Kind::Double; }
  [[nodiscard]] bool is_string() const noexcept { return kind_ == Kind::String; }
  [[nodiscard]] bool is_array() const noexcept { return kind_ == Kind::Array; }
  [[nodiscard]] bool is_object() const noexcept { return kind_ == Kind::Object; }

  [[nodiscard]] bool as_bool() const noexcept { return bool_; }
  [[nodiscard]] std::int64_t as_int() const noexcept { return int_; }
  [[nodiscard]] double as_double() const noexcept { return kind_ == Kind::Int ? static_cast<double>(int_) : double_; }
  [[nodiscard]] const std::string& as_string() const noexcept { return string_; }
  [[nodiscard]] const Array& as_array() const noexcept { return array_; }
  [[nodiscard]] Array& as_array() noexcept { return array_; }
  [[nodiscard]] const Object& as_object() const noexcept { return object_; }
  [[nodiscard]] Object& as_object() noexcept { return object_; }

  void push(JsonValue value);
  void set(std::string key, JsonValue value);
  [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;
  [[nodiscard]] std::optional<std::string_view> get_string(std::string_view key) const noexcept;
  [[nodiscard]] std::optional<bool> get_bool(std::string_view key) const noexcept;
  [[nodiscard]] std::optional<std::int64_t> get_int(std::string_view key) const noexcept;

 private:
  Kind kind_ = Kind::Null;
  bool bool_ = false;
  std::int64_t int_ = 0;
  double double_ = 0.0;
  std::string string_;
  Array array_;
  Object object_;
};

struct JsonParseResult {
  std::optional<JsonValue> value;
  std::string error;
};

// RFC 8259 準拠の解析。最大ネスト深さ 128、余剰トークンと不正 UTF-8 を拒否する。
[[nodiscard]] JsonParseResult parse_json(std::string_view text);
// 改行を含まないコンパクト UTF-8 JSON を出力する（非 ASCII UTF-8 はそのまま出力）。
[[nodiscard]] std::string dump_json(const JsonValue& value);

}  // namespace mosa::mcp
