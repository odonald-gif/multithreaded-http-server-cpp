#include "hs/server/config.hpp"
#include "test_harness.hpp"

#include <string>
#include <vector>

namespace {

hs::server::ParseArgsResult run_parse(std::vector<const char*> args) {
  return hs::server::parse_args(static_cast<int>(args.size()), args.data());
}

}  // namespace

TEST_CASE("config_defaults_and_null_guard") {
  const auto r0 = hs::server::parse_args(0, nullptr);
  CHECK(r0.error.empty());
  CHECK(!r0.show_help);
  CHECK_EQ(r0.config.host, std::string{"127.0.0.1"});
  CHECK_EQ(r0.config.port, 8080);
  CHECK_EQ(r0.config.threads, 0u);
  CHECK_EQ(r0.config.max_queue, 1024u);
  CHECK_EQ(r0.config.keep_alive_timeout.count(), 5000);
  CHECK_EQ(r0.config.header_timeout.count(), 10000);
  CHECK_EQ(r0.config.shutdown_grace.count(), 5000);
  CHECK_EQ(r0.config.max_requests_per_connection, 100u);
  CHECK_EQ(r0.config.limits.max_body, 1024u * 1024u);
  CHECK_EQ(r0.config.log_level, hs::util::LogLevel::Info);

  const auto r1 = run_parse({"http_server"});
  CHECK(r1.error.empty());
  CHECK_EQ(r1.config.port, 8080);
}

TEST_CASE("config_all_flags_separated_and_joined_and_boundaries") {
  const auto r = run_parse({
      "http_server",
      "--host",
      "0.0.0.0",
      "--port",
      "0",
      "--threads",
      "4",
      "--max-queue",
      "1",
      "--keep-alive-ms",
      "1500",
      "--header-timeout-ms",
      "2500",
      "--max-requests",
      "1",
      "--max-body-bytes",
      "0",
      "--log-level",
      "debug",
  });
  CHECK(r.error.empty());
  CHECK(!r.show_help);
  CHECK_EQ(r.config.host, std::string{"0.0.0.0"});
  CHECK_EQ(r.config.port, 0);
  CHECK_EQ(r.config.threads, 4u);
  CHECK_EQ(r.config.max_queue, 1u);
  CHECK_EQ(r.config.keep_alive_timeout.count(), 1500);
  CHECK_EQ(r.config.header_timeout.count(), 2500);
  CHECK_EQ(r.config.max_requests_per_connection, 1u);
  CHECK_EQ(r.config.limits.max_body, 0u);
  CHECK_EQ(r.config.log_level, hs::util::LogLevel::Debug);

  // Joined --flag=value form + duplicate flag (last wins) + port 65535.
  const auto r2 = run_parse({
      "http_server",
      "--host=localhost",
      "--port=80",
      "--port=65535",
      "--threads=0",
      "--max-queue=64",
      "--keep-alive-ms=200",
      "--header-timeout-ms=300",
      "--max-requests=50",
      "--max-body-bytes=4096",
      "--log-level=off",
  });
  CHECK(r2.error.empty());
  CHECK_EQ(r2.config.host, std::string{"localhost"});
  CHECK_EQ(r2.config.port, 65535);
  CHECK_EQ(r2.config.threads, 0u);
  CHECK_EQ(r2.config.max_queue, 64u);
  CHECK_EQ(r2.config.keep_alive_timeout.count(), 200);
  CHECK_EQ(r2.config.header_timeout.count(), 300);
  CHECK_EQ(r2.config.max_requests_per_connection, 50u);
  CHECK_EQ(r2.config.limits.max_body, 4096u);
  CHECK_EQ(r2.config.log_level, hs::util::LogLevel::Off);

  // Verify remaining log levels.
  CHECK_EQ(run_parse({"p", "--log-level=info"}).config.log_level, hs::util::LogLevel::Info);
  CHECK_EQ(run_parse({"p", "--log-level=warn"}).config.log_level, hs::util::LogLevel::Warn);
  CHECK_EQ(run_parse({"p", "--log-level=error"}).config.log_level, hs::util::LogLevel::Error);

  // Help flags.
  const auto h1 = run_parse({"http_server", "-h"});
  CHECK(h1.show_help);
  CHECK(h1.error.empty());
  const auto h2 = run_parse({"http_server", "--help"});
  CHECK(h2.show_help);
  CHECK(h2.error.empty());
}

TEST_CASE("config_invalid_flags_and_usage") {
  const std::vector<std::vector<const char*>> bad_invocations = {
      {"p", "--unknown"},
      {"p", "positional"},
      {"p", "--port"},
      {"p", "--host="},
      {"p", "--port="},
      {"p", "--log-level="},
      {"p", "--port", "-1"},
      {"p", "--port", "+80"},
      {"p", "--port", "65536"},
      {"p", "--port", "99999999999999999999999"},
      {"p", "--port", "8080abc"},
      {"p", "--threads", "-1"},
      {"p", "--threads", "4ms"},
      {"p", "--max-queue", "0"},
      {"p", "--keep-alive-ms", "0"},
      {"p", "--header-timeout-ms", "0"},
      {"p", "--max-requests", "0"},
      {"p", "--max-body-bytes", "-5"},
      {"p", "--log-level", "verbose"},
  };
  for (const auto& inv : bad_invocations) {
    const auto r = run_parse(inv);
    CHECK(!r.error.empty());
    CHECK(!r.show_help);
  }

  const std::string u_default = hs::server::usage("");
  CHECK(u_default.find("http_server") != std::string::npos);
  for (const char* flag : {"--host", "--port", "--threads", "--max-queue", "--keep-alive-ms",
                           "--header-timeout-ms", "--max-requests", "--max-body-bytes",
                           "--log-level", "--help", "-h"}) {
    CHECK(u_default.find(flag) != std::string::npos);
  }
}
