#include "hs/net/socket.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <poll.h>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace hs::net {

Socket::Socket(int fd) noexcept : fd_(fd >= 0 ? fd : -1) {}

Socket::~Socket() {
  close();
}

Socket::Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

Socket& Socket::operator=(Socket&& other) noexcept {
  if (this != &other) {
    close();
    fd_ = std::exchange(other.fd_, -1);
  }
  return *this;
}

int Socket::fd() const noexcept {
  return fd_;
}

bool Socket::valid() const noexcept {
  return fd_ >= 0;
}

int Socket::release() noexcept {
  return std::exchange(fd_, -1);
}

void Socket::close() noexcept {
  if (fd_ >= 0) {
    const int old_fd = std::exchange(fd_, -1);
    // On Linux, close() always releases the fd even on EINTR; never retry.
    (void)::close(old_fd);
  }
}

bool Socket::wait_readable(std::chrono::milliseconds timeout) const {
  if (!valid()) {
    throw std::system_error(EBADF, std::generic_category(), "Socket::wait_readable: invalid fd");
  }

  using Clock = std::chrono::steady_clock;
  const auto clamped_timeout =
      timeout.count() < 0 ? std::chrono::milliseconds{0} : timeout;
  const auto deadline = Clock::now() + clamped_timeout;

  while (true) {
    int poll_ms = 0;
    if (clamped_timeout.count() > 0) {
      const auto now = Clock::now();
      if (now >= deadline) {
        return false;
      }
      const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
      auto rem_ms = rem.count();
      if (rem_ms == 0 && now < deadline) {
        rem_ms = 1;
      }
      poll_ms = static_cast<int>(
          std::min<long long>(rem_ms, static_cast<long long>(INT_MAX)));
    }

    pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    pfd.revents = 0;

    const int rc = ::poll(&pfd, 1, poll_ms);
    if (rc == 0) {
      return false;
    }
    if (rc > 0) {
      if ((pfd.revents & POLLNVAL) != 0) {
        throw std::system_error(EBADF, std::generic_category(),
                                "Socket::wait_readable: POLLNVAL");
      }
      return (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
    }

    if (errno == EINTR) {
      if (clamped_timeout.count() == 0) {
        return false;
      }
      continue;
    }
    throw std::system_error(errno, std::generic_category(), "poll");
  }
}

std::size_t Socket::read_some(std::span<char> buf) {
  if (!valid()) {
    throw std::system_error(EBADF, std::generic_category(), "Socket::read_some: invalid fd");
  }
  if (buf.empty()) {
    return 0;
  }

  while (true) {
    const ssize_t n = ::recv(fd_, buf.data(), buf.size(), 0);
    if (n > 0) {
      return static_cast<std::size_t>(n);
    }
    if (n == 0) {
      return 0;
    }
    if (errno == EINTR) {
      continue;
    }
    if (errno == ECONNRESET) {
      return 0;
    }
    throw std::system_error(errno, std::generic_category(), "recv");
  }
}

void Socket::write_all(std::string_view data) {
  if (!valid()) {
    throw std::system_error(EBADF, std::generic_category(), "Socket::write_all: invalid fd");
  }

  std::size_t offset = 0;
  while (offset < data.size()) {
    const ssize_t n =
        ::send(fd_, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
    if (n > 0) {
      offset += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      throw std::system_error(EPIPE, std::generic_category(), "send returned 0");
    }
    if (errno == EINTR) {
      continue;
    }
    throw std::system_error(errno, std::generic_category(), "send");
  }
}

void Socket::shutdown_write() noexcept {
  if (valid()) {
    (void)::shutdown(fd_, SHUT_WR);
  }
}

void Socket::shutdown_both() noexcept {
  if (valid()) {
    (void)::shutdown(fd_, SHUT_RDWR);
  }
}

std::pair<Socket, Socket> Socket::make_pair() {
  int fds[2]{-1, -1};
  if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) {
    throw std::system_error(errno, std::generic_category(), "socketpair");
  }
  return {Socket(fds[0]), Socket(fds[1])};
}

}  // namespace hs::net
