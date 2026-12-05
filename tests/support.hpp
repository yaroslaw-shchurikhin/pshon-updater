#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "pshon/updater/http.hpp"

namespace test {

struct zip_item_t {
  std::string m_name;
  std::string m_data;
  uint32_t m_mode = 0100644;
  bool m_corrupt_crc = false;
};

std::string make_zip(const std::vector<zip_item_t>& items);

struct tar_item_t {
  std::string m_name;
  std::string m_data;
  char m_type = '0';
  uint32_t m_mode = 0644;
  std::string m_link;
};

std::string make_tar(const std::vector<tar_item_t>& items);
std::string gzip(const std::string& data);

std::filesystem::path temp_dir(const std::string& name);
std::string read_all(const std::filesystem::path& p);
void write_all(const std::filesystem::path& p, const std::string& data);
std::string sha(const std::string& data);

class mock_http_t final : public pshon::updater::http_client_i {
 public:
  struct route_t {
    int32_t m_status = 200;
    std::string m_body;
    std::map<std::string, std::string> m_headers;
    bool m_network_error = false;
    bool m_timeout = false;
    uint64_t m_cut_after = UINT64_MAX;
  };

  pshon::updater::http_reply_t get(const pshon::updater::http_request_t& req, const pshon::updater::http_sink_t* sink,
                                   std::stop_token stop) override;

  void route(const std::string& url, route_t r);
  std::vector<pshon::updater::http_request_t> requests();

  std::function<void()> m_on_chunk;

 private:
  std::mutex m_mutex;
  std::map<std::string, route_t> m_routes;
  std::vector<pshon::updater::http_request_t> m_requests;
};

inline constexpr char repo[] = "owner/app-releases";

std::string latest_url();
std::string asset_url(const std::string& tag, const std::string& name);
std::string release_json(const std::string& tag, const std::vector<std::pair<std::string, std::string>>& assets,
                         bool prerelease = false);

}  // namespace test
