#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>

#include "pshon/updater/http.hpp"
#include "pshon/updater/release.hpp"

namespace pshon::updater {

struct download_progress_t {
  uint64_t m_received = 0;
  uint64_t m_total = 0;
};

struct download_options_t {
  uint64_t m_max_size = 200ull << 20;
  uint64_t m_free_space_factor = 3;
  uint64_t m_required_free_space = 0;
  bool m_require_checksum = true;
  std::string m_expected_sha256;
};

struct download_result_t {
  bool m_ok = false;
  bool m_cancelled = false;
  std::filesystem::path m_file;
  std::string m_error;
  bool m_digest_checked = false;
};

[[nodiscard]] download_result_t download_asset(http_client_i& client, const update_source_t& source,
                                               const release_asset_t& asset, const std::filesystem::path& dir,
                                               const std::function<void(const download_progress_t&)>& progress,
                                               std::stop_token stop, const download_options_t& options = {});

[[nodiscard]] std::optional<std::string> fetch_checksums(http_client_i& client, const update_source_t& source,
                                                         const release_asset_t& asset, std::stop_token stop,
                                                         std::string* error);

}  // namespace pshon::updater
