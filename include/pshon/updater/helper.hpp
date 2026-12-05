#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "pshon/updater/installer.hpp"
#include "pshon/updater/log.hpp"
#include "pshon/updater/package.hpp"

namespace pshon::updater {

inline constexpr int helper_exit_ok = 0;
inline constexpr int helper_exit_failed = 1;
inline constexpr int helper_exit_usage = 2;
inline constexpr int helper_exit_busy = 3;
inline constexpr int helper_exit_cancelled = 4;

struct helper_config_t {
  std::string m_app_name;
  std::string m_instance_lock;
  std::filesystem::path m_restart_executable;
  std::string m_work_dir_name = ".pshon_update";
  std::vector<std::string> m_install_last;
  package_rules_t m_rules;
  install_verifier_t m_verify_installed;
  log_sink_t m_log;
  uint32_t m_exit_timeout_ms = 120000;
  std::string m_failure_hint = "see the updater log";
};

struct helper_request_t {
  std::filesystem::path m_helper;
  std::filesystem::path m_staging;
  std::filesystem::path m_target;
  semver_t m_version;
  uint32_t m_pid = 0;
  std::filesystem::path m_result;
  std::filesystem::path m_cleanup;
  bool m_restart = false;
  std::string m_restart_args;
};

[[nodiscard]] std::vector<std::string> helper_arguments(const helper_request_t& request);
[[nodiscard]] int run_helper(const helper_config_t& config, const std::vector<std::string>& args);

}  // namespace pshon::updater
