#include "pshon/updater/release.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <format>

#include <nlohmann/json.hpp>

namespace pshon::updater {

namespace {

using json = nlohmann::json;

std::string json_str(const json& j, const char* key) {
  if (auto it = j.find(key); it != j.end() && it->is_string()) {
    return it->get<std::string>();
  }
  return {};
}

bool json_bool(const json& j, const char* key) {
  if (auto it = j.find(key); it != j.end() && it->is_boolean()) {
    return it->get<bool>();
  }
  return false;
}

void replace_all(std::string& s, std::string_view from, std::string_view to) {
  std::size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
}

std::optional<release_t> release_from_json(const json& doc, std::string* error) {
  if (!doc.is_object()) {
    if (error != nullptr) {
      *error = "release metadata is not an object";
    }
    return std::nullopt;
  }
  release_t r;
  r.m_tag = json_str(doc, "tag_name");
  r.m_name = json_str(doc, "name");
  r.m_body = json_str(doc, "body");
  r.m_html_url = json_str(doc, "html_url");
  r.m_published_at = json_str(doc, "published_at");
  r.m_prerelease = json_bool(doc, "prerelease");
  r.m_draft = json_bool(doc, "draft");
  const auto version = parse_semver(r.m_tag);
  if (!version) {
    if (error != nullptr) {
      *error = std::format("release tag '{}' is not a version vX.Y.Z", r.m_tag);
    }
    return std::nullopt;
  }
  r.m_version = *version;
  if (auto it = doc.find("assets"); it != doc.end() && it->is_array()) {
    for (const json& a : *it) {
      if (!a.is_object()) {
        continue;
      }
      release_asset_t asset;
      asset.m_name = json_str(a, "name");
      asset.m_url = json_str(a, "browser_download_url");
      if (auto s = a.find("size"); s != a.end() && s->is_number_unsigned()) {
        asset.m_size = s->get<uint64_t>();
      }
      const std::string digest = json_str(a, "digest");
      if (digest.starts_with("sha256:") && digest.size() == 7 + 64) {
        std::string hex = digest.substr(7);
        for (char& c : hex) {
          c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (std::ranges::all_of(hex, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; })) {
          asset.m_sha256 = std::move(hex);
        }
      }
      r.m_assets.push_back(std::move(asset));
    }
  }
  return r;
}

bool offered(const release_t& r, channel_t channel) {
  if (r.m_draft) {
    return false;
  }
  if (channel == channel_t::stable) {
    return !r.m_prerelease && !r.m_version.is_prerelease();
  }
  return true;
}

}  // namespace

std::string update_source_t::download_prefix() const {
  return std::format("{}/{}/releases/download/", m_download_base, m_repo);
}

std::string update_source_t::web_url() const {
  return std::format("{}/{}", m_download_base, m_repo);
}

host_platform_t host_platform() {
  host_platform_t p;
#if defined(_WIN32)
  p.m_os = "windows";
#elif defined(__APPLE__)
  p.m_os = "macos";
#else
  p.m_os = "linux";
#endif
#if defined(_M_ARM64) || defined(__aarch64__) || defined(__arm64__)
  p.m_arch = "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
  p.m_arch = "x86_64";
#else
  p.m_arch = "unknown";
#endif
  return p;
}

std::string expand_asset_pattern(std::string_view pattern, const semver_t& version, const host_platform_t& platform) {
  std::string out(pattern);
  replace_all(out, "{version}", version.str());
  replace_all(out, "{tag}", version.tag());
  replace_all(out, "{os}", platform.m_os);
  replace_all(out, "{arch}", platform.m_arch);
  return out;
}

const release_asset_t* find_asset(const release_t& release, std::string_view name) {
  for (const auto& a : release.m_assets) {
    if (a.m_name == name) {
      return &a;
    }
  }
  return nullptr;
}

std::optional<std::string> find_checksum(std::string_view sums, std::string_view file_name) {
  std::size_t pos = 0;
  while (pos < sums.size()) {
    auto end = sums.find('\n', pos);
    if (end == std::string_view::npos) {
      end = sums.size();
    }
    std::string_view line = sums.substr(pos, end - pos);
    pos = end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
      line.remove_suffix(1);
    }
    if (line.size() < 66) {
      continue;
    }
    std::string hex(line.substr(0, 64));
    for (char& c : hex) {
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    std::string_view rest = line.substr(64);
    if (rest.front() != ' ' && rest.front() != '\t') {
      continue;
    }
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
      rest.remove_prefix(1);
    }
    if (!rest.empty() && rest.front() == '*') {
      rest.remove_prefix(1);
    }
    if (const auto slash = rest.find_last_of('/'); slash != std::string_view::npos) {
      rest.remove_prefix(slash + 1);
    }
    if (rest == file_name &&
        std::ranges::all_of(hex, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) {
      return hex;
    }
  }
  return std::nullopt;
}

std::optional<release_t> parse_release_json(const std::string& text, std::string* error) {
  const json doc = json::parse(text, nullptr, false);
  if (doc.is_discarded() || !doc.is_object()) {
    if (error != nullptr) {
      *error = "GitHub returned invalid JSON";
    }
    return std::nullopt;
  }
  return release_from_json(doc, error);
}

std::optional<std::vector<release_t>> parse_release_list_json(const std::string& text, std::string* error) {
  const json doc = json::parse(text, nullptr, false);
  if (doc.is_discarded() || !doc.is_array()) {
    if (error != nullptr) {
      *error = "GitHub returned invalid JSON";
    }
    return std::nullopt;
  }
  std::vector<release_t> out;
  for (const json& item : doc) {
    if (auto r = release_from_json(item, nullptr)) {
      out.push_back(std::move(*r));
    }
  }
  return out;
}

std::optional<release_t> select_release(const std::string& body, channel_t channel, std::string* error) {
  const json doc = json::parse(body, nullptr, false);
  if (doc.is_discarded() || (!doc.is_object() && !doc.is_array())) {
    if (error != nullptr) {
      *error = "GitHub returned invalid JSON";
    }
    return std::nullopt;
  }
  if (doc.is_object()) {
    auto r = release_from_json(doc, error);
    if (!r) {
      return std::nullopt;
    }
    if (!offered(*r, channel)) {
      if (error != nullptr) {
        error->clear();
      }
      return std::nullopt;
    }
    return r;
  }
  std::optional<release_t> best;
  for (const json& item : doc) {
    auto r = release_from_json(item, nullptr);
    if (r && offered(*r, channel) && (!best || r->m_version > best->m_version)) {
      best = std::move(r);
    }
  }
  if (!best && error != nullptr) {
    error->clear();
  }
  return best;
}

std::vector<std::pair<std::string, std::string>> github_api_headers() {
  return {{"Accept", "application/vnd.github+json"}, {"X-GitHub-Api-Version", "2022-11-28"}};
}

std::string http_error_text(const http_reply_t& r, std::string_view host) {
  if (r.m_cancelled) {
    return "cancelled";
  }
  if (r.m_timeout) {
    return std::format("{} did not answer in time", host);
  }
  if (r.m_status == 0) {
    if (!r.m_error_text.empty()) {
      return std::format("cannot reach {} ({})", host, r.m_error_text);
    }
    return std::format("cannot reach {} (network error {})", host, r.m_error);
  }
  if (r.m_status == 429 || (r.m_status == 403 && r.m_headers.contains("x-ratelimit-remaining") &&
                            r.m_headers.at("x-ratelimit-remaining") == "0")) {
    std::string when;
    if (auto it = r.m_headers.find("x-ratelimit-reset"); it != r.m_headers.end()) {
      const auto reset = std::strtoll(it->second.c_str(), nullptr, 10);
      const auto now =
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
              .count();
      if (reset > now) {
        when = std::format(" - try again in {} min", (reset - now + 59) / 60);
      }
    }
    return std::format("{} API rate limit reached{}", host, when);
  }
  if (r.m_status == 403) {
    return std::format("{} refused the request (HTTP 403)", host);
  }
  if (r.m_status >= 500) {
    return std::format("{} server error (HTTP {})", host, r.m_status);
  }
  return std::format("unexpected HTTP {}", r.m_status);
}

check_result_t check_for_update(http_client_i& client, const update_source_t& source, const semver_t& current,
                                const check_cache_t& cache, std::stop_token stop) {
  check_result_t result;
  http_request_t req;
  req.m_url = source.m_channel == channel_t::stable
                  ? std::format("{}/repos/{}/releases/latest", source.m_api_base, source.m_repo)
                  : std::format("{}/repos/{}/releases?per_page=30", source.m_api_base, source.m_repo);
  req.m_headers = github_api_headers();
  if (!cache.m_etag.empty() && !cache.m_body.empty()) {
    req.m_headers.emplace_back("If-None-Match", cache.m_etag);
  }
  const http_reply_t r = client.get(req, nullptr, stop);
  std::string body;
  if (r.m_status == 304 && !cache.m_body.empty()) {
    body = cache.m_body;
    result.m_etag = cache.m_etag;
    result.m_not_modified = true;
  } else if (r.m_status == 200 && !r.m_too_large && r.m_error == 0 && !r.m_cancelled) {
    body = r.m_body;
    if (auto it = r.m_headers.find("etag"); it != r.m_headers.end()) {
      result.m_etag = it->second;
    }
  } else if (r.m_status == 404) {
    http_request_t repo_req;
    repo_req.m_url = std::format("{}/repos/{}", source.m_api_base, source.m_repo);
    repo_req.m_headers = github_api_headers();
    const http_reply_t rr = client.get(repo_req, nullptr, stop);
    if (rr.m_status == 200) {
      result.m_status = check_status_t::no_releases;
      return result;
    }
    result.m_error = rr.m_status == 404
                         ? std::format("update repository {} is not available (missing or private)", source.m_repo)
                         : http_error_text(rr, source.m_label);
    return result;
  } else {
    result.m_error = r.m_too_large ? std::format("{} response is too large", source.m_label)
                                   : http_error_text(r, source.m_label);
    return result;
  }
  result.m_body = body;
  std::string error;
  auto release = select_release(body, source.m_channel, &error);
  if (!release) {
    if (!error.empty()) {
      result.m_error = error;
      return result;
    }
    result.m_status = check_status_t::no_releases;
    return result;
  }
  result.m_status = release->m_version > current ? check_status_t::available : check_status_t::up_to_date;
  result.m_release = std::move(release);
  return result;
}

}  // namespace pshon::updater
