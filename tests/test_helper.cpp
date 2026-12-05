#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <thread>

#include <nlohmann/json.hpp>

#include "pshon/updater/helper.hpp"
#include "pshon/updater/manager.hpp"
#include "pshon/updater/process.hpp"
#include "support.hpp"

using namespace pshon::updater;
namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
const std::string ext = ".exe";
#else
const std::string ext;
#endif

fs::path env_path(const char* name) {
  const char* v = std::getenv(name);
  REQUIRE_MESSAGE(v != nullptr, name);
  return fs::path(v);
}

bool wait_for_file(const fs::path& p, std::chrono::seconds limit) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < deadline) {
    if (fs::exists(p)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}

helper_config_t helper_config() {
  helper_config_t c;
  c.m_app_name = "Test App";
  c.m_instance_lock = "pshon-updater-test-helper";
  c.m_restart_executable = "app" + ext;
  c.m_work_dir_name = ".test_update";
  c.m_rules.m_required = {"app" + ext};
  return c;
}

}  // namespace

TEST_CASE("process: instance lock, waiting, command lines") {
  instance_lock_t a;
  instance_lock_t b;
  REQUIRE(a.acquire("pshon-updater-test-lock"));
  CHECK_FALSE(b.acquire("pshon-updater-test-lock"));
  a.release();
  CHECK(b.acquire("pshon-updater-test-lock"));
  CHECK_FALSE(wait_for_process_exit(current_process_id(), 100));
  CHECK(wait_for_process_exit(0, 0));
  CHECK(split_command_line(R"(--show "two words" --x=\"q\")") ==
        std::vector<std::string>{"--show", "two words", "--x=\"q\""});
  CHECK(fs::exists(current_executable()));
}

TEST_CASE("helper: arguments, single instance, failure result") {
  const auto root = test::temp_dir("helper_cli");
  helper_request_t req;
  req.m_staging = root / "staging";
  req.m_target = root / "install";
  req.m_version = {2, 0, 0, {}};
  req.m_pid = 0;
  req.m_result = root / "result.json";
  req.m_restart = true;
  req.m_restart_args = "--show";
  const auto args = helper_arguments(req);
  CHECK(std::ranges::find(args, "--restart-args") != args.end());
  CHECK(std::ranges::find(args, "2.0.0") != args.end());

  SUBCASE("usage errors") {
    CHECK(run_helper(helper_config(), {}) == helper_exit_usage);
    CHECK(run_helper(helper_config(), {"--install", "--version", "x"}) == helper_exit_usage);
    CHECK(run_helper(helper_config(), {"--verify-package", "x.zip", "--version", "bad"}) == helper_exit_usage);
  }
  SUBCASE("busy when another updater holds the lock") {
    instance_lock_t lock;
    REQUIRE(lock.acquire("pshon-updater-test-helper"));
    auto plain = req;
    plain.m_restart = false;
    CHECK(run_helper(helper_config(), helper_arguments(plain)) == helper_exit_busy);
  }
  SUBCASE("missing staging writes a failure result and keeps the program") {
    test::write_all(root / "install" / ("app" + ext), "v1");
    auto plain = req;
    plain.m_restart = false;
    CHECK(run_helper(helper_config(), helper_arguments(plain)) == helper_exit_failed);
    const auto doc = nlohmann::json::parse(test::read_all(root / "result.json"));
    CHECK_FALSE(doc["ok"].get<bool>());
    CHECK(doc["message"].get<std::string>().find("staged update not found") != std::string::npos);
    CHECK(test::read_all(root / "install" / ("app" + ext)) == "v1");
  }
  SUBCASE("verify-package accepts a good package and rejects a bad one") {
    test::write_all(root / "good.zip", test::make_zip({{"app" + ext, "x"}}));
    test::write_all(root / "bad.zip", test::make_zip({{"other", "x"}}));
    CHECK(run_helper(helper_config(), {"--verify-package", (root / "good.zip").string(), "--version", "2.0.0"}) ==
          helper_exit_ok);
    CHECK(run_helper(helper_config(), {"--verify-package", (root / "bad.zip").string(), "--version", "2.0.0"}) ==
          helper_exit_failed);
  }
}

TEST_CASE("end to end: manager downloads, helper process installs and restarts the program") {
  const auto root = test::temp_dir("e2e");
  const auto install = root / "install";
  fs::create_directories(install);
  fs::copy_file(env_path("PSHON_TEST_APP"), install / ("app" + ext));
  fs::copy_file(env_path("PSHON_TEST_HELPER"), install / ("helper" + ext));
  test::write_all(install / "data.txt", "v1");
  const std::string new_app = test::read_all(env_path("PSHON_TEST_APP"));
  const std::string package = test::make_zip({{"app" + ext, new_app, 0100755}, {"data.txt", "v2"}});

  auto http = std::make_shared<test::mock_http_t>();
  http->route(test::latest_url(), {200, test::release_json("v2.0.0", {{"app-2.0.0.zip", package}})});
  http->route(test::asset_url("v2.0.0", "app-2.0.0.zip"), {200, package});

  updater_config_t c;
  c.m_app_name = "Test App";
  c.m_current = {1, 0, 0, {}};
  c.m_source.m_repo = test::repo;
  c.m_asset_pattern = "app-{version}.zip";
  c.m_updates_dir = root / "data" / "updates";
  c.m_install_dir = install;
  c.m_helper = "helper" + ext;
  c.m_package = helper_config().m_rules;
  c.m_client_factory = [http]() -> std::unique_ptr<http_client_i> {
    struct proxy_t final : http_client_i {
      std::shared_ptr<test::mock_http_t> m_http;
      http_reply_t get(const http_request_t& r, const http_sink_t* s, std::stop_token t) override {
        return m_http->get(r, s, t);
      }
    };
    auto p = std::make_unique<proxy_t>();
    p->m_http = http;
    return p;
  };
  update_manager_t um(c);
  um.load_state();
  REQUIRE(um.check(true));
  um.wait_idle();
  REQUIRE_MESSAGE(um.status().m_state == update_state_t::ready, um.status().m_message);

  const auto marker = root / "marker.txt";
  const std::string restart_args = std::format("--marker \"{}\" --show", marker.string());
  REQUIRE(um.launch_installer(0, true, restart_args).empty());
  REQUIRE_MESSAGE(wait_for_file(marker, std::chrono::seconds(60)), "the program was not restarted");
  CHECK(test::read_all(marker) == "started\n--show\n");
  CHECK(test::read_all(install / "data.txt") == "v2");
  REQUIRE(wait_for_file(um.result_file(), std::chrono::seconds(10)));
  const auto doc = nlohmann::json::parse(test::read_all(um.result_file()));
  CHECK(doc["ok"].get<bool>());
  CHECK(doc["message"].get<std::string>() == "Updated to v2.0.0");
  CHECK_FALSE(fs::exists(c.m_updates_dir / "2.0.0"));
  CHECK_FALSE(fs::exists(install / ".test_update"));

  update_manager_t next(c);
  next.load_state();
  CHECK(next.status().m_last_install == "Updated to v2.0.0");
}
