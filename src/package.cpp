#include "pshon/updater/package.hpp"

#include <algorithm>
#include <format>
#include <set>

#include <nlohmann/json.hpp>

#include "archive.hpp"
#include "fs.hpp"
#include "pshon/updater/release.hpp"
#include "pshon/updater/sha256.hpp"

namespace pshon::updater {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

std::string normalize(std::string name) {
  while (name.starts_with("./")) {
    name.erase(0, 2);
  }
  while (!name.empty() && name.back() == '/') {
    name.pop_back();
  }
  return name;
}

std::string top_segment(std::string_view name) {
  return std::string(name.substr(0, name.find('/')));
}

std::string base_name(std::string_view name) {
  const auto slash = name.rfind('/');
  return std::string(slash == std::string_view::npos ? name : name.substr(slash + 1));
}

bool contains(const std::vector<std::string>& list, std::string_view value) {
  return std::ranges::find(list, value) != list.end();
}

bool link_stays_inside(std::string_view entry, std::string_view target) {
  if (target.empty() || target.front() == '/' || target.find('\\') != std::string_view::npos ||
      target.find(':') != std::string_view::npos) {
    return false;
  }
  std::vector<std::string> parts;
  std::string_view parent = entry;
  if (const auto slash = parent.rfind('/'); slash != std::string_view::npos) {
    parent = parent.substr(0, slash);
    std::size_t pos = 0;
    while (pos <= parent.size()) {
      const auto next = parent.find('/', pos);
      parts.emplace_back(parent.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos));
      if (next == std::string_view::npos) {
        break;
      }
      pos = next + 1;
    }
  }
  std::size_t pos = 0;
  while (pos <= target.size()) {
    const auto next = target.find('/', pos);
    const std::string_view part =
        target.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
    if (part == "..") {
      if (parts.empty()) {
        return false;
      }
      parts.pop_back();
    } else if (!part.empty() && part != ".") {
      parts.emplace_back(part);
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }
  return !parts.empty();
}

std::string rule_error(const package_rules_t& rules, const std::string& name, bool is_dir) {
  if (rules.m_flat && (is_dir || name.find('/') != std::string::npos)) {
    return std::format("unexpected path in the package: '{}'", name);
  }
  if (!rules.m_allowed.empty()) {
    const std::string key = rules.m_flat ? name : top_segment(name);
    if (!contains(rules.m_allowed, key)) {
      return std::format("unexpected file in the package: '{}'", name);
    }
  }
  if (name == staged_manifest_name) {
    return std::format("unexpected file in the package: '{}'", name);
  }
  return {};
}

bool is_reserved_device_name(std::string_view part) {
  const std::string base = detail::lower(part.substr(0, part.find('.')));
  if (base == "con" || base == "prn" || base == "aux" || base == "nul" || base == "conin$" || base == "conout$") {
    return true;
  }
  return base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) && base[3] >= '0' && base[3] <= '9';
}

}  // namespace

bool is_safe_relative_path(std::string_view name) {
  if (name.empty() || name.size() > 1024 || name.front() == '/' || name.find('\\') != std::string_view::npos ||
      name.find(':') != std::string_view::npos) {
    return false;
  }
  for (char c : name) {
    if (static_cast<unsigned char>(c) < 0x20) {
      return false;
    }
  }
  std::size_t pos = 0;
  while (pos <= name.size()) {
    const auto next = name.find('/', pos);
    const std::string_view part = name.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
    if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ' ||
        is_reserved_device_name(part)) {
      return false;
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }
  return true;
}

std::vector<std::string> staged_update_t::top_level_entries(const package_rules_t& rules) const {
  std::vector<std::string> out;
  for (const auto& f : m_files) {
    const std::string top = top_segment(f.m_name);
    if (!contains(rules.m_not_installed, top) && !contains(out, top)) {
      out.push_back(top);
    }
  }
  return out;
}

