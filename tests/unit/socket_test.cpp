#include "hs/net/socket.hpp"
#include "test_harness.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {

volatile sig_atomic_t g_sigusr1_hits = 0;

void sigusr1_handler(int) {
  g_sigusr1_hits = g_sigusr1_hits + 1;
}

struct Sigusr1Guard {
  struct sigaction old_action {};
  bool installed = false;

  Sigusr1Guard() {
    g_sigusr1_hits = 0;
    struct sigaction sa {};
    sa.sa_handler = &sigusr1_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // Explicitly no SA_RESTART so poll() returns EINTR.
    if (::sigaction(SIGUSR1, &sa, &old_action) == 0) {
      installed = true;
    }
  }

  ~Sigusr1Guard() {
    if (installed) {
      (void)::sigaction(SIGUSR1, &old_action, nullptr);
    }
  }
};

}  // namespace

TEST_CASE("socket_raii_move_release_close") {
  hs::net::Socket empty;
  CHECK(!empty.valid());
  CHECK_EQ(empty.fd(), -1);
  empty.close();
  empty.close();

  hs::net::Socket neg(-42);
  CHECK(!neg.valid());
  CHECK_EQ(neg.fd(), -1);

  auto [a, b] = hs::net::Socket::make_pair();
  REQUIRE(a.valid());
  REQUIRE(b.valid());
  const int orig_a_fd = a.fd();

  // Verify FD_CLOEXEC is set on both descriptors.
  const int flags_a = ::fcntl(a.fd(), F_GETFD);
  const int flags_b = ::fcntl(b.fd(), F_GETFD);
  CHECK((flags_a & FD_CLOEXEC) != 0);
  CHECK((flags_b & FD_CLOEXEC) != 0);

  // Move constructor transfers ownership.
  hs::net::Socket a_moved(std::move(a));
  CHECK(!a.valid());
  CHECK_EQ(a.fd(), -1);
  CHECK_EQ(a_moved.fd(), orig_a_fd);

  // Self-move assignment must not close the owned fd.
  hs::net::Socket* self_ptr = &a_moved;
  *self_ptr = std::move(a_moved);
  CHECK(a_moved.valid());
  CHECK_EQ(a_moved.fd(), orig_a_fd);

  // Move assignment over an already-open socket closes the overwritten fd.
  auto [c, d] = hs::net::Socket::make_pair();
  const int overwritten_fd = c.fd();
  c = std::move(a_moved);
  CHECK(!a_moved.valid());
  CHECK_EQ(c.fd(), orig_a_fd);
  CHECK_EQ(::fcntl(overwritten_fd, F_GETFD), -1);
  CHECK_EQ(errno, EBADF);

  // release() detaches without closing.
  const int released = c.release();
  CHECK(!c.valid());
  CHECK_EQ(released, orig_a_fd);
  CHECK(::fcntl(released, F_GETFD) >= 0);
  CHECK_EQ(::close(released), 0);

  // Double close() is idempotent.
  b.close();
  CHECK(!b.valid());
  b.close();
  CHECK(!b.valid());
  d.close();
}

TEST_CASE("socket_small_and_large_io") {
  auto [a, b] = hs::net::Socket::make_pair();

  // Empty write_all / read_some on valid sockets are no-ops.
  a.write_all("");
  CHECK_EQ(b.read_some(std::span<char>{}), 0u);

  const std::string small_msg = "hello socket";
  a.write_all(small_msg);
  char buf[64]{};
  const std::size_t got = b.read_some(std::span<char>(buf, sizeof(buf)));
  CHECK_EQ(std::string(buf, got), small_msg);

  // Large (> 256 KiB) payload sent concurrently to force partial writes & reads.
  std::string payload(320 * 1024, '\0');
  for (std::size_t i = 0; i < payload.size(); ++i) {
    payload[i] = static_cast<char>('A' + (i % 26));
  }

  std::thread writer([&]() {
    a.write_all(payload);
    a.shutdown_write();
  });

  std::string received;
  received.reserve(payload.size());
  char chunk[4096];
  while (true) {
    const std::size_t n = b.read_some(std::span<char>(chunk, sizeof(chunk)));
    if (n == 0) {
      break;
    }
    received.append(chunk, n);
  }
  writer.join();

  CHECK_EQ(received.size(), payload.size());
  CHECK(received == payload);
}

