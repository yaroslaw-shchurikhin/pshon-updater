#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace pshon::updater {

[[nodiscard]] uint32_t current_process_id();
[[nodiscard]] std::filesystem::path current_executable();
[[nodiscard]] bool wait_for_process_exit(uint32_t pid, uint32_t timeout_ms);
[[nodiscard]] std::string launch_detached(const std::filesystem::path& executable, const std::vector<std::string>& args,
                                          const std::filesystem::path& working_dir);
[[nodiscard]] std::vector<std::string> split_command_line(std::string_view text);
[[nodiscard]] bool elevation_supported();
[[nodiscard]] int run_elevated(const std::filesystem::path& executable, const std::vector<std::string>& args,
                               bool* declined);

class instance_lock_t {
 public:
  instance_lock_t() = default;
  ~instance_lock_t();
  instance_lock_t(const instance_lock_t&) = delete;
  instance_lock_t& operator=(const instance_lock_t&) = delete;

  [[nodiscard]] bool acquire(std::string_view name);
  void release();

 private:
#ifdef _WIN32
  void* m_handle = nullptr;
#else
  int m_fd = -1;
#endif
};

}  // namespace pshon::updater
