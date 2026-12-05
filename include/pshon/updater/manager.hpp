#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "pshon/updater/download.hpp"
#include "pshon/updater/http.hpp"
#include "pshon/updater/log.hpp"
#include "pshon/updater/package.hpp"
#include "pshon/updater/release.hpp"
#include "pshon/updater/version.hpp"

namespace pshon::updater {

enum class update_state_t : uint8_t {
  idle,
  checking,
  up_to_date,
  no_releases,
  available,
  downloading,
  verifying,
  ready,
  error,
};

enum class install_mode_t : uint8_t {
  portable,
  needs_elevation,
  development,
  unsupported,
  read_only,
};

enum class update_policy_t : uint8_t {
  manual,
  notify,
  download,
};

struct update_status_t {
  update_state_t m_state = update_state_t::idle;
  semver_t m_current;
  std::optional<release_t> m_release;
  std::string m_message;
  download_progress_t m_progress;
  std::string m_stage;
  int64_t m_last_checked = 0;
  bool m_digest_checked = false;
  bool m_auto = false;
  std::string m_last_install;
  bool m_last_install_ok = true;
};

struct updater_config_t {
  std::string m_app_name;
  semver_t m_current;
  update_source_t m_source;
  std::string m_asset_pattern;
  host_platform_t m_platform = host_platform();
  std::string m_checksums_asset;
  bool m_require_checksum = true;
  download_options_t m_download;
  std::filesystem::path m_updates_dir;
  std::filesystem::path m_install_dir;
  std::filesystem::path m_helper;
  std::vector<std::string> m_development_markers = {"build.ninja", "meson-info"};
  std::filesystem::path m_executable_dir;
  package_rules_t m_package;
  std::chrono::seconds m_check_interval{0};
  http_client_factory_t m_client_factory;
  log_sink_t m_log;
};

class update_manager_t {
 public:
  explicit update_manager_t(updater_config_t config);
  ~update_manager_t();
  update_manager_t(const update_manager_t&) = delete;
  update_manager_t& operator=(const update_manager_t&) = delete;

  void set_on_event(std::function<void()> on_event);
  void load_state();

  bool check(bool download_if_available, bool automatic = false);
  bool download();
  void cancel();
  void dismiss();
  bool run_automatic(update_policy_t policy);
  [[nodiscard]] bool check_due(int64_t now) const;

  [[nodiscard]] bool busy() const;
  [[nodiscard]] update_status_t status() const;
  [[nodiscard]] std::optional<semver_t> ready_version() const;
  void wait_idle();

  [[nodiscard]] const updater_config_t& config() const { return m_config; }
  [[nodiscard]] std::filesystem::path updates_dir() const { return m_config.m_updates_dir; }
  [[nodiscard]] std::filesystem::path staging_dir(const semver_t& v) const;
  [[nodiscard]] std::filesystem::path result_file() const;

  [[nodiscard]] install_mode_t install_mode() const;
  [[nodiscard]] std::string install_mode_text(install_mode_t mode) const;
  [[nodiscard]] std::string launch_installer(uint32_t pid, bool restart, const std::string& restart_args) const;

 private:
  void run_check(std::stop_token stop, bool download_if_available);
  void run_download(std::stop_token stop);
  void set(const std::function<void(update_status_t&)>& change);
  void notify();
  void save_cache(const check_cache_t& cache, int64_t checked);
  void log(log_level_t level, const std::string& text) const;

  updater_config_t m_config;
  std::function<void()> m_on_event;
  mutable std::mutex m_mutex;
  std::condition_variable m_idle;
  update_status_t m_status;
  check_cache_t m_cache;
  bool m_running = false;
  std::jthread m_thread;
};

}  // namespace pshon::updater
