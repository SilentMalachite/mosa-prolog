cmake_minimum_required(VERSION 3.25)

project(mosa VERSION 0.6.0 LANGUAGES CXX)

# include/mosa/version.hpp の定数と project VERSION が食い違うと版表示と旗がずれるので、構成時に止める。
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/mosa/version.hpp" mosa_version_lines REGEX "kVersion(Major|Minor|Patch) = [0-9]+;")
set(mosa_header_version "")
foreach(mosa_line IN LISTS mosa_version_lines)
  string(REGEX REPLACE ".*= ([0-9]+);.*" "\\1" mosa_part "${mosa_line}")
  list(APPEND mosa_header_version "${mosa_part}")
endforeach()
list(JOIN mosa_header_version "." mosa_header_version)
if(NOT mosa_header_version STREQUAL PROJECT_VERSION)
  message(FATAL_ERROR "include/mosa/version.hpp の版 (${mosa_header_version}) が project VERSION (${PROJECT_VERSION}) と違う")
endif()
# version.hpp だけを直したビルドでも、この確かめを構成し直して流す（レビュー L-44）。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS include/mosa/version.hpp)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# 既定の静的リンク（SPEC 第6節）。MSVC の C++ 実行時ライブラリも静的（/MT）にし、mosac build の実行ファイルが
# DLL を要らないようにする。libmosa と生成コードの /MT と /MD がずれると LNK2038 でリンクできない。
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(mosa_warnings INTERFACE)
# clang-cl は CMAKE_CXX_COMPILER_ID が Clang で FRONTEND_VARIANT が MSVC。build_runtime が CMAKE_CXX_FLAGS を空にするため /EHsc もここに置く。
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(mosa_warnings INTERFACE /EHsc /W4 /WX /utf-8 /permissive- /Zc:__cplusplus)
else()
  target_compile_options(mosa_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror)
endif()

add_library(mosa_lib STATIC src/version.cpp)
target_include_directories(mosa_lib PUBLIC include)
set_target_properties(mosa_lib PROPERTIES OUTPUT_NAME mosa)
target_link_libraries(mosa_lib PUBLIC mosa_warnings)
if(UNIX AND NOT APPLE)
  # file_identity.cpp の SIGPIPE 抑止（F_SETNOSIGPIPE 非定義環境）が pthread_sigmask を使うため、
  # glibc < 2.34 や BSD 系でも未解決シンボルにならないよう -pthread を伝播させる（find_package は使わない）。
  target_compile_options(mosa_lib PUBLIC -pthread)
  target_link_options(mosa_lib PUBLIC -pthread)
endif()
if(WIN32 AND NOT CMAKE_CXX_FLAGS MATCHES "_WIN32_WINNT")
  # file_identity_win.cpp が Windows 8 以降の FileIdInfo / ExtendedFileIdType を使う。
  # MinGW-w64 等の既定（0x0601 以下）でも有効になるよう libmosa に 0x0602 を指定する（L-10）。
  target_compile_definitions(mosa_lib PRIVATE _WIN32_WINNT=0x0602)
endif()

add_executable(mosa src/main_mosa.cpp)
target_link_libraries(mosa PRIVATE mosa_lib)

add_executable(mosac src/main_mosac.cpp)
target_link_libraries(mosac PRIVATE mosa_lib)

add_executable(mosatest src/main_mosatest.cpp)
target_link_libraries(mosatest PRIVATE mosa_lib)

# mosa-mcp の JSON 層・サンドボックス・証明木記録・MCP サーバは libmosa へ混ぜず独立静的ライブラリに分離する（ADR 0033）。
add_library(mosa_mcp_lib STATIC
  src/mcp/json.cpp
  src/mcp/sandbox.cpp
  src/mcp/proof.cpp
  src/mcp/proof_diagnose.cpp
  src/mcp/tools_check.cpp
  src/mcp/tools_reason.cpp
  src/mcp/tools_whatif.cpp
  src/mcp/server.cpp
)
target_include_directories(mosa_mcp_lib PUBLIC src)
target_link_libraries(mosa_mcp_lib PUBLIC mosa_lib)

add_executable(mosa-mcp src/main_mosa_mcp.cpp)
target_link_libraries(mosa-mcp PRIVATE mosa_mcp_lib)

# library(...) は実行ファイルの隣の lib/ を探す（SPEC 第5節）。POST_BUILD は再リンクのときしか動かず、
# lib/*.pl だけを直したビルドで古い写しが残るので、ビルドのたびに写す目標にする。
# include/ も写す。mosac はビルド木の形では自分の隣で libmosa と include/ と pl/ を引く（計画 Task 5、Task 10）。
# copy_directory は写し先の余分なファイルを消さないので、先に写し先を消す。前は源から消した見出しが残り、生成コードの
# ビルドに渡った（レビュー L-44）。写すたびに時刻が新しくなるのは前の copy_directory と同じ。
add_custom_target(mosa_lib_dir ALL
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "$<TARGET_FILE_DIR:mosa>/lib" "$<TARGET_FILE_DIR:mosac>/include"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/lib" "$<TARGET_FILE_DIR:mosa>/lib"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/include" "$<TARGET_FILE_DIR:mosac>/include"
  VERBATIM)
