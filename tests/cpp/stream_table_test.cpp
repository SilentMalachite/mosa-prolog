// H-4 / ADR 0005 改訂: StreamTable の定数メモリ・非再利用・閉鎖済み別名・開順列挙・誤り順序を検証する。
#include "harness.hpp"
#include "machine/internal.hpp"
#include "mosa/machine.hpp"
#include "mosa/path_text.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::string prolog_path(const std::filesystem::path& path) {
  std::string out = "'";
  for (const char ch : mosa::utf8_from_path(path)) {
    if (ch == '\'') out += "''";
    else if (ch == '\\') out += "\\\\";
    else out.push_back(ch);
  }
  out.push_back('\'');
  return out;
}

void check_with_output_to_loop() {
  auto machine = mosa::Machine::create();
  constexpr const char* kProg =
      "cap(0) :- !.\n"
      "cap(N) :- with_output_to(atom(_), write(x)), N1 is N - 1, cap(N1).\n";
  mosa_test::check(machine->load_program(kProg).ok, "table: cap loads");
  const auto& impl = mosa::engine_impl(*machine);
  const auto t0 = std::chrono::steady_clock::now();
  const auto first = machine->query("cap(50000).");
  const auto t1 = std::chrono::steady_clock::now();
  const auto second = machine->query("cap(50000).");
  const auto t2 = std::chrono::steady_clock::now();
  mosa_test::check(first.kind == mosa::StopKind::Success && second.kind == mosa::StopKind::Success,
                   "table: 100000 with_output_to calls succeed");
  mosa_test::check(impl.streams.open_count() == 3,
                   "table: open_count stays 3, got " + std::to_string(impl.streams.open_count()));
  mosa_test::check(impl.streams.next_id() == 100003,
                   "table: next_id monotonically advances to 100003, got " + std::to_string(impl.streams.next_id()));
  const double d1 = std::chrono::duration<double>(t1 - t0).count();
  const double d2 = std::chrono::duration<double>(t2 - t1).count();
  mosa_test::check(d2 <= d1 * 4.0 + 0.5,
                   "table: second 50k should stay linear (d1=" + std::to_string(d1) + "s, d2=" + std::to_string(d2) +
                       "s)");
}

void check_print_portray_loop() {
  auto machine = mosa::Machine::create();
  constexpr const char* kProg =
      "portray(p(X)) :- write(q(X)).\n"
      "ploop(0) :- !.\n"
      "ploop(N) :- with_output_to(atom(_), print(p(a))), N1 is N - 1, ploop(N1).\n";
  mosa_test::check(machine->load_program(kProg).ok, "table: ploop loads");
  const auto& impl = mosa::engine_impl(*machine);
  const auto stop = machine->query("ploop(10000).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "table: 10000 print/portray calls succeed");
  mosa_test::check(impl.streams.open_count() == 3,
                   "table: portray loop keeps open_count 3, got " + std::to_string(impl.streams.open_count()));
  mosa_test::check(impl.streams.next_id() >= 20003, "table: portray loop consumes unique IDs");
}

void check_closed_handle_not_reused() {
  auto machine = mosa::Machine::create();
  const auto stop = machine->query(
      "open_string(a, S), close(S), open_string(b, T), S \\== T, close(T), "
      "catch(get_char(S, _), error(E1, _), true), E1 == existence_error(stream, S), "
      "catch(write(S, x), error(E2, _), true), E2 == existence_error(stream, S), "
      "catch(close(S), error(E3, _), true), E3 == existence_error(stream, S), "
      "catch(set_input(S), error(E4, _), true), E4 == existence_error(stream, S), "
      "catch(stream_property(S, mode(_)), error(E5, _), true), E5 == existence_error(stream, S), "
      "catch(current_input(S), error(E6, _), true), E6 == domain_error(stream, S), "
      "catch(current_output(S), error(E7, _), true), E7 == domain_error(stream, S).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "table: closed handle is not reused and keeps ISO errors");
}

void check_closed_alias_lifecycle(const std::filesystem::path& file) {
  {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "abc";
  }
  const std::string p = prolog_path(file);
  auto machine = mosa::Machine::create();
  const auto stop = machine->query(
      "open(" + p + ", read, _, [alias(tbl_a)]), close(tbl_a), "
      "catch(open('/no/such/mosa-tbl-missing', read, _, [alias(tbl_a)]), "
      "      error(existence_error(source_sink, _), _), true), "
      "catch(get_char(tbl_a, _), error(E1, _), true), E1 == existence_error(stream, tbl_a), "
      "catch(current_input(tbl_a), error(E2, _), true), E2 == domain_error(stream, tbl_a), "
      "open(" + p + ", read, _, [alias(tbl_a)]), get_char(tbl_a, C), C == a, close(tbl_a), "
      "catch(get_char(tbl_a, _), error(E3, _), true), E3 == existence_error(stream, tbl_a).");
  mosa_test::check(stop.kind == mosa::StopKind::Success, "table: closed alias lifecycle preserved");
  mosa_test::check(mosa::engine_impl(*machine).streams.open_count() == 3, "table: open_count back to 3");
}

void check_open_order_and_error_order() {
  auto machine = mosa::Machine::create();
  const auto order = machine->query(
      "open_string(a, S1), open_string(b, S2), open_string(c, S3), close(S2), "
      "findall(S, stream_property(S, mode(_)), Ss), "
      "Ss == ['$stream'(0), '$stream'(1), '$stream'(2), S1, S3], "
      "close(S1), close(S3).");
  mosa_test::check(order.kind == mosa::StopKind::Success, "table: stream_property enumerates open order");

  const auto err_order = machine->query(
      "open_string(a, S), close(S), "
      "catch(read_term(S, _, bar), error(E1, _), true), E1 == type_error(list, bar), "
      "catch(write_term(S, x, bar), error(E2, _), true), E2 == type_error(list, bar), "
      "catch(read_term(S, _, []), error(E3, _), true), E3 == existence_error(stream, S), "
      "catch(write_term(S, x, []), error(E4, _), true), E4 == existence_error(stream, S).");
  mosa_test::check(err_order.kind == mosa::StopKind::Success,
                   "table: option type errors precede closed-stream existence_error");
}

}  // namespace

int main() {
  const std::filesystem::path dir = std::filesystem::path{MOSA_SOURCE_DIR} / "tests" / "tmp";
  std::filesystem::create_directories(dir);
  check_with_output_to_loop();
  check_print_portray_loop();
  check_closed_handle_not_reused();
  check_closed_alias_lifecycle(dir / "stream_table_alias.txt");
  check_open_order_and_error_order();
  return mosa_test::failures();
}
