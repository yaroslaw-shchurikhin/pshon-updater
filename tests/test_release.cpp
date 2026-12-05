#include <doctest/doctest.h>

#include <format>

#include "pshon/updater/release.hpp"
#include "support.hpp"

using namespace pshon::updater;

TEST_CASE("version: parse and compare") {
  CHECK(parse_semver("1.2.10") > parse_semver("1.2.9"));
  CHECK(parse_semver("v2.0.0") == semver_t{2, 0, 0, {}});
  CHECK(parse_semver("V3.4.5")->tag() == "v3.4.5");
  CHECK_FALSE(parse_semver("1.2"));
  CHECK_FALSE(parse_semver("1.2.3.4"));
  CHECK_FALSE(parse_semver("01.2.3"));
  CHECK_FALSE(parse_semver(" 1.2.3"));
  CHECK_FALSE(parse_semver("1.2.x"));
  CHECK_FALSE(parse_semver("1.2.3-"));
  CHECK_FALSE(parse_semver("1.2.3-beta..1"));
  CHECK_FALSE(parse_semver("1.2.3-01"));
  CHECK_FALSE(parse_semver("1.2.3+build"));
  CHECK_FALSE(parse_semver("1234567890.0.0"));
  const auto beta = parse_semver("1.2.0-beta.2");
  REQUIRE(beta);
  CHECK(beta->is_prerelease());
  CHECK(beta->str() == "1.2.0-beta.2");
  CHECK(*parse_semver("1.2.0-alpha") < *parse_semver("1.2.0-alpha.1"));
  CHECK(*parse_semver("1.2.0-alpha.1") < *parse_semver("1.2.0-alpha.beta"));
  CHECK(*parse_semver("1.2.0-beta.2") < *parse_semver("1.2.0-beta.11"));
  CHECK(*parse_semver("1.2.0-rc.1") < *parse_semver("1.2.0"));
  CHECK(*parse_semver("1.1.9") < *parse_semver("1.2.0-rc.1"));
}

TEST_CASE("release metadata: parsing") {
  const std::string json = test::release_json("v2.1.0", {{"app-v2.1.0-windows-x64.zip", "zipdata"}});
  std::string error;
  const auto r = parse_release_json(json, &error);
  REQUIRE(r);
  CHECK(r->m_version == semver_t{2, 1, 0, {}});
  CHECK(r->m_assets.size() == 1);
  CHECK(r->m_assets[0].m_sha256 == test::sha("zipdata"));
  CHECK(r->m_assets[0].m_size == 7);
  CHECK(r->m_published_at == "2026-12-01T10:00:00Z");

  CHECK_FALSE(parse_release_json("{not json", &error));
  CHECK(error == "GitHub returned invalid JSON");
  CHECK_FALSE(parse_release_json("[]", &error));
  CHECK_FALSE(parse_release_json(R"({"tag_name":"latest"})", &error));
  CHECK(error.find("not a version") != std::string::npos);

  const auto bad_digest = parse_release_json(
      R"({"tag_name":"v1.0.0","assets":[{"name":"a","digest":"sha256:zz","size":1},{"name":"b","digest":"md5:00"},7]})",
      &error);
  REQUIRE(bad_digest);
  CHECK(bad_digest->m_assets.size() == 2);
  CHECK(bad_digest->m_assets[0].m_sha256.empty());

  const auto list = parse_release_list_json(
      std::format("[{},{},{{\"tag_name\":\"nightly\"}}]", test::release_json("v1.0.0", {}),
                  test::release_json("v1.1.0-rc.1", {}, true)),
      &error);
  REQUIRE(list);
  CHECK(list->size() == 2);
}

TEST_CASE("release selection: channels, platform assets and checksum files") {
  const std::string stable = test::release_json("v1.0.0", {});
  const std::string pre = test::release_json("v1.1.0-rc.1", {}, true);
  const std::string list = std::format("[{},{}]", pre, stable);
  CHECK(select_release(list, channel_t::stable, nullptr)->m_tag == "v1.0.0");
  CHECK(select_release(list, channel_t::prerelease, nullptr)->m_tag == "v1.1.0-rc.1");
  std::string error = "x";
  CHECK_FALSE(select_release(pre, channel_t::stable, &error));
  CHECK(error.empty());

  const host_platform_t p{"macos", "arm64"};
  CHECK(expand_asset_pattern("App-{version}-{os}-{arch}.zip", *parse_semver("0.4.0"), p) == "App-0.4.0-macos-arm64.zip");
  CHECK(expand_asset_pattern("x36_control-{tag}-windows-x64.zip", *parse_semver("2.2.0"), p) ==
        "x36_control-v2.2.0-windows-x64.zip");
  const auto host = host_platform();
  CHECK_FALSE(host.m_os.empty());
  CHECK(host.m_arch != "unknown");

  const auto r = parse_release_json(test::release_json("v1.0.0", {{"a.zip", "1"}, {"b.tar.gz", "2"}}), nullptr);
  REQUIRE(r);
  CHECK(find_asset(*r, "b.tar.gz")->m_name == "b.tar.gz");
  CHECK(find_asset(*r, "c.zip") == nullptr);

  const std::string sums = std::string(64, 'A') + "  dist/App-1.zip\r\n" + std::string(64, 'b') + " *App-2.zip\n" +
                           "garbage\n" + std::string(63, 'c') + "  App-3.zip\n";
  CHECK(find_checksum(sums, "App-1.zip") == std::string(64, 'a'));
  CHECK(find_checksum(sums, "App-2.zip") == std::string(64, 'b'));
  CHECK_FALSE(find_checksum(sums, "App-3.zip"));
  CHECK_FALSE(find_checksum(sums, "App-4.zip"));
}

