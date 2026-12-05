#include "pshon/updater/manager.hpp"

#include <format>

#include <nlohmann/json.hpp>

#include "fs.hpp"
#include "pshon/updater/helper.hpp"
#include "pshon/updater/installer.hpp"
#include "pshon/updater/process.hpp"

namespace pshon::updater {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

int64_t unix_now() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string archive_label(std::string_view pattern) {
  return detail::lower(pattern).ends_with(".zip") ? "ZIP" : "archive";
}

}  // namespace

update_manager_t::update_manager_t(updater_config_t config) : m_config(std::move(config)) {
  m_status.m_current = m_config.m_current;
  m_config.m_download.m_require_checksum = m_config.m_require_checksum;
}

update_manager_t::~update_manager_t() {
  if (m_thread.joinable()) {
    m_thread.request_stop();
    m_thread.join();
  }
}

void update_manager_t::set_on_event(std::function<void()> on_event) {
  std::lock_guard lock(m_mutex);
  m_on_event = std::move(on_event);
}

fs::path update_manager_t::staging_dir(const semver_t& v) const {
  return updates_dir() / detail::from_utf8(v.str()) / "staging";
}

fs::path update_manager_t::result_file() const {
  return updates_dir() / "last_result.json";
}

void update_manager_t::log(log_level_t level, const std::string& text) const {
  if (m_config.m_log) {
    m_config.m_log(level, text);
  }
}

void update_manager_t::load_state() {
  std::lock_guard lock(m_mutex);
  if (const auto data = detail::read_file(updates_dir() / "check_cache.json", 4u << 20)) {
    const json doc = json::parse(*data, nullptr, false);
    if (doc.is_object()) {
      m_cache.m_etag = doc.value("etag", std::string{});
      m_cache.m_body = doc.value("body", std::string{});
      m_status.m_last_checked = doc.value("last_checked", int64_t{0});
      if (!m_cache.m_body.empty()) {
        if (auto r = select_release(m_cache.m_body, m_config.m_source.m_channel, nullptr)) {
          m_status.m_release = std::move(r);
        }
      }
    }
  }
  if (const auto data = detail::read_file(result_file(), 1u << 20)) {
    const json doc = json::parse(*data, nullptr, false);
    if (doc.is_object()) {
      m_status.m_last_install_ok = doc.value("ok", false);
      m_status.m_last_install = doc.value("message", std::string{});
      log(log_level_t::info, "Updates: last install result - " + m_status.m_last_install);
    }
    detail::remove_file(result_file());
  }
  if (m_status.m_release && m_status.m_release->m_version > m_status.m_current) {
    m_status.m_state = load_staged_update(staging_dir(m_status.m_release->m_version), m_config.m_package, nullptr)
                           ? update_state_t::ready
                           : update_state_t::available;
  }
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(detail::native(updates_dir()), ec)) {
    if (!entry.is_directory()) {
      continue;
    }
    const auto v = parse_semver(detail::utf8(entry.path().filename()));
    if (v && *v <= m_status.m_current) {
      detail::remove_tree(entry.path());
    }
  }
}

void update_manager_t::save_cache(const check_cache_t& cache, int64_t checked) {
  const json doc = {{"etag", cache.m_etag}, {"body", cache.m_body}, {"last_checked", checked}};
  (void)detail::make_dirs(updates_dir());
  (void)detail::write_file_atomic(updates_dir() / "check_cache.json", doc.dump());
}

void update_manager_t::set(const std::function<void(update_status_t&)>& change) {
  {
    std::lock_guard lock(m_mutex);
    change(m_status);
  }
  notify();
}

void update_manager_t::notify() {
  std::function<void()> on_event;
  {
    std::lock_guard lock(m_mutex);
    on_event = m_on_event;
  }
  if (on_event) {
    on_event();
  }
}

bool update_manager_t::busy() const {
  std::lock_guard lock(m_mutex);
  return m_running;
}