foreach(command mosa mosac mosatest mosa-mcp)
  add_dependencies(${command} mosa_lib_dir)
endforeach()

target_sources(mosa_lib PRIVATE src/read/char_class.cpp src/read/fullwidth.cpp)
target_sources(mosa_lib PRIVATE src/read/lexer.cpp src/read/lexer_literal.cpp)
target_sources(mosa_lib PRIVATE src/read/operator_table.cpp)
target_sources(mosa_lib PRIVATE src/core/atom.cpp src/core/heap.cpp src/core/ir.cpp src/core/unify.cpp)
target_sources(mosa_lib PRIVATE src/core/bigint.cpp src/core/bigint_div.cpp src/core/bigint_text.cpp)
target_sources(mosa_lib PRIVATE src/read/reader.cpp src/read/reader_bracket.cpp src/read/reader_frames.cpp)
target_sources(mosa_lib PRIVATE src/write/writer.cpp src/write/writer_list.cpp)
target_sources(mosa_lib PRIVATE src/write/spelling.cpp src/write/term_equal.cpp)
target_sources(mosa_lib PRIVATE src/read/roundtrip.cpp)
target_sources(mosa_lib PRIVATE
  src/machine/engine.cpp
  src/machine/builtin_dispatch.cpp
  src/machine/materialize.cpp
  src/machine/query.cpp
  src/machine/gc.cpp
  src/machine/gc_mark.cpp
  src/machine/gc_compact.cpp
  src/machine/load.cpp
  src/machine/load_use.cpp
  src/machine/load_clauses.cpp
  src/machine/dcg.cpp
  src/machine/native.cpp
  src/machine/native_redo.cpp
  src/machine/native_control.cpp
  src/machine/native_main.cpp
  src/machine/native_library.cpp
  src/machine/load_directive.cpp
  src/machine/load_meta.cpp
  src/machine/load_note.cpp
  src/machine/load_cond.cpp
  src/machine/load_flags.cpp
  src/module/module_table.cpp
  src/module/qualify.cpp
  src/module/target.cpp
  src/module/meta.cpp
  src/module/module_ops.cpp
  src/module/export_ops.cpp
  src/module/import.cpp
  src/module/library_path.cpp
  src/machine/load_path.cpp
  src/machine/compile.cpp
  src/machine/compile_data.cpp
  src/machine/compile_shared.cpp
  src/machine/choice.cpp
  src/machine/cut.cpp
  src/machine/catch.cpp
  src/machine/debug_box.cpp
  src/machine/debug_port.cpp
  src/machine/state_count.cpp
  src/machine/index.cpp
  src/machine/clause_list.cpp
  src/machine/pred_table.cpp
  src/machine/clause_store.cpp
  src/machine/answer.cpp
  src/machine/consult.cpp
  src/machine/goal_libraries.cpp
  src/machine/session.cpp
  src/machine/heap_option.cpp
  src/machine/messages.cpp
  src/machine/suite.cpp
  src/machine/iso_suite.cpp
  src/machine/lgt_file.cpp
  src/machine/lgt_load.cpp
  src/machine/lgt_shape.cpp
  src/machine/lgt_judge.cpp
  src/machine/lgt_check.cpp
  src/machine/lgt_approx.cpp
  src/machine/lgt_copy.cpp
  src/machine/lgt_exec.cpp
  src/machine/lgt_exec_env.cpp
  src/machine/lgt_build.cpp
  src/machine/lgt_cond.cpp
  src/machine/lgt_io.cpp
  src/machine/lgt_output.cpp
  src/machine/lgt_libs.cpp
  src/platform/terminal.cpp
  src/platform/exe_path.cpp
  src/platform/command_line.cpp
  src/platform/console.cpp
  src/platform/ui_language.cpp
  src/platform/process.cpp
  src/platform/address_range.cpp
  src/platform/toolchain.cpp
  src/platform/file_identity.cpp
  src/platform/file_identity_win.cpp
  src/machine/bench.cpp
  src/machine/bench_report.cpp
  src/machine/answer_text.cpp
  src/machine/diff.cpp
  src/machine/diff_main.cpp
  src/machine/diff_report.cpp
  src/machine/diff_tool.cpp
  src/machine/manual_parse.cpp
  src/machine/manual_markdown.cpp
  src/machine/manual_check.cpp
  src/builtins/errors.cpp
  src/builtins/types.cpp
  src/builtins/order.cpp
  src/builtins/lists.cpp
  src/builtins/format_float.cpp
  src/builtins/format_support.cpp
  src/builtins/dcg_translate.cpp
  src/builtins/case.cpp
  src/builtins/char_width.cpp
  src/builtins/terms.cpp
  src/builtins/control.cpp
  src/builtins/phrase.cpp
  src/builtins/subsumes.cpp
  src/builtins/arith.cpp
  src/builtins/arith_big.cpp
  src/builtins/arith_float.cpp
  src/builtins/arith_int.cpp
  src/builtins/atoms.cpp
  src/builtins/atoms_number.cpp
  src/builtins/atoms_sub.cpp
  src/builtins/flags.cpp
  src/builtins/statistics.cpp
  src/builtins/debugger_pred.cpp
  src/builtins/database.cpp
  src/builtins/database_scan.cpp
  src/builtins/database_sweep.cpp
  src/builtins/module_prop.cpp
  src/builtins/module_goal.cpp
  src/builtins/clause_term.cpp
  src/builtins/solutions.cpp
  src/builtins/solutions_answer.cpp
  src/builtins/solutions_goal.cpp
  src/builtins/streams.cpp
  src/builtins/stream_budget.cpp
  src/builtins/stream_close.cpp
  src/builtins/stream_prop.cpp
  src/builtins/chars.cpp
  src/builtins/bytes.cpp
  src/builtins/read_pred.cpp
  src/builtins/write_pred.cpp
  src/builtins/write_capture.cpp
  src/builtins/write_portray.cpp
  src/builtins/term_text.cpp
  src/builtins/global_vars.cpp
  src/builtins/cleanup.cpp
  src/builtins/operators.cpp
)
# mosac の翻訳器（計画 Task 4）。Machine の IR を読むので libmosa の中に置く。
target_sources(mosa_lib PRIVATE
  src/codegen/emit.cpp
  src/codegen/emit_dispatch.cpp
  src/codegen/emit_head.cpp
  src/codegen/emit_body.cpp
  src/codegen/emit_inline.cpp
  src/codegen/emit_control.cpp
  src/codegen/emit_walk.cpp
  src/codegen/mangle.cpp
  src/codegen/project.cpp
  src/codegen/project_main.cpp
  src/codegen/units.cpp
  src/codegen/check.cpp
  src/codegen/build.cpp
  src/codegen/cache.cpp
  src/codegen/runtime_layout.cpp
  src/codegen/archive.cpp
  src/codegen/dist.cpp
)
# mosac dist が書庫に入れる LICENSE と NOTICE の文面を、この木のファイルから作る（ADR 0023）。文面が変われば構成し直す。
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" MOSA_LICENSE_TEXT)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE" MOSA_NOTICE_TEXT)
configure_file(src/codegen/dist_texts.inc.in "${CMAKE_BINARY_DIR}/generated/dist/dist_texts.inc" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS LICENSE NOTICE)
target_include_directories(mosa_lib PRIVATE "${CMAKE_BINARY_DIR}/generated/dist")