TEST_CASE("update check: available, up to date, no releases, invalid responses, network failures") {
  test::mock_http_t http;
  update_source_t source;
  source.m_repo = test::repo;
  const semver_t current{2, 0, 0, {}};

  SUBCASE("available with GitHub API headers") {
    http.route(test::latest_url(), {200, test::release_json("v2.1.0", {}), {{"etag", "\"e1\""}}});
    const auto r = check_for_update(http, source, current, {});
    CHECK(r.m_status == check_status_t::available);
    CHECK(r.m_etag == "\"e1\"");
    const auto req = http.requests().front();
    CHECK(std::ranges::find(req.m_headers, std::pair<std::string, std::string>{"X-GitHub-Api-Version", "2022-11-28"}) !=
          req.m_headers.end());
  }
  SUBCASE("up to date and older") {
    http.route(test::latest_url(), {200, test::release_json("v2.0.0", {})});
    CHECK(check_for_update(http, source, current, {}).m_status == check_status_t::up_to_date);
    http.route(test::latest_url(), {200, test::release_json("v1.9.9", {})});
    CHECK(check_for_update(http, source, current, {}).m_status == check_status_t::up_to_date);
  }
  SUBCASE("prerelease is not offered on the stable channel") {
    http.route(test::latest_url(), {200, test::release_json("v3.0.0", {}, true)});
    CHECK(check_for_update(http, source, current, {}).m_status == check_status_t::no_releases);
  }
  SUBCASE("prerelease channel uses the release list") {
    source.m_channel = channel_t::prerelease;
    http.route(std::format("https://api.github.com/repos/{}/releases?per_page=30", test::repo),
               {200, std::format("[{},{}]", test::release_json("v2.1.0", {}), test::release_json("v2.2.0-beta.1", {}, true))});
    const auto r = check_for_update(http, source, current, {});
    CHECK(r.m_status == check_status_t::available);
    CHECK(r.m_release->m_tag == "v2.2.0-beta.1");
  }
  SUBCASE("no releases versus missing repository") {
    http.route(std::format("https://api.github.com/repos/{}", test::repo), {200, "{}"});
    CHECK(check_for_update(http, source, current, {}).m_status == check_status_t::no_releases);
    source.m_repo = "owner/missing";
    const auto r = check_for_update(http, source, current, {});
    CHECK(r.m_status == check_status_t::error);
    CHECK(r.m_error.find("missing or private") != std::string::npos);
  }
  SUBCASE("invalid JSON, invalid tag and oversized body") {
    http.route(test::latest_url(), {200, "<html>"});
    CHECK(check_for_update(http, source, current, {}).m_error == "GitHub returned invalid JSON");
    http.route(test::latest_url(), {200, R"({"tag_name":"release-7"})"});
    CHECK(check_for_update(http, source, current, {}).m_error.find("not a version") != std::string::npos);
    http.route(test::latest_url(), {200, std::string((4u << 20) + 1, ' ')});
    CHECK(check_for_update(http, source, current, {}).m_error == "GitHub response is too large");
  }
  SUBCASE("rate limit, refusal, server error, network error, timeout") {
    http.route(test::latest_url(), {403, "", {{"x-ratelimit-remaining", "0"}}});
    CHECK(check_for_update(http, source, current, {}).m_error.find("rate limit") != std::string::npos);
    http.route(test::latest_url(), {429, ""});
    CHECK(check_for_update(http, source, current, {}).m_error.find("rate limit") != std::string::npos);
    http.route(test::latest_url(), {403, ""});
    CHECK(check_for_update(http, source, current, {}).m_error.find("HTTP 403") != std::string::npos);
    http.route(test::latest_url(), {502, ""});
    CHECK(check_for_update(http, source, current, {}).m_error.find("server error") != std::string::npos);
    http.route(test::latest_url(), {200, "", {}, true});
    CHECK(check_for_update(http, source, current, {}).m_error.find("cannot reach GitHub") != std::string::npos);
    http.route(test::latest_url(), {200, "", {}, false, true});
    CHECK(check_for_update(http, source, current, {}).m_error == "GitHub did not answer in time");
  }
  SUBCASE("ETag: If-None-Match and 304 from cache") {
    const check_cache_t cache{"\"e1\"", test::release_json("v2.1.0", {})};
    http.route(test::latest_url(), {304, ""});
    const auto r = check_for_update(http, source, current, cache);
    CHECK(r.m_not_modified);
    CHECK(r.m_status == check_status_t::available);
    const auto req = http.requests().back();
    CHECK(std::ranges::find(req.m_headers, std::pair<std::string, std::string>{"If-None-Match", "\"e1\""}) !=
          req.m_headers.end());
  }
}
