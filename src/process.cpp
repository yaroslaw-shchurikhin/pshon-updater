#include "pshon/updater/process.hpp"

#include <chrono>
#include <format>
#include <thread>

#include "fs.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <cctype>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace pshon::updater {

namespace fs = std::filesystem;

std::vector<std::string> split_command_line(std::string_view text) {
  std::vector<std::string> out;
  std::string current;
  bool quoted = false;
  bool has = false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\\' && i + 1 < text.size() && text[i + 1] == '"') {
      current.push_back('"');
      has = true;
      ++i;
    } else if (c == '"') {
      quoted = !quoted;
      has = true;
    } else if ((c == ' ' || c == '\t') && !quoted) {
      if (has) {
        out.push_back(std::move(current));
        current.clear();
        has = false;
      }
    } else {
      current.push_back(c);
      has = true;
    }
  }
  if (has) {
    out.push_back(std::move(current));
  }
  return out;
}

#ifdef _WIN32

namespace {

std::wstring to_wide(const std::string& s) {
  return detail::from_utf8(s).wstring();
}

std::string quote_arg(const std::string& s) {
  std::string out = "\"";
  std::size_t backslashes = 0;
  for (char c : s) {
    if (c == '\\') {
      ++backslashes;
    } else if (c == '"') {
      out.append(backslashes * 2 + 1, '\\');
      backslashes = 0;
    } else {
      out.append(backslashes, '\\');
      backslashes = 0;
    }
    if (c != '\\') {
      out.push_back(c);
    }
  }
  out.append(backslashes * 2, '\\');
  out.push_back('"');
  return out;
}

}  // namespace

uint32_t current_process_id() {
  return GetCurrentProcessId();
}

fs::path current_executable() {
  std::wstring buffer(32768, L'\0');
  const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  buffer.resize(n);
  return fs::path(buffer);
}

bool wait_for_process_exit(uint32_t pid, uint32_t timeout_ms) {
  if (pid == 0) {
    return true;
  }
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (h == nullptr) {
    return GetLastError() == ERROR_INVALID_PARAMETER;
  }
  const DWORD r = WaitForSingleObject(h, timeout_ms);
  CloseHandle(h);
  return r == WAIT_OBJECT_0;
}

std::string launch_detached(const fs::path& executable, const std::vector<std::string>& args,
                            const fs::path& working_dir) {
  std::string cmd = quote_arg(detail::utf8(executable));
  for (const auto& a : args) {
    cmd += " " + quote_arg(a);
  }
  std::wstring wcmd = to_wide(cmd);
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  const std::wstring cwd = working_dir.wstring();
  if (!CreateProcessW(executable.wstring().c_str(), wcmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi)) {
    return std::format("cannot start {} (error {})", detail::utf8(executable.filename()), GetLastError());
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return {};
}

bool elevation_supported() {
  return true;
}

int run_elevated(const fs::path& executable, const std::vector<std::string>& args, bool* declined) {
  std::string params;
  for (const auto& a : args) {
    if (!params.empty()) {
      params += " ";
    }
    params += quote_arg(a);
  }
  const std::wstring wparams = to_wide(params);
  const std::wstring file = executable.wstring();
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  sei.lpVerb = L"runas";
  sei.lpFile = file.c_str();
  sei.lpParameters = wparams.c_str();
  sei.nShow = SW_HIDE;
  if (!ShellExecuteExW(&sei) || sei.hProcess == nullptr) {
    if (declined != nullptr) {
      *declined = GetLastError() == ERROR_CANCELLED;
    }
    return -1;
  }
  WaitForSingleObject(sei.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(sei.hProcess, &code);
  CloseHandle(sei.hProcess);
  return static_cast<int>(code);
}

instance_lock_t::~instance_lock_t() {
  release();
}

bool instance_lock_t::acquire(std::string_view name) {
  release();
  HANDLE h = CreateMutexW(nullptr, TRUE, to_wide(std::string(name)).c_str());
  if (h == nullptr) {
    return false;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(h);
    return false;
  }
  m_handle = h;
  return true;
}

void instance_lock_t::release() {
  if (m_handle != nullptr) {
    ReleaseMutex(static_cast<HANDLE>(m_handle));
    CloseHandle(static_cast<HANDLE>(m_handle));
    m_handle = nullptr;
  }
}

#else

uint32_t current_process_id() {
  return static_cast<uint32_t>(::getpid());
}

fs::path current_executable() {
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string buffer(size, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
    return {};
  }
  std::error_code ec;
  const auto p = fs::canonical(fs::path(buffer.c_str()), ec);
  return ec ? fs::path(buffer.c_str()) : p;
#else
  std::error_code ec;
  return fs::read_symlink("/proc/self/exe", ec);
#endif
}

bool wait_for_process_exit(uint32_t pid, uint32_t timeout_ms) {
  if (pid == 0) {
    return true;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) {
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

std::string launch_detached(const fs::path& executable, const std::vector<std::string>& args,
                            const fs::path& working_dir) {
  std::vector<std::string> storage;
  storage.push_back(executable.string());
  storage.insert(storage.end(), args.begin(), args.end());
  std::vector<char*> argv;
  for (auto& s : storage) {
    argv.push_back(s.data());
  }
  argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  if (!working_dir.empty()) {
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    posix_spawn_file_actions_addchdir_np(&actions, working_dir.c_str());
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
  }
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, executable.c_str(), &actions, &attr, argv.data(), environ);
  posix_spawnattr_destroy(&attr);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) {
    return std::format("cannot start {} (error {})", executable.filename().string(), rc);
  }
  return {};
}

bool elevation_supported() {
  return false;
}

int run_elevated(const fs::path&, const std::vector<std::string>&, bool* declined) {
  if (declined != nullptr) {
    *declined = false;
  }
  return -1;
}

instance_lock_t::~instance_lock_t() {
  release();
}

bool instance_lock_t::acquire(std::string_view name) {
  release();
  std::string safe;
  for (char c : name) {
    safe.push_back(std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '.' ? c : '_');
  }
  std::error_code ec;
  const auto path = fs::temp_directory_path(ec) / (safe + ".lock");
  const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) {
    return false;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    ::close(fd);
    return false;
  }
  m_fd = fd;
  return true;
}

void instance_lock_t::release() {
  if (m_fd >= 0) {
    ::flock(m_fd, LOCK_UN);
    ::close(m_fd);
    m_fd = -1;
  }
}

#endif

}  // namespace pshon::updater
