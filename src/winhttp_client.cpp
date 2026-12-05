#include "pshon/updater/http.hpp"

#ifdef _WIN32

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>

#include <windows.h>
#include <winhttp.h>

namespace pshon::updater {

namespace {

std::wstring to_wide(const std::string& s) {
  if (s.empty()) {
    return {};
  }
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string to_utf8(const std::wstring& s) {
  if (s.empty()) {
    return {};
  }
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
  return out;
}

std::string lower(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

class handle_t {
 public:
  explicit handle_t(HINTERNET h = nullptr) : m_h(h) {}
  ~handle_t() {
    if (m_h != nullptr) {
      WinHttpCloseHandle(m_h);
    }
  }
  handle_t(const handle_t&) = delete;
  handle_t& operator=(const handle_t&) = delete;
  [[nodiscard]] HINTERNET get() const { return m_h; }
  explicit operator bool() const { return m_h != nullptr; }

 private:
  HINTERNET m_h;
};

class winhttp_client_t final : public http_client_i {
 public:
  winhttp_client_t(std::string user_agent, proxy_config_t proxy)
      : m_user_agent(std::move(user_agent)), m_proxy(std::move(proxy)) {}

  http_reply_t get(const http_request_t& request, const http_sink_t* sink, std::stop_token stop) override {
    http_reply_t r;
    if (!request.m_url.starts_with("https://")) {
      r.m_error = ERROR_INVALID_PARAMETER;
      return r;
    }
    const std::wstring url = to_wide(request.m_url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[4096]{};
    wchar_t extra[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = static_cast<DWORD>(std::size(extra));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) {
      r.m_error = ERROR_INVALID_PARAMETER;
      return r;
    }
    const std::wstring ua = to_wide(m_user_agent);
    handle_t session(m_proxy.m_mode == proxy_config_t::mode_t::named
                         ? WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NAMED_PROXY, to_wide(m_proxy.m_server).c_str(),
                                       L"<local>", 0)
                     : m_proxy.m_mode == proxy_config_t::mode_t::direct
                         ? WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0)
                         : WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
      r.m_error = GetLastError();
      return r;
    }
    WinHttpSetTimeouts(session.get(), 15000, 15000, 30000, 30000);
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
      protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
      WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
#else
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
#endif
    handle_t connect(WinHttpConnect(session.get(), host, uc.nPort, 0));
    if (!connect) {
      r.m_error = GetLastError();
      return r;
    }
    const std::wstring object = std::wstring(path) + extra;
    handle_t req(WinHttpOpenRequest(connect.get(), L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                    WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) {
      r.m_error = GetLastError();
      return r;
    }
    std::wstring headers;
    for (const auto& [k, v] : request.m_headers) {
      headers += to_wide(k) + L": " + to_wide(v) + L"\r\n";
    }
    BOOL ok = WinHttpSendRequest(req.get(), headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                 headers.empty() ? 0 : static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) {
      ok = WinHttpReceiveResponse(req.get(), nullptr);
    }
    if (!ok) {
      r.m_error = GetLastError();
      r.m_timeout = r.m_error == ERROR_WINHTTP_TIMEOUT;
      return r;
    }
    DWORD status = 0;
    DWORD size = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    r.m_status = static_cast<int32_t>(status);
    DWORD hsize = 0;
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &hsize,
                        WINHTTP_NO_HEADER_INDEX);
    if (hsize > 0) {
      std::wstring raw(hsize / sizeof(wchar_t), L'\0');
      if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(),
                              &hsize, WINHTTP_NO_HEADER_INDEX)) {
        raw.resize(hsize / sizeof(wchar_t));
        const std::string text = to_utf8(raw);
        std::size_t pos = 0;
        while (pos < text.size()) {
          const auto end = text.find("\r\n", pos);
          const std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
          if (const auto colon = line.find(':'); colon != std::string::npos) {
            std::string value = line.substr(colon + 1);
            value.erase(0, value.find_first_not_of(' '));
            r.m_headers[lower(line.substr(0, colon))] = value;
          }
          if (end == std::string::npos) {
            break;
          }
          pos = end + 2;
        }
      }
    }
    uint64_t total = 0;
    if (auto it = r.m_headers.find("content-length"); it != r.m_headers.end()) {
      total = std::strtoull(it->second.c_str(), nullptr, 10);
    }
    const bool stream = sink != nullptr && r.m_status == 200;
    std::vector<char> buffer(64 * 1024);
    while (true) {
      if (stop.stop_requested()) {
        r.m_cancelled = true;
        break;
      }
      DWORD available = 0;
      if (!WinHttpQueryDataAvailable(req.get(), &available)) {
        r.m_error = GetLastError();
        r.m_timeout = r.m_error == ERROR_WINHTTP_TIMEOUT;
        break;
      }
      if (available == 0) {
        break;
      }
      DWORD read = 0;
      const DWORD chunk = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
      if (!WinHttpReadData(req.get(), buffer.data(), chunk, &read)) {
        r.m_error = GetLastError();
        break;
      }
      r.m_received += read;
      if (stream) {
        if (!sink->m_write(buffer.data(), read)) {
          r.m_error = ERROR_WRITE_FAULT;
          break;
        }
        if (sink->m_progress) {
          sink->m_progress(r.m_received, total);
        }
      } else {
        if (r.m_body.size() + read > request.m_max_body) {
          r.m_too_large = true;
          break;
        }
        r.m_body.append(buffer.data(), read);
      }
    }
    return r;
  }

 private:
  std::string m_user_agent;
  proxy_config_t m_proxy;
};

}  // namespace

bool winhttp_available() {
  return true;
}

std::unique_ptr<http_client_i> make_winhttp_client(const std::string& user_agent, const proxy_config_t& proxy) {
  return std::make_unique<winhttp_client_t>(user_agent, proxy);
}

}  // namespace pshon::updater

#else

namespace pshon::updater {

bool winhttp_available() {
  return false;
}

std::unique_ptr<http_client_i> make_winhttp_client(const std::string&, const proxy_config_t&) {
  return nullptr;
}

}  // namespace pshon::updater

#endif
