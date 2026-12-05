#include <doctest/doctest.h>

#include <filesystem>
#include <format>

#include "pshon/updater/package.hpp"
#include "support.hpp"

using namespace pshon::updater;
namespace fs = std::filesystem;

namespace {

const semver_t v110{1, 1, 0, {}};

package_rules_t flat_rules() {
  package_rules_t r;
  r.m_flat = true;
  r.m_allowed = {"app.exe", "helper.exe", "README.txt", "release.json"};
  r.m_required = {"app.exe", "helper.exe"};
  r.m_not_installed = {"release.json"};
  r.m_manifest = "release.json";
  r.m_max_entries = 16;
  return r;
}

package_rules_t tree_rules() {
  package_rules_t r;
  r.m_root = "App-{version}-linux-x86_64";
  r.m_required = {"bin/app"};
  r.m_allow_symlinks = true;
  return r;
}

stage_result_t stage_bytes(const std::string& bytes, const package_rules_t& rules, const std::string& ext = ".zip") {
  const auto dir = test::temp_dir("package");
  test::write_all(dir / ("pkg" + ext), bytes);
  return stage_package(dir / ("pkg" + ext), dir / "staging", v110, rules);
}

}  // namespace

TEST_CASE("package: flat ZIP with an allowlist") {
  SUBCASE("valid package is staged with a manifest") {
    const auto dir = test::temp_dir("package_ok");
    test::write_all(dir / "pkg.zip", test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}, {"README.txt", "R"}}));
    const auto r = stage_package(dir / "pkg.zip", dir / "staging", v110, flat_rules());
    REQUIRE_MESSAGE(r.m_ok, r.m_error);
    CHECK(r.m_update.m_files.size() == 3);
    CHECK(fs::exists(dir / "staging" / "update.json"));
    std::string error;
    const auto loaded = load_staged_update(dir / "staging", flat_rules(), &error);
    REQUIRE_MESSAGE(loaded, error);
    CHECK(loaded->m_version == v110);
    CHECK(loaded->top_level_entries(flat_rules()).size() == 3);
    test::write_all(dir / "staging" / "app.exe", "tampered");
    CHECK_FALSE(load_staged_update(dir / "staging", flat_rules(), &error));
    CHECK(error.find("modified") != std::string::npos);
  }
  SUBCASE("Zip Slip, folders, unknown files, duplicates, missing files") {
    CHECK(stage_bytes(test::make_zip({{"../app.exe", "A"}, {"helper.exe", "H"}}), flat_rules()).m_error.find("unexpected path") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"/abs/app.exe", "A"}}), flat_rules()).m_error.find("unexpected path") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"C:app.exe", "A"}}), flat_rules()).m_error.find("unexpected path") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"dir\\app.exe", "A"}}), flat_rules()).m_error.find("unexpected path") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"sub/app.exe", "A"}}), flat_rules()).m_error.find("unexpected path") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"evil.dll", "E"}}), flat_rules()).m_error.find("unexpected file") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"update.json", "{}"}}), flat_rules()).m_error.find("unexpected file") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"app.exe", "B"}, {"helper.exe", "H"}}), flat_rules()).m_error.find("duplicate") != std::string::npos);
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}}), flat_rules()).m_error == "the package has no helper.exe");
  }
  SUBCASE("corrupted, empty, truncated and oversized archives") {
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A", 0100644, true}, {"helper.exe", "H"}}), flat_rules()).m_error.find("corrupted") != std::string::npos);
    CHECK(stage_bytes("not a zip at all", flat_rules()).m_error.find("not a valid") != std::string::npos);
    const std::string zip = test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}});
    CHECK_FALSE(stage_bytes(zip.substr(0, zip.size() / 2), flat_rules()).m_ok);
    CHECK(stage_bytes(test::make_zip({}), flat_rules()).m_error.find("not a valid") != std::string::npos);
    auto small = flat_rules();
    small.m_max_entry_size = 4;
    CHECK(stage_bytes(test::make_zip({{"app.exe", "AAAAAAAA"}, {"helper.exe", "H"}}), small).m_error.find("too large") != std::string::npos);
    small = flat_rules();
    small.m_max_entries = 1;
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}}), small).m_error.find("number of files") != std::string::npos);
  }
  SUBCASE("release.json must match the content") {
    const std::string good = std::format(R"({{"version":"1.1.0","files":{{"app.exe":"{}","helper.exe":"{}"}}}})", test::sha("A"), test::sha("H"));
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}, {"release.json", good}}), flat_rules()).m_ok);
    const std::string wrong_version = std::format(R"({{"version":"1.0.0","files":{{}}}})");
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}, {"release.json", wrong_version}}), flat_rules()).m_error.find("version does not match") != std::string::npos);
    const std::string wrong_sha = std::format(R"({{"version":"1.1.0","files":{{"app.exe":"{}","helper.exe":"{}"}}}})", test::sha("B"), test::sha("H"));
    CHECK(stage_bytes(test::make_zip({{"app.exe", "A"}, {"helper.exe", "H"}, {"release.json", wrong_sha}}), flat_rules()).m_error.find("checksum mismatch") != std::string::npos);
  }
  SUBCASE("custom verifier rejects the package and removes the staging folder") {
    auto rules = flat_rules();
    rules.m_verify = [](const fs::path& root, const semver_t& v) {
      return test::read_all(root / "app.exe") == v.str() ? std::string{} : std::string("'app.exe' has a wrong version");
    };
    const auto dir = test::temp_dir("package_verify");
    test::write_all(dir / "pkg.zip", test::make_zip({{"app.exe", "1.0.0"}, {"helper.exe", "H"}}));
    const auto r = stage_package(dir / "pkg.zip", dir / "staging", v110, rules);
    CHECK(r.m_error == "'app.exe' has a wrong version");
    CHECK_FALSE(fs::exists(dir / "staging"));
    test::write_all(dir / "pkg.zip", test::make_zip({{"app.exe", "1.1.0"}, {"helper.exe", "H"}}));
    CHECK(stage_package(dir / "pkg.zip", dir / "staging", v110, rules).m_ok);
  }
}

