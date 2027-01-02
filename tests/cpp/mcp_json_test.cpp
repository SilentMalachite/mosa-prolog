// RFC 8259 JSON パーサ／シリアライザの単体テスト（ADR 0033）。
#include "harness.hpp"
#include "mcp/json.hpp"
#include "mcp/sandbox.hpp"

#include <ostream>
#include <string>

namespace {

using mosa::mcp::dump_json;
using mosa::mcp::JsonValue;
using mosa::mcp::parse_json;

void test_roundtrip_and_utf8() {
  const auto res = parse_json(R"json({"jp":"親(たろう, じろう)","arr":[1,true,false,null,3.5],"esc":"a\nb\"c\\d"})json");
  mosa_test::check(res.value.has_value(), "parse valid object");
  if (!res.value) return;
  const JsonValue& root = *res.value;
  mosa_test::check(root.get_string("jp") == "親(たろう, じろう)", "japanese utf8 preserved");
  const JsonValue* arr = root.find("arr");
  mosa_test::check(arr != nullptr && arr->is_array() && arr->as_array().size() == 5, "array length");
  mosa_test::check(arr->as_array()[0].is_int() && arr->as_array()[0].as_int() == 1, "int element");
  mosa_test::check(arr->as_array()[1].is_bool() && arr->as_array()[1].as_bool(), "true element");
  mosa_test::check(arr->as_array()[2].is_bool() && !arr->as_array()[2].as_bool(), "false element");
  mosa_test::check(arr->as_array()[3].is_null(), "null element");
  mosa_test::check(arr->as_array()[4].is_double(), "double element");
  mosa_test::check(root.get_string("esc") == "a\nb\"c\\d", "escape decoded");
  const std::string dumped = dump_json(root);
  mosa_test::check(dumped.find('\n') == std::string::npos, "dump is single line");
  mosa_test::check(dumped.find("親(たろう, じろう)") != std::string::npos, "dump keeps utf8");
  const auto again = parse_json(dumped);
  mosa_test::check(again.value.has_value(), "reparse dumped json");
}

void test_unicode_escapes_and_surrogates() {
  const auto bmp = parse_json(R"("\u89aa")");  // 親
  mosa_test::check(bmp.value.has_value() && bmp.value->as_string() == "親", "BMP unicode escape");
  const auto pair = parse_json(R"("\uD83D\uDE00")");  // 😀
  mosa_test::check(pair.value.has_value() && pair.value->as_string() == "\xF0\x9F\x98\x80", "surrogate pair");
  mosa_test::check(!parse_json(R"("\uD800")").value.has_value(), "reject lone high surrogate");
  mosa_test::check(!parse_json(R"("\uDC00")").value.has_value(), "reject lone low surrogate");
}

void test_rejections_and_depth_limit() {
  mosa_test::check(!parse_json("").value.has_value(), "reject empty");
  mosa_test::check(!parse_json("{\"a\":1} extra").value.has_value(), "reject trailing");
  mosa_test::check(!parse_json("[1,2,]").value.has_value(), "reject trailing comma");
  mosa_test::check(!parse_json("{\"a\":\"\x01\"}").value.has_value(), "reject raw control char");
  mosa_test::check(!parse_json("01").value.has_value(), "reject leading zero");
  std::string invalid_utf8 = "\"";
  invalid_utf8.push_back(static_cast<char>(0xFF));
  invalid_utf8.push_back('"');
  mosa_test::check(!parse_json(invalid_utf8).value.has_value(), "reject invalid utf8");
  std::string deep(140, '[');
  deep.append(140, ']');
  mosa_test::check(!parse_json(deep).value.has_value(), "reject excessive nesting");
  std::string ok_depth(100, '[');
  ok_depth.append(100, ']');
  mosa_test::check(parse_json(ok_depth).value.has_value(), "accept moderate nesting");
}

void test_promotion_and_number_forms() {
  JsonValue arr;
  arr.push(std::int64_t{1});
  arr.push("x");
  mosa_test::check(arr.is_array() && arr.as_array().size() == 2, "push promotes Null to Array");
  JsonValue obj;
  obj.set("k", std::int64_t{10});
  obj.set("k", std::int64_t{20});
  mosa_test::check(obj.is_object() && obj.get_int("k") == 20, "set promotes Null to Object and overwrites");
  const auto sci = parse_json("1e5");
  mosa_test::check(sci.value.has_value() && sci.value->is_double() && sci.value->as_double() == 100000.0,
                   "scientific notation parsed as double");
  const auto whole = parse_json("10.0");
  mosa_test::check(whole.value.has_value() && whole.value->is_double() && whole.value->as_double() == 10.0,
                   "whole float parsed as double");
}

void test_deep_json_iterative_copy_dump_destroy() {
  JsonValue cur = JsonValue::object();
  cur.set("leaf", std::int64_t{42});
  for (int i = 0; i < 4000; ++i) {
    JsonValue arr = JsonValue::array();
    arr.push(std::move(cur));
    JsonValue obj = JsonValue::object();
    obj.set("c", std::move(arr));
    cur = std::move(obj);
  }
  const JsonValue copy = cur;
  const std::string dumped = dump_json(copy);
  mosa_test::check(dumped.find("\"leaf\":42") != std::string::npos, "deep json dumped iteratively");
}

void test_utf8_sanitization_and_bounded_stream_truncation() {
  // 不正 UTF-8 バイト列を含む文字列・キーでも dump_json は妥当な UTF-8 JSON を出力し再パース可能。
  std::string broken = "ok";
  broken.push_back(static_cast<char>(0xFF));
  broken.append("\xE3\x81", 2);  // 3 バイト文字「あ」の途中切断
  broken.push_back(static_cast<char>(0x80));
  broken.append("\xC0\xAF", 2);  // 過長符号
  JsonValue obj = JsonValue::object();
  obj.set(broken, broken);
  const std::string dumped = dump_json(obj);
  const auto reparsed = parse_json(dumped);
  mosa_test::check(reparsed.value.has_value(), "dump_json of invalid utf8 is valid JSON");
  mosa_test::check(dumped.find("\xEF\xBF\xBD") != std::string::npos, "invalid utf8 replaced with U+FFFD");

  // BoundedStreamBuf がマルチバイト UTF-8 の途中で切り詰めるとき文字境界まで切り戻し、後続出力を捨てる。
  mosa::mcp::BoundedStreamBuf buf3(4);
  std::ostream os3(&buf3);
  os3 << "ああ";
  os3 << "x";
  mosa_test::check(buf3.truncated() && buf3.str() == "あ", "xsputn truncates 3-byte utf8 on char boundary");

  mosa::mcp::BoundedStreamBuf buf_ov(5);
  std::ostream os_ov(&buf_ov);
  os_ov << "あ";
  for (const char ch : std::string{"い"}) os_ov.put(ch);
  mosa_test::check(buf_ov.truncated() && buf_ov.str() == "あ", "overflow truncates 3-byte utf8 on char boundary");

  mosa::mcp::BoundedStreamBuf buf4(3);
  std::ostream os4(&buf4);
  os4 << "\xF0\x9F\x98\x80";  // 4 バイト文字 😀
  mosa_test::check(buf4.truncated() && buf4.str().empty(), "4-byte utf8 truncated cleanly to empty");
}

}  // namespace

int main() {
  test_roundtrip_and_utf8();
  test_unicode_escapes_and_surrogates();
  test_rejections_and_depth_limit();
  test_promotion_and_number_forms();
  test_deep_json_iterative_copy_dump_destroy();
  test_utf8_sanitization_and_bounded_stream_truncation();
  return mosa_test::failures();
}
