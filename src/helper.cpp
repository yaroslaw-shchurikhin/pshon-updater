#include "pshon/updater/helper.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>

#include <nlohmann/json.hpp>

#include "fs.hpp"
#include "pshon/updater/process.hpp"

namespace pshon::updater {

namespace {

namespace fs = std::filesystem;

struct args_t {
  bool m_install = false;
  bool m_recover = false;
  bool m_restart = false;
  bool m_elevated = false;
  std::string m_verify;
  std::string m_staging;
  std::string m_target;
  std::string m_version;
  std::string m_result;
  std::string m_cleanup;
  std::string m_restart_args;
  uint32_t m_pid = 0;
};

args_t parse(const std::vector<std::string>& a) {
  args_t r;
  for (std::size_t i = 0; i < a.size(); ++i) {
    auto next = [&]() { return i + 1 < a.size() ? a[++i] : std::string{}; };
    if (a[i] == "--install") {
      r.m_install = true;
    } else if (a[i] == "--recover") {
      r.m_recover = true;
    } else if (a[i] == "--restart") {
      r.m_restart = true;
    } else if (a[i] == "--elevated") {
      r.m_elevated = true;
    } else if (a[i] == "--verify-package") {
      r.m_verify = next();
    } else if (a[i] == "--staging") {
      r.m_staging = next();
    } else if (a[i] == "--target") {
      r.m_target = next();
    } else if (a[i] == "--version") {
      r.m_version = next();
    } else if (a[i] == "--result") {
      r.m_result = next();
    } else if (a[i] == "--cleanup") {
      r.m_cleanup = next();
    } else if (a[i] == "--restart-args") {
      r.m_restart_args = next();
    } else if (a[i] == "--pid") {
      r.m_pid = static_cast<uint32_t>(std::strtoul(next().c_str(), nullptr, 10));
    }
  }
  return r;
}

class helper_t {
 public:
  helper_t(const helper_config_t& config, const std::vector<std::string>& raw)
      : m_config(config), m_raw(raw), m_args(parse(raw)) {}

  int run() {
    if (!m_args.m_verify.empty()) {
      return verify();
    }
    if (m_args.m_recover) {
      std::vector<std::string> log;
      const bool ok = recover_interrupted_install(detail::from_utf8(m_args.m_target), m_config.m_work_dir_name, &log);
      for (const auto& line : log) {
        info("updater: " + line);
      }
      return ok ? helper_exit_ok : helper_exit_failed;
    }
    if (!m_args.m_install) {
      return helper_exit_usage;
    }
    instance_lock_t lock;
    if (!m_args.m_elevated && !lock.acquire(m_config.m_instance_lock)) {
      log(log_level_t::warning, "updater: another updater is already running");
      return helper_exit_busy;
    }
    return install();
  }

 private:
  void log(log_level_t level, const std::string& text) const {
    if (m_config.m_log) {
      m_config.m_log(level, text);
    }
  }

  void info(const std::string& text) const { log(log_level_t::info, text); }

  void write_result(bool ok, const std::string& message, bool rolled_back) const {
    if (m_args.m_result.empty()) {
      return;
    }
    const nlohmann::json doc = {
        {"ok", ok},
        {"version", m_args.m_version},
        {"message", message},
        {"rolled_back", rolled_back},
        {"time", std::chrono::duration_cast<std::chrono::seconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count()}};
    (void)detail::write_file_atomic(detail::from_utf8(m_args.m_result), doc.dump());
  }

  void restart() const {
    const auto target = detail::from_utf8(m_args.m_target);
    const auto exe = target / m_config.m_restart_executable;
    const auto err = launch_detached(exe, split_command_line(m_args.m_restart_args), target);
    if (err.empty()) {
      info(std::format("updater: {} restarted", m_config.m_app_name));
    } else {
      log(log_level_t::error, std::format("updater: cannot restart {} ({})", m_config.m_app_name, err));
    }
  }

  int elevated() const {
    std::vector<std::string> params;
    for (std::size_t i = 0; i < m_raw.size(); ++i) {
      if (m_raw[i] == "--restart") {
        continue;
      }
      if (m_raw[i] == "--restart-args") {
        ++i;
        continue;
      }
      params.push_back(m_raw[i]);
    }
    params.emplace_back("--elevated");
    bool declined = false;
    const int code = run_elevated(current_executable(), params, &declined);
    if (code < 0) {
      return declined ? helper_exit_cancelled : helper_exit_failed;
    }
    return code;
  }

