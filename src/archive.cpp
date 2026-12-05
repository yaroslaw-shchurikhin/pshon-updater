#include "archive.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <cstdio>
#include <cstring>
#include <format>
#include <vector>

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>

#include "fs.hpp"

namespace pshon::updater::detail {

namespace {

constexpr uint32_t mode_type_mask = 0170000;
constexpr uint32_t mode_symlink = 0120000;
constexpr uint32_t mode_directory = 0040000;
constexpr uint64_t max_link_size = 4096;

FILE* open_read(const std::filesystem::path& p) {
#ifdef _WIN32
  return _wfopen(native(p).c_str(), L"rb");
#else
  return std::fopen(p.c_str(), "rb");
#endif
}

struct file_closer_t {
  void operator()(FILE* f) const {
    if (f != nullptr) {
      std::fclose(f);
    }
  }
};
using file_ptr_t = std::unique_ptr<FILE, file_closer_t>;

void set_error(std::string* error, std::string text) {
  if (error != nullptr) {
    *error = std::move(text);
  }
}

class zip_reader_t final : public archive_reader_i {
 public:
  ~zip_reader_t() override {
    if (m_open) {
      mz_zip_reader_end(&m_zip);
    }
  }

  bool open(file_ptr_t file, uint64_t size, std::string* error) {
    m_file = std::move(file);
    if (!mz_zip_reader_init_cfile(&m_zip, m_file.get(), size, 0)) {
      set_error(error, "the package is not a valid ZIP archive");
      return false;
    }
    m_open = true;
    m_count = mz_zip_reader_get_num_files(&m_zip);
    return true;
  }

  bool next(archive_entry_t& entry, std::string* error) override {
    if (m_index >= m_count) {
      return false;
    }
    m_current = m_index++;
    mz_zip_archive_file_stat st{};
    if (!mz_zip_reader_file_stat(&m_zip, m_current, &st)) {
      set_error(error, "corrupted ZIP directory");
      return false;
    }
    entry = {};
    entry.m_name = st.m_filename;
    entry.m_size = st.m_uncomp_size;
    entry.m_unsupported = st.m_is_encrypted || !st.m_is_supported;
    const bool unix_origin = (st.m_version_made_by >> 8) == 3;
    const uint32_t unix_mode = unix_origin ? (st.m_external_attr >> 16) & 0xFFFF : 0;
    entry.m_mode = unix_mode & 07777;
    if (st.m_is_directory || (unix_mode & mode_type_mask) == mode_directory) {
      entry.m_kind = entry_kind_t::directory;
    } else if ((unix_mode & mode_type_mask) == mode_symlink) {
      entry.m_kind = entry_kind_t::symlink;
      if (st.m_uncomp_size == 0 || st.m_uncomp_size > max_link_size || entry.m_unsupported) {
        set_error(error, std::format("invalid symbolic link '{}'", entry.m_name));
        return false;
      }
      std::string link;
      if (!read_data([&](const char* d, std::size_t n) {
            link.append(d, n);
            return true;
          },
                     error)) {
        return false;
      }
      entry.m_link = std::move(link);
    }
    return true;
  }

  bool read_data(const data_sink_t& sink, std::string* error) override {
    struct ctx_t {
      const data_sink_t* m_sink;
      uint64_t m_written;
    } ctx{&sink, 0};
    const auto callback = [](void* opaque, mz_uint64, const void* buf, size_t n) -> size_t {
      auto* c = static_cast<ctx_t*>(opaque);
      if (!(*c->m_sink)(static_cast<const char*>(buf), n)) {
        return 0;
      }
      c->m_written += n;
      return n;
    };
    if (!mz_zip_reader_extract_to_callback(&m_zip, m_current, callback, &ctx, 0)) {
      mz_zip_archive_file_stat st{};
      mz_zip_reader_file_stat(&m_zip, m_current, &st);
      set_error(error, std::format("'{}' is corrupted in the package", st.m_filename));
      return false;
    }
    return true;
  }

 private:
  file_ptr_t m_file;
  mz_zip_archive m_zip{};
  bool m_open = false;
  mz_uint m_count = 0;
  mz_uint m_index = 0;
  mz_uint m_current = 0;
};

class gzip_stream_t {
 public:
  ~gzip_stream_t() {
    if (m_init) {
      mz_inflateEnd(&m_z);
    }
  }

