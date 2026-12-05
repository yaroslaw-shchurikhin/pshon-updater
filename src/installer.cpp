#include "pshon/updater/installer.hpp"

#include <algorithm>
#include <format>

#include <nlohmann/json.hpp>

#include "fs.hpp"
#include "pshon/updater/sha256.hpp"

namespace pshon::updater {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

fs::path work_dir(const fs::path& target, std::string_view name) {
  return target / detail::from_utf8(name);
}

bool write_journal(const fs::path& file, const json& doc) {
  return detail::write_file_atomic(file, doc.dump(1));
}

void rollback(const fs::path& target, std::string_view work_name, const std::vector<std::string>& entries,
              const std::vector<bool>& had_original, std::vector<std::string>& log) {
  const auto work = work_dir(target, work_name);
  for (std::size_t i = entries.size(); i-- > 0;) {
    const auto name = detail::from_utf8(entries[i]);
    const auto dst = target / name;
    const auto backup = work / "backup" / name;
    if (had_original[i]) {
      if (detail::path_exists(backup)) {
        if (detail::path_exists(dst) && !detail::path_exists(work / "new" / name)) {
          detail::remove_tree(dst);
        }
        if (detail::move_path(backup, dst)) {
          log.push_back(std::format("rollback: restored {}", entries[i]));
        } else {
          log.push_back(std::format("rollback: FAILED to restore {} (error {}) - backup kept in {}", entries[i],
                                    detail::last_error(), detail::utf8(backup)));
        }
      }
    } else if (detail::path_exists(dst) && !detail::path_exists(work / "new" / name)) {
      detail::remove_tree(dst);
      log.push_back(std::format("rollback: removed added {}", entries[i]));
    }
  }
}

bool backups_restored(const fs::path& work) {
  std::error_code ec;
  const auto backup = work / "backup";
  if (!fs::exists(detail::native(backup), ec)) {
    return true;
  }
  return fs::is_empty(detail::native(backup), ec) && !ec;
}

}  // namespace

bool can_write_directory(const fs::path& dir) {
  return detail::probe_write(dir);
}

bool recover_interrupted_install(const fs::path& target, std::string_view work_name, std::vector<std::string>* log) {
  const auto work = work_dir(target, work_name);
  const auto journal = work / "journal.json";
  std::vector<std::string> local;
  std::vector<std::string>& out = log != nullptr ? *log : local;
  if (!detail::path_exists(journal)) {
    if (detail::path_exists(work)) {
      if (!backups_restored(work)) {
        out.push_back("recovery: backups without a journal - kept for manual restore in " + detail::utf8(work));
        return false;
      }
      detail::remove_tree(work);
    }
    return true;
  }
  const auto data = detail::read_file(journal, 1u << 20);
  const json doc = data ? json::parse(*data, nullptr, false) : json();
  if (doc.is_discarded() || !doc.is_object()) {
    out.push_back("recovery: journal is damaged - backups kept for manual restore in " + detail::utf8(work));
    return false;
  }
  if (doc.value("state", std::string{}) == "replacing") {
    std::vector<std::string> entries;
    std::vector<bool> had;
    const auto files = doc.find("files");
    if (files != doc.end() && files->is_array()) {
      for (const json& f : *files) {
        if (!f.is_object()) {
          continue;
        }
        const std::string name = f.value("name", std::string{});
        if (!is_safe_relative_path(name) || name.find('/') != std::string::npos) {
          out.push_back("recovery: journal lists an unexpected entry - backups kept in " + detail::utf8(work));
          return false;
        }
        entries.push_back(name);
        had.push_back(f.value("had_original", false));
      }
    }
    out.push_back("recovery: interrupted update found - rolling back");
    rollback(target, work_name, entries, had, out);
    if (!backups_restored(work)) {
      out.push_back("recovery: some backups could not be restored - kept in " + detail::utf8(work));
      return false;
    }
  }
  detail::remove_tree(work);
  return true;
}