  int install() const {
    const auto version = parse_semver(m_args.m_version);
    if (m_args.m_staging.empty() || m_args.m_target.empty() || !version) {
      return helper_exit_usage;
    }
    info(std::format("updater: installing {} into {}", version->tag(), m_args.m_target));
    if (!wait_for_process_exit(m_args.m_pid, m_config.m_exit_timeout_ms)) {
      const std::string msg = std::format("{} did not exit - the update was not installed", m_config.m_app_name);
      log(log_level_t::error, "updater: " + msg);
      write_result(false, msg, false);
      return helper_exit_failed;
    }
    const auto target = detail::from_utf8(m_args.m_target);
    int code = helper_exit_ok;
    std::string message;
    bool rolled_back = false;
    if (!m_args.m_elevated && !can_write_directory(target) && elevation_supported()) {
      info("updater: the program folder is protected - asking for administrator approval");
      code = elevated();
      if (code == helper_exit_cancelled) {
        message = "Administrator approval was declined - the update was not installed";
        write_result(false, message, false);
      } else if (code != helper_exit_ok) {
        message = "The elevated updater failed - " + m_config.m_failure_hint;
      } else {
        message = std::format("Updated to {}", version->tag());
      }
    } else {
      install_options_t o;
      o.m_staging = detail::from_utf8(m_args.m_staging);
      o.m_target = target;
      o.m_expected = *version;
      o.m_rules = m_config.m_rules;
      o.m_work_dir_name = m_config.m_work_dir_name;
      o.m_install_last = m_config.m_install_last;
      o.m_verify_installed = m_config.m_verify_installed;
      const install_result_t r = install_update(o);
      for (const auto& line : r.m_log) {
        info("updater: " + line);
      }
      rolled_back = r.m_rolled_back;
      if (r.m_ok) {
        message = std::format("Updated to {}", version->tag());
        if (!m_args.m_cleanup.empty()) {
          detail::remove_tree(detail::from_utf8(m_args.m_cleanup));
        }
      } else {
        message = r.m_rolled_back ? "Update failed and was rolled back: " + r.m_error : "Update failed: " + r.m_error;
        code = helper_exit_failed;
      }
      write_result(r.m_ok, message, rolled_back);
    }
    log(code == helper_exit_ok ? log_level_t::info : log_level_t::error, "updater: " + message);
    if (m_args.m_restart && !m_args.m_elevated) {
      restart();
    }
    return code;
  }

  int verify() const {
    const auto version = parse_semver(m_args.m_version);
    if (!version) {
      std::printf("invalid --version\n");
      return helper_exit_usage;
    }
    std::error_code ec;
    const auto staging =
        fs::temp_directory_path(ec) / std::format("pshon_verify_{}", current_process_id());
    const stage_result_t r = stage_package(detail::from_utf8(m_args.m_verify), staging, *version, m_config.m_rules);
    if (r.m_ok) {
      std::printf("package OK: %s\n", version->tag().c_str());
      for (const auto& f : r.m_update.m_files) {
        std::printf("  %-28s %10llu  %s\n", f.m_name.c_str(), static_cast<unsigned long long>(f.m_size),
                    f.m_link.empty() ? f.m_sha256.c_str() : ("-> " + f.m_link).c_str());
      }
    } else {
      std::printf("package REJECTED: %s\n", r.m_error.c_str());
    }
    detail::remove_tree(staging);
    return r.m_ok ? helper_exit_ok : helper_exit_failed;
  }

  const helper_config_t& m_config;
  const std::vector<std::string>& m_raw;
  args_t m_args;
};

}  // namespace

std::vector<std::string> helper_arguments(const helper_request_t& r) {
  std::vector<std::string> args = {"--install",
                                   "--staging",
                                   detail::utf8(r.m_staging),
                                   "--target",
                                   detail::utf8(r.m_target),
                                   "--version",
                                   r.m_version.str(),
                                   "--pid",
                                   std::to_string(r.m_pid)};
  if (!r.m_result.empty()) {
    args.insert(args.end(), {"--result", detail::utf8(r.m_result)});
  }
  if (!r.m_cleanup.empty()) {
    args.insert(args.end(), {"--cleanup", detail::utf8(r.m_cleanup)});
  }
  if (r.m_restart) {
    args.emplace_back("--restart");
    if (!r.m_restart_args.empty()) {
      args.insert(args.end(), {"--restart-args", r.m_restart_args});
    }
  }
  return args;
}

int run_helper(const helper_config_t& config, const std::vector<std::string>& args) {
  return helper_t(config, args).run();
}

}  // namespace pshon::updater
