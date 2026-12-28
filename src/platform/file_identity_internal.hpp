#pragma once

// file_identity.cpp と file_identity_win.cpp だけが共有する内部宣言。OS ごとの分岐は src/platform/ だけに置く。
#include "mosa/file_identity.hpp"

#include <cstdint>
#include <optional>

namespace mosa::file_identity_detail {

struct ProbeResult {
  IdentityProbeStatus status = IdentityProbeStatus::Error;
  FileIdentity identity{};
};

std::optional<ProbeResult> run_probe_hook() noexcept;
void close_raw(std::uintptr_t raw, bool& open) noexcept;

}  // namespace mosa::file_identity_detail
