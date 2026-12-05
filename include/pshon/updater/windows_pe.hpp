#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "pshon/updater/version.hpp"

namespace pshon::updater {

inline constexpr uint16_t pe_machine_amd64 = 0x8664;
inline constexpr uint16_t pe_machine_arm64 = 0xAA64;

[[nodiscard]] std::optional<uint16_t> pe_machine(const std::filesystem::path& p);
[[nodiscard]] std::optional<semver_t> read_product_version(const std::filesystem::path& p);

}  // namespace pshon::updater