  bool open(file_ptr_t file, std::string* error) {
    m_file = std::move(file);
    unsigned char h[10];
    if (std::fread(h, 1, 10, m_file.get()) != 10 || h[0] != 0x1f || h[1] != 0x8b || h[2] != 8) {
      set_error(error, "the package is not a valid gzip archive");
      return false;
    }
    const unsigned flags = h[3];
    if ((flags & 0xE0) != 0) {
      set_error(error, "the package uses unsupported gzip flags");
      return false;
    }
    if ((flags & 0x04) != 0) {
      unsigned char x[2];
      if (std::fread(x, 1, 2, m_file.get()) != 2 ||
          std::fseek(m_file.get(), static_cast<long>(x[0] | (x[1] << 8)), SEEK_CUR) != 0) {
        set_error(error, "the gzip header is damaged");
        return false;
      }
    }
    for (unsigned bit : {0x08u, 0x10u}) {
      if ((flags & bit) != 0) {
        int c = 0;
        while ((c = std::fgetc(m_file.get())) > 0) {
        }
        if (c != 0) {
          set_error(error, "the gzip header is damaged");
          return false;
        }
      }
    }
    if ((flags & 0x02) != 0 && std::fseek(m_file.get(), 2, SEEK_CUR) != 0) {
      set_error(error, "the gzip header is damaged");
      return false;
    }
    if (mz_inflateInit2(&m_z, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
      set_error(error, "cannot initialize decompression");
      return false;
    }
    m_init = true;
    return true;
  }

  std::size_t read(char* out, std::size_t n, std::string* error) {
    std::size_t produced = 0;
    while (produced < n && !m_ended) {
      if (m_z.avail_in == 0 && !m_eof) {
        const std::size_t got = std::fread(m_in.data(), 1, m_in.size(), m_file.get());
        if (got == 0) {
          m_eof = true;
        }
        m_z.next_in = m_in.data();
        m_z.avail_in = static_cast<unsigned int>(got);
      }
      m_z.next_out = reinterpret_cast<unsigned char*>(out + produced);
      m_z.avail_out = static_cast<unsigned int>(n - produced);
      const int status = mz_inflate(&m_z, MZ_NO_FLUSH);
      const std::size_t made = (n - produced) - m_z.avail_out;
      m_crc = static_cast<uint32_t>(mz_crc32(m_crc, reinterpret_cast<const unsigned char*>(out + produced), made));
      m_total += made;
      produced += made;
      if (status == MZ_STREAM_END) {
        m_ended = true;
        if (!check_trailer(error)) {
          m_failed = true;
          return 0;
        }
        break;
      }
      if (status == MZ_BUF_ERROR && m_z.avail_in == 0 && m_eof) {
        set_error(error, "the package is truncated");
        m_failed = true;
        return 0;
      }
      if (status != MZ_OK && status != MZ_BUF_ERROR) {
        set_error(error, "the package is corrupted (decompression failed)");
        m_failed = true;
        return 0;
      }
    }
    return produced;
  }

  [[nodiscard]] bool failed() const { return m_failed; }

 private:
  bool check_trailer(std::string* error) {
    std::string trailer(reinterpret_cast<const char*>(m_z.next_in), m_z.avail_in);
    while (trailer.size() < 8) {
      char buf[8];
      const std::size_t got = std::fread(buf, 1, 8 - trailer.size(), m_file.get());
      if (got == 0) {
        break;
      }
      trailer.append(buf, got);
    }
    if (trailer.size() < 8) {
      set_error(error, "the package is truncated");
      return false;
    }
    const auto u32 = [&](std::size_t o) {
      return static_cast<uint32_t>(static_cast<unsigned char>(trailer[o])) |
             (static_cast<uint32_t>(static_cast<unsigned char>(trailer[o + 1])) << 8) |
             (static_cast<uint32_t>(static_cast<unsigned char>(trailer[o + 2])) << 16) |
             (static_cast<uint32_t>(static_cast<unsigned char>(trailer[o + 3])) << 24);
    };
    if (u32(0) != m_crc || u32(4) != static_cast<uint32_t>(m_total)) {
      set_error(error, "the package is corrupted (CRC mismatch)");
      return false;
    }
    return true;
  }

  file_ptr_t m_file;
  mz_stream m_z{};
  bool m_init = false;
  bool m_eof = false;
  bool m_ended = false;
  bool m_failed = false;
  uint32_t m_crc = MZ_CRC32_INIT;
  uint64_t m_total = 0;
  std::vector<unsigned char> m_in = std::vector<unsigned char>(256u << 10);
};

class tar_reader_t final : public archive_reader_i {
 public:
  bool open(file_ptr_t file, std::string* error) { return m_gz.open(std::move(file), error); }