TEST_CASE("socket_wait_readable_and_shutdown") {
  auto [a, b] = hs::net::Socket::make_pair();

  // Negative timeout clamps to 0 ms (non-blocking poll).
  CHECK(!a.wait_readable(std::chrono::milliseconds{-50}));
  CHECK(!a.wait_readable(std::chrono::milliseconds{20}));

  b.write_all("x");
  CHECK(a.wait_readable(std::chrono::milliseconds{100}));
  char ch = 0;
  CHECK_EQ(a.read_some(std::span<char>(&ch, 1)), 1u);
  CHECK_EQ(ch, 'x');

  // shutdown_write makes peer readable with EOF (0).
  b.shutdown_write();
  CHECK(a.wait_readable(std::chrono::milliseconds{100}));
  CHECK_EQ(a.read_some(std::span<char>(&ch, 1)), 0u);
}

TEST_CASE("socket_closed_peer_sigpipe_and_invalid_fd") {
  auto [a, b] = hs::net::Socket::make_pair();
  b.close();

  // Must throw std::system_error (EPIPE/ECONNRESET) and never terminate via SIGPIPE.
  bool threw_sys = false;
  try {
    a.write_all("data to closed peer");
  } catch (const std::system_error& err) {
    threw_sys = true;
    const int code = err.code().value();
    CHECK(code == EPIPE || code == ECONNRESET);
  }
  CHECK(threw_sys);

  // Operations on invalid/closed Socket throw EBADF.
  hs::net::Socket invalid;
  auto check_ebadf = [](auto&& fn) {
    bool ok = false;
    try {
      fn();
    } catch (const std::system_error& err) {
      ok = (err.code().value() == EBADF);
    }
    CHECK(ok);
  };
  char byte = 0;
  check_ebadf([&]() { (void)invalid.wait_readable(std::chrono::milliseconds{0}); });
  check_ebadf([&]() { (void)invalid.read_some(std::span<char>(&byte, 1)); });
  check_ebadf([&]() { (void)invalid.read_some(std::span<char>{}); });
  check_ebadf([&]() { invalid.write_all(""); });
  check_ebadf([&]() { invalid.write_all("hi"); });
}

TEST_CASE("socket_wait_readable_retries_eintr") {
  Sigusr1Guard sig_guard;
  REQUIRE(sig_guard.installed);

  auto [a, b] = hs::net::Socket::make_pair();
  const pthread_t main_tid = ::pthread_self();

  // Case 1: EINTR followed by remaining timeout expiring cleanly.
  std::thread kicker1([main_tid]() {
    std::this_thread::sleep_for(std::chrono::milliseconds{25});
    (void)::pthread_kill(main_tid, SIGUSR1);
  });
  const auto t0 = std::chrono::steady_clock::now();
  const bool ready1 = a.wait_readable(std::chrono::milliseconds{100});
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - t0);
  kicker1.join();
  CHECK(!ready1);
  CHECK(g_sigusr1_hits >= 1);
  CHECK(elapsed.count() >= 75);

  // Case 2: EINTR followed by data arriving before deadline.
  const sig_atomic_t hits_before = g_sigusr1_hits;
  std::thread kicker2([main_tid, &b]() {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    (void)::pthread_kill(main_tid, SIGUSR1);
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    b.write_all("ok");
  });
  const bool ready2 = a.wait_readable(std::chrono::milliseconds{500});
  kicker2.join();
  CHECK(ready2);
  CHECK(g_sigusr1_hits > hits_before);
  char buf[8]{};
  CHECK_EQ(a.read_some(std::span<char>(buf, sizeof(buf))), 2u);
  CHECK_EQ(std::string(buf, 2), std::string{"ok"});
}
