#pragma once

#include <filesystem>
#include <string>

namespace pshon::updater {

[[nodiscard]] bool codesign_supported();
[[nodiscard]] std::string verify_same_signer(const std::filesystem::path& candidate,
                                             const std::filesystem::path& reference);

}  // namespace pshon::updater
