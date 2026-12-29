// BUG-10C。mosac の翻訳（translate_program / translate_units）と build_cached が、ヒープ予約失敗や小上限での
// ResourceLimit / std::bad_alloc を未捕捉で漏らさず、heap_exhausted と終了コード 2 で安全に返すことを確かめる。
// また clang-cl 向けに生成 CMakeLists.txt が CMAKE_CXX_COMPILER_FRONTEND_VARIANT を見ることも確かめる。
#include "harness.hpp"

#include "codegen/build.hpp"
#include "codegen/codegen.hpp"
#include "codegen/project.hpp"
#include "mosa/heap_option.hpp"
#include "mosa/mosa.hpp"
#include "mosa/path_text.hpp"

#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>

namespace {

const std::filesystem::path kTmp = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp" / "mosac_oom";

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out{path, std::ios::binary};
  out << text;
}

bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

const mosa::codegen::ProjectFile* find_file(const mosa::codegen::Project& project, std::string_view name) {
  for (const auto& file : project.files) {
    if (file.name == name) return &file;
  }
  return nullptr;
}

// 未捕捉例外をクラッシュではなくテスト失敗として記録するための補助。
template <typename F>
void expect_no_throw(std::string_view label, F&& body) {
  try {
    body();
  } catch (const std::exception& error) {
    mosa_test::check(false, std::string{label} + ": escaped exception: " + error.what());
  } catch (...) {
    mosa_test::check(false, std::string{label} + ": escaped unknown exception");
  }
}

void check_translate_program_reserve_fail(const std::filesystem::path& source) {
  expect_no_throw("translate_program reserve fail", [&]() {
    mosa::codegen::ProjectOptions options;
    options.heap_limit = std::numeric_limits<std::size_t>::max();
    const auto project = mosa::codegen::translate_program(mosa::utf8_from_path(source), options);
    mosa_test::check(!project.ok && project.heap_exhausted, "reserve fail sets !ok and heap_exhausted");
    mosa_test::check(has(project.diagnostic, "MiB") && has(project.diagnostic, "MOSA_HEAP_MAX"),
                     "reserve fail mentions MiB and MOSA_HEAP_MAX: " + project.diagnostic);
  });
}

void check_translate_program_small_limits(const std::filesystem::path& source, bool library, std::string_view label) {
  constexpr std::array<std::size_t, 5> kLimits{16, 64, 256, 1024, 4096};
  for (const std::size_t limit : kLimits) {
    const std::string tag = std::string{label} + " limit=" + std::to_string(limit);
    expect_no_throw(tag, [&]() {
      mosa::codegen::ProjectOptions options;
      options.library = library;
      options.heap_limit = limit;
      const auto project = mosa::codegen::translate_program(mosa::utf8_from_path(source), options);
      mosa_test::check(project.ok || project.heap_exhausted,
                       tag + ": unexpected non-heap failure: " + project.diagnostic);
      if (!project.ok) {
        mosa_test::check(has(project.diagnostic, "MiB"), tag + ": missing MiB: " + project.diagnostic);
      }
    });
  }
}

void check_translate_program_oom() {
  const std::filesystem::path plain = kTmp / "prog.pl";
  const std::filesystem::path undef = kTmp / "undef.pl";
  const std::filesystem::path lib = kTmp / "mylib.pl";
  write_file(plain, "p(a).\np(b) :- q(1).\nq(X) :- X > 0.\n");
  write_file(undef, "main :- missing_pred_one(1, 2), missing_pred_two(a).\n");
  write_file(lib, ":- module(mylib, [item/1]).\nitem(f(1, 2, 3)).\nitem(g(X)) :- item(X).\n");
  check_translate_program_reserve_fail(plain);
  check_translate_program_small_limits(plain, false, "plain");
  check_translate_program_small_limits(undef, false, "undef");
  check_translate_program_small_limits(lib, true, "library");
}

void check_translate_units_oom() {
  const std::filesystem::path dir = kTmp / "units";
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  write_file(dir / "sample.pl", "test_pred(1).\ntest_pred(2) :- test_pred(1).\n");
  expect_no_throw("translate_units reserve fail", [&]() {
    mosa::codegen::ProjectOptions options;
    options.heap_limit = std::numeric_limits<std::size_t>::max();
    const auto project = mosa::codegen::translate_units(mosa::utf8_from_path(dir), options);
    mosa_test::check(!project.ok && project.heap_exhausted, "units reserve fail sets !ok and heap_exhausted");
    mosa_test::check(has(project.diagnostic, "MiB") && has(project.diagnostic, "MOSA_HEAP_MAX"),
                     "units reserve fail mentions MiB and MOSA_HEAP_MAX: " + project.diagnostic);
  });
  constexpr std::array<std::size_t, 3> kLimits{64, 1024, 4096};
  for (const std::size_t limit : kLimits) {
    const std::string tag = "translate_units limit=" + std::to_string(limit);
    expect_no_throw(tag, [&]() {
      mosa::codegen::ProjectOptions options;
      options.heap_limit = limit;
      const auto project = mosa::codegen::translate_units(mosa::utf8_from_path(dir), options);
      mosa_test::check(project.ok || project.heap_exhausted,
                       tag + ": unexpected non-heap failure: " + project.diagnostic);
    });
  }
}

void check_build_cached_oom() {
  const std::filesystem::path source = kTmp / "build_oom.pl";
  write_file(source, "main :- true.\n");
  expect_no_throw("build_cached reserve fail", [&]() {
    mosa::codegen::BuildRequest request;
    request.source = mosa::utf8_from_path(source);
    request.heap_limit = std::numeric_limits<std::size_t>::max();
    const auto built = mosa::codegen::build_cached(request);
    mosa_test::check(built.code == 2, "build_cached reserve fail returns exit code 2, got " + std::to_string(built.code));
  });
}

