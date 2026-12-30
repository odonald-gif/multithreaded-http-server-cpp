#include "hs/server/connection.hpp"
#include "hs/http/router.hpp"
#include "hs/net/socket.hpp"
#include "test_harness.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <thread>

namespace {

hs::http::Router make_test_router() {
  hs::http::Router r;
  r.add(hs::http::Method::Get, "/a",
        [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "resp-a"); });
  r.add(hs::http::Method::Get, "/b",
        [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "resp-b"); });
  r.add(hs::http::Method::Get, "/c",
        [](const hs::http::HttpRequest&) { return hs::http::HttpResponse::text(200, "resp-c"); });
  r.add(hs::http::Method::Post, "/echo", [](const hs::http::HttpRequest& req) {
    return hs::http::HttpResponse::text(200, req.body);
  });
  return r;
}

std::string read_until_eof(hs::net::Socket& sock, int timeout_ms = 2000) {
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

std::string read_one_response(hs::net::Socket& sock, std::string& carry,
                              bool expect_body = true) {
  char buf[4096];
  while (true) {
    const auto sep = carry.find("\r\n\r\n");
    if (sep != std::string::npos) {
      std::size_t content_len = 0;
      if (expect_body) {
        const std::string_view hdrs{carry.data(), sep};
        const std::string_view needle = "Content-Length: ";
        const auto pos = hdrs.find(needle);
        if (pos != std::string_view::npos) {
          const auto eol = hdrs.find("\r\n", pos);
          const auto val_sv = hdrs.substr(pos + needle.size(),
                                          eol == std::string_view::npos
                                              ? std::string_view::npos
                                              : eol - (pos + needle.size()));
          content_len = static_cast<std::size_t>(std::stoul(std::string(val_sv)));
        }
      }
      const std::size_t total = sep + 4 + (expect_body ? content_len : 0);
      if (carry.size() >= total) {
        std::string resp = carry.substr(0, total);
        carry.erase(0, total);
        return resp;
      }
    }
    REQUIRE(sock.wait_readable(std::chrono::milliseconds{2000}));
    const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
    REQUIRE(n > 0u);
    carry.append(buf, n);
  }
}

}  // namespace

