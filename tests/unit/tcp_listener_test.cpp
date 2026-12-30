#include "hs/net/tcp_listener.hpp"
#include "test_harness.hpp"

#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <span>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <utility>

TEST_CASE("tcp_listener_bind_ephemeral_and_localhost") {
  auto l1 = hs::net::TcpListener::bind("127.0.0.1", 0);
  CHECK(l1.port() > 0);
  CHECK(l1.fd() >= 0);
  CHECK((::fcntl(l1.fd(), F_GETFD) & FD_CLOEXEC) != 0);

  auto l2 = hs::net::TcpListener::bind("localhost", 0);
  CHECK(l2.port() > 0);
  CHECK(l2.fd() >= 0);
  CHECK((::fcntl(l2.fd(), F_GETFD) & FD_CLOEXEC) != 0);
}

TEST_CASE("tcp_listener_invalid_args_and_eaddrinuse") {
  CHECK_THROWS_AS(hs::net::TcpListener::bind("", 0), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::TcpListener::bind("not-an-ip", 0), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::TcpListener::bind("::1", 0), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::TcpListener::bind("999.0.0.1", 0), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::TcpListener::bind("127.0.0.1", 0, 0), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::TcpListener::bind("127.0.0.1", 0, -5), std::invalid_argument);
  CHECK_THROWS_AS(hs::net::connect_tcp("not-an-ip", 80), std::invalid_argument);

  auto l1 = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto bound_port = l1.port();
  bool got_eaddrinuse = false;
  try {
    (void)hs::net::TcpListener::bind("127.0.0.1", bound_port);
  } catch (const std::system_error& err) {
    got_eaddrinuse = (err.code().value() == EADDRINUSE);
  }
  CHECK(got_eaddrinuse);
}

TEST_CASE("tcp_listener_accept_timeout_and_roundtrip") {
  auto listener = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto bound_port = listener.port();

  // No pending client: accept returns nullopt promptly.
  const auto empty = listener.accept(std::chrono::milliseconds{30});
  CHECK(!empty.has_value());

  std::thread client_thread([bound_port]() {
    auto client = hs::net::connect_tcp("127.0.0.1", bound_port);
    CHECK((::fcntl(client.fd(), F_GETFD) & FD_CLOEXEC) != 0);
    CHECK((::fcntl(client.fd(), F_GETFL) & O_NONBLOCK) == 0);
    client.write_all("hello-server");
    char buf[64]{};
    const auto n = client.read_some(std::span<char>(buf, sizeof(buf)));
    CHECK_EQ(std::string(buf, n), std::string{"hello-client"});
  });

  auto accepted = listener.accept(std::chrono::milliseconds{2000});
  REQUIRE(accepted.has_value());
  REQUIRE(accepted->valid());

  CHECK((::fcntl(accepted->fd(), F_GETFD) & FD_CLOEXEC) != 0);
  CHECK((::fcntl(accepted->fd(), F_GETFL) & O_NONBLOCK) == 0);
  int nodelay = 0;
  socklen_t len = sizeof(nodelay);
  CHECK_EQ(::getsockopt(accepted->fd(), IPPROTO_TCP, TCP_NODELAY, &nodelay, &len), 0);
  CHECK(nodelay != 0);

  char buf[64]{};
  const auto n = accepted->read_some(std::span<char>(buf, sizeof(buf)));
  CHECK_EQ(std::string(buf, n), std::string{"hello-server"});
  accepted->write_all("hello-client");

  client_thread.join();
}

TEST_CASE("tcp_listener_connect_refused_move_and_close") {
  auto listener = hs::net::TcpListener::bind("127.0.0.1", 0);
  const auto port = listener.port();
  const int orig_fd = listener.fd();

  hs::net::TcpListener moved(std::move(listener));
  CHECK_EQ(listener.fd(), -1);
  CHECK_EQ(listener.port(), 0);
  CHECK_EQ(moved.fd(), orig_fd);
  CHECK_EQ(moved.port(), port);

  hs::net::TcpListener assigned;
  assigned = std::move(moved);
  CHECK_EQ(moved.fd(), -1);
  CHECK_EQ(moved.port(), 0);
  CHECK_EQ(assigned.fd(), orig_fd);
  CHECK_EQ(assigned.port(), port);

  assigned.close();
  CHECK_EQ(assigned.fd(), -1);
  CHECK_EQ(assigned.port(), 0);
  assigned.close();

  bool got_ebadf = false;
  try {
    (void)assigned.accept(std::chrono::milliseconds{10});
  } catch (const std::system_error& err) {
    got_ebadf = (err.code().value() == EBADF);
  }
  CHECK(got_ebadf);

  bool got_refused = false;
  try {
    (void)hs::net::connect_tcp("127.0.0.1", port, std::chrono::milliseconds{1000});
  } catch (const std::system_error& err) {
    got_refused = (err.code().value() == ECONNREFUSED);
  }
  CHECK(got_refused);
}
