#include "hs/net/wakeup.hpp"
#include "test_harness.hpp"

#include <chrono>
#include <fcntl.h>
#include <poll.h>
#include <thread>

namespace {

int poll_readable(int fd, int timeout_ms) {
  pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLIN;
  pfd.revents = 0;
  const int rc = ::poll(&pfd, 1, timeout_ms);
  if (rc > 0 && (pfd.revents & POLLIN) != 0) {
    return 1;
  }
  return rc;
}

}  // namespace

TEST_CASE("wakeup_flags_and_initial_state") {
  hs::net::WakeupFd w;
  CHECK(w.fd() >= 0);
  CHECK((::fcntl(w.fd(), F_GETFD) & FD_CLOEXEC) != 0);
  CHECK((::fcntl(w.fd(), F_GETFL) & O_NONBLOCK) != 0);
  CHECK_EQ(poll_readable(w.fd(), 0), 0);

  // Draining an empty WakeupFd must return immediately without blocking.
  w.drain();
  CHECK_EQ(poll_readable(w.fd(), 0), 0);
}

TEST_CASE("wakeup_notify_coalesce_and_drain") {
  hs::net::WakeupFd w;
  w.notify();
  CHECK_EQ(poll_readable(w.fd(), 100), 1);

  w.notify();
  w.notify();
  w.notify();
  CHECK_EQ(poll_readable(w.fd(), 100), 1);

  w.drain();
  CHECK_EQ(poll_readable(w.fd(), 0), 0);
}

TEST_CASE("wakeup_cross_thread_poll") {
  hs::net::WakeupFd w;
  const auto start = std::chrono::steady_clock::now();

  std::thread notifier([&w]() {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    w.notify();
  });

  const int rc = poll_readable(w.fd(), 2000);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);
  notifier.join();

  CHECK_EQ(rc, 1);
  CHECK(elapsed.count() < 1500);
  w.drain();
  CHECK_EQ(poll_readable(w.fd(), 0), 0);
}