  bool next(archive_entry_t& entry, std::string* error) override {
    if (!skip(m_remaining + m_padding, error)) {
      return false;
    }
    m_remaining = 0;
    m_padding = 0;
    std::string long_name;
    std::string long_link;
    std::string pax_path;
    std::string pax_link;
    std::optional<uint64_t> pax_size;
    while (true) {
      std::array<char, 512> h{};
      if (!read_exact(h.data(), h.size(), error)) {
        return false;
      }
      if (std::all_of(h.begin(), h.end(), [](char c) { return c == 0; })) {
        m_done = true;
        return drain(error);
      }
      if (!checksum_ok(h)) {
        set_error(error, "the package is corrupted (tar header checksum)");
        return false;
      }
      uint64_t size = 0;
      if (!parse_number(h.data() + 124, 12, size)) {
        set_error(error, "the package is corrupted (tar size field)");
        return false;
      }
      const char type = h[156];
      if (type == 'L' || type == 'K' || type == 'x' || type == 'g') {
        if (size > (1u << 20)) {
          set_error(error, "the package has an oversized tar metadata record");
          return false;
        }
        std::string data(static_cast<std::size_t>(size), '\0');
        if (!read_exact(data.data(), data.size(), error) || !skip(pad(size), error)) {
          return false;
        }
        if (type == 'L') {
          long_name = data.c_str();
        } else if (type == 'K') {
          long_link = data.c_str();
        } else if (type == 'x') {
          parse_pax(data, pax_path, pax_link, pax_size);
        }
        continue;
      }
      entry = {};
      const std::string name = field(h.data(), 100);
      const std::string prefix = std::memcmp(h.data() + 257, "ustar", 5) == 0 ? field(h.data() + 345, 155) : "";
      entry.m_name = !pax_path.empty()    ? pax_path
                     : !long_name.empty() ? long_name
                     : prefix.empty()     ? name
                                          : prefix + "/" + name;
      uint64_t mode = 0;
      parse_number(h.data() + 100, 8, mode);
      entry.m_mode = static_cast<uint32_t>(mode) & 07777;
      if (pax_size) {
        size = *pax_size;
      }
      if (type == '0' || type == '\0' || type == '7') {
        entry.m_kind = entry_kind_t::file;
        entry.m_size = size;
        m_remaining = size;
        m_padding = pad(size);
      } else if (type == '5') {
        entry.m_kind = entry_kind_t::directory;
        m_remaining = size;
        m_padding = pad(size);
      } else if (type == '2') {
        entry.m_kind = entry_kind_t::symlink;
        entry.m_link = !pax_link.empty() ? pax_link : !long_link.empty() ? long_link : field(h.data() + 157, 100);
        m_remaining = size;
        m_padding = pad(size);
      } else {
        set_error(error, std::format("unsupported entry type in the package: '{}'", entry.m_name));
        return false;
      }
      return true;
    }
  }

  bool read_data(const data_sink_t& sink, std::string* error) override {
    std::vector<char> buffer(256u << 10);
    while (m_remaining > 0) {
      const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(m_remaining, buffer.size()));
      if (!read_exact(buffer.data(), want, error)) {
        return false;
      }
      m_remaining -= want;
      if (!sink(buffer.data(), want)) {
        set_error(error, "cannot write the unpacked file");
        return false;
      }
    }
    return true;
  }

 private:
  static uint64_t pad(uint64_t size) { return (512 - size % 512) % 512; }

  static std::string field(const char* p, std::size_t n) {
    std::size_t len = 0;
    while (len < n && p[len] != 0) {
      ++len;
    }
    return std::string(p, len);
  }

