#pragma once

#include <functional>
#include <string>

#include <imgui.h>

#include "pshon/updater/manager.hpp"

namespace pshon::updater {

struct panel_style_t {
  ImVec4 m_ok{0.35f, 0.80f, 0.45f, 1.0f};
  ImVec4 m_warn{0.95f, 0.75f, 0.30f, 1.0f};
  ImVec4 m_err{0.95f, 0.40f, 0.40f, 1.0f};
  ImVec4 m_muted{0.60f, 0.60f, 0.60f, 1.0f};
  ImVec4 m_accent{0.40f, 0.65f, 1.00f, 1.0f};
  float m_kv_width = 150.0f;
  float m_dpi = 1.0f;
};

struct panel_texts_t {
  std::string m_current_version = "Current version";
  std::string m_latest_version = "Latest version";
  std::string m_last_checked = "Last checked";
  std::string m_never = "never";
  std::string m_unknown = "unknown";
  std::string m_no_releases_short = "no stable releases yet";
  std::string m_check = "Check for Updates";
  std::string m_checking = "Checking...";
  std::string m_up_to_date = "Up to date";
  std::string m_no_releases = "No stable releases are published yet";
  std::string m_last_install = "Last install:";
  std::string m_update_ready = "Update ready to install";
  std::string m_update_available = "Update available";
  std::string m_current = "Current:";
  std::string m_latest = "Latest:";
  std::string m_published = "Published:";
  std::string m_release_notes = "Release Notes";
  std::string m_cancel = "Cancel";
  std::string m_later = "Later";
  std::string m_view_on = "View on";
  std::string m_download_install = "Download & Install";
  std::string m_open_release = "Open Release";
};

struct panel_host_t {
  panel_texts_t m_texts;
  std::function<std::string(install_mode_t mode)> m_install_mode_text;
  bool* m_auto_update = nullptr;
  std::string m_auto_update_label;
  std::string m_auto_update_tooltip;
  std::function<void()> m_auto_update_changed;
  std::function<void(const std::string& url)> m_open_url;
  std::function<std::string()> m_blocked_reason;
  std::function<std::string()> m_install_now;
  std::function<void(bool)> m_set_install_on_exit;
  std::function<bool()> m_install_on_exit;
  std::string m_install_now_label = "Restart Now";
  std::string m_install_on_exit_text;
  std::string m_footer;
};

class updates_panel_t {
 public:
  void draw(update_manager_t& manager, const panel_style_t& style, const panel_host_t& host);

 private:
  std::string m_message;
  bool m_message_error = false;
};

}  // namespace pshon::updater
