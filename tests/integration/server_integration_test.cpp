#include "hs/http/headers.hpp"
#include "hs/http/request.hpp"
#include "hs/http/response.hpp"
#include "hs/http/router.hpp"
#include "hs/net/socket.hpp"
#include "hs/net/tcp_listener.hpp"
#include "hs/server/config.hpp"
#include "hs/server/server.hpp"
#include "hs/util/logger.hpp"
#include "test_harness.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct ServerFixture {
  hs::server::HttpServer server;
  std::thread runner;
  bool running = false;

  ServerFixture(hs::server::ServerConfig cfg, hs::http::Router router)
      : server(std::move(cfg), std::move(router)) {
    server.start();
    running = true;
    runner = std::thread([this]() { server.run(); });
  }

  ~ServerFixture() {
    stop_and_join();
  }

  void stop_and_join() {
    if (running) {
      server.stop();
      if (runner.joinable()) {
        runner.join();
      }
      running = false;
    }
  }

  std::uint16_t port() const noexcept {
    return server.port();
  }
};

struct ParsedResponse {
  int status = 0;
  hs::http::Headers headers;
  std::string body;
};

struct RawHttpClient {
  hs::net::Socket sock;
  std::string carry;

  explicit RawHttpClient(std::uint16_t port)
      : sock(hs::net::connect_tcp("127.0.0.1", port, std::chrono::milliseconds{3000})) {}

  void send(std::string_view data) {
    sock.write_all(data);
  }

  ParsedResponse read_response(bool expect_body = true, int timeout_ms = 5000) {
    char buf[4096];
    std::size_t sep = std::string::npos;
    while (true) {
      sep = carry.find("\r\n\r\n");
      if (sep != std::string::npos) {
        break;
      }
      REQUIRE(sock.wait_readable(std::chrono::milliseconds{timeout_ms}));
      const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
      REQUIRE(n > 0u);
      carry.append(buf, n);
    }

    const std::string header_block = carry.substr(0, sep);
    carry.erase(0, sep + 4);

    ParsedResponse resp;
    const std::size_t first_eol = header_block.find("\r\n");
    const std::string_view status_line =
        (first_eol == std::string::npos) ? std::string_view{header_block}
                                         : std::string_view{header_block}.substr(0, first_eol);
    const std::size_t sp1 = status_line.find(' ');
    REQUIRE(sp1 != std::string_view::npos);
    const std::size_t sp2 = status_line.find(' ', sp1 + 1);
    const std::string_view code_sv =
        (sp2 == std::string_view::npos) ? status_line.substr(sp1 + 1)
                                        : status_line.substr(sp1 + 1, sp2 - sp1 - 1);
    resp.status = std::stoi(std::string(code_sv));

    if (first_eol != std::string::npos) {
      std::size_t pos = first_eol + 2;
      while (pos < header_block.size()) {
        const std::size_t eol = header_block.find("\r\n", pos);
        const std::string_view line =
            (eol == std::string::npos) ? std::string_view{header_block}.substr(pos)
                                       : std::string_view{header_block}.substr(pos, eol - pos);
        const std::size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
          std::string_view name = line.substr(0, colon);
          std::string_view val = line.substr(colon + 1);
          while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) {
            val.remove_prefix(1);
          }
          resp.headers.add(std::string(name), std::string(val));
        }
        if (eol == std::string::npos) {
          break;
        }
        pos = eol + 2;
      }
    }

    const bool has_body = expect_body && !(resp.status >= 100 && resp.status < 200) &&
                          resp.status != 204 && resp.status != 304;
    if (has_body) {
      std::size_t content_len = 0;
      if (const auto cl = resp.headers.get("Content-Length"); cl.has_value()) {
        content_len = static_cast<std::size_t>(std::stoul(std::string(*cl)));
      }
      while (carry.size() < content_len) {
        REQUIRE(sock.wait_readable(std::chrono::milliseconds{timeout_ms}));
        const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
        REQUIRE(n > 0u);
        carry.append(buf, n);
      }
      resp.body = carry.substr(0, content_len);
      carry.erase(0, content_len);
    }

    return resp;
  }

  bool wait_eof(int timeout_ms = 2000) {
    if (!carry.empty()) {
      return false;
    }
    if (!sock.wait_readable(std::chrono::milliseconds{timeout_ms})) {
      return false;
    }
    char buf[64];
    return sock.read_some(std::span<char>(buf, sizeof(buf))) == 0u;
  }
};

