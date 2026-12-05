#include "support.hpp"

#include <cstring>
#include <format>
#include <fstream>
#include <random>
#include <sstream>

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

#include "pshon/updater/process.hpp"
#include "pshon/updater/sha256.hpp"

namespace test {

namespace {

void put16(std::string& s, uint32_t v) {
  s.push_back(static_cast<char>(v & 0xFF));
  s.push_back(static_cast<char>((v >> 8) & 0xFF));
}

void put32(std::string& s, uint32_t v) {
  put16(s, v & 0xFFFF);
  put16(s, v >> 16);
}

void octal(char* field, std::size_t n, uint64_t value) {
  std::string text = std::format("{:0{}o}", value, n - 1);
  std::memcpy(field, text.data(), n - 1);
  field[n - 1] = 0;
}

}  // namespace

std::string make_zip(const std::vector<zip_item_t>& items) {
  std::string out;
  std::string central;
  for (const auto& it : items) {
    uint32_t crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(it.m_data.data()),
                                                  it.m_data.size()));
    if (it.m_corrupt_crc) {
      crc ^= 0xDEADBEEF;
    }
    const uint32_t offset = static_cast<uint32_t>(out.size());
    put32(out, 0x04034b50);
    put16(out, 20);
    put16(out, 0x0800);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0x21);
    put32(out, crc);
    put32(out, static_cast<uint32_t>(it.m_data.size()));
    put32(out, static_cast<uint32_t>(it.m_data.size()));
    put16(out, static_cast<uint32_t>(it.m_name.size()));
    put16(out, 0);
    out += it.m_name;
    out += it.m_data;
    put32(central, 0x02014b50);
    put16(central, (3u << 8) | 20);
    put16(central, 20);
    put16(central, 0x0800);
    put16(central, 0);
    put16(central, 0);
    put16(central, 0x21);
    put32(central, crc);
    put32(central, static_cast<uint32_t>(it.m_data.size()));
    put32(central, static_cast<uint32_t>(it.m_data.size()));
    put16(central, static_cast<uint32_t>(it.m_name.size()));
    put16(central, 0);
    put16(central, 0);
    put16(central, 0);
    put16(central, 0);
    put32(central, (it.m_mode << 16) | (it.m_name.ends_with('/') ? 0x10u : 0u));
    put32(central, offset);
    central += it.m_name;
  }
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  out += central;
  put32(out, 0x06054b50);
  put16(out, 0);
  put16(out, 0);
  put16(out, static_cast<uint32_t>(items.size()));
  put16(out, static_cast<uint32_t>(items.size()));
  put32(out, static_cast<uint32_t>(central.size()));
  put32(out, central_offset);
  put16(out, 0);
  return out;
}

std::string make_tar(const std::vector<tar_item_t>& items) {
  std::string out;
  for (const auto& it : items) {
    char h[512] = {};
    std::memcpy(h, it.m_name.data(), std::min<std::size_t>(it.m_name.size(), 100));
    octal(h + 100, 8, it.m_mode);
    octal(h + 108, 8, 0);
    octal(h + 116, 8, 0);
    octal(h + 124, 12, it.m_data.size());
    octal(h + 136, 12, 0);
    h[156] = it.m_type;
    std::memcpy(h + 157, it.m_link.data(), std::min<std::size_t>(it.m_link.size(), 100));
    std::memcpy(h + 257, "ustar", 6);
    h[263] = '0';
    h[264] = '0';
    std::memset(h + 148, ' ', 8);
    uint64_t sum = 0;
    for (unsigned char c : h) {
      sum += c;
    }
    octal(h + 148, 7, sum);
    h[155] = ' ';
    out.append(h, 512);
    out += it.m_data;
    out.append((512 - it.m_data.size() % 512) % 512, '\0');
  }
  out.append(1024, '\0');
  return out;
}