# 実行時ライブラリの置き場所の鍵 <OS>-<arch>-<compiler>（SPEC 第6節、計画 Task 10）。綴りは mosac の runtime_abi
# （src/codegen/runtime_layout.cpp）と、mosac emit が出す CMakeLists.txt の既定と同じにする。構成（Debug/Release）は
# 鍵に入れない。インストールするのは Release だけで、mosac build --debug も Release の libmosa（MSVC は /MT）に結ぶ。
string(TOLOWER "${CMAKE_SYSTEM_NAME}" mosa_abi_os)
if(mosa_abi_os STREQUAL "darwin")
  set(mosa_abi_os macos)
endif()
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" mosa_abi_arch)
if(mosa_abi_arch MATCHES "^(amd64|x86_64|x64)$")
  set(mosa_abi_arch x86_64)
elseif(mosa_abi_arch MATCHES "^(arm64|aarch64)$")
  set(mosa_abi_arch arm64)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  set(mosa_abi_cxx clang)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set(mosa_abi_cxx gcc)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  set(mosa_abi_cxx msvc)
else()
  string(TOLOWER "${CMAKE_CXX_COMPILER_ID}" mosa_abi_cxx)
endif()
set(mosa_abi "${mosa_abi_os}-${mosa_abi_arch}-${mosa_abi_cxx}")
set(mosa_runtime_dest "lib/mosa/${mosa_abi}")
# パッケージを作る台本 cmake/package.cmake は、名前の <OS>-<arch> をビルド木の CMakeCache.txt のこの鍵から取る
# （リリース 0.1.0 Task 9）。版は project() が残す CMAKE_PROJECT_VERSION から取る。
set(MOSA_ABI "${mosa_abi}" CACHE INTERNAL "Runtime key <OS>-<arch>-<compiler> of this build")