stage_result_t stage_package(const fs::path& archive, const fs::path& staging, const semver_t& expected,
                             const package_rules_t& rules) {
  stage_result_t result;
  auto fail = [&](std::string text) {
    detail::remove_tree(staging);
    result.m_error = std::move(text);
    return result;
  };
  std::string error;
  auto reader = detail::open_archive(archive, &error);
  if (!reader) {
    return fail(error);
  }
  detail::remove_tree(staging);
  if (!detail::make_dirs(staging)) {
    return fail(std::format("cannot create the staging folder (error {})", detail::last_error()));
  }
  const std::string root = rules.m_root.empty() ? std::string{} : expand_asset_pattern(rules.m_root, expected, rules.m_platform);
  std::set<std::string> seen;
  std::vector<std::string> links;
  std::string manifest_text;
  uint64_t total = 0;
  uint32_t entries = 0;
  detail::archive_entry_t entry;
  while (true) {
    error.clear();
    if (!reader->next(entry, &error)) {
      if (!error.empty()) {
        return fail(error);
      }
      break;
    }
    if (++entries > rules.m_max_entries) {
      return fail(std::format("unexpected number of files in the package (more than {})", rules.m_max_entries));
    }
    const std::string raw = entry.m_name;
    std::string name = normalize(raw);
    if (rules.m_skip_appledouble && (name == "__MACOSX" || name.starts_with("__MACOSX/") ||
                                     base_name(name).starts_with("._"))) {
      continue;
    }
    if (!is_safe_relative_path(name)) {
      return fail(std::format("unexpected path in the package: '{}'", raw));
    }
    if (!root.empty()) {
      if (name == root && entry.m_kind == detail::entry_kind_t::directory) {
        continue;
      }
      if (!name.starts_with(root + "/")) {
        return fail(std::format("unexpected path in the package: '{}'", raw));
      }
      name = name.substr(root.size() + 1);
    }
    const bool is_dir = entry.m_kind == detail::entry_kind_t::directory;
    if (auto e = rule_error(rules, name, is_dir); !e.empty()) {
      return fail(e);
    }
    if (!seen.insert(detail::lower(name)).second) {
      if (is_dir) {
        continue;
      }
      return fail(std::format("duplicate file in the package: '{}'", name));
    }
    for (const auto& link : links) {
      if (name.starts_with(link + "/")) {
        return fail(std::format("unexpected path in the package: '{}'", raw));
      }
    }
    if (entry.m_unsupported) {
      return fail(std::format("unsupported compression or encryption for '{}'", name));
    }
    const fs::path dest = staging / detail::from_utf8(name);
    if (is_dir) {
      if (!detail::make_dirs(dest)) {
        return fail(std::format("cannot write '{}' to the staging folder (error {})", name, detail::last_error()));
      }
      continue;
    }
    if (!detail::make_dirs(dest.parent_path())) {
      return fail(std::format("cannot write '{}' to the staging folder (error {})", name, detail::last_error()));
    }
    if (entry.m_kind == detail::entry_kind_t::symlink) {
      if (!rules.m_allow_symlinks || !link_stays_inside(name, entry.m_link)) {
        return fail(std::format("unexpected symbolic link in the package: '{}'", name));
      }
      if (!detail::make_symlink(entry.m_link, dest)) {
        return fail(std::format("cannot write '{}' to the staging folder (error {})", name, detail::last_error()));
      }
      links.push_back(name);
      result.m_update.m_files.push_back({name, 0, {}, 0, entry.m_link});
      continue;
    }
    if (entry.m_size > rules.m_max_entry_size) {
      return fail(std::format("'{}' is too large", name));
    }
    total += entry.m_size;
    if (total > rules.m_max_total_size) {
      return fail("the package is too large when unpacked");
    }
    detail::file_writer_t out;
    if (!out.open(dest)) {
      return fail(std::format("cannot write '{}' to the staging folder (error {})", name, detail::last_error()));
    }
    sha256_t hash;
    const bool capture = !rules.m_manifest.empty() && name == rules.m_manifest;
    bool write_failed = false;
    error.clear();
    const bool read = reader->read_data(
        [&](const char* data, std::size_t size) {
          if (out.written() + size > entry.m_size) {
            return false;
          }
          hash.update(data, size);
          if (capture && manifest_text.size() + size <= (1u << 20)) {
            manifest_text.append(data, size);
          }
          if (!out.write(data, size)) {
            write_failed = true;
            return false;
          }
          return true;
        },
        &error);
    const uint64_t written = out.written();
    const bool closed = out.close();
    if (write_failed || !closed) {
      return fail(std::format("cannot write '{}' to the staging folder (error {})", name, detail::last_error()));
    }
    if (!read || written != entry.m_size) {
      return fail(std::format("'{}' is corrupted in the package", name));
    }
    const uint32_t mode = entry.m_mode != 0 ? entry.m_mode : 0644;
    if (!detail::set_file_mode(dest, mode)) {
      return fail(std::format("cannot set permissions of '{}' (error {})", name, detail::last_error()));
    }
    result.m_update.m_files.push_back({name, written, hash.hex(), mode, {}});
  }
  if (result.m_update.m_files.empty()) {
    return fail("the package is empty");
  }
  for (const auto& req : rules.m_required) {
    if (!seen.contains(detail::lower(req))) {
      return fail(std::format("the package has no {}", req));
    }
  }
  if (!rules.m_manifest.empty() && seen.contains(detail::lower(rules.m_manifest))) {
    const json manifest = json::parse(manifest_text, nullptr, false);
    if (!manifest.is_discarded() && manifest.is_object()) {
      const auto version = manifest.find("version");
      if (version == manifest.end() || !version->is_string() || version->get<std::string>() != expected.str()) {
        return fail(std::format("{} version does not match the release", rules.m_manifest));
      }
      if (auto files = manifest.find("files"); files != manifest.end() && files->is_object()) {
        for (const auto& f : result.m_update.m_files) {
          if (f.m_name == rules.m_manifest || !f.m_link.empty()) {
            continue;
          }
          auto it = files->find(f.m_name);
          if (it == files->end() || !it->is_string() || detail::lower(it->get<std::string>()) != f.m_sha256) {
            return fail(std::format("{} checksum mismatch for '{}'", rules.m_manifest, f.m_name));
          }
        }
      }
    }
  }
  if (rules.m_verify) {
    if (auto e = rules.m_verify(staging, expected); !e.empty()) {
      return fail(e);
    }
  }
  result.m_update.m_version = expected;
  json out;
  out["version"] = expected.str();
  out["files"] = json::array();
  for (const auto& f : result.m_update.m_files) {
    json item = {{"name", f.m_name}, {"size", f.m_size}, {"sha256", f.m_sha256}};
    if (f.m_mode != 0) {
      item["mode"] = f.m_mode;
    }
    if (!f.m_link.empty()) {
      item["link"] = f.m_link;
    }
    out["files"].push_back(std::move(item));
  }
  if (!detail::write_file(staging / std::string(staged_manifest_name), out.dump(1))) {
    return fail(std::format("cannot write {}", staged_manifest_name));
  }
  result.m_ok = true;
  return result;
}

