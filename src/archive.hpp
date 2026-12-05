#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace pshon::updater::detail {

enum class entry_kind_t : uint8_t {
  file,
  directory,
  symlink,
};

struct archive_entry_t {
  std::string m_name;
  entry_kind_t m_kind = entry_kind_t::file;
  uint64_t m_size = 0;
  uint32_t m_mode = 0;
  std::string m_link;
  bool m_unsupported = false;
};

using data_sink_t = std::function<bool(const char* data, std::size_t size)>;

class archive_reader_i {
 public:
  virtual ~archive_reader_i() = default;
  virtual bool next(archive_entry_t& entry, std::string* error) = 0;
  virtual bool read_data(const data_sink_t& sink, std::string* error) = 0;
};

[[nodiscard]] std::unique_ptr<archive_reader_i> open_archive(const std::filesystem::path& file, std::string* error);

}  // namespace pshon::updater::detail