update_status_t update_manager_t::status() const {
  std::lock_guard lock(m_mutex);
  return m_status;
}

std::optional<semver_t> update_manager_t::ready_version() const {
  std::lock_guard lock(m_mutex);
  if (m_status.m_state == update_state_t::ready && m_status.m_release) {
    return m_status.m_release->m_version;
  }
  return std::nullopt;
}

void update_manager_t::wait_idle() {
  std::jthread t;
  {
    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [this] { return !m_running; });
    t = std::move(m_thread);
  }
  if (t.joinable()) {
    t.join();
  }
}

bool update_manager_t::check(bool download_if_available, bool automatic) {
  std::lock_guard lock(m_mutex);
  if (m_running) {
    return false;
  }
  if (m_thread.joinable()) {
    m_thread.join();
  }
  m_running = true;
  m_status.m_state = update_state_t::checking;
  m_status.m_stage = std::format("Checking {} Releases", m_config.m_source.m_label);
  m_status.m_message.clear();
  m_status.m_auto = automatic;
  m_thread = std::jthread([this, download_if_available](std::stop_token stop) { run_check(stop, download_if_available); });
  return true;
}

bool update_manager_t::download() {
  std::lock_guard lock(m_mutex);
  if (m_running || !m_status.m_release || m_status.m_release->m_version <= m_status.m_current) {
    return false;
  }
  if (m_thread.joinable()) {
    m_thread.join();
  }
  m_running = true;
  m_status.m_state = update_state_t::downloading;
  m_status.m_message.clear();
  m_status.m_progress = {};
  m_thread = std::jthread([this](std::stop_token stop) { run_download(stop); });
  return true;
}

void update_manager_t::cancel() {
  std::lock_guard lock(m_mutex);
  if (m_running) {
    m_thread.request_stop();
  }
}

void update_manager_t::dismiss() {
  std::lock_guard lock(m_mutex);
  if (!m_running && m_status.m_state == update_state_t::available) {
    m_status.m_state = update_state_t::idle;
  }
}

bool update_manager_t::check_due(int64_t now) const {
  std::lock_guard lock(m_mutex);
  if (m_running || (m_status.m_state == update_state_t::ready && m_status.m_release)) {
    return false;
  }
  const int64_t interval = m_config.m_check_interval.count();
  return interval <= 0 || m_status.m_last_checked <= 0 || now - m_status.m_last_checked >= interval;
}

bool update_manager_t::run_automatic(update_policy_t policy) {
  if (policy == update_policy_t::manual || !check_due(unix_now())) {
    return false;
  }
  return check(policy == update_policy_t::download, true);
}

void update_manager_t::run_check(std::stop_token stop, bool download_if_available) {
  check_cache_t cache;
  semver_t current;
  {
    std::lock_guard lock(m_mutex);
    cache = m_cache;
    current = m_status.m_current;
  }
  check_result_t r;
  try {
    const auto client = m_config.m_client_factory ? m_config.m_client_factory() : nullptr;
    if (!client) {
      r.m_error = "no HTTP client is available";
    } else {
      r = check_for_update(*client, m_config.m_source, current, cache, stop);
    }
  } catch (const std::exception& e) {
    r.m_error = e.what();
  }
  const int64_t now = unix_now();
  bool start_download = false;
  {
    std::lock_guard lock(m_mutex);
    m_status.m_stage.clear();
    if (stop.stop_requested()) {
      m_status.m_state = update_state_t::idle;
      m_status.m_message = "Check cancelled";
    } else if (r.m_status == check_status_t::error) {
      m_status.m_state = update_state_t::error;
      m_status.m_message = r.m_error;
    } else {
      m_status.m_last_checked = now;
      if (!r.m_body.empty()) {
        m_cache = {r.m_etag, r.m_body};
      }
      if (r.m_status == check_status_t::no_releases) {
        m_status.m_state = update_state_t::no_releases;
        m_status.m_release.reset();
      } else {
        m_status.m_release = r.m_release;
        if (r.m_status == check_status_t::up_to_date) {
          m_status.m_state = update_state_t::up_to_date;
        } else if (load_staged_update(staging_dir(r.m_release->m_version), m_config.m_package, nullptr)) {
          m_status.m_state = update_state_t::ready;
        } else {
          m_status.m_state = update_state_t::available;
          start_download = download_if_available;
        }
      }
    }
    if (start_download) {
      m_status.m_state = update_state_t::downloading;
      m_status.m_progress = {};
    } else {
      m_running = false;
      m_idle.notify_all();
    }
  }
  if (r.m_status != check_status_t::error && !stop.stop_requested()) {
    save_cache(m_cache, now);
  }
  log(r.m_status == check_status_t::error ? log_level_t::warning : log_level_t::info,
      std::format("Updates: check - {}", r.m_status == check_status_t::error       ? r.m_error
                                         : r.m_status == check_status_t::available ? "available " + r.m_release->m_tag
                                         : r.m_status == check_status_t::up_to_date ? std::string("up to date")
                                                                                    : std::string("no releases")));
  notify();
  if (start_download) {
    run_download(stop);
  }
}