void check_call_warnings_heap_behavior() {
  const std::filesystem::path source = kTmp / "warn_heap.pl";
  std::string body = ":- module(warn_heap, [entry/0]).\nentry :-\n";
  for (int i = 1; i <= 20; ++i) {
    body += "  missing_pred_" + std::to_string(i) + "(1)" + (i == 20 ? ".\n" : ",\n");
  }
  write_file(source, body);
  constexpr std::size_t kLimit = 4096;
  mosa::TranslationLog log;
  auto machine = mosa::Machine::create(kLimit);
  mosa::Impl& impl = mosa::engine_impl(*machine);
  {
    mosa::codegen::TranslationScope scope(impl, log);
    mosa_test::check(machine->consult(mosa::utf8_from_path(source)), "warn_heap consult succeeds");
  }
  const mosa::codegen::DisplayNames names{mosa::utf8_from_path(source)};
  // 残りちょうど 3 語（structure("/", 2) 1 回分）で 20 個の未定義警告が truncate により OOM せず通ることを確かめる。
  const std::size_t mark = impl.heap.size();
  const std::size_t avail = impl.heap.limit() - mark - impl.heap.held();
  mosa_test::check(avail >= 3, "warn_heap has at least 3 words available");
  if (avail < 3) return;
  impl.heap.hold(avail - 3);
  expect_no_throw("call_warnings truncates temporary cells across 20 warnings", [&]() {
    const auto lines = mosa::codegen::call_warnings(impl, log, names);
    mosa_test::check(lines.size() == 20, "call_warnings returns all 20 warnings with 3 words left");
    mosa_test::check(impl.heap.size() == mark, "call_warnings restores heap size after dynamic_indicator");
  });
  // 残り 2 語まで詰めると dynamic_indicator が ResourceLimit を確実に送出することを確かめる。
  impl.heap.hold(1);
  bool caught_heap = false;
  try {
    static_cast<void>(mosa::codegen::call_warnings(impl, log, names));
  } catch (...) {
    caught_heap = mosa::is_heap_exhaustion();
  }
  mosa_test::check(caught_heap, "call_warnings throws heap exhaustion with 2 words left");
}

void check_emit_module_oom() {
  const std::filesystem::path source = kTmp / "emit_oom.pl";
  // ゴール位置の変数は ClauseText の ir_to_term が call(X) へ展開するため、consult より emit_module の方が多くヒープを要する。
  write_file(source,
             ":- module(emit_oom, [p/1]).\n"
             "p(X) :- X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,\n"
             "        X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X.\n");
  const std::string path = mosa::utf8_from_path(source);
  auto consult_ok = [&](std::size_t limit) {
    try {
      auto machine = mosa::Machine::create(limit);
      return machine->consult(path);
    } catch (...) {
      return false;
    }
  };
  auto translate = [&](std::size_t limit) {
    mosa::codegen::ProjectOptions options;
    options.library = true;
    options.check_calls = false;
    options.heap_limit = limit;
    return mosa::codegen::translate_program(path, options);
  };
  mosa_test::check(translate(4096).ok, "emit_oom succeeds with ample limit");
  std::size_t lo = 1;
  std::size_t hi = 4096;
  while (lo < hi) {
    const std::size_t mid = lo + (hi - lo) / 2;
    if (consult_ok(mid)) hi = mid;
    else lo = mid + 1;
  }
  mosa_test::check(consult_ok(lo), "emit_oom consult succeeds at boundary limit=" + std::to_string(lo));
  expect_no_throw("emit_module OOM", [&]() {
    const auto emitted = translate(lo);
    mosa_test::check(!emitted.ok && emitted.heap_exhausted,
                     "emit_module OOM caught at limit=" + std::to_string(lo) + ": " + emitted.diagnostic);
    mosa_test::check(has(emitted.diagnostic, "MiB"), "emit_module OOM reports MiB: " + emitted.diagnostic);
  });
}

void check_cmake_clang_cl_options() {
  const std::filesystem::path source = kTmp / "cmake_check.pl";
  write_file(source, "main :- true.\n");
  const auto project = mosa::codegen::translate_program(mosa::utf8_from_path(source), {});
  mosa_test::check(project.ok, "cmake_check ok: " + project.diagnostic);
  const auto* cmake = find_file(project, "CMakeLists.txt");
  constexpr std::string_view kFrontend = "CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL \"MSVC\"";
  constexpr std::string_view kPthread = "if(UNIX AND NOT APPLE)\n  target_link_options(";
  mosa_test::check(cmake != nullptr && has(cmake->text, kFrontend) && has(cmake->text, kPthread),
                   "generated CMakeLists.txt checks MSVC frontend variant and Unix -pthread");
  const std::string plain = mosa::codegen::cmake_plain_text("demo", "main.cpp", "/tmp/rt");
  mosa_test::check(has(plain, kFrontend) && has(plain, "target_link_options(demo PRIVATE -pthread)"),
                   "cmake_plain_text checks MSVC frontend variant and Unix -pthread");
}

}  // namespace

int main() {
  std::error_code error;
  std::filesystem::remove_all(kTmp, error);
  std::filesystem::create_directories(kTmp, error);
  check_translate_program_oom();
  check_translate_units_oom();
  check_build_cached_oom();
  check_call_warnings_heap_behavior();
  check_emit_module_oom();
  check_cmake_clang_cl_options();
  return mosa_test::failures() == 0 ? 0 : 1;
}