std::string gzip(const std::string& data) {
  std::string out = std::string("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03", 10);
  mz_stream z{};
  mz_deflateInit2(&z, MZ_DEFAULT_LEVEL, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS, 9, MZ_DEFAULT_STRATEGY);
  std::string buffer(mz_deflateBound(&z, static_cast<mz_ulong>(data.size())) + 64, '\0');
  z.next_in = reinterpret_cast<const unsigned char*>(data.data());
  z.avail_in = static_cast<unsigned int>(data.size());
  z.next_out = reinterpret_cast<unsigned char*>(buffer.data());
  z.avail_out = static_cast<unsigned int>(buffer.size());
  mz_deflate(&z, MZ_FINISH);
  buffer.resize(buffer.size() - z.avail_out);
  mz_deflateEnd(&z);
  out += buffer;
  put32(out, static_cast<uint32_t>(
                 mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(data.data()), data.size())));
  put32(out, static_cast<uint32_t>(data.size()));
  return out;
}

std::filesystem::path temp_dir(const std::string& name) {
  static const std::string run = std::to_string(pshon::updater::current_process_id());
  auto dir = std::filesystem::temp_directory_path() / "pshon_updater_tests" / (name + "_" + run);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  return dir;
}

std::string read_all(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void write_all(const std::filesystem::path& p, const std::string& data) {
  std::filesystem::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << data;
}

std::string sha(const std::string& data) {
  return pshon::updater::sha256_hex(data);
}

pshon::updater::http_reply_t mock_http_t::get(const pshon::updater::http_request_t& req,
                                              const pshon::updater::http_sink_t* sink, std::stop_token stop) {
  route_t route;
  {
    std::lock_guard lock(m_mutex);
    m_requests.push_back(req);
    auto it = m_routes.find(req.m_url);
    if (it == m_routes.end()) {
      pshon::updater::http_reply_t r;
      r.m_status = 404;
      return r;
    }
    route = it->second;
  }
  pshon::updater::http_reply_t r;
  if (route.m_network_error) {
    r.m_error = 12029;
    return r;
  }
  if (route.m_timeout) {
    r.m_error = 12002;
    r.m_timeout = true;
    return r;
  }
  r.m_status = route.m_status;
  r.m_headers = route.m_headers;
  const std::string& body = route.m_body;
  if (sink != nullptr && r.m_status == 200) {
    for (std::size_t pos = 0; pos < body.size(); pos += 4096) {
      if (m_on_chunk) {
        m_on_chunk();
      }
      if (stop.stop_requested()) {
        r.m_cancelled = true;
        return r;
      }
      if (pos >= route.m_cut_after) {
        r.m_error = 12030;
        return r;
      }
      const std::size_t n = std::min<std::size_t>(4096, body.size() - pos);
      if (!sink->m_write(body.data() + pos, n)) {
        r.m_error = 29;
        return r;
      }
      r.m_received += n;
      if (sink->m_progress) {
        sink->m_progress(r.m_received, body.size());
      }
    }
  } else {
    if (body.size() > req.m_max_body) {
      r.m_too_large = true;
      return r;
    }
    r.m_body = body;
  }
  return r;
}

void mock_http_t::route(const std::string& url, route_t r) {
  std::lock_guard lock(m_mutex);
  m_routes[url] = std::move(r);
}

std::vector<pshon::updater::http_request_t> mock_http_t::requests() {
  std::lock_guard lock(m_mutex);
  return m_requests;
}

std::string latest_url() {
  return std::format("https://api.github.com/repos/{}/releases/latest", repo);
}

std::string asset_url(const std::string& tag, const std::string& name) {
  return std::format("https://github.com/{}/releases/download/{}/{}", repo, tag, name);
}

std::string release_json(const std::string& tag, const std::vector<std::pair<std::string, std::string>>& assets,
                         bool prerelease) {
  std::string list;
  for (const auto& [name, data] : assets) {
    if (!list.empty()) {
      list += ",";
    }
    list += std::format(R"({{"name":"{}","browser_download_url":"{}","size":{},"digest":"sha256:{}"}})", name,
                        asset_url(tag, name), data.size(), sha(data));
  }
  return std::format(
      R"({{"tag_name":"{}","name":"App {}","body":"notes","html_url":"https://github.com/{}/releases/tag/{}","published_at":"2026-12-01T10:00:00Z","prerelease":{},"draft":false,"assets":[{}]}})",
      tag, tag, repo, tag, prerelease ? "true" : "false", list);
}

}  // namespace test
