#include "pshon/updater/windows_pe.hpp"

#include <cstring>
#include <fstream>
#include <vector>

#include "fs.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace pshon::updater {

std::optional<uint16_t> pe_machine(const std::filesystem::path& p) {
  std::ifstream in(detail::native(p), std::ios::binary);
  char dos[0x40]{};
  if (!in.read(dos, sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') {
    return std::nullopt;
  }
  uint32_t pe = 0;
  std::memcpy(&pe, dos + 0x3C, 4);
  char header[6]{};
  if (pe > (64u << 20) || !in.seekg(pe) || !in.read(header, sizeof(header)) ||
      std::memcmp(header, "PE\0\0", 4) != 0) {
    return std::nullopt;
  }
  uint16_t machine = 0;
  std::memcpy(&machine, header + 4, 2);
  return machine;
}

#ifdef _WIN32

std::optional<semver_t> read_product_version(const std::filesystem::path& p) {
  const std::wstring w = detail::native(p).wstring();
  DWORD handle = 0;
  const DWORD size = GetFileVersionInfoSizeExW(FILE_VER_GET_NEUTRAL, w.c_str(), &handle);
  if (size == 0) {
    return std::nullopt;
  }
  std::vector<char> data(size);
  if (!GetFileVersionInfoExW(FILE_VER_GET_NEUTRAL, w.c_str(), 0, size, data.data())) {
    return std::nullopt;
  }
  VS_FIXEDFILEINFO* fixed = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&fixed), &len) || fixed == nullptr) {
    return std::nullopt;
  }
  return semver_t{HIWORD(fixed->dwProductVersionMS), LOWORD(fixed->dwProductVersionMS),
                  HIWORD(fixed->dwProductVersionLS), {}};
}

#else

std::optional<semver_t> read_product_version(const std::filesystem::path&) {
  return std::nullopt;
}

#endif

}  // namespace pshon::updater
