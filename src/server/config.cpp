#include "hs/server/config.hpp"

#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace hs::server {

namespace {

template <typename UInt>
std::optional<UInt> parse_strict_uint(std::string_view text) noexcept {
  if (text.empty()) {
    return std::nullopt;
  }
  if (text.front() < '0' || text.front() > '9') {
    return std::nullopt;
  }
  UInt value = 0;
  const char* begin = text.data();
  const char* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value, 10);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return value;
}

}  // namespace

ParseArgsResult parse_args(int argc, const char* const argv[]) {
  ParseArgsResult result;
  if (argc <= 1 || argv == nullptr) {
    return result;
  }

  for (int i = 1; i < argc; ++i) {
    if (argv[i] == nullptr) {
      result.error = "Null argument encountered";
      return result;
    }
    const std::string_view arg{argv[i]};
    if (arg == "-h" || arg == "--help") {
      result.show_help = true;
      return result;
    }

    if (!arg.starts_with("--") || arg.size() <= 2) {
      result.error = "Unexpected argument: " + std::string(arg);
      return result;
    }

    std::string_view flag = arg;
    std::optional<std::string_view> inline_val;
    const std::size_t eq = arg.find('=');
    if (eq != std::string_view::npos) {
      flag = arg.substr(0, eq);
      inline_val = arg.substr(eq + 1);
    }

    auto read_value = [&](std::string_view& out_val) -> bool {
      if (inline_val.has_value()) {
        if (inline_val->empty()) {
          result.error = "Empty value for flag " + std::string(flag);
          return false;
        }
        out_val = *inline_val;
        return true;
      }
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        result.error = "Missing value for flag " + std::string(flag);
        return false;
      }
      out_val = std::string_view{argv[++i]};
      if (out_val.empty()) {
        result.error = "Empty value for flag " + std::string(flag);
        return false;
      }
      return true;
    };

    std::string_view val;
    if (flag == "--host") {
      if (!read_value(val)) {
        return result;
      }
      result.config.host = std::string(val);
    } else if (flag == "--port") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::uint64_t>(val);
      if (!parsed.has_value() || *parsed > 65535u) {
        result.error = "Invalid --port (expected 0..65535): " + std::string(val);
        return result;
      }
      result.config.port = static_cast<std::uint16_t>(*parsed);
    } else if (flag == "--threads") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::size_t>(val);
      if (!parsed.has_value()) {
        result.error = "Invalid --threads (expected >= 0): " + std::string(val);
        return result;
      }
      result.config.threads = *parsed;
    } else if (flag == "--max-queue") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::size_t>(val);
      if (!parsed.has_value() || *parsed < 1u) {
        result.error = "Invalid --max-queue (expected >= 1): " + std::string(val);
        return result;
      }
      result.config.max_queue = *parsed;
    } else if (flag == "--keep-alive-ms") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::uint64_t>(val);
      const auto max_rep = static_cast<std::uint64_t>(
          std::numeric_limits<std::chrono::milliseconds::rep>::max());
      if (!parsed.has_value() || *parsed < 1u || *parsed > max_rep) {
        result.error = "Invalid --keep-alive-ms (expected >= 1): " + std::string(val);
        return result;
      }
      result.config.keep_alive_timeout =
          std::chrono::milliseconds{static_cast<std::chrono::milliseconds::rep>(*parsed)};
    } else if (flag == "--header-timeout-ms") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::uint64_t>(val);
      const auto max_rep = static_cast<std::uint64_t>(
          std::numeric_limits<std::chrono::milliseconds::rep>::max());
      if (!parsed.has_value() || *parsed < 1u || *parsed > max_rep) {
        result.error = "Invalid --header-timeout-ms (expected >= 1): " + std::string(val);
        return result;
      }
      result.config.header_timeout =
          std::chrono::milliseconds{static_cast<std::chrono::milliseconds::rep>(*parsed)};
    } else if (flag == "--max-requests") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::size_t>(val);
      if (!parsed.has_value() || *parsed < 1u) {
        result.error = "Invalid --max-requests (expected >= 1): " + std::string(val);
        return result;
      }
      result.config.max_requests_per_connection = *parsed;
    } else if (flag == "--max-body-bytes") {
      if (!read_value(val)) {
        return result;
      }
      const auto parsed = parse_strict_uint<std::size_t>(val);
      if (!parsed.has_value()) {
        result.error = "Invalid --max-body-bytes (expected >= 0): " + std::string(val);
        return result;
      }
      result.config.limits.max_body = *parsed;
    } else if (flag == "--log-level") {
      if (!read_value(val)) {
        return result;
      }
      const auto lvl = util::parse_log_level(val);
      if (!lvl.has_value()) {
        result.error = "Invalid --log-level (expected debug|info|warn|error|off): " +
                       std::string(val);
        return result;
      }
      result.config.log_level = *lvl;
    } else {
      result.error = "Unknown option: " + std::string(flag);
      return result;
    }
  }

  return result;
}

std::string usage(std::string_view program_name) {
  const std::string_view prog = program_name.empty() ? std::string_view{"http_server"} : program_name;
  std::ostringstream os;
  os << "Usage: " << prog << " [OPTIONS]\n"
     << "\nOptions:\n"
     << "  --host H                  IPv4 bind host (default: 127.0.0.1)\n"
     << "  --port N                  Bind port 0..65535, 0=ephemeral (default: 8080)\n"
     << "  --threads N               Worker thread count, 0=auto (default: 0)\n"
     << "  --max-queue N             Max queued connections >= 1 (default: 1024)\n"
     << "  --keep-alive-ms N         Idle keep-alive timeout in ms >= 1 (default: 5000)\n"
     << "  --header-timeout-ms N     Header/request read timeout in ms >= 1 (default: 10000)\n"
     << "  --max-requests N          Max requests per connection >= 1 (default: 100)\n"
     << "  --max-body-bytes N        Max request body size in bytes >= 0 (default: 1048576)\n"
     << "  --log-level L             Log level: debug|info|warn|error|off (default: info)\n"
     << "  -h, --help                Show this help message and exit\n";
  return os.str();
}

}  // namespace hs::server