TEST_CASE("connection_single_keep_alive_and_close_and_http10") {
  const auto router = make_test_router();
  hs::server::ServerConfig cfg;
  cfg.keep_alive_timeout = std::chrono::milliseconds{1000};
  cfg.header_timeout = std::chrono::milliseconds{1000};

  // (1) & (2) Sequential keep-alive (3 requests) then peer close.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    std::string carry;
    client_sock.write_all("GET /a HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(read_one_response(client_sock, carry).ends_with("resp-a"));
    client_sock.write_all("GET /b HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(read_one_response(client_sock, carry).ends_with("resp-b"));
    client_sock.write_all("GET /c HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(read_one_response(client_sock, carry).ends_with("resp-c"));
    client_sock.close();

    worker.join();
    CHECK_EQ(stats.requests, 3u);
    CHECK(stats.peer_closed);
    CHECK(!stats.timed_out);
    CHECK(!stats.parse_error);
  }

  // (3) HTTP/1.1 Connection: close.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("GET /a HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    const std::string raw = read_until_eof(client_sock);
    worker.join();
    CHECK(raw.find("Connection: close\r\n") != std::string::npos);
    CHECK(raw.ends_with("resp-a"));
    CHECK_EQ(stats.requests, 1u);
  }

  // (4) HTTP/1.0 default close vs HTTP/1.0 Connection: keep-alive.
  {
    auto [s1, c1] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats st1{};
    std::thread w1([&]() {
      st1 = hs::server::serve_connection(s1, router, cfg, stopping);
      s1.close();
    });
    c1.write_all("GET /a HTTP/1.0\r\n\r\n");
    const std::string r1 = read_until_eof(c1);
    w1.join();
    CHECK(r1.find("Connection: close\r\n") != std::string::npos);
    CHECK_EQ(st1.requests, 1u);

    auto [s2, c2] = hs::net::Socket::make_pair();
    hs::server::ConnectionStats st2{};
    std::thread w2([&]() {
      st2 = hs::server::serve_connection(s2, router, cfg, stopping);
      s2.close();
    });
    std::string carry;
    c2.write_all("GET /a HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
    const std::string ka1 = read_one_response(c2, carry);
    CHECK(ka1.find("Connection: keep-alive\r\n") != std::string::npos);
    c2.write_all("GET /b HTTP/1.0\r\n\r\n");
    const std::string ka2 = read_one_response(c2, carry);
    CHECK(ka2.find("Connection: close\r\n") != std::string::npos);
    CHECK(ka2.ends_with("resp-b"));
    w2.join();
    CHECK_EQ(st2.requests, 2u);
  }
}

TEST_CASE("connection_pipelining_max_requests_and_head") {
  const auto router = make_test_router();
  hs::server::ServerConfig cfg;
  cfg.keep_alive_timeout = std::chrono::milliseconds{1000};
  cfg.header_timeout = std::chrono::milliseconds{1000};

  // (5) Pipelined 3 requests in a single write_all answered in order.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all(
        "GET /a HTTP/1.1\r\nHost: x\r\n\r\n"
        "GET /b HTTP/1.1\r\nHost: x\r\n\r\n"
        "GET /c HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    std::string carry;
    CHECK(read_one_response(client_sock, carry).ends_with("resp-a"));
    CHECK(read_one_response(client_sock, carry).ends_with("resp-b"));
    CHECK(read_one_response(client_sock, carry).ends_with("resp-c"));
    worker.join();
    CHECK_EQ(stats.requests, 3u);
  }

  // Pipelined request #1 with Connection: close discards #2.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all(
        "GET /a HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"
        "GET /b HTTP/1.1\r\nHost: x\r\n\r\n");
    const std::string raw = read_until_eof(client_sock);
    worker.join();
    CHECK_EQ(stats.requests, 1u);
    CHECK(raw.find("resp-a") != std::string::npos);
    CHECK(raw.find("resp-b") == std::string::npos);
  }

  // (6) max_requests_per_connection=2 closes on request #2.
  {
    hs::server::ServerConfig lim_cfg = cfg;
    lim_cfg.max_requests_per_connection = 2;
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, lim_cfg, stopping);
      server_sock.close();
    });

    std::string carry;
    client_sock.write_all("GET /a HTTP/1.1\r\nHost: x\r\n\r\n");
    const std::string r1 = read_one_response(client_sock, carry);
    CHECK(r1.find("Connection: close") == std::string::npos);
    client_sock.write_all("GET /b HTTP/1.1\r\nHost: x\r\n\r\n");
    const std::string r2 = read_one_response(client_sock, carry);
    CHECK(r2.find("Connection: close\r\n") != std::string::npos);
    worker.join();
    CHECK_EQ(stats.requests, 2u);
  }

  // (12) HEAD on GET route -> 200 OK with Content-Length matching GET body and zero body bytes.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    std::thread worker([&]() {
      (void)hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("HEAD /a HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    const std::string raw = read_until_eof(client_sock);
    worker.join();
    CHECK(raw.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK(raw.find("Content-Length: 6\r\n") != std::string::npos);
    CHECK(raw.ends_with("\r\n\r\n"));
  }
}