TEST_CASE("package: tree archives, root folder, modes, links, AppleDouble") {
  SUBCASE("ZIP with a bundle, AppleDouble files are skipped, modes are kept") {
    package_rules_t rules;
    rules.m_required = {"App.app/Contents/MacOS/App"};
    const auto r = stage_bytes(test::make_zip({{"App.app/", "", 040755},
                                               {"App.app/Contents/MacOS/App", "bin", 0100755},
                                               {"App.app/Contents/MacOS/._App", "xattr"},
                                               {"__MACOSX/App.app/._x", "xattr"},
                                               {"App.app/Contents/Info.plist", "plist"}}),
                               rules);
    REQUIRE_MESSAGE(r.m_ok, r.m_error);
    CHECK(r.m_update.m_files.size() == 2);
    CHECK(r.m_update.top_level_entries(rules) == std::vector<std::string>{"App.app"});
#ifndef _WIN32
    for (const auto& f : r.m_update.m_files) {
      if (f.m_name.ends_with("MacOS/App")) {
        CHECK(f.m_mode == 0755);
      }
    }
#endif
  }
  SUBCASE("tar.gz with a root folder, long names and links") {
    const std::string long_name = "App-1.1.0-linux-x86_64/share/" + std::string(120, 'n') + ".txt";
    const std::string tar = test::make_tar({{"App-1.1.0-linux-x86_64/", "", '5', 0755},
                                            {"App-1.1.0-linux-x86_64/bin/app", "ELF", '0', 0755},
                                            {"././@LongLink", long_name + std::string(1, '\0'), 'L'},
                                            {"ignored", "long", '0'},
                                            {"App-1.1.0-linux-x86_64/lib/libx.so.1", "so"},
#ifndef _WIN32
                                            {"App-1.1.0-linux-x86_64/lib/libx.so", "", '2', 0777, "libx.so.1"},
#endif
                                            {"App-1.1.0-linux-x86_64/app", "#!/bin/sh", '0', 0755}});
    const auto r = stage_bytes(test::gzip(tar), tree_rules(), ".tar.gz");
    REQUIRE_MESSAGE(r.m_ok, r.m_error);
    bool found_long = false;
    for (const auto& f : r.m_update.m_files) {
      found_long = found_long || f.m_name == long_name.substr(std::string("App-1.1.0-linux-x86_64/").size());
    }
    CHECK(found_long);
    const auto entries = r.m_update.top_level_entries(tree_rules());
    CHECK(std::ranges::find(entries, "bin") != entries.end());
    CHECK(std::ranges::find(entries, "app") != entries.end());
  }
  SUBCASE("entries outside the root folder are rejected") {
    const std::string tar = test::make_tar({{"Other/bin/app", "x"}});
    CHECK(stage_bytes(test::gzip(tar), tree_rules(), ".tar.gz").m_error.find("unexpected path") != std::string::npos);
  }
#ifndef _WIN32
  SUBCASE("links that escape, or files written through links, are rejected") {
    const std::string escape = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", "x"},
                                               {"App-1.1.0-linux-x86_64/evil", "", '2', 0777, "../../etc"}});
    CHECK(stage_bytes(test::gzip(escape), tree_rules(), ".tar.gz").m_error.find("symbolic link") != std::string::npos);
    const std::string absolute = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", "x"},
                                                 {"App-1.1.0-linux-x86_64/evil", "", '2', 0777, "/etc"}});
    CHECK(stage_bytes(test::gzip(absolute), tree_rules(), ".tar.gz").m_error.find("symbolic link") != std::string::npos);
    const std::string through = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", "x"},
                                                {"App-1.1.0-linux-x86_64/dir", "", '2', 0777, "bin"},
                                                {"App-1.1.0-linux-x86_64/dir/app2", "x"}});
    CHECK(stage_bytes(test::gzip(through), tree_rules(), ".tar.gz").m_error.find("unexpected path") != std::string::npos);
    auto no_links = tree_rules();
    no_links.m_allow_symlinks = false;
    const std::string link = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", "x"},
                                             {"App-1.1.0-linux-x86_64/bin/a", "", '2', 0777, "app"}});
    CHECK(stage_bytes(test::gzip(link), no_links, ".tar.gz").m_error.find("symbolic link") != std::string::npos);
  }
