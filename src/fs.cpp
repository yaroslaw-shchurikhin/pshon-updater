#include "fs.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pshon::updater::detail {

namespace fs = std::filesystem;

std::string lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

std::string utf8(const fs::path& p) {
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

fs::path from_utf8(std::string_view s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}

#ifdef _WIN32

fs::path native(const fs::path& p) {
  std::wstring w = p.lexically_normal().wstring();
  std::ranges::replace(w, L'/', L'\\');
  if (w.starts_with(L"\\\\?\\") || w.size() < MAX_PATH - 12) {
    return fs::path(w);
  }
  if (w.starts_with(L"\\\\")) {
    return fs::path(L"\\\\?\\UNC\\" + w.substr(2));
  }
  return fs::path(L"\\\\?\\" + w);
}

uint32_t last_error() {
  return GetLastError();
}

file_writer_t::~file_writer_t() {
  close();
}

bool file_writer_t::is_open() const {
  return m_handle != nullptr;
}

bool file_writer_t::open(const fs::path& p) {
  close();
  HANDLE h = CreateFileW(native(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return false;
  }
  m_handle = h;
  m_written = 0;
  return true;
}

bool file_writer_t::write(const void* data, std::size_t size) {
  if (m_handle == nullptr) {
    return false;
  }
  const auto* p = static_cast<const char*>(data);
  while (size > 0) {
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1u << 30));
    DWORD written = 0;
    if (!WriteFile(static_cast<HANDLE>(m_handle), p, chunk, &written, nullptr) || written != chunk) {
      return false;
    }
    m_written += written;
    p += written;
    size -= written;
  }
  return true;
}

bool file_writer_t::close() {
  if (m_handle == nullptr) {
    return true;
  }
  const bool ok = FlushFileBuffers(static_cast<HANDLE>(m_handle)) != 0;
  CloseHandle(static_cast<HANDLE>(m_handle));
  m_handle = nullptr;
  return ok;
}

bool move_path(const fs::path& from, const fs::path& to) {
  return MoveFileExW(native(from).c_str(), native(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) !=
         0;
}

uint32_t file_mode(const fs::path&) {
  return 0;
}

bool set_file_mode(const fs::path&, uint32_t) {
  return true;
}

bool make_symlink(const std::string&, const fs::path&) {
  SetLastError(ERROR_NOT_SUPPORTED);
  return false;
}

void set_hidden(const fs::path& p) {
  SetFileAttributesW(native(p).c_str(), FILE_ATTRIBUTE_HIDDEN);
}

bool probe_write(const fs::path& dir) {
  const auto probe = dir / std::format(L".pshon_write_test_{}", GetCurrentProcessId());
  HANDLE h = CreateFileW(native(probe).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return false;
  }
  CloseHandle(h);
  return true;
}

#else

fs::path native(const fs::path& p) {
  return p;
}

uint32_t last_error() {
  return static_cast<uint32_t>(errno);
}

file_writer_t::~file_writer_t() {
  close();
}

bool file_writer_t::is_open() const {
  return m_fd >= 0;
}

bool file_writer_t::open(const fs::path& p) {
  close();
  m_fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  m_written = 0;
  return m_fd >= 0;
}

bool file_writer_t::write(const void* data, std::size_t size) {
  if (m_fd < 0) {
    return false;
  }
  const auto* p = static_cast<const char*>(data);
  while (size > 0) {
    const ssize_t n = ::write(m_fd, p, size);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    m_written += static_cast<uint64_t>(n);
    p += n;
    size -= static_cast<std::size_t>(n);
  }
  return true;
}

bool file_writer_t::close() {
  if (m_fd < 0) {
    return true;
  }
  bool ok = ::fsync(m_fd) == 0;
  ok = ::close(m_fd) == 0 && ok;
  m_fd = -1;
  return ok;
}

bool move_path(const fs::path& from, const fs::path& to) {
  return ::rename(from.c_str(), to.c_str()) == 0;
}

uint32_t file_mode(const fs::path& p) {
  struct stat st {};
  if (::lstat(p.c_str(), &st) != 0) {
    return 0;
  }
  return static_cast<uint32_t>(st.st_mode & 07777);
}

bool set_file_mode(const fs::path& p, uint32_t mode) {
  return ::chmod(p.c_str(), static_cast<mode_t>(mode & 0777)) == 0;
}

bool make_symlink(const std::string& target, const fs::path& link) {
  return ::symlink(target.c_str(), link.c_str()) == 0;
}

void set_hidden(const fs::path&) {}

bool probe_write(const fs::path& dir) {
  const auto probe = dir / std::format(".pshon_write_test_{}", ::getpid());
  const int fd = ::open(probe.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    return false;
  }
  ::close(fd);
  ::unlink(probe.c_str());
  return true;
}

#endif

std::optional<std::string> read_file(const fs::path& p, uint64_t max_bytes) {
  std::error_code ec;
  const auto size = fs::file_size(native(p), ec);
  if (ec || size > max_bytes) {
    return std::nullopt;
  }
#ifdef _WIN32
  HANDLE h = CreateFileW(native(p).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  std::string data(static_cast<std::size_t>(size), '\0');
  std::size_t done = 0;
  bool ok = true;
  while (done < data.size()) {
    DWORD read = 0;
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(data.size() - done, 16u << 20));
    if (!ReadFile(h, data.data() + done, chunk, &read, nullptr) || read == 0) {
      ok = false;
      break;
    }
    done += read;
  }
  CloseHandle(h);
  if (!ok) {
    return std::nullopt;
  }
  return data;
#else
  const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return std::nullopt;
  }
  std::string data(static_cast<std::size_t>(size), '\0');
  std::size_t done = 0;
  bool ok = true;
  while (done < data.size()) {
    const ssize_t n = ::read(fd, data.data() + done, data.size() - done);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      ok = false;
      break;
    }
    done += static_cast<std::size_t>(n);
  }
  ::close(fd);
  if (!ok) {
    return std::nullopt;
  }
  return data;