TEST_CASE("connection_timeouts_parse_error_and_expect_100_continue") {
  const auto router = make_test_router();
  hs::server::ServerConfig cfg;
  cfg.keep_alive_timeout = std::chrono::milliseconds{120};
  cfg.header_timeout = std::chrono::milliseconds{150};

  // (7) Idle keep-alive timeout -> silent close (no 408), timed_out=true.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    std::string carry;
    client_sock.write_all("GET /a HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(read_one_response(client_sock, carry).ends_with("resp-a"));

    // Wait for silent close.
    const std::string tail = read_until_eof(client_sock, 1500);
    worker.join();
    CHECK(tail.empty());
    CHECK_EQ(stats.requests, 1u);
    CHECK(stats.timed_out);
  }

  // (8) First-request idle timeout (0 bytes) -> silent close (no 408).
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    const std::string raw = read_until_eof(client_sock, 1500);
    worker.join();
    CHECK(raw.empty());
    CHECK_EQ(stats.requests, 0u);
    CHECK(stats.timed_out);
  }

  // (9) Slowloris partial header timeout -> 408 + Connection: close, timed_out=true.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("GET /a HTTP/1.1\r\nHost: ");
    const std::string raw = read_until_eof(client_sock, 1500);
    worker.join();
    CHECK(raw.starts_with("HTTP/1.1 408 Request Timeout\r\n"));
    CHECK(raw.find("Connection: close\r\n") != std::string::npos);
    CHECK(stats.timed_out);
  }

  // (10) Parse error -> 400 + Connection: close, parse_error=true.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("GET /a HTTP/1.1\r\n\r\n");
    const std::string raw = read_until_eof(client_sock, 1500);
    worker.join();
    CHECK(raw.starts_with("HTTP/1.1 400 Bad Request\r\n"));
    CHECK(raw.find("Connection: close\r\n") != std::string::npos);
    CHECK(stats.parse_error);
  }

  // (11) Expect: 100-continue -> interim 100 Continue once before body, then 200 OK.
  {
    hs::server::ServerConfig long_cfg = cfg;
    long_cfg.header_timeout = std::chrono::milliseconds{2000};
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    std::thread worker([&]() {
      (void)hs::server::serve_connection(server_sock, router, long_cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all(
        "POST /echo HTTP/1.1\r\nHost: x\r\nExpect: 100-continue\r\nContent-Length: 10\r\n"
        "Connection: close\r\n\r\n");
    std::string carry;
    const std::string interim = read_one_response(client_sock, carry, false);
    CHECK_EQ(interim, std::string{"HTTP/1.1 100 Continue\r\n\r\n"});

    // Send body across two chunks; must not receive a second 100 Continue.
    client_sock.write_all("hello");
    std::this_thread::sleep_for(std::chrono::milliseconds{15});
    client_sock.write_all("world");

    const std::string rest = carry + read_until_eof(client_sock, 2000);
    worker.join();
    CHECK(rest.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK(rest.find("100 Continue") == std::string::npos);
    CHECK(rest.ends_with("helloworld"));
  }
}

TEST_CASE("connection_stopping_idle_inflight_and_abrupt_disconnect") {
  const auto router = make_test_router();
  hs::server::ServerConfig cfg;
  cfg.keep_alive_timeout = std::chrono::milliseconds{5000};
  cfg.header_timeout = std::chrono::milliseconds{5000};

  // (13) Stopping flipped concurrently while idle -> returns promptly (< 500 ms) with silent close.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    std::string carry;
    client_sock.write_all("GET /a HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK(read_one_response(client_sock, carry).ends_with("resp-a"));

    const auto t0 = std::chrono::steady_clock::now();
    stopping.store(true, std::memory_order_release);
    worker.join();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(elapsed.count() < 500);
    CHECK(!stats.timed_out);
    CHECK_EQ(stats.requests, 1u);
    CHECK(read_until_eof(client_sock, 500).empty());
  }

  // (14) Stopping flipped while partial request is in flight -> completes with Connection: close.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("GET /a HTTP/1.1\r\n");
    std::this_thread::sleep_for(std::chrono::milliseconds{30});
    stopping.store(true, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds{30});
    client_sock.write_all("Host: x\r\n\r\n");

    const std::string raw = read_until_eof(client_sock, 2000);
    worker.join();
    CHECK(raw.starts_with("HTTP/1.1 200 OK\r\n"));
    CHECK(raw.find("Connection: close\r\n") != std::string::npos);
    CHECK(raw.ends_with("resp-a"));
    CHECK_EQ(stats.requests, 1u);
  }

  // (15) Abrupt peer disconnect mid-request returns cleanly without throwing.
  {
    auto [server_sock, client_sock] = hs::net::Socket::make_pair();
    std::atomic<bool> stopping{false};
    hs::server::ConnectionStats stats{};
    std::thread worker([&]() {
      stats = hs::server::serve_connection(server_sock, router, cfg, stopping);
      server_sock.close();
    });

    client_sock.write_all("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\npart");
    client_sock.close();
    worker.join();
    CHECK(stats.peer_closed);
  }
}
