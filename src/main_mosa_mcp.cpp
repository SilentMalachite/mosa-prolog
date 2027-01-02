#include "mosa/command_line.hpp"
#include "mosa/console.hpp"
#include "mosa/heap.hpp"
#include "mosa/heap_option.hpp"
#include "mcp/mcp.hpp"
#include "mosa/messages.hpp"
#include "mosa/path_text.hpp"
#include "mosa/version.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::uint64_t kMaxStepsLimit = 10000000;

void print_usage(std::ostream& out) {
  out << mosa::render_message_fresh(mosa::default_message_language(), "mosa_mcp_usage") << '\n';
}

bool parse_max_steps(std::string_view text, std::uint64_t& out) {
  std::uint64_t val = 0;
  const auto res = std::from_chars(text.data(), text.data() + text.size(), val);
  if (res.ec != std::errc{} || res.ptr != text.data() + text.size() || val < 1 || val > kMaxStepsLimit) {
    return false;
  }
  out = val;
  return true;
}

bool parse_args(std::span<const std::string_view> args, mosa::McpServerConfig& config, bool& version, bool& help) {
  if (args.size() == 2 && args[1] == "--version") {
    version = true;
    return true;
  }
  if (args.size() == 2 && (args[1] == "--help" || args[1] == "-h")) {
    help = true;
    return true;
  }
  for (std::size_t i = 1; i < args.size(); ++i) {
    const std::string_view arg = args[i];
    if (arg == "--heap-max" && i + 1 < args.size()) {
      const auto words = mosa::parse_heap_max_mib(args[++i]);
      if (!words) return false;
      config.heap_limit = *words;
    } else if (arg == "--max-steps" && i + 1 < args.size()) {
      if (!parse_max_steps(args[++i], config.default_max_steps)) return false;
    } else if (arg == "--allow-dir" && i + 1 < args.size()) {
      std::error_code ec;
      const auto dir = std::filesystem::weakly_canonical(mosa::path_from_utf8(args[++i]), ec);
      if (ec || !std::filesystem::is_directory(dir, ec) || ec) return false;
      config.allowed_dirs.push_back(dir);
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  mosa::McpServerConfig config;
  try {
    mosa::prepare_console();
    const std::vector<std::string> owned = mosa::command_line_utf8(argc, argv);
    const std::vector<std::string_view> args(owned.begin(), owned.end());
    bool version = false;
    bool help = false;
    if (!parse_args(args, config, version, help)) {
      print_usage(std::cerr);
      return 1;
    }
    if (version) {
      std::cout << mosa::version_line() << '\n';
      return 0;
    }
    if (help) {
      print_usage(std::cout);
      return 0;
    }
    return mosa::run_mcp_stdio(std::cin, std::cout, config);
  } catch (...) {
    if (!mosa::is_heap_exhaustion()) throw;
    std::cerr << mosa::render_message_fresh(mosa::default_message_language(), mosa::heap_stop_key(),
                                            std::array{mosa::heap_limit_mib_text(config.heap_limit)})
              << '\n';
    return 2;
  }
}
