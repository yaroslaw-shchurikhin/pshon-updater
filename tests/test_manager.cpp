#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <thread>
#include <vector>

#include "pshon/updater/manager.hpp"
#include "support.hpp"

using namespace pshon::updater;
namespace fs = std::filesystem;

namespace {

struct env_t {
  fs::path m_root;
  std::shared_ptr<test::mock_http_t> m_http = std::make_shared<test::mock_http_t>();
  std::string m_package;
  updater_config_t m_config;

  explicit env_t(const std::string& name) {
    m_root = test::temp_dir(name);
    m_package = test::make_zip({{"app.exe", "app v2"}, {"helper.exe", "helper v2"}});
    m_http->route(test::latest_url(), {200, test::release_json("v2.0.0", {{"app-v2.0.0.zip", m_package}})});
    m_http->route(test::asset_url("v2.0.0", "app-v2.0.0.zip"), {200, m_package});
    m_config.m_app_name = "Test App";
    m_config.m_current = {1, 0, 0, {}};
    m_config.m_source.m_repo = test::repo;
    m_config.m_asset_pattern = "app-{tag}.zip";
    m_config.m_updates_dir = m_root / "data" / "updates";
    m_config.m_install_dir = m_root / "install";
    m_config.m_helper = "helper.exe";
    m_config.m_package.m_flat = true;
    m_config.m_package.m_required = {"app.exe", "helper.exe"};
    auto http = m_http;
    m_config.m_client_factory = [http]() -> std::unique_ptr<http_client_i> {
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
    test::write_all(m_root / "install" / "app.exe", "app v1");
    test::write_all(m_root / "install" / "helper.exe", "helper v1");
  }
};

}  // namespace

TEST_CASE("manager: manual check, download, ready state survives a restart") {
  env_t env("manager_flow");
  update_manager_t um(env.m_config);
  um.load_state();
  CHECK(um.status().m_state == update_state_t::idle);
  CHECK(env.m_http->requests().empty());
  REQUIRE(um.check(false));
  um.wait_idle();
  auto s = um.status();
  CHECK(s.m_state == update_state_t::available);
  CHECK(s.m_last_checked > 0);
  REQUIRE(um.download());
  um.wait_idle();
  s = um.status();
  REQUIRE_MESSAGE(s.m_state == update_state_t::ready, s.m_message);
  CHECK(s.m_digest_checked);
  CHECK(um.ready_version() == semver_t{2, 0, 0, {}});
  CHECK(um.install_mode() == install_mode_t::portable);

  update_manager_t again(env.m_config);
  again.load_state();
  CHECK(again.status().m_state == update_state_t::ready);
  CHECK(again.status().m_release->m_tag == "v2.0.0");
}

TEST_CASE("manager: automatic policies and check interval") {
  env_t env("manager_auto");
  SUBCASE("manual policy never touches the network") {
    update_manager_t um(env.m_config);
    um.load_state();
    CHECK_FALSE(um.run_automatic(update_policy_t::manual));
    CHECK(env.m_http->requests().empty());
  }
  SUBCASE("notify policy checks but does not download") {
    update_manager_t um(env.m_config);
    CHECK(um.run_automatic(update_policy_t::notify));
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::available);
    CHECK(um.status().m_auto);
  }
  SUBCASE("download policy keeps the manager busy from check to ready") {
    update_manager_t um(env.m_config);
    std::atomic<bool> saw_idle_available = false;
    um.set_on_event([&]() {
      const auto st = um.status();
      if (st.m_state == update_state_t::available && !um.busy()) {
        saw_idle_available = true;
      }
    });
    CHECK(um.run_automatic(update_policy_t::download));
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::ready);
    CHECK_FALSE(saw_idle_available);
  }
  SUBCASE("interval prevents repeated automatic checks") {
    env.m_config.m_check_interval = std::chrono::hours(24);
    update_manager_t um(env.m_config);
    CHECK(um.run_automatic(update_policy_t::notify));
    um.wait_idle();
    CHECK_FALSE(um.run_automatic(update_policy_t::notify));
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
    CHECK(um.check_due(now + 25 * 3600));
    CHECK(um.check(false));
    um.wait_idle();
  }
}

