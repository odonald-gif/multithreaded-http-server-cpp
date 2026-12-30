#include "hs/util/logger.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace hs::util {

namespace {

unsigned char ascii_lower(unsigned char c) noexcept {
  if (c >= 'A' && c <= 'Z') {
    return static_cast<unsigned char>(c - 'A' + 'a');
  }
  return c;
}

bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(static_cast<unsigned char>(a[i])) !=
        ascii_lower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

const char* level_tag(LogLevel level) noexcept {
  switch (level) {
    case LogLevel::Debug:
      return "DEBUG";
    case LogLevel::Info:
      return "INFO";
    case LogLevel::Warn:
      return "WARN";
    case LogLevel::Error:
      return "ERROR";
    case LogLevel::Off:
      return "OFF";
  }
  return "UNKNOWN";
}

}  // namespace

std::optional<LogLevel> parse_log_level(std::string_view text) noexcept {
  if (ascii_iequals(text, "debug")) {
    return LogLevel::Debug;
  }
  if (ascii_iequals(text, "info")) {
    return LogLevel::Info;
  }
  if (ascii_iequals(text, "warn")) {
    return LogLevel::Warn;
  }
  if (ascii_iequals(text, "error")) {
    return LogLevel::Error;
  }
  if (ascii_iequals(text, "off")) {
    return LogLevel::Off;
  }
  return std::nullopt;
}

Logger& Logger::instance() {
  static Logger logger;
  return logger;
}

void Logger::set_level(LogLevel level) noexcept {
  level_.store(level, std::memory_order_release);
}

LogLevel Logger::level() const noexcept {
  return level_.load(std::memory_order_acquire);
}

void Logger::set_sink(std::function<void(std::string_view line)> sink) {
  std::lock_guard<std::mutex> lock(mutex_);
  sink_ = std::move(sink);
}

void Logger::log(LogLevel lvl, std::string_view msg) {
  if (lvl == LogLevel::Off) {
    return;
  }
  const LogLevel threshold = level_.load(std::memory_order_acquire);
  if (threshold == LogLevel::Off || static_cast<int>(lvl) < static_cast<int>(threshold)) {
    return;
  }

  const auto now = std::chrono::system_clock::now();
  const auto secs = std::chrono::floor<std::chrono::seconds>(now);
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - secs).count();
  const std::time_t tt = std::chrono::system_clock::to_time_t(secs);
  std::tm utc_tm{};
  ::gmtime_r(&tt, &utc_tm);

  char prefix[64];
  const auto tid = static_cast<unsigned long>(::syscall(SYS_gettid));
  const int prefix_len = std::snprintf(
      prefix, sizeof(prefix), "%04d-%02d-%02dT%02d:%02d:%02d.%03lldZ [%s] [%lu] ",
      utc_tm.tm_year + 1900, utc_tm.tm_mon + 1, utc_tm.tm_mday, utc_tm.tm_hour, utc_tm.tm_min,
      utc_tm.tm_sec, static_cast<long long>(ms), level_tag(lvl), tid);

  std::string line;
  if (prefix_len > 0) {
    const auto safe_len =
        static_cast<std::size_t>(prefix_len) < sizeof(prefix)
            ? static_cast<std::size_t>(prefix_len)
            : sizeof(prefix) - 1;
    line.reserve(safe_len + msg.size() + 1);
    line.append(prefix, safe_len);
  } else {
    line.reserve(msg.size() + 1);
  }

  for (char ch : msg) {
    if (ch == '\r' || ch == '\n') {
      line.push_back(' ');
    } else {
      line.push_back(ch);
    }
  }

  std::lock_guard<std::mutex> lock(mutex_);
  if (sink_) {
    sink_(line);
  } else {
    line.push_back('\n');
    (void)std::fwrite(line.data(), 1, line.size(), stderr);
    (void)std::fflush(stderr);
  }
}

void log_debug(std::string_view msg) {
  Logger::instance().log(LogLevel::Debug, msg);
}

void log_info(std::string_view msg) {
  Logger::instance().log(LogLevel::Info, msg);
}

void log_warn(std::string_view msg) {
  Logger::instance().log(LogLevel::Warn, msg);
}

void log_error(std::string_view msg) {
  Logger::instance().log(LogLevel::Error, msg);
}

}  // namespace hs::util
