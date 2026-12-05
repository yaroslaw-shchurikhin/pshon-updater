#include "pshon/updater/imgui_panel.hpp"

#include <algorithm>
#include <cfloat>
#include <ctime>
#include <format>

namespace pshon::updater {

namespace {

std::string format_time(int64_t t, const std::string& never) {
  if (t <= 0) {
    return never;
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
  const panel_texts_t& tx = host.m_texts;
  const install_mode_t mode = um.install_mode();
  const float x0 = ImGui::GetCursorPosX();
  auto kv = [&](const std::string& key, const std::string& value) {
    ImGui::TextColored(st.m_muted, "%s", key.c_str());
    ImGui::SameLine(x0 + st.m_kv_width);
    ImGui::TextUnformatted(value.c_str());
  };

  kv(tx.m_current_version, s.m_current.tag());
  kv(tx.m_latest_version, s.m_release                                  ? s.m_release->m_tag
                          : s.m_state == update_state_t::no_releases ? tx.m_no_releases_short
                                                                     : tx.m_unknown);
  kv(tx.m_last_checked, format_time(s.m_last_checked, tx.m_never));

  const bool busy = um.busy();
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(tx.m_check.c_str())) {
    m_message.clear();
    um.check(false, false);
  }
  ImGui::EndDisabled();
  const bool has_status = s.m_state == update_state_t::checking || s.m_state == update_state_t::up_to_date ||
                          s.m_state == update_state_t::no_releases || s.m_state == update_state_t::error;
  if (has_status || host.m_auto_update != nullptr) {
    ImGui::SameLine();
  }
  switch (s.m_state) {
    case update_state_t::checking: ImGui::TextColored(st.m_muted, "%s", tx.m_checking.c_str()); break;
    case update_state_t::up_to_date: ImGui::TextColored(st.m_ok, "%s", tx.m_up_to_date.c_str()); break;
    case update_state_t::no_releases: ImGui::TextColored(st.m_muted, "%s", tx.m_no_releases.c_str()); break;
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
  const std::string mode_text = host.m_install_mode_text ? host.m_install_mode_text(mode) : um.install_mode_text(mode);
  ImGui::PushStyleColor(ImGuiCol_Text, can_install ? st.m_muted : st.m_warn);
  ImGui::TextWrapped("%s", mode_text.c_str());
  ImGui::PopStyleColor();
  if (!s.m_last_install.empty()) {
    ImGui::TextColored(s.m_last_install_ok ? st.m_ok : st.m_err, "%s %s", tx.m_last_install.c_str(),
                       s.m_last_install.c_str());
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
      ImGui::TextColored(st.m_ok, "%s", tx.m_update_ready.c_str());
    } else {
      ImGui::TextColored(st.m_accent, "%s", tx.m_update_available.c_str());
    }
    ImGui::TextColored(st.m_muted, "%s %s   %s %s   %s %s", tx.m_current.c_str(), s.m_current.tag().c_str(),
                       tx.m_latest.c_str(), r.m_tag.c_str(), tx.m_published.c_str(),
                       format_published(r.m_published_at).c_str());
    if (!r.m_body.empty() && ImGui::CollapsingHeader(tx.m_release_notes.c_str())) {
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
      if (ImGui::SmallButton(tx.m_cancel.c_str())) {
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
      if (ImGui::Button(tx.m_later.c_str()) && host.m_set_install_on_exit) {
        host.m_set_install_on_exit(true);
      }
      ImGui::SameLine();
      view_release(tx.m_view_on + " " + label);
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
        if (ImGui::Button(tx.m_download_install.c_str())) {
          m_message.clear();
          um.download();
        }
        ImGui::SameLine();
        view_release(tx.m_view_on + " " + label);
      } else {
        view_release(tx.m_open_release);
      }
      ImGui::SameLine();
      if (ImGui::Button(tx.m_later.c_str())) {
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