void update_manager_t::run_download(std::stop_token stop) {
  release_t release;
  {
    std::lock_guard lock(m_mutex);
    release = *m_status.m_release;
  }
  auto finish = [&](update_state_t state, std::string message) {
    {
      std::lock_guard lock(m_mutex);
      m_status.m_state = state;
      m_status.m_message = std::move(message);
      m_status.m_stage.clear();
      m_running = false;
      m_idle.notify_all();
    }
    notify();
  };
  const std::string package_name = expand_asset_pattern(m_config.m_asset_pattern, release.m_version, m_config.m_platform);
  const release_asset_t* asset = find_asset(release, package_name);
  if (asset == nullptr) {
    finish(update_state_t::error, std::format("release {} has no {} - install it manually from {}", release.m_tag,
                                              package_name, m_config.m_source.m_label));
    return;
  }
  set([](update_status_t& s) { s.m_stage = "Downloading"; });
  const auto dir = updates_dir() / detail::from_utf8(release.m_version.str());
  download_result_t d;
  try {
    const auto client = m_config.m_client_factory ? m_config.m_client_factory() : nullptr;
    if (!client) {
      d.m_error = "no HTTP client is available";
    } else {
      download_options_t options = m_config.m_download;
      if (asset->m_sha256.empty() && !m_config.m_checksums_asset.empty()) {
        const std::string sums_name = expand_asset_pattern(m_config.m_checksums_asset, release.m_version, m_config.m_platform);
        if (const release_asset_t* sums = find_asset(release, sums_name)) {
          std::string error;
          if (const auto text = fetch_checksums(*client, m_config.m_source, *sums, stop, &error)) {
            if (const auto sha = find_checksum(*text, asset->m_name)) {
              options.m_expected_sha256 = *sha;
            }
          } else {
            log(log_level_t::warning, "Updates: checksum file - " + error);
          }
        }
      }
      d = download_asset(*client, m_config.m_source, *asset, dir,
                         [&](const download_progress_t& p) { set([&](update_status_t& s) { s.m_progress = p; }); },
                         stop, options);
    }
  } catch (const std::exception& e) {
    d.m_error = e.what();
  }
  if (!d.m_ok) {
    finish(d.m_cancelled ? update_state_t::available : update_state_t::error,
           d.m_cancelled ? "Download cancelled" : d.m_error);
    log(log_level_t::warning, "Updates: download - " + d.m_error);
    return;
  }
  set([&](update_status_t& s) {
    s.m_state = update_state_t::verifying;
    s.m_stage = d.m_digest_checked ? "Verifying package (SHA-256 matched)" : "Verifying package";
    s.m_digest_checked = d.m_digest_checked;
  });
  const stage_result_t st = stage_package(d.m_file, staging_dir(release.m_version), release.m_version, m_config.m_package);
  detail::remove_file(d.m_file);
  if (!st.m_ok) {
    finish(update_state_t::error, "Package check failed: " + st.m_error);
    log(log_level_t::warning, "Updates: package check - " + st.m_error);
    return;
  }
  log(log_level_t::info, std::format("Updates: {} downloaded and verified ({})", release.m_tag,
                                     d.m_digest_checked ? "SHA-256 matched" : "no SHA-256 digest"));
  finish(update_state_t::ready,
         d.m_digest_checked ? std::string{} : std::format("{} did not provide a SHA-256 digest", m_config.m_source.m_label));
}

