// BUG-10C。mosac の翻訳（translate_program / translate_units）と build_cached が、ヒープ予約失敗や小上限での
// ResourceLimit / std::bad_alloc を未捕捉で漏らさず、heap_exhausted と終了コード 2 で安全に返すことを確かめる。
// また clang-cl 向けに生成 CMakeLists.txt が CMAKE_CXX_COMPILER_FRONTEND_VARIANT を見ることも確かめる。
#include "harness.hpp"

#include "codegen/build.hpp"
#include "codegen/codegen.hpp"
#include "codegen/project.hpp"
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

void check_cmake_clang_cl_options() {
  const std::filesystem::path source = kTmp / "cmake_check.pl";
  write_file(source, "main :- true.\n");
  const auto project = mosa::codegen::translate_program(mosa::utf8_from_path(source), {});
  mosa_test::check(project.ok, "cmake_check ok: " + project.diagnostic);
  const auto* cmake = find_file(project, "CMakeLists.txt");
  constexpr std::string_view kFrontend = "CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL \"MSVC\"";
  mosa_test::check(cmake != nullptr && has(cmake->text, kFrontend),
                   "generated CMakeLists.txt checks MSVC frontend variant for clang-cl");
  const std::string plain = mosa::codegen::cmake_plain_text("demo", "main.cpp", "/tmp/rt");
  mosa_test::check(has(plain, kFrontend), "cmake_plain_text checks MSVC frontend variant for clang-cl");
}

}  // namespace

int main() {
  std::error_code error;
  std::filesystem::remove_all(kTmp, error);
  std::filesystem::create_directories(kTmp, error);
  check_translate_program_oom();
  check_translate_units_oom();
  check_build_cached_oom();
  check_cmake_clang_cl_options();
  return mosa_test::failures() == 0 ? 0 : 1;
}
