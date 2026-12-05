#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "pshon/updater/package.hpp"
#include "pshon/updater/version.hpp"

namespace pshon::updater {

using install_verifier_t =
    std::function<std::string(const std::filesystem::path& target, const semver_t& expected)>;

struct install_options_t {
  std::filesystem::path m_staging;
  std::filesystem::path m_target;
  semver_t m_expected;
  package_rules_t m_rules;
  std::string m_work_dir_name = ".pshon_update";
  std::vector<std::string> m_install_last;
  install_verifier_t m_verify_installed;
  int m_fail_after = -1;
};

struct install_result_t {
  bool m_ok = false;
  bool m_rolled_back = false;
  bool m_access_denied = false;
  std::string m_error;
  std::vector<std::string> m_log;
};

[[nodiscard]] install_result_t install_update(const install_options_t& options);
bool recover_interrupted_install(const std::filesystem::path& target, std::string_view work_dir_name,
                                 std::vector<std::string>* log);
[[nodiscard]] bool can_write_directory(const std::filesystem::path& dir);

}  // namespace pshon::updater
