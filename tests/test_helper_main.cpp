#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "pshon/updater/helper.hpp"

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
#ifdef _WIN32
  const std::string ext = ".exe";
#else
  const std::string ext;
#endif
  pshon::updater::helper_config_t config;
  config.m_app_name = "Test App";
  config.m_instance_lock = "pshon-updater-test-helper";
  config.m_restart_executable = "app" + ext;
  config.m_work_dir_name = ".test_update";
  config.m_install_last = {"app" + ext};
  config.m_rules.m_required = {"app" + ext};
  config.m_rules.m_not_installed = {"release.json"};
  std::ofstream log;
  if (const char* path = std::getenv("PSHON_TEST_LOG")) {
    log.open(path, std::ios::app);
  }
  config.m_log = [&](pshon::updater::log_level_t, const std::string& line) {
    if (log) {
      log << line << "\n";
      log.flush();
    }
  };
  return pshon::updater::run_helper(config, args);
}
