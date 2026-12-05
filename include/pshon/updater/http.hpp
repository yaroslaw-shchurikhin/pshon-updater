#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace pshon::updater {

struct http_request_t {
  std::string m_url;
  std::vector<std::pair<std::string, std::string>> m_headers;
  uint64_t m_max_body = 4u << 20;
};

struct http_reply_t {
  int32_t m_status = 0;
  uint32_t m_error = 0;
  std::string m_error_text;
  bool m_timeout = false;
  bool m_cancelled = false;
  bool m_too_large = false;
  std::string m_body;
  std::map<std::string, std::string> m_headers;
  uint64_t m_received = 0;
};

struct http_sink_t {
  std::function<bool(const char* data, std::size_t size)> m_write;
  std::function<void(uint64_t received, uint64_t total)> m_progress;
};

class http_client_i {
 public:
  virtual ~http_client_i() = default;
  virtual http_reply_t get(const http_request_t& request, const http_sink_t* sink, std::stop_token stop) = 0;
};

using http_client_factory_t = std::function<std::unique_ptr<http_client_i>()>;

struct proxy_config_t {
  enum class mode_t : uint8_t {
    automatic,
    named,
    direct,
  };
  mode_t m_mode = mode_t::automatic;
  std::string m_server;
};

[[nodiscard]] bool winhttp_available();
[[nodiscard]] std::unique_ptr<http_client_i> make_winhttp_client(const std::string& user_agent,
                                                                 const proxy_config_t& proxy = {});

}  // namespace pshon::updater
