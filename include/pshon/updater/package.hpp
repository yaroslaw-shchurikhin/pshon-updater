#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pshon/updater/release.hpp"
#include "pshon/updater/version.hpp"

namespace pshon::updater {

using package_verifier_t =
    std::function<std::string(const std::filesystem::path& root, const semver_t& expected)>;

struct package_rules_t {
  std::string m_root;
  host_platform_t m_platform = host_platform();
  bool m_flat = false;
  std::vector<std::string> m_allowed;
  std::vector<std::string> m_required;
  std::vector<std::string> m_not_installed;
  std::string m_manifest;
  bool m_allow_symlinks = false;
  bool m_skip_appledouble = true;
  uint64_t m_max_entry_size = 512ull << 20;
  uint64_t m_max_total_size = 2ull << 30;
  uint32_t m_max_entries = 20000;
  package_verifier_t m_verify;
};

struct staged_file_t {
  std::string m_name;
  uint64_t m_size = 0;
  std::string m_sha256;
  uint32_t m_mode = 0;
  std::string m_link;
};

struct staged_update_t {
  semver_t m_version;
  std::vector<staged_file_t> m_files;

  [[nodiscard]] std::vector<std::string> top_level_entries(const package_rules_t& rules) const;
};

struct stage_result_t {
  bool m_ok = false;
  std::string m_error;
  staged_update_t m_update;
};

inline constexpr std::string_view staged_manifest_name = "update.json";

[[nodiscard]] bool is_safe_relative_path(std::string_view name);
[[nodiscard]] stage_result_t stage_package(const std::filesystem::path& archive,
                                           const std::filesystem::path& staging, const semver_t& expected,
                                           const package_rules_t& rules);
[[nodiscard]] std::optional<staged_update_t> load_staged_update(const std::filesystem::path& staging,
                                                                const package_rules_t& rules, std::string* error);

}  // namespace pshon::updater
