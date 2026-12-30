#include "hs/core/thread_pool.hpp"
#include "hs/http/parser.hpp"
#include "hs/http/response.hpp"
#include "hs/net/socket.hpp"
#include "hs/net/tcp_listener.hpp"
#include "test_harness.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

void handle_one_request(hs::net::Socket& sock) {
  hs::http::RequestParser parser;
  char buf[4096];
  hs::http::ParseState state = hs::http::ParseState::Incomplete;

  while (state == hs::http::ParseState::Incomplete) {
    if (!sock.wait_readable(std::chrono::milliseconds{2000})) {
      return;
    }
    const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
    if (n == 0) {
      return;
    }
    std::size_t consumed = 0;
    state = parser.feed(std::string_view{buf, n}, consumed);
  }

  hs::http::HttpResponse resp;
  if (state == hs::http::ParseState::Complete) {
    const auto req = parser.take_request();
    resp = hs::http::HttpResponse::text(200, "skeleton:" + req.path + "\n");
  } else {
    resp = hs::http::HttpResponse::error(parser.error_status());
  }
  resp.headers.set("Connection", "close");
  sock.write_all(resp.serialize(true));
  sock.shutdown_write();
}

std::string read_all_response(hs::net::Socket& sock) {
  std::string out;
  char buf[4096];
  while (sock.wait_readable(std::chrono::milliseconds{3000})) {
    const std::size_t n = sock.read_some(std::span<char>(buf, sizeof(buf)));
    if (n == 0) {
      break;
    }
    out.append(buf, n);
  }
  return out;
}

}  // namespace

TEST_CASE("walking_skeleton_real_tcp_get") {
  auto listener = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto port = listener.port();
  hs::core::ThreadPool pool(2, 16);

  std::thread acceptor([&]() {
    auto client = listener.accept(std::chrono::milliseconds{3000});
    REQUIRE(client.has_value());
    auto sp = std::make_shared<hs::net::Socket>(std::move(*client));
    REQUIRE(pool.try_submit([sp]() { handle_one_request(*sp); }));
  });

  auto conn = hs::net::connect_tcp("127.0.0.1", port);
  conn.write_all("GET /hello HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
  const std::string raw = read_all_response(conn);

  acceptor.join();
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  CHECK(raw.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(raw.find("Date: ") != std::string::npos);
  CHECK(raw.find("Server: hs/") != std::string::npos);
  CHECK(raw.find("Content-Length: 16\r\n") != std::string::npos);
  const auto sep = raw.find("\r\n\r\n");
  REQUIRE(sep != std::string::npos);
  CHECK_EQ(raw.substr(sep + 4), std::string{"skeleton:/hello\n"});
}

TEST_CASE("walking_skeleton_bad_request_400") {
  auto listener = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto port = listener.port();
  hs::core::ThreadPool pool(2, 16);

  std::thread acceptor([&]() {
    auto client = listener.accept(std::chrono::milliseconds{3000});
    REQUIRE(client.has_value());
    auto sp = std::make_shared<hs::net::Socket>(std::move(*client));
    REQUIRE(pool.try_submit([sp]() { handle_one_request(*sp); }));
  });

  auto conn = hs::net::connect_tcp("127.0.0.1", port);
  // Missing Host header in HTTP/1.1 -> 400 Bad Request.
  conn.write_all("GET /bad HTTP/1.1\r\n\r\n");
  const std::string raw = read_all_response(conn);

  acceptor.join();
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  CHECK(raw.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK(raw.find("Connection: close\r\n") != std::string::npos);
}

TEST_CASE("walking_skeleton_concurrent_clients") {
  auto listener = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto port = listener.port();
  hs::core::ThreadPool pool(4, 16);

  constexpr int kClients = 4;
  std::thread acceptor([&]() {
    for (int i = 0; i < kClients; ++i) {
      auto client = listener.accept(std::chrono::milliseconds{3000});
      REQUIRE(client.has_value());
      auto sp = std::make_shared<hs::net::Socket>(std::move(*client));
      REQUIRE(pool.try_submit([sp]() { handle_one_request(*sp); }));
    }
  });

  std::vector<std::thread> clients;
  std::vector<std::string> responses(kClients);
  clients.reserve(kClients);
  for (int i = 0; i < kClients; ++i) {
    clients.emplace_back([&, i]() {
      auto conn = hs::net::connect_tcp("127.0.0.1", port);
      conn.write_all("GET /c" + std::to_string(i) +
                     " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
      responses[static_cast<std::size_t>(i)] = read_all_response(conn);
    });
  }

  for (auto& c : clients) {
    c.join();
  }
  acceptor.join();
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  for (int i = 0; i < kClients; ++i) {
    const std::string& raw = responses[static_cast<std::size_t>(i)];
    CHECK(raw.starts_with("HTTP/1.1 200 OK\r\n"));
    const auto sep = raw.find("\r\n\r\n");
    REQUIRE(sep != std::string::npos);
    CHECK_EQ(raw.substr(sep + 4), "skeleton:/c" + std::to_string(i) + "\n");
  }
}
