#pragma once

#include "hs/http/parser.hpp"
#include "hs/util/logger.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace hs::server {

struct ServerConfig {
  std::string host = "127.0.0.1";
  std::uint16_t port = 8080;
  std::size_t threads = 0;
  std::size_t max_queue = 1024;
  std::chrono::milliseconds keep_alive_timeout{5000};
  std::chrono::milliseconds header_timeout{10000};
  std::chrono::milliseconds shutdown_grace{5000};
  std::size_t max_requests_per_connection = 100;
  http::ParserLimits limits{};
  util::LogLevel log_level = util::LogLevel::Info;
};

struct ParseArgsResult {
  ServerConfig config;
  bool show_help = false;
  std::string error;
};

ParseArgsResult parse_args(int argc, const char* const argv[]);
std::string usage(std::string_view program_name);

}  // namespace hs::server
