#include "hs/util/logger.hpp"
#include "test_harness.hpp"

#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct LoggerGuard {
  LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
  ~LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
};

bool is_digit(char c) {
  return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool has_valid_timestamp_prefix(std::string_view line) {
  // Format: YYYY-MM-DDTHH:MM:SS.mmmZ
  if (line.size() < 24) {
    return false;
  }
  const int digit_idx[] = {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18, 20, 21, 22};
  for (int idx : digit_idx) {
    if (!is_digit(line[static_cast<std::size_t>(idx)])) {
      return false;
    }
  }
  return line[4] == '-' && line[7] == '-' && line[10] == 'T' && line[13] == ':' &&
         line[16] == ':' && line[19] == '.' && line[23] == 'Z';
}

}  // namespace

TEST_CASE("logger_parse_log_level") {
  CHECK_EQ(hs::util::parse_log_level("debug"), hs::util::LogLevel::Debug);
  CHECK_EQ(hs::util::parse_log_level("DEBUG"), hs::util::LogLevel::Debug);
  CHECK_EQ(hs::util::parse_log_level("Info"), hs::util::LogLevel::Info);
  CHECK_EQ(hs::util::parse_log_level("wArN"), hs::util::LogLevel::Warn);
  CHECK_EQ(hs::util::parse_log_level("ERROR"), hs::util::LogLevel::Error);
  CHECK_EQ(hs::util::parse_log_level("off"), hs::util::LogLevel::Off);

  CHECK(!hs::util::parse_log_level("").has_value());
  CHECK(!hs::util::parse_log_level(" info").has_value());
  CHECK(!hs::util::parse_log_level("info ").has_value());
  CHECK(!hs::util::parse_log_level("warning").has_value());
  CHECK(!hs::util::parse_log_level("trace").has_value());
}

TEST_CASE("logger_level_filtering") {
  LoggerGuard guard;
  std::vector<std::string> lines;
  auto& logger = hs::util::Logger::instance();
  logger.set_sink([&](std::string_view line) { lines.emplace_back(line); });

  logger.set_level(hs::util::LogLevel::Debug);
  CHECK_EQ(logger.level(), hs::util::LogLevel::Debug);
  hs::util::log_debug("d");
  hs::util::log_info("i");
  hs::util::log_warn("w");
  hs::util::log_error("e");
  logger.log(hs::util::LogLevel::Off, "never");
  CHECK_EQ(lines.size(), 4u);

  lines.clear();
  logger.set_level(hs::util::LogLevel::Warn);
  hs::util::log_debug("d");
  hs::util::log_info("i");
  hs::util::log_warn("w");
  hs::util::log_error("e");
  CHECK_EQ(lines.size(), 2u);

  lines.clear();
  logger.set_level(hs::util::LogLevel::Off);
  hs::util::log_debug("d");
  hs::util::log_info("i");
  hs::util::log_warn("w");
  hs::util::log_error("e");
  CHECK_EQ(lines.size(), 0u);
}

TEST_CASE("logger_line_format_and_sanitization") {
  LoggerGuard guard;
  std::vector<std::string> lines;
  auto& logger = hs::util::Logger::instance();
  logger.set_sink([&](std::string_view line) { lines.emplace_back(line); });
  logger.set_level(hs::util::LogLevel::Debug);

  hs::util::log_info("hello\nworld\rtest");
  hs::util::log_warn("");

  REQUIRE(lines.size() == 2u);

  const std::string& l0 = lines[0];
  CHECK(has_valid_timestamp_prefix(l0));
  CHECK(l0.find(" [INFO] [") == 24u);
  const auto close_tid = l0.find("] ", 33u);
  REQUIRE(close_tid != std::string::npos);
  CHECK(close_tid > 33u);
  for (std::size_t i = 33u; i < close_tid; ++i) {
    CHECK(is_digit(l0[i]));
  }
  CHECK_EQ(l0.substr(close_tid + 2u), std::string{"hello world test"});
  CHECK(l0.find('\n') == std::string::npos);
  CHECK(l0.find('\r') == std::string::npos);

  const std::string& l1 = lines[1];
  CHECK(has_valid_timestamp_prefix(l1));
  CHECK(l1.find(" [WARN] [") == 24u);
  const auto close_tid1 = l1.find("] ", 33u);
  REQUIRE(close_tid1 != std::string::npos);
  CHECK_EQ(l1.substr(close_tid1 + 2u), std::string{""});
}

TEST_CASE("logger_sink_restore_and_exception_safety") {
  LoggerGuard guard;
  auto& logger = hs::util::Logger::instance();

  logger.set_sink([](std::string_view) { throw std::runtime_error("sink failure"); });
  CHECK_THROWS_AS(hs::util::log_info("trigger"), std::runtime_error);

  std::vector<std::string> lines;
  logger.set_sink([&](std::string_view line) { lines.emplace_back(line); });
  hs::util::log_info("after throw");
  CHECK_EQ(lines.size(), 1u);

  // Restoring nullptr sink must not throw bad_function_call.
  logger.set_sink(nullptr);
  logger.set_level(hs::util::LogLevel::Off);
  hs::util::log_error("suppressed");
}

TEST_CASE("logger_multithreaded_serialization") {
  LoggerGuard guard;
  std::vector<std::string> lines;  // Unsynchronized: Logger mutex must serialize all writes.
  auto& logger = hs::util::Logger::instance();
  logger.set_level(hs::util::LogLevel::Info);
  logger.set_sink([&](std::string_view line) { lines.emplace_back(line); });

  constexpr int kThreads = 8;
  constexpr int kPerThread = 200;
  std::vector<std::thread> workers;
  workers.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([t]() {
      for (int i = 0; i < kPerThread; ++i) {
        if ((i % 2) == 0) {
          hs::util::log_info("t=" + std::to_string(t) + " i=" + std::to_string(i));
        } else {
          hs::util::log_warn("t=" + std::to_string(t) + " i=" + std::to_string(i));
        }
      }
    });
  }
  for (auto& w : workers) {
    w.join();
  }

  CHECK_EQ(lines.size(), static_cast<std::size_t>(kThreads * kPerThread));
  for (const auto& line : lines) {
    CHECK(has_valid_timestamp_prefix(line));
    CHECK(line.find('\n') == std::string::npos);
  }
}