#endif
  SUBCASE("corrupted and truncated tar.gz, unsupported entry types") {
    const std::string tar = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", std::string(5000, 'x')}});
    std::string gz = test::gzip(tar);
    CHECK_FALSE(stage_bytes(gz.substr(0, gz.size() - 20), tree_rules(), ".tar.gz").m_ok);
    gz[gz.size() - 6] ^= 0x55;
    CHECK(stage_bytes(gz, tree_rules(), ".tar.gz").m_error.find("CRC") != std::string::npos);
    std::string bad_header = tar;
    bad_header[10] ^= 0x01;
    CHECK(stage_bytes(test::gzip(bad_header), tree_rules(), ".tar.gz").m_error.find("checksum") != std::string::npos);
    const std::string hardlink = test::make_tar({{"App-1.1.0-linux-x86_64/bin/app", "x", '1', 0644, "other"}});
    CHECK(stage_bytes(test::gzip(hardlink), tree_rules(), ".tar.gz").m_error.find("unsupported entry") != std::string::npos);
  }
}

TEST_CASE("package: path safety") {
  for (const char* ok : {"app.exe", "lib/libfoo.so.1", "MyApp.app/Contents/MacOS/MyApp", "console.txt", "com10.txt",
                         "a..b"}) {
    CHECK_MESSAGE(is_safe_relative_path(ok), ok);
  }
  for (const char* bad : {"", "/etc/passwd", "../x", "a/../b", "a//b", "./a", "C:x", "a\\b", "CON", "nul.txt",
                          "dir/Aux.dll", "COM1", "lpt9.log", "trailing.", "space ", "tab\tname"}) {
    CHECK_FALSE_MESSAGE(is_safe_relative_path(bad), bad);
  }
}