hs::http::Router make_standard_router() {
  hs::http::Router router;
  router.add(hs::http::Method::Get, "/", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "root-body");
  });
  router.add(hs::http::Method::Get, "/users/:id", [](const hs::http::HttpRequest& req) {
    return hs::http::HttpResponse::text(200, "user:" + req.path_params.at("id"));
  });
  router.add(hs::http::Method::Get, "/item/:n", [](const hs::http::HttpRequest& req) {
    return hs::http::HttpResponse::text(200, req.path_params.at("n"));
  });
  router.add(hs::http::Method::Post, "/echo", [](const hs::http::HttpRequest& req) {
    return hs::http::HttpResponse::text(200, req.body);
  });
  router.add(hs::http::Method::Get, "/boom",
             [](const hs::http::HttpRequest&) -> hs::http::HttpResponse {
               throw std::runtime_error("intentional handler throw");
             });
  return router;
}

hs::server::ServerConfig make_base_config() {
  hs::server::ServerConfig cfg;
  cfg.host = "127.0.0.1";
  cfg.port = 0;
  cfg.threads = 4;
  cfg.max_queue = 64;
  cfg.keep_alive_timeout = std::chrono::milliseconds{2000};
  cfg.header_timeout = std::chrono::milliseconds{2000};
  cfg.shutdown_grace = std::chrono::milliseconds{1000};
  return cfg;
}

}  // namespace

