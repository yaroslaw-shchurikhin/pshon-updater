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

struct panel_host_t {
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
