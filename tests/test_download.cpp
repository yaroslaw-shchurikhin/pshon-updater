#include <doctest/doctest.h>

#include <filesystem>

#include "pshon/updater/download.hpp"
#include "support.hpp"

using namespace pshon::updater;
namespace fs = std::filesystem;

namespace {

release_asset_t asset_of(const std::string& name, const std::string& data) {
  return {name, test::asset_url("v1.1.0", name), data.size(), test::sha(data)};
}

bool no_partial_files(const fs::path& dir) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    if (e.path().extension() == ".part") {
      return false;
    }
  }
  return true;
}

}  // namespace

TEST_CASE("download: verified, interrupted, corrupted, cancelled, rejected") {
  test::mock_http_t http;
  update_source_t source;
  source.m_repo = test::repo;
  const auto dir = test::temp_dir("download");
  const std::string data(100000, 'x');
  auto asset = asset_of("app.zip", data);

  SUBCASE("success with progress and digest") {
    http.route(asset.m_url, {200, data});
    uint64_t last = 0;
    const auto r = download_asset(http, source, asset, dir, [&](const download_progress_t& p) { last = p.m_received; }, {});
    CHECK(r.m_ok);
    CHECK(r.m_digest_checked);
    CHECK(last == data.size());
    CHECK(test::read_all(r.m_file) == data);
  }
  SUBCASE("interrupted transfer leaves no file") {
    test::mock_http_t::route_t route{200, data};
    route.m_cut_after = 40000;
    http.route(asset.m_url, route);
    const auto r = download_asset(http, source, asset, dir, {}, {});
    CHECK_FALSE(r.m_ok);
    CHECK(r.m_error.find("download failed") != std::string::npos);
    CHECK_FALSE(fs::exists(dir / "app.zip"));
    CHECK(no_partial_files(dir));
  }
  SUBCASE("server sends fewer bytes than declared") {
    http.route(asset.m_url, {200, data.substr(0, 5000)});
    const auto r = download_asset(http, source, asset, dir, {}, {});
    CHECK(r.m_error.find("size mismatch") != std::string::npos);
    CHECK(no_partial_files(dir));
  }
  SUBCASE("server sends more bytes than declared") {
    http.route(asset.m_url, {200, data + "tail"});
    CHECK(download_asset(http, source, asset, dir, {}, {}).m_error.find("size mismatch") != std::string::npos);
  }
  SUBCASE("corrupted content fails the SHA-256 check") {
    std::string bad = data;
    bad[500] = 'y';
    http.route(asset.m_url, {200, bad});
    const auto r = download_asset(http, source, asset, dir, {}, {});
    CHECK(r.m_error.find("SHA-256 mismatch") != std::string::npos);
    CHECK_FALSE(fs::exists(dir / "app.zip"));
  }
  SUBCASE("checksum required but missing, or provided by a checksum file") {
    asset.m_sha256.clear();
    http.route(asset.m_url, {200, data});
    CHECK(download_asset(http, source, asset, dir, {}, {}).m_error.find("cannot be verified") != std::string::npos);
    download_options_t options;
    options.m_expected_sha256 = test::sha(data);
    CHECK(download_asset(http, source, asset, dir, {}, {}, options).m_digest_checked);
    options.m_expected_sha256.clear();
    options.m_require_checksum = false;
    const auto r = download_asset(http, source, asset, dir, {}, {}, options);
    CHECK(r.m_ok);
    CHECK_FALSE(r.m_digest_checked);
  }
  SUBCASE("cancellation during the transfer") {
    http.route(asset.m_url, {200, data});
    std::stop_source stop;
    int chunks = 0;
    http.m_on_chunk = [&]() {
      if (++chunks == 3) {
        stop.request_stop();
      }
    };
    const auto r = download_asset(http, source, asset, dir, {}, stop.get_token());
    CHECK(r.m_cancelled);
    CHECK(no_partial_files(dir));
  }
  SUBCASE("foreign URL, bad name, size limits, network error") {
    auto foreign = asset;
    foreign.m_url = "https://github.com/evil/repo/releases/download/v1.1.0/app.zip";
    CHECK(download_asset(http, source, foreign, dir, {}, {}).m_error.find("does not belong") != std::string::npos);
    auto http_url = asset;
    http_url.m_url = "http://github.com/owner/app-releases/releases/download/v1.1.0/app.zip";
    CHECK_FALSE(download_asset(http, source, http_url, dir, {}, {}).m_ok);
    auto traversal = asset;
    traversal.m_name = "../app.zip";
    CHECK(download_asset(http, source, traversal, dir, {}, {}).m_error.find("unexpected asset name") != std::string::npos);
    download_options_t small;
    small.m_max_size = 1000;
    CHECK(download_asset(http, source, asset, dir, {}, {}, small).m_error.find("unexpected package size") !=
          std::string::npos);
    download_options_t huge;
    huge.m_required_free_space = UINT64_MAX / 2;
    CHECK(download_asset(http, source, asset, dir, {}, {}, huge).m_error.find("not enough disk space") !=
          std::string::npos);
    http.route(asset.m_url, {200, "", {}, true});
    CHECK(download_asset(http, source, asset, dir, {}, {}).m_error.find("cannot reach") != std::string::npos);
  }
  SUBCASE("checksum file fetch is verified against its own digest") {
    const std::string sums = test::sha(data) + "  app.zip\n";
    auto sums_asset = asset_of("SHA256SUMS", sums);
    http.route(sums_asset.m_url, {200, sums});
    std::string error;
    const auto text = fetch_checksums(http, source, sums_asset, {}, &error);
    REQUIRE(text);
    CHECK(find_checksum(*text, "app.zip") == test::sha(data));
    sums_asset.m_sha256 = test::sha("other");
    CHECK_FALSE(fetch_checksums(http, source, sums_asset, {}, &error));
    CHECK(error.find("does not match") != std::string::npos);
  }
}