TEST_CASE("manager: concurrent requests, cancellation, errors and recovery") {
  env_t env("manager_errors");
  SUBCASE("only one operation at a time") {
    std::atomic<bool> release = false;
    env.m_http->m_on_chunk = [&]() {
      while (!release) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    };
    update_manager_t um(env.m_config);
    REQUIRE(um.check(true));
    std::atomic<int> accepted = 0;
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
      threads.emplace_back([&]() {
        if (um.check(true) || um.download()) {
          ++accepted;
        }
      });
    }
    for (auto& t : threads) {
      t.join();
    }
    CHECK(accepted == 0);
    CHECK(um.busy());
    release = true;
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::ready);
  }
  SUBCASE("cancel during download returns to available and cleans up") {
    update_manager_t um(env.m_config);
    um.check(false);
    um.wait_idle();
    std::atomic<bool> cancelled = false;
    env.m_http->m_on_chunk = [&]() {
      if (!cancelled.exchange(true)) {
        um.cancel();
      }
    };
    env.m_http->route(test::asset_url("v2.0.0", "app-v2.0.0.zip"), {200, env.m_package});
    REQUIRE(um.download());
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::available);
    CHECK(um.status().m_message == "Download cancelled");
    CHECK_FALSE(fs::exists(env.m_config.m_updates_dir / "2.0.0" / "app-v2.0.0.zip.part"));
  }
  SUBCASE("corrupted download, then a successful retry") {
    std::string bad = env.m_package;
    bad[bad.size() / 2] ^= 0x20;
    env.m_http->route(test::asset_url("v2.0.0", "app-v2.0.0.zip"), {200, bad});
    update_manager_t um(env.m_config);
    um.check(true);
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::error);
    CHECK(um.status().m_message.find("SHA-256") != std::string::npos);
    CHECK(um.status().m_release.has_value());
    env.m_http->route(test::asset_url("v2.0.0", "app-v2.0.0.zip"), {200, env.m_package});
    REQUIRE(um.download());
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::ready);
  }
  SUBCASE("package without the platform asset") {
    env.m_http->route(test::latest_url(), {200, test::release_json("v2.0.0", {{"other.zip", "x"}})});
    update_manager_t um(env.m_config);
    um.check(true);
    um.wait_idle();
    CHECK(um.status().m_message.find("has no app-v2.0.0.zip") != std::string::npos);
  }
  SUBCASE("network failure keeps the previous release information") {
    update_manager_t um(env.m_config);
    um.check(false);
    um.wait_idle();
    env.m_http->route(test::latest_url(), {200, "", {}, true});
    um.check(false);
    um.wait_idle();
    CHECK(um.status().m_state == update_state_t::error);
    CHECK(um.status().m_release->m_tag == "v2.0.0");
  }
  SUBCASE("last install result is reported once") {
    test::write_all(env.m_config.m_updates_dir / "last_result.json", R"({"ok":false,"message":"Update failed"})");
    update_manager_t um(env.m_config);
    um.load_state();
    CHECK(um.status().m_last_install == "Update failed");
    CHECK_FALSE(um.status().m_last_install_ok);
    CHECK_FALSE(fs::exists(env.m_config.m_updates_dir / "last_result.json"));
  }
  SUBCASE("install modes") {
    update_manager_t um(env.m_config);
    CHECK(um.install_mode() == install_mode_t::portable);
    test::write_all(env.m_root / "install" / "build.ninja", "");
    CHECK(um.install_mode() == install_mode_t::development);
    fs::remove(env.m_root / "install" / "build.ninja");
    fs::remove(env.m_root / "install" / "helper.exe");
    CHECK(um.install_mode() == install_mode_t::unsupported);
    CHECK(um.install_mode_text(install_mode_t::unsupported) ==
          "helper.exe is missing next to the program - install the release ZIP");
    CHECK(um.launch_installer(1, false, {}) == "no update is ready to install");
  }
}

TEST_CASE("manager: platform override selects the asset name") {
  env_t env("manager_platform");
  const std::string name = "app-2.0.0-linux-aarch64.zip";
  env.m_http->route(test::latest_url(), {200, test::release_json("v2.0.0", {{name, env.m_package}})});
  env.m_http->route(test::asset_url("v2.0.0", name), {200, env.m_package});
  env.m_config.m_asset_pattern = "app-{version}-{os}-{arch}.zip";
  env.m_config.m_platform = {"linux", "aarch64"};
  update_manager_t um(env.m_config);
  um.load_state();
  REQUIRE(um.check(true));
  um.wait_idle();
  const auto s = um.status();
  CHECK_MESSAGE(s.m_state == update_state_t::ready, s.m_message);
}
