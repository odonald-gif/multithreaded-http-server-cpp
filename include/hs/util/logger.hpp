#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string_view>

namespace hs::util {

enum class LogLevel { Debug, Info, Warn, Error, Off };

std::optional<LogLevel> parse_log_level(std::string_view text) noexcept;

class Logger {
 public:
  static Logger& instance();

  Logger(const Logger&) = delete;
  Logger& operator=(const Logger&) = delete;
  Logger(Logger&&) = delete;
  Logger& operator=(Logger&&) = delete;

  void set_level(LogLevel level) noexcept;
  LogLevel level() const noexcept;

  void set_sink(std::function<void(std::string_view line)> sink);
  void log(LogLevel level, std::string_view msg);

 private:
  Logger() = default;

  std::atomic<LogLevel> level_{LogLevel::Info};
  std::mutex mutex_;
  std::function<void(std::string_view)> sink_;
};

void log_debug(std::string_view msg);
void log_info(std::string_view msg);
void log_warn(std::string_view msg);
void log_error(std::string_view msg);

}  // namespace hs::util
