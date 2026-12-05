#include "pshon/updater/download.hpp"

#include <format>

#include "fs.hpp"
#include "pshon/updater/sha256.hpp"

namespace pshon::updater {

download_result_t download_asset(http_client_i& client, const update_source_t& source, const release_asset_t& asset,
                                 const std::filesystem::path& dir,
                                 const std::function<void(const download_progress_t&)>& progress, std::stop_token stop,
                                 const download_options_t& options) {
  download_result_t result;
  if (!asset.m_url.starts_with(source.download_prefix())) {
    result.m_error = "release asset URL does not belong to the update repository";
    return result;
  }
  if (asset.m_name.empty() || asset.m_name.find_first_of("/\\:") != std::string::npos ||
      asset.m_name.find("..") != std::string::npos) {
    result.m_error = std::format("unexpected asset name '{}'", asset.m_name);
    return result;
  }
  if (asset.m_size == 0 || asset.m_size > options.m_max_size) {
    result.m_error = std::format("unexpected package size ({} bytes)", asset.m_size);
    return result;
  }
  std::string expected = options.m_expected_sha256.empty() ? asset.m_sha256 : detail::lower(options.m_expected_sha256);
  if (!expected.empty() && !is_sha256_hex(expected)) {
    result.m_error = "the release checksum is not a SHA-256 value";
    return result;
  }
  if (expected.empty() && options.m_require_checksum) {
    result.m_error = std::format("{} did not provide a SHA-256 checksum for {} - the package cannot be verified",
                                 source.m_label, asset.m_name);
    return result;
  }
  if (!detail::make_dirs(dir)) {
    result.m_error = std::format("cannot write to {} (error {})", detail::utf8(dir), detail::last_error());
    return result;
  }
  if (const auto free = detail::free_space(dir)) {
    const uint64_t needed = std::max<uint64_t>(options.m_required_free_space, asset.m_size * options.m_free_space_factor);
    if (*free < needed) {
      result.m_error = std::format("not enough disk space: {} MB free, {} MB needed", *free >> 20, needed >> 20);
      return result;
    }
  }
  const auto final_path = dir / detail::from_utf8(asset.m_name);
  const auto part = dir / detail::from_utf8(asset.m_name + ".part");
  detail::file_writer_t out;
  if (!out.open(part)) {
    result.m_error = std::format("cannot write to {} (error {})", detail::utf8(dir), detail::last_error());
    return result;
  }
  sha256_t hash;
  bool overflow = false;
  http_sink_t sink;
  sink.m_write = [&](const char* data, std::size_t size) {
    if (out.written() + size > asset.m_size) {
      overflow = true;
      return false;
    }
    hash.update(data, size);
    return out.write(data, size);
  };
  sink.m_progress = [&](uint64_t received, uint64_t total) {
    if (progress) {
      progress({received, total != 0 ? total : asset.m_size});
    }
  };
  http_request_t req;
  req.m_url = asset.m_url;
  req.m_headers = {{"Accept", "application/octet-stream"}};
  const http_reply_t r = client.get(req, &sink, stop);
  const uint64_t written = out.written();
  const bool closed = out.close();
  auto fail = [&](std::string text) {
    detail::remove_file(part);
    result.m_error = std::move(text);
    return result;
  };
  if (r.m_cancelled || stop.stop_requested()) {
    result.m_cancelled = true;
    return fail("cancelled");
  }
  if (r.m_status != 200) {
    return fail(http_error_text(r, source.m_label));
  }
  if (overflow) {
    return fail(std::format("size mismatch: received more than {} bytes", asset.m_size));
  }
  if (r.m_error != 0 || !r.m_error_text.empty() || !closed) {
    return fail(!r.m_error_text.empty() ? std::format("download failed ({})", r.m_error_text)
                                        : std::format("download failed (error {})",
                                                      r.m_error != 0 ? r.m_error : detail::last_error()));
  }
  if (written != asset.m_size) {
    return fail(std::format("size mismatch: received {} bytes, expected {}", written, asset.m_size));
  }
  if (!expected.empty()) {
    if (hash.hex() != expected) {
      return fail("SHA-256 mismatch: the downloaded package does not match the release digest");
    }
    result.m_digest_checked = true;
  }
  if (!detail::move_path(part, final_path)) {
    return fail(std::format("cannot finalize download (error {})", detail::last_error()));
  }
  result.m_ok = true;
  result.m_file = final_path;
  return result;
}

std::optional<std::string> fetch_checksums(http_client_i& client, const update_source_t& source,
                                           const release_asset_t& asset, std::stop_token stop, std::string* error) {
  if (!asset.m_url.starts_with(source.download_prefix())) {
    if (error != nullptr) {
      *error = "checksum file URL does not belong to the update repository";
    }
    return std::nullopt;
  }
  http_request_t req;
  req.m_url = asset.m_url;
  req.m_headers = {{"Accept", "application/octet-stream"}};
  req.m_max_body = 256u << 10;
  const http_reply_t r = client.get(req, nullptr, stop);
  if (r.m_status != 200 || r.m_error != 0 || r.m_too_large || r.m_cancelled) {
    if (error != nullptr) {
      *error = r.m_too_large ? std::string("checksum file is too large") : http_error_text(r, source.m_label);
    }
    return std::nullopt;
  }
  if (!asset.m_sha256.empty() && sha256_hex(r.m_body) != asset.m_sha256) {
    if (error != nullptr) {
      *error = "checksum file does not match its release digest";
    }
    return std::nullopt;
  }
  return r.m_body;
}

}  // namespace pshon::updater
