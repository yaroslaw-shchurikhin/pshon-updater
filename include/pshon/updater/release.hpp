#pragma once

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "pshon/updater/http.hpp"
#include "pshon/updater/version.hpp"

namespace pshon::updater {

enum class channel_t : uint8_t {
  stable,
  prerelease,
};

struct update_source_t {
  std::string m_repo;
  channel_t m_channel = channel_t::stable;
  std::string m_api_base = "https://api.github.com";
  std::string m_download_base = "https://github.com";
  std::string m_label = "GitHub";

  [[nodiscard]] std::string download_prefix() const;
  [[nodiscard]] std::string web_url() const;
};

struct release_asset_t {
  std::string m_name;
  std::string m_url;
  uint64_t m_size = 0;
  std::string m_sha256;
};

struct release_t {
  semver_t m_version;
  std::string m_tag;
  std::string m_name;
  std::string m_body;
  std::string m_html_url;
  std::string m_published_at;
  bool m_prerelease = false;
  bool m_draft = false;
  std::vector<release_asset_t> m_assets;
};

struct host_platform_t {
  std::string m_os;
  std::string m_arch;
};

[[nodiscard]] host_platform_t host_platform();
[[nodiscard]] std::string expand_asset_pattern(std::string_view pattern, const semver_t& version,
                                               const host_platform_t& platform = host_platform());
[[nodiscard]] const release_asset_t* find_asset(const release_t& release, std::string_view name);
[[nodiscard]] std::optional<std::string> find_checksum(std::string_view sums, std::string_view file_name);

[[nodiscard]] std::optional<release_t> parse_release_json(const std::string& json, std::string* error);
[[nodiscard]] std::optional<std::vector<release_t>> parse_release_list_json(const std::string& json,
                                                                            std::string* error);

enum class check_status_t : uint8_t {
  up_to_date,
  available,
  no_releases,
  error,
};

struct check_cache_t {
  std::string m_etag;
  std::string m_body;
};

struct check_result_t {
  check_status_t m_status = check_status_t::error;
  std::optional<release_t> m_release;
  std::string m_error;
  std::string m_etag;
  std::string m_body;
  bool m_not_modified = false;
};

[[nodiscard]] std::vector<std::pair<std::string, std::string>> github_api_headers();
[[nodiscard]] std::string http_error_text(const http_reply_t& reply, std::string_view host_label = "GitHub");
[[nodiscard]] std::optional<release_t> select_release(const std::string& body, channel_t channel, std::string* error);

[[nodiscard]] check_result_t check_for_update(http_client_i& client, const update_source_t& source,
                                              const semver_t& current, const check_cache_t& cache,
                                              std::stop_token stop = {});

}  // namespace pshon::updater