std::optional<staged_update_t> load_staged_update(const fs::path& staging, const package_rules_t& rules,
                                                  std::string* error) {
  auto fail = [&](std::string text) -> std::optional<staged_update_t> {
    if (error != nullptr) {
      *error = std::move(text);
    }
    return std::nullopt;
  };
  const auto data = detail::read_file(staging / std::string(staged_manifest_name), 64u << 20);
  if (!data) {
    return fail("staged update not found");
  }
  const json doc = json::parse(*data, nullptr, false);
  if (doc.is_discarded() || !doc.is_object()) {
    return fail(std::format("{} is damaged", staged_manifest_name));
  }
  staged_update_t u;
  const auto version = doc.contains("version") && doc["version"].is_string()
                           ? parse_semver(doc["version"].get<std::string>())
                           : std::nullopt;
  if (!version) {
    return fail(std::format("{} has no valid version", staged_manifest_name));
  }
  u.m_version = *version;
  std::set<std::string> names;
  const auto files = doc.find("files");
  if (files == doc.end() || !files->is_array()) {
    return fail(std::format("{} is damaged", staged_manifest_name));
  }
  for (const json& f : *files) {
    if (!f.is_object()) {
      return fail(std::format("{} is damaged", staged_manifest_name));
    }
    staged_file_t sf;
    sf.m_name = f.value("name", std::string{});
    sf.m_size = f.value("size", uint64_t{0});
    sf.m_sha256 = f.value("sha256", std::string{});
    sf.m_mode = f.value("mode", uint32_t{0});
    sf.m_link = f.value("link", std::string{});
    if (!is_safe_relative_path(sf.m_name) || !rule_error(rules, sf.m_name, false).empty() ||
        !names.insert(detail::lower(sf.m_name)).second) {
      return fail(std::format("{} lists an unexpected file '{}'", staged_manifest_name, sf.m_name));
    }
    const fs::path path = staging / detail::from_utf8(sf.m_name);
    if (!sf.m_link.empty()) {
      std::error_code ec;
      const auto target = fs::read_symlink(detail::native(path), ec);
      if (!rules.m_allow_symlinks || ec || detail::utf8(target) != sf.m_link) {
        return fail(std::format("staged file '{}' was modified or is missing", sf.m_name));
      }
    } else {
      const auto actual = sha256_file(path);
      if (!actual || *actual != sf.m_sha256) {
        return fail(std::format("staged file '{}' was modified or is missing", sf.m_name));
      }
    }
    u.m_files.push_back(std::move(sf));
  }
  for (const auto& req : rules.m_required) {
    if (!names.contains(detail::lower(req))) {
      return fail(std::format("staged update has no {}", req));
    }
  }
  return u;
}

}  // namespace pshon::updater