install_result_t install_update(const install_options_t& o) {
  install_result_t r;
  auto& log = r.m_log;
  std::string error;
  const auto staged = load_staged_update(o.m_staging, o.m_rules, &error);
  if (!staged) {
    r.m_error = error;
    return r;
  }
  if (staged->m_version != o.m_expected) {
    r.m_error = std::format("staged version {} does not match {}", staged->m_version.str(), o.m_expected.str());
    return r;
  }
  if (!can_write_directory(o.m_target)) {
    r.m_access_denied = true;
    r.m_error = "no write access to " + detail::utf8(o.m_target);
    return r;
  }
  if (!recover_interrupted_install(o.m_target, o.m_work_dir_name, &log)) {
    r.m_error = "a previous interrupted update could not be recovered";
    return r;
  }
  const auto work = work_dir(o.m_target, o.m_work_dir_name);
  if (!detail::make_dirs(work / "new") || !detail::make_dirs(work / "backup")) {
    r.m_error = std::format("cannot create {} (error {})", detail::utf8(work), detail::last_error());
    return r;
  }
  detail::set_hidden(work);
  std::vector<std::string> entries = staged->top_level_entries(o.m_rules);
  std::ranges::stable_partition(entries, [&](const std::string& e) {
    return std::ranges::find(o.m_install_last, e) == o.m_install_last.end();
  });
  std::vector<bool> had_original;
  for (const auto& entry : entries) {
    const auto name = detail::from_utf8(entry);
    if (!detail::copy_tree(o.m_staging / name, work / "new" / name, &error)) {
      r.m_error = error;
      detail::remove_tree(work);
      return r;
    }
    had_original.push_back(detail::path_exists(o.m_target / name));
  }
  json journal;
  journal["state"] = "replacing";
  journal["version"] = o.m_expected.str();
  journal["files"] = json::array();
  for (std::size_t i = 0; i < entries.size(); ++i) {
    journal["files"].push_back({{"name", entries[i]}, {"had_original", static_cast<bool>(had_original[i])}});
  }
  if (!write_journal(work / "journal.json", journal)) {
    r.m_error = "cannot write the update journal";
    detail::remove_tree(work);
    return r;
  }
  auto abort = [&](std::string text) {
    r.m_error = std::move(text);
    log.push_back("install failed: " + r.m_error);
    rollback(o.m_target, o.m_work_dir_name, entries, had_original, log);
    if (backups_restored(work)) {
      detail::remove_tree(work);
    } else {
      log.push_back("rollback incomplete - backups kept in " + detail::utf8(work));
    }
    r.m_rolled_back = true;
    return r;
  };
  int replaced = 0;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const auto name = detail::from_utf8(entries[i]);
    const auto dst = o.m_target / name;
    if (had_original[i] && !detail::move_path(dst, work / "backup" / name)) {
      return abort(std::format("cannot back up {} (error {}) - is it still running?", entries[i],
                               detail::last_error()));
    }
    if (o.m_fail_after >= 0 && replaced == o.m_fail_after) {
      return abort("simulated failure (test)");
    }
    if (!detail::move_path(work / "new" / name, dst)) {
      return abort(std::format("cannot install {} (error {})", entries[i], detail::last_error()));
    }
    ++replaced;
    log.push_back("installed " + entries[i]);
  }
  for (const auto& f : staged->m_files) {
    if (std::ranges::find(o.m_rules.m_not_installed, f.m_name.substr(0, f.m_name.find('/'))) !=
        o.m_rules.m_not_installed.end()) {
      continue;
    }
    const auto path = o.m_target / detail::from_utf8(f.m_name);
    if (!f.m_link.empty()) {
      std::error_code ec;
      if (detail::utf8(fs::read_symlink(detail::native(path), ec)) != f.m_link || ec) {
        return abort(std::format("verification failed for {}", f.m_name));
      }
      continue;
    }
    const auto actual = sha256_file(path);
    if (!actual || *actual != f.m_sha256) {
      return abort(std::format("verification failed for {}", f.m_name));
    }
  }
  if (o.m_verify_installed) {
    if (auto e = o.m_verify_installed(o.m_target, o.m_expected); !e.empty()) {
      return abort(e);
    }
  }
  journal["state"] = "done";
  (void)write_journal(work / "journal.json", journal);
  detail::remove_tree(work);
  log.push_back(std::format("update to {} installed", o.m_expected.str()));
  r.m_ok = true;
  return r;
}

}  // namespace pshon::updater