  static bool parse_number(const char* p, std::size_t n, uint64_t& out) {
    out = 0;
    if ((static_cast<unsigned char>(p[0]) & 0x80) != 0) {
      for (std::size_t i = 1; i < n; ++i) {
        if (out > (UINT64_MAX >> 8)) {
          return false;
        }
        out = (out << 8) | static_cast<unsigned char>(p[i]);
      }
      return true;
    }
    std::size_t i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0)) {
      ++i;
    }
    for (; i < n && p[i] >= '0' && p[i] <= '7'; ++i) {
      if (out > (UINT64_MAX >> 3)) {
        return false;
      }
      out = (out << 3) | static_cast<uint64_t>(p[i] - '0');
    }
    return true;
  }

  static bool checksum_ok(const std::array<char, 512>& h) {
    uint64_t stored = 0;
    if (!parse_number(h.data() + 148, 8, stored)) {
      return false;
    }
    uint64_t sum = 0;
    for (std::size_t i = 0; i < h.size(); ++i) {
      sum += (i >= 148 && i < 156) ? ' ' : static_cast<unsigned char>(h[i]);
    }
    return sum == stored;
  }

  static void parse_pax(const std::string& data, std::string& path, std::string& link,
                        std::optional<uint64_t>& size) {
    std::size_t pos = 0;
    while (pos < data.size()) {
      const auto space = data.find(' ', pos);
      if (space == std::string::npos) {
        return;
      }
      const auto len = std::strtoull(data.c_str() + pos, nullptr, 10);
      if (len == 0 || pos + len > data.size()) {
        return;
      }
      const std::string record = data.substr(space + 1, pos + len - space - 2);
      pos += len;
      const auto eq = record.find('=');
      if (eq == std::string::npos) {
        continue;
      }
      const std::string key = record.substr(0, eq);
      const std::string value = record.substr(eq + 1);
      if (key == "path") {
        path = value;
      } else if (key == "linkpath") {
        link = value;
      } else if (key == "size") {
        size = std::strtoull(value.c_str(), nullptr, 10);
      }
    }
  }

  bool read_exact(char* out, std::size_t n, std::string* error) {
    std::size_t done = 0;
    while (done < n) {
      const std::size_t got = m_gz.read(out + done, n - done, error);
      if (got == 0) {
        if (!m_gz.failed()) {
          set_error(error, "the package is truncated");
        }
        return false;
      }
      done += got;
    }
    return true;
  }

  bool drain(std::string* error) {
    std::vector<char> buffer(64u << 10);
    while (m_gz.read(buffer.data(), buffer.size(), error) > 0) {
    }
    return false;
  }

  bool skip(uint64_t n, std::string* error) {
    char buf[4096];
    while (n > 0) {
      const std::size_t want = static_cast<std::size_t>(std::min<uint64_t>(n, sizeof(buf)));
      if (!read_exact(buf, want, error)) {
        return false;
      }
      n -= want;
    }
    return true;
  }

  gzip_stream_t m_gz;
  uint64_t m_remaining = 0;
  uint64_t m_padding = 0;
  bool m_done = false;
};

}  // namespace

std::unique_ptr<archive_reader_i> open_archive(const std::filesystem::path& file, std::string* error) {
  file_ptr_t f(open_read(file));
  if (!f) {
    set_error(error, "cannot read the downloaded package");
    return nullptr;
  }
  unsigned char magic[4]{};
  const std::size_t got = std::fread(magic, 1, 4, f.get());
  std::rewind(f.get());
  if (got >= 4 && magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 && magic[3] == 4) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(native(file), ec);
    auto reader = std::make_unique<zip_reader_t>();
    if (ec || !reader->open(std::move(f), size, error)) {
      if (ec) {
        set_error(error, "cannot read the downloaded package");
      }
      return nullptr;
    }
    return reader;
  }
  if (got >= 2 && magic[0] == 0x1f && magic[1] == 0x8b) {
    auto reader = std::make_unique<tar_reader_t>();
    if (!reader->open(std::move(f), error)) {
      return nullptr;
    }
    return reader;
  }
  set_error(error, "the package is not a valid ZIP archive");
  return nullptr;
}

}  // namespace pshon::updater::detail