# lib/*.pl の翻訳済みの単位（計画 Task 10）。作った mosac に emit --library を頼んで <語幹>.cpp を出し、ライブラリごとの
# 静的ライブラリ libmosa_pl_<語幹>.a（MSVC は mosa_pl_<語幹>.lib）にして mosac の隣の pl/ に置く。mosac build は
# use_module された物と文面の表だけを結ぶ。翻訳のとき library(_) は MOSA_LIB で渡したこの lib/ から読み、開発者の
# 環境の MOSA_LIB に左右されない。どのライブラリもほかのライブラリを use_module しうるので、依存は lib/*.pl 全部にする。
file(GLOB mosa_pl_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/lib/*.pl")
set(mosa_pl_units_dir "${CMAKE_BINARY_DIR}/pl_units")
set(mosa_pl_targets)
foreach(pl_source IN LISTS mosa_pl_sources)
  get_filename_component(pl_stem "${pl_source}" NAME_WE)
  add_custom_command(OUTPUT "${mosa_pl_units_dir}/${pl_stem}.cpp"
    COMMAND "${CMAKE_COMMAND}" -E env "MOSA_LIB=${CMAKE_SOURCE_DIR}/lib"
      "$<TARGET_FILE:mosac>" emit --library "${pl_source}" -o "${mosa_pl_units_dir}"
    DEPENDS mosac ${mosa_pl_sources}
    COMMENT "mosac emit --library ${pl_stem}.pl"
    VERBATIM)
  add_library(mosa_pl_${pl_stem} STATIC "${mosa_pl_units_dir}/${pl_stem}.cpp")
  target_link_libraries(mosa_pl_${pl_stem} PRIVATE mosa_lib)
  set_target_properties(mosa_pl_${pl_stem} PROPERTIES ARCHIVE_OUTPUT_DIRECTORY $<TARGET_FILE_DIR:mosac>/pl)
  list(APPEND mosa_pl_targets mosa_pl_${pl_stem})
endforeach()
add_custom_target(mosa_pl_units ALL DEPENDS ${mosa_pl_targets})

# インストールの形（SPEC 第6節）。bin/ に 3 コマンドと lib/*.pl（library(_) は実行ファイルの隣の lib/ を探す。SPEC 第5節）、
# lib/mosa/<OS>-<arch>-<compiler>/ に libmosa と include/mosa/ と翻訳済みの単位 pl/、lib/mosa/source/ に
# mosac build --runtime-source が ABI の合わないコンパイラで作り直すための源（tests/ は要らない。MOSA_BUILD_TESTS=OFF）。
# runtime は Release だけ入れる。鍵 <OS>-<arch>-<compiler> に構成が無いので、Debug の libmosa を同じ場所に入れると
# mosac build が取り違える（MSVC の /MTd は結べない）。
install(TARGETS mosa mosac mosatest mosa-mcp RUNTIME DESTINATION bin COMPONENT tools)
install(DIRECTORY lib/ DESTINATION bin/lib COMPONENT tools FILES_MATCHING PATTERN "*.pl" PATTERN "README.md")
install(TARGETS mosa_lib ARCHIVE DESTINATION ${mosa_runtime_dest} COMPONENT runtime CONFIGURATIONS Release)
install(DIRECTORY include/mosa DESTINATION ${mosa_runtime_dest}/include COMPONENT runtime CONFIGURATIONS Release)
install(TARGETS ${mosa_pl_targets} ARCHIVE DESTINATION ${mosa_runtime_dest}/pl COMPONENT runtime CONFIGURATIONS Release)
# LICENSE と NOTICE は、同梱の源を構成するとき mosac dist の文面になる（ADR 0023）。
install(FILES CMakeLists.txt LICENSE NOTICE DESTINATION lib/mosa/source COMPONENT source)
install(DIRECTORY src include lib DESTINATION lib/mosa/source COMPONENT source PATTERN ".DS_Store" EXCLUDE)
# 利用者向けの文書（リリース 0.1.0 Task 9）。根に置く README と CHANGELOG の docs/manual/… へのリンクがパッケージの中でも
# 通るよう、マニュアルはリポジトリと同じ docs/manual/ に置く。
install(FILES LICENSE NOTICE README.md README.ja.md CHANGELOG.md CHANGELOG.ja.md DESTINATION . COMPONENT docs)
install(DIRECTORY docs/manual/ DESTINATION docs/manual COMPONENT docs PATTERN ".DS_Store" EXCLUDE)

# テスト（tests/tests.cmake）。同梱の源から実行時ライブラリだけを作るとき（mosac build --runtime-source）は外す。
option(MOSA_BUILD_TESTS "Build the tests" ON)
if(MOSA_BUILD_TESTS)
  include(${CMAKE_SOURCE_DIR}/tests/tests.cmake)
endif()
