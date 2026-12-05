#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pshon::updater::detail {

[[nodiscard]] std::filesystem::path native(const std::filesystem::path& p);
[[nodiscard]] std::string utf8(const std::filesystem::path& p);
[[nodiscard]] std::filesystem::path from_utf8(std::string_view s);
[[nodiscard]] uint32_t last_error();

class file_writer_t {
 public:
  file_writer_t() = default;
  ~file_writer_t();
  file_writer_t(const file_writer_t&) = delete;
  file_writer_t& operator=(const file_writer_t&) = delete;

  bool open(const std::filesystem::path& p);
  bool write(const void* data, std::size_t size);
  bool close();
  [[nodiscard]] uint64_t written() const { return m_written; }
  [[nodiscard]] bool is_open() const;

 private:
#ifdef _WIN32
  void* m_handle = nullptr;
#else
  int m_fd = -1;
#endif
  uint64_t m_written = 0;
};

[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& p, uint64_t max_bytes);
[[nodiscard]] bool write_file(const std::filesystem::path& p, std::string_view data);
[[nodiscard]] bool write_file_atomic(const std::filesystem::path& p, std::string_view data);
[[nodiscard]] bool move_path(const std::filesystem::path& from, const std::filesystem::path& to);
[[nodiscard]] bool copy_tree(const std::filesystem::path& from, const std::filesystem::path& to, std::string* error);
void remove_tree(const std::filesystem::path& p);
void remove_file(const std::filesystem::path& p);
[[nodiscard]] bool path_exists(const std::filesystem::path& p);
[[nodiscard]] bool make_dirs(const std::filesystem::path& p);
[[nodiscard]] std::optional<uint64_t> free_space(const std::filesystem::path& p);
[[nodiscard]] uint32_t file_mode(const std::filesystem::path& p);
bool set_file_mode(const std::filesystem::path& p, uint32_t mode);
bool make_symlink(const std::string& target, const std::filesystem::path& link);
void set_hidden(const std::filesystem::path& p);
[[nodiscard]] bool probe_write(const std::filesystem::path& dir);
[[nodiscard]] std::string lower(std::string_view s);

}  // namespace pshon::updater::detail
