#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pshon::updater {

class sha256_t {
 public:
  sha256_t();
  void update(const void* data, std::size_t size);
  [[nodiscard]] std::string hex();

 private:
  void block(const unsigned char* p);

  std::array<uint32_t, 8> m_state{};
  std::array<unsigned char, 64> m_buffer{};
  std::size_t m_buffered = 0;
  uint64_t m_length = 0;
  bool m_finished = false;
  std::string m_hex;
};

[[nodiscard]] std::string sha256_hex(std::string_view data);
[[nodiscard]] std::optional<std::string> sha256_file(const std::filesystem::path& p);
[[nodiscard]] bool is_sha256_hex(std::string_view s);

}  // namespace pshon::updater