#endif
}

bool write_file(const fs::path& p, std::string_view data) {
  file_writer_t w;
  return w.open(p) && w.write(data.data(), data.size()) && w.close();
}

bool write_file_atomic(const fs::path& p, std::string_view data) {
  fs::path tmp = p;
  tmp += ".tmp";
  if (!write_file(tmp, data)) {
    remove_file(tmp);
    return false;
  }
  if (!move_path(tmp, p)) {
    remove_file(tmp);
    return false;
  }
  return true;
}

bool copy_tree(const fs::path& from, const fs::path& to, std::string* error) {
  std::error_code ec;
  const auto st = fs::symlink_status(native(from), ec);
  auto fail = [&](std::string text) {
    if (error != nullptr) {
      *error = std::move(text);
    }
    return false;
  };
  if (ec) {
    return fail(std::format("cannot read {} ({})", utf8(from), ec.message()));
  }
  if (fs::is_symlink(st)) {
    const auto target = fs::read_symlink(native(from), ec);
    if (ec || !make_symlink(utf8(target), to)) {
      return fail(std::format("cannot copy link {} (error {})", utf8(from), last_error()));
    }
    return true;
  }
  if (fs::is_directory(st)) {
    if (!make_dirs(to)) {
      return fail(std::format("cannot create {} (error {})", utf8(to), last_error()));
    }
    for (const auto& entry : fs::directory_iterator(native(from), ec)) {
      if (!copy_tree(from / entry.path().filename(), to / entry.path().filename(), error)) {
        return false;
      }
    }
    if (ec) {
      return fail(std::format("cannot list {} ({})", utf8(from), ec.message()));
    }
    (void)set_file_mode(to, file_mode(from));
    return true;
  }
#ifdef _WIN32
  if (!CopyFileExW(native(from).c_str(), native(to).c_str(), nullptr, nullptr, nullptr, 0)) {
    return fail(std::format("cannot copy {} (error {})", utf8(from), last_error()));
  }
#else
  fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    return fail(std::format("cannot copy {} ({})", utf8(from), ec.message()));
  }
  (void)set_file_mode(to, file_mode(from));
#endif
  return true;
}

void remove_tree(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(native(p), ec);
}

void remove_file(const fs::path& p) {
  std::error_code ec;
  fs::remove(native(p), ec);
}

bool path_exists(const fs::path& p) {
  std::error_code ec;
  const auto st = fs::symlink_status(native(p), ec);
  return !ec && st.type() != fs::file_type::not_found && st.type() != fs::file_type::none;
}

bool make_dirs(const fs::path& p) {
  std::error_code ec;
  fs::create_directories(native(p), ec);
  return !ec && fs::is_directory(native(p), ec);
}

std::optional<uint64_t> free_space(const fs::path& p) {
  std::error_code ec;
  const auto info = fs::space(native(p), ec);
  if (ec) {
    return std::nullopt;
  }
  return info.available;
}

}  // namespace pshon::updater::detail
