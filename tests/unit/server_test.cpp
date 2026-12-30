#include "hs/server/server.hpp"
#include "hs/http/router.hpp"
#include "hs/net/socket.hpp"
#include "hs/net/tcp_listener.hpp"
#include "test_harness.hpp"

#include <cerrno>
#include <chrono>
#include <future>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

std::string read_all_until_eof(hs::net::Socket& sock, int timeout_ms = 3000) {
  std::string out;
  char buf[4096];
  while (sock.wait_readable(std::chrono::milliseconds{timeout_ms})) {
    const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
    if (n == 0) {
      break;
    }
    out.append(buf, n);
  }
  return out;
}

}  // namespace

TEST_CASE("server_lifecycle_basic_get_and_stop_before_run") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/ping",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "pong\n"); });

  hs::server::ServerConfig cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 0;
  cfg.threads = 2;
  cfg.max_queue = 16;

  hs::server::HttpServer server(cfg, router);
  // run() before start() must throw std::logic_error.
  CHECK_THROWS_AS(server.run(), std::logic_error);

  server.start();
  CHECK(server.port() > 0);
  // Double start() must throw std::logic_error.
  CHECK_THROWS_AS(server.start(), std::logic_error);

  const auto port = server.port();
  std::thread runner([&]() { server.run(); });

  auto client = hs::net::connect_tcp("127.0.0.1", port);
  client.write_all("GET /ping HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
  const std::string raw = read_all_until_eof(client);
  CHECK(raw.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(raw.ends_with("pong\n"));

  server.stop();
  runner.join();
  CHECK_EQ(server.active_connections(), 0u);

  // (2) stop() called before run() returns immediately.
  hs::server::HttpServer s2(cfg, router);
  s2.start();
  s2.stop();
  const auto t0 = std::chrono::steady_clock::now();
  s2.run();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - t0);
  CHECK(elapsed.count() < 1000);

  // (8) start() followed by destruction without run() cleans up cleanly.
  {
    hs::server::HttpServer s3(cfg, router);
    s3.start();
    CHECK(s3.port() > 0);
  }
}

TEST_CASE("server_concurrent_repeated_stop_tsan") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "ok"); });

  hs::server::ServerConfig cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 0;
  cfg.threads = 2;
  cfg.max_queue = 8;

  hs::server::HttpServer server(cfg, router);
  server.start();
  std::thread runner([&]() { server.run(); });

  std::vector<std::thread> stoppers;
  for (int i = 0; i < 6; ++i) {
    stoppers.emplace_back([&]() {
      for (int j = 0; j < 20; ++j) {
        server.stop();
      }
    });
  }
  for (auto& t : stoppers) {
    t.join();
  }
  runner.join();
  CHECK_EQ(server.active_connections(), 0u);
}

TEST_CASE("server_503_saturation_backpressure") {
  std::promise<void> entered_slow;
  std::promise<void> release_slow;
  auto release_fut = release_slow.get_future().share();

  hs::http::Router router;
  router.add(hs::http::Method::Get, "/slow", [&](const hs::http::HttpRequest&) {
    entered_slow.set_value();
    release_fut.wait();
    return hs::http::HttpResponse::text(200, "slow-ok");
  });
  router.add(hs::http::Method::Get, "/fast", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "fast-ok");
  });

  hs::server::ServerConfig cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 0;
  cfg.threads = 1;
  cfg.max_queue = 1;

  hs::server::HttpServer server(cfg, std::move(router));
  server.start();
  const auto port = server.port();
  std::thread runner([&]() { server.run(); });

  // Client #1 occupies the single worker thread.
  auto c1 = hs::net::connect_tcp("127.0.0.1", port);
  c1.write_all("GET /slow HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
  entered_slow.get_future().wait();

  // Client #2 occupies the single queue slot.
  auto c2 = hs::net::connect_tcp("127.0.0.1", port);
  c2.write_all("GET /fast HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");

  const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
  while (server.active_connections() < 2u && std::chrono::steady_clock::now() < wait_deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  REQUIRE(server.active_connections() == 2u);

  // Client #3 must be rejected inline with 503 + Connection: close + Retry-After: 1.
  auto c3 = hs::net::connect_tcp("127.0.0.1", port);
  const std::string r3 = read_all_until_eof(c3);
  CHECK(r3.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(r3.find("Connection: close\r\n") != std::string::npos);
  CHECK(r3.find("Retry-After: 1\r\n") != std::string::npos);

  // Release gate so clients #1 and #2 complete with 200 OK.
  release_slow.set_value();
  const std::string r1 = read_all_until_eof(c1);
  const std::string r2 = read_all_until_eof(c2);
  CHECK(r1.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(r1.ends_with("slow-ok"));
  CHECK(r2.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(r2.ends_with("fast-ok"));

  server.stop();
  runner.join();
  CHECK_EQ(server.active_connections(), 0u);
}

TEST_CASE("server_graceful_drain_and_forced_drain_and_eaddrinuse") {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/ok",
             [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "ok"); });

  // (5) Graceful drain of idle keep-alive client before shutdown_grace.
  {
    hs::server::ServerConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = 0;
    cfg.threads = 2;
    cfg.max_queue = 8;
    cfg.keep_alive_timeout = std::chrono::milliseconds{5000};
    cfg.shutdown_grace = std::chrono::milliseconds{2000};

    hs::server::HttpServer server(cfg, router);
    server.start();
    const auto port = server.port();
    std::thread runner([&]() { server.run(); });

    auto client = hs::net::connect_tcp("127.0.0.1", port);
    client.write_all("GET /ok HTTP/1.1\r\nHost: x\r\n\r\n");
    char buf[512]{};
    REQUIRE(client.wait_readable(std::chrono::milliseconds{2000}));
    CHECK(client.read_some(std::span<char>(buf, sizeof(buf))) > 0u);

    const auto t0 = std::chrono::steady_clock::now();
    server.stop();
    runner.join();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(elapsed.count() < 1000);
    CHECK_EQ(server.active_connections(), 0u);
  }

  // (6) Forced drain past short shutdown_grace (150 ms) with stalled partial-header client.
  {
    hs::server::ServerConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = 0;
    cfg.threads = 2;
    cfg.max_queue = 8;
    cfg.header_timeout = std::chrono::milliseconds{10000};
    cfg.shutdown_grace = std::chrono::milliseconds{150};

    hs::server::HttpServer server(cfg, router);
    server.start();
    const auto port = server.port();
    std::thread runner([&]() { server.run(); });

    auto stalled = hs::net::connect_tcp("127.0.0.1", port);
    stalled.write_all("GET /ok HTTP/1.1\r\nHost: ");  // Partial header blocks until grace expires.

    const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while (server.active_connections() < 1u && std::chrono::steady_clock::now() < wait_deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    REQUIRE(server.active_connections() == 1u);

    const auto t0 = std::chrono::steady_clock::now();
    server.stop();
    runner.join();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(elapsed.count() < 1500);
    CHECK_EQ(server.active_connections(), 0u);
  }

  // (7) EADDRINUSE throws std::system_error.
  {
    auto occupied = hs::net::TcpListener::bind("127.0.0.1", 0);
    hs::server::ServerConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = occupied.port();
    hs::server::HttpServer s(cfg, router);
    bool got_eaddrinuse = false;
    try {
      s.start();
    } catch (const std::system_error& err) {
      got_eaddrinuse = (err.code().value() == EADDRINUSE);
    }
    CHECK(got_eaddrinuse);
  }
}
