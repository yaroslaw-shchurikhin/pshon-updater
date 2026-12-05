#include <doctest/doctest.h>

#include <filesystem>
#include <format>

#include "pshon/updater/installer.hpp"
#include "support.hpp"

using namespace pshon::updater;
namespace fs = std::filesystem;

namespace {

const semver_t v2{2, 0, 0, {}};

struct fixture_t {
  fs::path m_root;
  fs::path m_target;
  fs::path m_staging;
  package_rules_t m_rules;

  explicit fixture_t(const std::string& name) {
    m_root = test::temp_dir(name);
    m_target = m_root / "install";
    m_staging = m_root / "staging";
    test::write_all(m_target / "app.exe", "app v1");
    test::write_all(m_target / "helper.exe", "helper v1");
    test::write_all(m_target / "lib" / "old.dll", "lib v1");
    test::write_all(m_target / "user.cfg", "user data");
    m_rules.m_required = {"app.exe"};
    m_rules.m_not_installed = {"release.json"};
    test::write_all(m_root / "pkg.zip", test::make_zip({{"app.exe", "app v2"},
                                                        {"helper.exe", "helper v2"},
                                                        {"lib/new.dll", "lib v2"},
                                                        {"extra.txt", "added"},
                                                        {"release.json", R"({"version":"2.0.0"})"}}));
    const auto staged = stage_package(m_root / "pkg.zip", m_staging, v2, m_rules);
    REQUIRE_MESSAGE(staged.m_ok, staged.m_error);
  }

  install_options_t options() const {
    install_options_t o;
    o.m_staging = m_staging;
    o.m_target = m_target;
    o.m_expected = v2;
    o.m_rules = m_rules;
    o.m_work_dir_name = ".test_update";
    o.m_install_last = {"app.exe"};
    return o;
  }

  void check_original() const {
    CHECK(test::read_all(m_target / "app.exe") == "app v1");
    CHECK(test::read_all(m_target / "helper.exe") == "helper v1");
    CHECK(test::read_all(m_target / "lib" / "old.dll") == "lib v1");
    CHECK_FALSE(fs::exists(m_target / "lib" / "new.dll"));
    CHECK_FALSE(fs::exists(m_target / "extra.txt"));
    CHECK(test::read_all(m_target / "user.cfg") == "user data");
    CHECK_FALSE(fs::exists(m_target / ".test_update"));
  }
};

}  // namespace

TEST_CASE("install: success replaces entries and keeps other files") {
  fixture_t f("install_ok");
  const auto r = install_update(f.options());
  REQUIRE_MESSAGE(r.m_ok, r.m_error);
  CHECK(test::read_all(f.m_target / "app.exe") == "app v2");
  CHECK(test::read_all(f.m_target / "lib" / "new.dll") == "lib v2");
  CHECK_FALSE(fs::exists(f.m_target / "lib" / "old.dll"));
  CHECK(test::read_all(f.m_target / "extra.txt") == "added");
  CHECK(test::read_all(f.m_target / "user.cfg") == "user data");
  CHECK_FALSE(fs::exists(f.m_target / "release.json"));
  CHECK_FALSE(fs::exists(f.m_target / ".test_update"));
  CHECK(r.m_log.size() >= 4);
  CHECK(r.m_log[r.m_log.size() - 2] == "installed app.exe");
}

TEST_CASE("install: failures roll back and keep the working installation") {
  SUBCASE("failure in the middle of the replacement") {
    for (int n = 0; n < 4; ++n) {
      fixture_t f("install_fail_" + std::to_string(n));
      auto o = f.options();
      o.m_fail_after = n;
      const auto r = install_update(o);
      CHECK_FALSE(r.m_ok);
      CHECK(r.m_rolled_back);
      f.check_original();
    }
  }
  SUBCASE("verification of the installed program fails") {
    fixture_t f("install_verify");
    auto o = f.options();
    o.m_verify_installed = [](const fs::path&, const semver_t&) { return std::string("app.exe reports 1.0.0"); };
    const auto r = install_update(o);
    CHECK(r.m_error == "app.exe reports 1.0.0");
    CHECK(r.m_rolled_back);
    f.check_original();
  }
  SUBCASE("staging changed after verification") {
    fixture_t f("install_tampered");
    test::write_all(f.m_staging / "helper.exe", "evil");
    const auto r = install_update(f.options());
    CHECK(r.m_error.find("modified") != std::string::npos);
    CHECK_FALSE(r.m_rolled_back);
    f.check_original();
  }
  SUBCASE("staged version differs") {
    fixture_t f("install_version");
    auto o = f.options();
    o.m_expected = {3, 0, 0, {}};
    CHECK(install_update(o).m_error.find("does not match") != std::string::npos);
    f.check_original();
  }
#ifndef _WIN32
  SUBCASE("program folder is read-only") {
    fixture_t f("install_readonly");
    fs::permissions(f.m_target, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove);
    const auto r = install_update(f.options());
    fs::permissions(f.m_target, fs::perms::owner_write, fs::perm_options::add);
    CHECK(r.m_access_denied);
    f.check_original();
  }
#endif
}

TEST_CASE("install: recovery after an interrupted update") {
  fixture_t f("install_recover");
  const auto work = f.m_target / ".test_update";
  fs::create_directories(work / "backup");
  fs::create_directories(work / "new");
  fs::rename(f.m_target / "helper.exe", work / "backup" / "helper.exe");
  test::write_all(f.m_target / "helper.exe", "half-installed v2");
  fs::rename(f.m_target / "lib", work / "backup" / "lib");
  test::write_all(f.m_target / "lib" / "new.dll", "lib v2");
  test::write_all(f.m_target / "extra.txt", "added");
  test::write_all(work / "new" / "app.exe", "app v2");
  test::write_all(work / "journal.json",
                  R"({"state":"replacing","version":"2.0.0","files":[{"name":"helper.exe","had_original":true},)"
                  R"({"name":"lib","had_original":true},{"name":"extra.txt","had_original":false},)"
                  R"({"name":"app.exe","had_original":true}]})");
  std::vector<std::string> log;
  CHECK(recover_interrupted_install(f.m_target, ".test_update", &log));
  f.check_original();

  SUBCASE("a damaged journal keeps the backups") {
    fs::create_directories(work / "backup");
    test::write_all(work / "backup" / "app.exe", "app v1");
    test::write_all(work / "journal.json", "{broken");
    CHECK_FALSE(recover_interrupted_install(f.m_target, ".test_update", &log));
    CHECK(fs::exists(work / "backup" / "app.exe"));
    auto o = f.options();
    CHECK(install_update(o).m_error.find("could not be recovered") != std::string::npos);
  }
  SUBCASE("a journal that points outside the folder is refused") {
    test::write_all(work / "journal.json",
                    R"({"state":"replacing","files":[{"name":"../../outside","had_original":false}]})");
    CHECK_FALSE(recover_interrupted_install(f.m_target, ".test_update", &log));
  }
  SUBCASE("the next install works after recovery") {
    const auto r = install_update(f.options());
    CHECK_MESSAGE(r.m_ok, r.m_error);
  }
}
