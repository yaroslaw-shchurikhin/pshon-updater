#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pshon::updater {

struct semver_t {
  uint32_t m_major = 0;
  uint32_t m_minor = 0;
  uint32_t m_patch = 0;
  std::string m_prerelease;

  [[nodiscard]] std::string str() const;
  [[nodiscard]] std::string tag() const;
  [[nodiscard]] bool is_prerelease() const { return !m_prerelease.empty(); }

  friend bool operator==(const semver_t& a, const semver_t& b) = default;
  friend std::strong_ordering operator<=>(const semver_t& a, const semver_t& b);
};

[[nodiscard]] std::optional<semver_t> parse_semver(std::string_view text);

}  // namespace pshon::updater