install_mode_t update_manager_t::install_mode() const {
  const fs::path exe_dir = m_config.m_executable_dir.empty() ? m_config.m_install_dir : m_config.m_executable_dir;
  fs::path probe = exe_dir;
  for (int depth = 0; depth < 4 && !probe.empty(); ++depth) {
    for (const auto& marker : m_config.m_development_markers) {
      if (detail::path_exists(probe / detail::from_utf8(marker))) {
        return install_mode_t::development;
      }
    }
    if (probe == probe.parent_path()) {
      break;
    }
    probe = probe.parent_path();
  }
  if (m_config.m_install_dir.empty() || !detail::path_exists(m_config.m_install_dir / m_config.m_helper)) {
    return install_mode_t::unsupported;
  }
  if (can_write_directory(m_config.m_install_dir)) {
    return install_mode_t::portable;
  }
  return elevation_supported() ? install_mode_t::needs_elevation : install_mode_t::read_only;
}

std::string update_manager_t::install_mode_text(install_mode_t mode) const {
  const std::string label = archive_label(m_config.m_asset_pattern);
  switch (mode) {
    case install_mode_t::portable: return "Portable folder - updated in place";
    case install_mode_t::needs_elevation:
      return "Protected folder - Windows asks for administrator approval (UAC) for the updater only";
    case install_mode_t::development:
      return std::format("Development build folder - automatic install is disabled, install the release {} manually",
                         label);
    case install_mode_t::unsupported:
      return std::format("{} is missing next to the program - install the release {}",
                         detail::utf8(m_config.m_helper.filename()), label);
    case install_mode_t::read_only:
      return std::format("The program folder is read-only - move {} to a writable folder or install the release {}",
                         m_config.m_app_name, label);
  }
  return {};
}

std::string update_manager_t::launch_installer(uint32_t pid, bool restart, const std::string& restart_args) const {
  const auto version = ready_version();
  if (!version) {
    return "no update is ready to install";
  }
  const install_mode_t mode = install_mode();
  if (mode != install_mode_t::portable && mode != install_mode_t::needs_elevation) {
    return install_mode_text(mode);
  }
  const auto runner_dir = updates_dir() / "runner";
  if (!detail::make_dirs(runner_dir)) {
    return std::format("cannot prepare the updater (error {})", detail::last_error());
  }
  const auto runner = runner_dir / m_config.m_helper.filename();
  detail::remove_file(runner);
  std::string error;
  if (!detail::copy_tree(m_config.m_install_dir / m_config.m_helper, runner, &error)) {
    return "cannot prepare the updater: " + error;
  }
  helper_request_t request;
  request.m_staging = staging_dir(*version);
  request.m_target = m_config.m_install_dir;
  request.m_version = *version;
  request.m_pid = pid;
  request.m_result = result_file();
  request.m_cleanup = updates_dir() / detail::from_utf8(version->str());
  request.m_restart = restart;
  request.m_restart_args = restart_args;
  if (auto err = launch_detached(runner, helper_arguments(request), runner_dir); !err.empty()) {
    return err;
  }
  log(log_level_t::info, std::format("Updates: installer for {} started (restart: {})", version->tag(),
                                     restart ? "yes" : "no"));
  return {};
}

}  // namespace pshon::updater
