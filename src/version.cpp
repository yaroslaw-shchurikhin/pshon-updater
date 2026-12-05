#include "pshon/updater/version.hpp"

#include <charconv>
#include <format>
#include <vector>

namespace pshon::updater {

namespace {

bool is_digits(std::string_view s) {
  if (s.empty()) {
    return false;
  }
  for (char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

bool parse_number(std::string_view part, uint32_t& out) {
  if (!is_digits(part) || part.size() > 9 || (part.size() > 1 && part.front() == '0')) {
    return false;
  }
  std::from_chars(part.data(), part.data() + part.size(), out);
  return true;
}

std::vector<std::string_view> split_dots(std::string_view s) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  while (true) {
    const auto dot = s.find('.', start);
    out.push_back(s.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start));
    if (dot == std::string_view::npos) {
      break;
    }
    start = dot + 1;
  }
  return out;
}

bool valid_prerelease(std::string_view s) {
  if (s.empty() || s.size() > 64) {
    return false;
  }
  for (const auto id : split_dots(s)) {
    if (id.empty()) {
      return false;
    }
    for (char c : id) {
      const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
      if (!ok) {
        return false;
      }
    }
    if (is_digits(id) && id.size() > 1 && id.front() == '0') {
      return false;
    }
  }
  return true;
}

std::strong_ordering compare_identifier(std::string_view a, std::string_view b) {
  const bool na = is_digits(a);
  const bool nb = is_digits(b);
  if (na && nb) {
    if (a.size() != b.size()) {
      return a.size() <=> b.size();
    }
    return a.compare(b) <=> 0;
  }
  if (na != nb) {
    return na ? std::strong_ordering::less : std::strong_ordering::greater;
  }
  return a.compare(b) <=> 0;
}

}  // namespace

std::string semver_t::str() const {
  std::string out = std::format("{}.{}.{}", m_major, m_minor, m_patch);
  if (!m_prerelease.empty()) {
    out += "-" + m_prerelease;
  }
  return out;
}

std::string semver_t::tag() const {
  return "v" + str();
}

std::strong_ordering operator<=>(const semver_t& a, const semver_t& b) {
  if (auto c = a.m_major <=> b.m_major; c != 0) {
    return c;
  }
  if (auto c = a.m_minor <=> b.m_minor; c != 0) {
    return c;
  }
  if (auto c = a.m_patch <=> b.m_patch; c != 0) {
    return c;
  }
  if (a.m_prerelease.empty() || b.m_prerelease.empty()) {
    return a.m_prerelease.empty() <=> b.m_prerelease.empty();
  }
  const auto ia = split_dots(a.m_prerelease);
  const auto ib = split_dots(b.m_prerelease);
  for (std::size_t i = 0; i < ia.size() && i < ib.size(); ++i) {
    if (auto c = compare_identifier(ia[i], ib[i]); c != 0) {
      return c;
    }
  }
  return ia.size() <=> ib.size();
}

std::optional<semver_t> parse_semver(std::string_view text) {
  if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
    text.remove_prefix(1);
  }
  semver_t v;
  if (const auto dash = text.find('-'); dash != std::string_view::npos) {
    const std::string_view pre = text.substr(dash + 1);
    if (!valid_prerelease(pre)) {
      return std::nullopt;
    }
    v.m_prerelease = std::string(pre);
    text = text.substr(0, dash);
  }
  const auto parts = split_dots(text);
  if (parts.size() != 3 || !parse_number(parts[0], v.m_major) || !parse_number(parts[1], v.m_minor) ||
      !parse_number(parts[2], v.m_patch)) {
    return std::nullopt;
  }
  return v;
}

}  // namespace pshon::updater
