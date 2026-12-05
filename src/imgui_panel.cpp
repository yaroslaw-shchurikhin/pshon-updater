#include "pshon/updater/imgui_panel.hpp"

#include <algorithm>
#include <cfloat>
#include <ctime>
#include <format>

namespace pshon::updater {

namespace {

std::string format_time(int64_t t) {
  if (t <= 0) {
    return "never";
  }
  const std::time_t tt = static_cast<std::time_t>(t);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &tt);
#else
  localtime_r(&tt, &tm);
#endif
  char buf[32] = {};
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
  return buf;
}

std::string format_published(const std::string& iso) {
  if (iso.size() < 16) {
    return iso;
  }
  return iso.substr(0, 10) + " " + iso.substr(11, 5) + " UTC";
}

std::string megabytes(uint64_t bytes) {
  return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

}  // namespace

void updates_panel_t::draw(update_manager_t& um, const panel_style_t& st, const panel_host_t& host) {
  const update_status_t s = um.status();
  const install_mode_t mode = um.install_mode();
  const float x0 = ImGui::GetCursorPosX();
  auto kv = [&](const char* key, const std::string& value) {
    ImGui::TextColored(st.m_muted, "%s", key);
    ImGui::SameLine(x0 + st.m_kv_width);
    ImGui::TextUnformatted(value.c_str());
  };

  kv("Current version", s.m_current.tag());
  kv("Latest version", s.m_release ? s.m_release->m_tag
                       : s.m_state == update_state_t::no_releases ? std::string("no stable releases yet")
                                                                  : std::string("unknown"));
  kv("Last checked", format_time(s.m_last_checked));

  const bool busy = um.busy();
  ImGui::BeginDisabled(busy);
  if (ImGui::Button("Check for Updates")) {
    m_message.clear();
    um.check(false, false);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  switch (s.m_state) {
    case update_state_t::checking: ImGui::TextColored(st.m_muted, "Checking..."); break;
    case update_state_t::up_to_date: ImGui::TextColored(st.m_ok, "Up to date"); break;
    case update_state_t::no_releases: ImGui::TextColored(st.m_muted, "No stable releases are published yet"); break;
    case update_state_t::error:
      ImGui::PushStyleColor(ImGuiCol_Text, st.m_warn);
      ImGui::TextWrapped("%s", s.m_message.c_str());
      ImGui::PopStyleColor();
      break;
    default: break;
  }

  if (host.m_auto_update != nullptr) {
    bool auto_update = *host.m_auto_update;
    if (ImGui::Checkbox(host.m_auto_update_label.c_str(), &auto_update)) {
      *host.m_auto_update = auto_update;
      if (host.m_auto_update_changed) {
        host.m_auto_update_changed();
      }
    }
    if (!host.m_auto_update_tooltip.empty() && ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", host.m_auto_update_tooltip.c_str());
    }
  }
  const bool can_install = mode == install_mode_t::portable || mode == install_mode_t::needs_elevation;
  ImGui::TextColored(can_install ? st.m_muted : st.m_warn, "%s", um.install_mode_text(mode).c_str());
  if (!s.m_last_install.empty()) {
    ImGui::TextColored(s.m_last_install_ok ? st.m_ok : st.m_err, "Last install: %s", s.m_last_install.c_str());
  }

  const bool newer = s.m_release && s.m_release->m_version > s.m_current;
  const std::string& label = um.config().m_source.m_label;
  auto view_release = [&](const std::string& text) {
    if (s.m_release && !s.m_release->m_html_url.empty() && host.m_open_url && ImGui::Button(text.c_str())) {
      host.m_open_url(s.m_release->m_html_url);
    }
  };

  if (newer && (s.m_state == update_state_t::available || s.m_state == update_state_t::error ||
                s.m_state == update_state_t::downloading || s.m_state == update_state_t::verifying ||
                s.m_state == update_state_t::ready)) {
    ImGui::BeginChild("##update_panel", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    const release_t& r = *s.m_release;
    if (s.m_state == update_state_t::ready) {
      ImGui::TextColored(st.m_ok, "Update ready to install");
    } else {
      ImGui::TextColored(st.m_accent, "Update available");
    }
    ImGui::TextColored(st.m_muted, "Current: %s   Latest: %s   Published: %s", s.m_current.tag().c_str(),
                       r.m_tag.c_str(), format_published(r.m_published_at).c_str());
    if (!r.m_body.empty() && ImGui::CollapsingHeader("Release Notes")) {
      const float wrap = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().WindowPadding.x * 2.0f;
      const float text_h =
          ImGui::CalcTextSize(r.m_body.c_str(), nullptr, false, wrap).y + ImGui::GetStyle().WindowPadding.y * 2.0f;
      ImGui::BeginChild("##release_notes", ImVec2(0.0f, std::min(text_h, 220.0f * st.m_dpi)), ImGuiChildFlags_Borders);
      ImGui::TextWrapped("%s", r.m_body.c_str());
      ImGui::EndChild();
    }
    if (s.m_state == update_state_t::downloading || s.m_state == update_state_t::verifying) {
      const uint64_t total = s.m_progress.m_total;
      const float fraction =
          total > 0 ? static_cast<float>(static_cast<double>(s.m_progress.m_received) / static_cast<double>(total))
                    : 0.0f;
      const std::string overlay =
          total > 0 ? std::format("{:.0f}%  {} / {}", fraction * 100.0f, megabytes(s.m_progress.m_received),
                                  megabytes(total))
                    : megabytes(s.m_progress.m_received);
      ImGui::ProgressBar(s.m_state == update_state_t::verifying ? 1.0f : fraction, ImVec2(-FLT_MIN, 0.0f),
                         overlay.c_str());
      ImGui::TextColored(st.m_muted, "%s", s.m_stage.c_str());
      ImGui::SameLine();
      if (ImGui::SmallButton("Cancel")) {
        um.cancel();
      }
    } else if (s.m_state == update_state_t::ready) {
      const std::string blocked = host.m_blocked_reason ? host.m_blocked_reason() : std::string{};
      ImGui::BeginDisabled(!blocked.empty() || !can_install || !host.m_install_now);
      if (ImGui::Button(host.m_install_now_label.c_str())) {
        const std::string err = host.m_install_now();
        m_message = err;
        m_message_error = !err.empty();
      }
      ImGui::EndDisabled();
      if (!blocked.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", blocked.c_str());
      }
      ImGui::SameLine();
      if (ImGui::Button("Later") && host.m_set_install_on_exit) {
        host.m_set_install_on_exit(true);
      }
      ImGui::SameLine();
      view_release("View on " + label);
      if (!blocked.empty()) {
        ImGui::TextColored(st.m_muted, "%s", blocked.c_str());
      }
      if (host.m_install_on_exit && host.m_install_on_exit() && can_install && !host.m_install_on_exit_text.empty()) {
        ImGui::TextColored(st.m_muted, "%s", host.m_install_on_exit_text.c_str());
      }
      if (!s.m_digest_checked && !s.m_message.empty()) {
        ImGui::TextColored(st.m_warn, "%s", s.m_message.c_str());
      }
    } else {
      if (can_install) {
        if (ImGui::Button("Download & Install")) {
          m_message.clear();
          um.download();
        }
      } else {
        view_release("Open Release");
      }
      ImGui::SameLine();
      view_release("View on " + label);
      ImGui::SameLine();
      if (ImGui::Button("Later")) {
        um.dismiss();
      }
    }
    ImGui::EndChild();
  }
  if (!m_message.empty()) {
    ImGui::TextColored(m_message_error ? st.m_err : st.m_ok, "%s", m_message.c_str());
  }
  if (!host.m_footer.empty()) {
    ImGui::TextColored(st.m_muted, "%s", host.m_footer.c_str());
  }
}

}  // namespace pshon::updater
