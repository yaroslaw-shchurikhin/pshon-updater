#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace pshon::updater {

enum class log_level_t : uint8_t {
  info,
  warning,
  error,
};

using log_sink_t = std::function<void(log_level_t level, const std::string& message)>;

}  // namespace pshon::updater