TEST_CASE("keep_alive_multiple_requests_and_params_and_head") {
  ServerFixture fx(make_base_config(), make_standard_router());
  RawHttpClient c(fx.port());

  c.send("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  const auto r1 = c.read_response();
  CHECK_EQ(r1.status, 200);
  CHECK_EQ(r1.body, std::string{"root-body"});

  c.send("GET /users/42 HTTP/1.1\r\nHost: localhost\r\n\r\n");
  const auto r2 = c.read_response();
  CHECK_EQ(r2.status, 200);
  CHECK_EQ(r2.body, std::string{"user:42"});

  c.send("HEAD / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  const auto r3 = c.read_response(/*expect_body=*/false);
  CHECK_EQ(r3.status, 200);
  CHECK_EQ(r3.headers.get("Content-Length").value_or(""), std::string_view{"9"});
  CHECK(r3.body.empty());
  CHECK(c.carry.empty());
}

TEST_CASE("http10_close_default_and_explicit_keep_alive") {
  ServerFixture fx(make_base_config(), make_standard_router());

  // HTTP/1.0 default closes.
  {
    RawHttpClient c(fx.port());
    c.send("GET / HTTP/1.0\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 200);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }

  // HTTP/1.0 with Connection: keep-alive persists for 2nd request.
  {
    RawHttpClient c(fx.port());
    c.send("GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
    const auto r1 = c.read_response();
    CHECK_EQ(r1.status, 200);
    CHECK(r1.headers.has_token("Connection", "keep-alive"));

    c.send("GET /users/7 HTTP/1.0\r\n\r\n");
    const auto r2 = c.read_response();
    CHECK_EQ(r2.status, 200);
    CHECK_EQ(r2.body, std::string{"user:7"});
    CHECK(r2.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }
}

TEST_CASE("http11_connection_close") {
  ServerFixture fx(make_base_config(), make_standard_router());
  RawHttpClient c(fx.port());
  c.send("GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
  const auto r = c.read_response();
  CHECK_EQ(r.status, 200);
  CHECK(r.headers.has_token("Connection", "close"));
  CHECK(c.wait_eof());
}

TEST_CASE("pipelining_in_order") {
  ServerFixture fx(make_base_config(), make_standard_router());
  RawHttpClient c(fx.port());
  c.send("GET /item/1 HTTP/1.1\r\nHost: localhost\r\n\r\n"
         "GET /item/2 HTTP/1.1\r\nHost: localhost\r\n\r\n"
         "GET /item/3 HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
  CHECK_EQ(c.read_response().body, std::string{"1"});
  CHECK_EQ(c.read_response().body, std::string{"2"});
  CHECK_EQ(c.read_response().body, std::string{"3"});
  CHECK(c.wait_eof());
}

TEST_CASE("error_statuses_400_404_405_413_431_505") {
  auto cfg = make_base_config();
  cfg.limits.max_body = 64;
  cfg.limits.max_header_bytes = 512;
  cfg.limits.max_headers = 16;

  // Silence expected 500 handler error log during test.
  struct LogRestore {
    ~LogRestore() { hs::util::Logger::instance().set_sink(nullptr); }
  } restore;
  hs::util::Logger::instance().set_sink([](std::string_view) {});

  ServerFixture fx(cfg, make_standard_router());

  // 400 missing Host -> closed.
  {
    RawHttpClient c(fx.port());
    c.send("GET / HTTP/1.1\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 400);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }

  // 400 CL+TE smuggling -> closed.
  {
    RawHttpClient c(fx.port());
    c.send("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n"
           "Transfer-Encoding: chunked\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 400);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }

  // 404 reusable connection, 405 with Allow, and 500 handler exception leaving server healthy.
  {
    RawHttpClient c(fx.port());
    c.send("GET /does-not-exist HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK_EQ(c.read_response().status, 404);

    c.send("DELETE / HTTP/1.1\r\nHost: x\r\n\r\n");
    const auto r405 = c.read_response();
    CHECK_EQ(r405.status, 405);
    const auto allow = r405.headers.get("Allow").value_or("");
    CHECK(allow.find("GET") != std::string_view::npos);
    CHECK(allow.find("HEAD") != std::string_view::npos);

    c.send("GET /boom HTTP/1.1\r\nHost: x\r\n\r\n");
    CHECK_EQ(c.read_response().status, 500);

    c.send("GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
    CHECK_EQ(c.read_response().status, 200);
  }

  // 413 body > 64 bytes -> closed.
  {
    RawHttpClient c(fx.port());
    c.send("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 128\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 413);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }

  // 431 oversized header block > 512 bytes -> closed.
  {
    RawHttpClient c(fx.port());
    c.send("GET / HTTP/1.1\r\nHost: x\r\nX-Big: " + std::string(600, 'a') + "\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 431);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }

  // 505 unsupported HTTP/2.0 -> closed.
  {
    RawHttpClient c(fx.port());
    c.send("GET / HTTP/2.0\r\nHost: x\r\n\r\n");
    const auto r = c.read_response();
    CHECK_EQ(r.status, 505);
    CHECK(r.headers.has_token("Connection", "close"));
    CHECK(c.wait_eof());
  }
}

TEST_CASE("chunked_post_body") {
  ServerFixture fx(make_base_config(), make_standard_router());
  RawHttpClient c(fx.port());
  c.send("POST /echo HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n"
         "Connection: close\r\n\r\n"
         "5\r\nhello\r\n"
         "1\r\n \r\n"
         "b\r\nchunked-end\r\n"
         "0\r\nX-Trailer: ignore-me\r\n\r\n");
  const auto r = c.read_response();
  CHECK_EQ(r.status, 200);
  CHECK_EQ(r.body, std::string{"hello chunked-end"});
}

TEST_CASE("expect_100_continue") {
  ServerFixture fx(make_base_config(), make_standard_router());
  RawHttpClient c(fx.port());
  c.send("POST /echo HTTP/1.1\r\nHost: localhost\r\nExpect: 100-continue\r\n"
         "Content-Length: 11\r\nConnection: close\r\n\r\n");
  const auto interim = c.read_response(/*expect_body=*/false);
  CHECK_EQ(interim.status, 100);

  c.send("hello world");
  const auto final_resp = c.read_response();
  CHECK_EQ(final_resp.status, 200);
  CHECK_EQ(final_resp.body, std::string{"hello world"});
}

TEST_CASE("idle_timeout_silent_close") {
  auto cfg = make_base_config();
  cfg.keep_alive_timeout = std::chrono::milliseconds{150};
  ServerFixture fx(cfg, make_standard_router());

  RawHttpClient c(fx.port());
  c.send("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  CHECK_EQ(c.read_response().status, 200);

  const auto t0 = std::chrono::steady_clock::now();
  CHECK(c.wait_eof(1500));
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - t0);
  CHECK(elapsed.count() < 1500);
  CHECK(c.carry.empty());
}

TEST_CASE("max_requests_per_connection_close") {
  auto cfg = make_base_config();
  cfg.max_requests_per_connection = 3;
  ServerFixture fx(cfg, make_standard_router());

  RawHttpClient c(fx.port());
  c.send("GET /item/1 HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto r1 = c.read_response();
  CHECK_EQ(r1.status, 200);
  CHECK(!r1.headers.has_token("Connection", "close"));

  c.send("GET /item/2 HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto r2 = c.read_response();
  CHECK_EQ(r2.status, 200);
  CHECK(!r2.headers.has_token("Connection", "close"));

  c.send("GET /item/3 HTTP/1.1\r\nHost: x\r\n\r\n");
  const auto r3 = c.read_response();
  CHECK_EQ(r3.status, 200);
  CHECK(r3.headers.has_token("Connection", "close"));
  CHECK(c.wait_eof());
}

TEST_CASE("concurrent_64_clients") {
  auto cfg = make_base_config();
  cfg.threads = 8;
  cfg.max_queue = 256;
  ServerFixture fx(cfg, make_standard_router());

  constexpr int kClients = 64;
  std::atomic<int> failures{0};
  std::vector<std::thread> clients;
  clients.reserve(kClients);

  for (int i = 0; i < kClients; ++i) {
    clients.emplace_back([&, i]() {
      try {
        RawHttpClient c(fx.port());
        c.send("GET /users/" + std::to_string(i) + " HTTP/1.1\r\nHost: x\r\n\r\n");
        const auto r1 = c.read_response();
        if (r1.status != 200 || r1.body != "user:" + std::to_string(i)) {
          failures.fetch_add(1, std::memory_order_relaxed);
          return;
        }
        const std::string payload = "payload-" + std::to_string(i);
        c.send("POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: " +
               std::to_string(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
        const auto r2 = c.read_response();
        if (r2.status != 200 || r2.body != payload) {
          failures.fetch_add(1, std::memory_order_relaxed);
        }
      } catch (...) {
        failures.fetch_add(1, std::memory_order_relaxed);
      }
    });
  }

  for (auto& t : clients) {
    t.join();
  }
  CHECK_EQ(failures.load(), 0);
}

TEST_CASE("saturation_503_backpressure") {
  std::promise<void> in_slow;
  std::promise<void> release_slow;
  auto release_fut = release_slow.get_future().share();

  hs::http::Router router;
  router.add(hs::http::Method::Get, "/slow", [&](const hs::http::HttpRequest&) {
    in_slow.set_value();
    release_fut.wait();
    return hs::http::HttpResponse::text(200, "slow-done");
  });
  router.add(hs::http::Method::Get, "/fast", [](const hs::http::HttpRequest&) {
    return hs::http::HttpResponse::text(200, "fast-done");
  });

  auto cfg = make_base_config();
  cfg.threads = 1;
  cfg.max_queue = 1;
  ServerFixture fx(cfg, std::move(router));

  RawHttpClient c1(fx.port());
  c1.send("GET /slow HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
  in_slow.get_future().wait();

  RawHttpClient c2(fx.port());
  c2.send("GET /fast HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
  while (fx.server.active_connections() < 2u && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  REQUIRE(fx.server.active_connections() == 2u);

  RawHttpClient c3(fx.port());
  const auto r3 = c3.read_response();
  CHECK_EQ(r3.status, 503);
  CHECK(r3.headers.has_token("Connection", "close"));
  CHECK_EQ(r3.headers.get("Retry-After").value_or(""), std::string_view{"1"});
  CHECK(c3.wait_eof());

  release_slow.set_value();
  const auto r1 = c1.read_response();
  const auto r2 = c2.read_response();
  CHECK_EQ(r1.status, 200);
  CHECK_EQ(r1.body, std::string{"slow-done"});
  CHECK_EQ(r2.status, 200);
  CHECK_EQ(r2.body, std::string{"fast-done"});
}

TEST_CASE("stop_while_clients_connected") {
  auto cfg = make_base_config();
  cfg.threads = 4;
  cfg.max_queue = 16;
  cfg.keep_alive_timeout = std::chrono::milliseconds{10000};
  cfg.header_timeout = std::chrono::milliseconds{10000};
  cfg.shutdown_grace = std::chrono::milliseconds{200};

  ServerFixture fx(cfg, make_standard_router());

  // 2 idle keep-alive clients.
  RawHttpClient idle1(fx.port());
  idle1.send("GET / HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK_EQ(idle1.read_response().status, 200);

  RawHttpClient idle2(fx.port());
  idle2.send("GET / HTTP/1.1\r\nHost: x\r\n\r\n");
  CHECK_EQ(idle2.read_response().status, 200);

  // 1 stalled partial-header client.
  RawHttpClient stalled(fx.port());
  stalled.send("GET / HTTP/1.1\r\nHost: ");

  const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
  while (fx.server.active_connections() < 3u && std::chrono::steady_clock::now() < wait_deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  REQUIRE(fx.server.active_connections() == 3u);

  const auto t0 = std::chrono::steady_clock::now();
  fx.stop_and_join();
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - t0);
  CHECK(elapsed.count() < 2000);
  CHECK_EQ(fx.server.active_connections(), 0u);
}
