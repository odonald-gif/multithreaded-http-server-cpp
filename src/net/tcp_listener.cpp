#include "hs/net/tcp_listener.hpp"
#include "hs/util/logger.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <climits>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <utility>

namespace hs::net {

namespace {

in_addr parse_ipv4_host(const std::string& host) {
  if (host.empty()) {
    throw std::invalid_argument("invalid IPv4 host: empty string");
  }
  const std::string& addr_str = (host == "localhost") ? std::string("127.0.0.1") : host;
  in_addr out{};
  if (::inet_pton(AF_INET, addr_str.c_str(), &out) != 1) {
    throw std::invalid_argument("invalid IPv4 host: " + host);
  }
  return out;
}

int clamp_poll_ms(std::chrono::milliseconds timeout) noexcept {
  if (timeout.count() <= 0) {
    return 0;
  }
  return static_cast<int>(
      std::min<long long>(timeout.count(), static_cast<long long>(INT_MAX)));
}

}  // namespace

TcpListener::TcpListener(Socket sock, std::uint16_t port) noexcept
    : sock_(std::move(sock)), port_(port) {}

TcpListener::TcpListener(TcpListener&& other) noexcept
    : sock_(std::move(other.sock_)), port_(std::exchange(other.port_, 0)) {}

TcpListener& TcpListener::operator=(TcpListener&& other) noexcept {
  if (this != &other) {
    sock_ = std::move(other.sock_);
    port_ = std::exchange(other.port_, 0);
  }
  return *this;
}

TcpListener TcpListener::bind(const std::string& host, std::uint16_t port, int backlog) {
  const in_addr addr = parse_ipv4_host(host);
  if (backlog < 1) {
    throw std::invalid_argument("TcpListener::bind: backlog must be >= 1");
  }

  const int raw_fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (raw_fd < 0) {
    throw std::system_error(errno, std::generic_category(), "socket");
  }
  Socket sock(raw_fd);

  const int one = 1;
  if (::setsockopt(sock.fd(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0) {
    throw std::system_error(errno, std::generic_category(), "setsockopt(SO_REUSEADDR)");
  }

  sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_addr = addr;
  sin.sin_port = htons(port);

  if (::bind(sock.fd(), reinterpret_cast<const sockaddr*>(&sin), sizeof(sin)) != 0) {
    throw std::system_error(errno, std::generic_category(), "bind");
  }

  if (::listen(sock.fd(), backlog) != 0) {
    throw std::system_error(errno, std::generic_category(), "listen");
  }

  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  if (::getsockname(sock.fd(), reinterpret_cast<sockaddr*>(&bound), &len) != 0) {
    throw std::system_error(errno, std::generic_category(), "getsockname");
  }

  return TcpListener(std::move(sock), ntohs(bound.sin_port));
}

std::uint16_t TcpListener::port() const noexcept {
  return port_;
}

int TcpListener::fd() const noexcept {
  return sock_.fd();
}

std::optional<Socket> TcpListener::accept(std::chrono::milliseconds timeout) {
  if (!sock_.valid()) {
    throw std::system_error(EBADF, std::generic_category(),
                            "TcpListener::accept: closed listener");
  }

  pollfd pfd{};
  pfd.fd = sock_.fd();
  pfd.events = POLLIN;
  pfd.revents = 0;

  const int poll_ms = clamp_poll_ms(timeout);
  const int rc = ::poll(&pfd, 1, poll_ms);
  if (rc == 0) {
    return std::nullopt;
  }
  if (rc < 0) {
    if (errno == EINTR) {
      return std::nullopt;
    }
    throw std::system_error(errno, std::generic_category(), "poll");
  }
  if ((pfd.revents & POLLNVAL) != 0) {
    throw std::system_error(EBADF, std::generic_category(), "TcpListener::accept: POLLNVAL");
  }

  const int client_fd = ::accept4(sock_.fd(), nullptr, nullptr, SOCK_CLOEXEC);
  if (client_fd < 0) {
    const int err = errno;
    if (err == EINTR || err == EAGAIN || err == EWOULDBLOCK || err == ECONNABORTED ||
        err == EPROTO) {
      return std::nullopt;
    }
    if (err == EMFILE || err == ENFILE) {
      hs::util::log_warn(std::string("TcpListener::accept fd exhaustion: ") +
                         std::generic_category().message(err));
      if (timeout.count() <= 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
      }
      return std::nullopt;
    }
    throw std::system_error(err, std::generic_category(), "accept4");
  }

  Socket client(client_fd);
  const int one = 1;
  (void)::setsockopt(client.fd(), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  return client;
}

void TcpListener::close() noexcept {
  sock_.close();
  port_ = 0;
}

Socket connect_tcp(const std::string& host, std::uint16_t port,
                   std::chrono::milliseconds timeout) {
  const in_addr addr = parse_ipv4_host(host);

  const int raw_fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (raw_fd < 0) {
    throw std::system_error(errno, std::generic_category(), "socket");
  }
  Socket sock(raw_fd);

  sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_addr = addr;
  sin.sin_port = htons(port);

  const int rc = ::connect(sock.fd(), reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
  if (rc < 0) {
    const int err = errno;
    if (err == EINPROGRESS || err == EINTR) {
      using Clock = std::chrono::steady_clock;
      const auto clamped_timeout =
          timeout.count() < 0 ? std::chrono::milliseconds{0} : timeout;
      const auto deadline = Clock::now() + clamped_timeout;

      while (true) {
        int poll_ms = 0;
        if (clamped_timeout.count() > 0) {
          const auto now = Clock::now();
          if (now >= deadline) {
            throw std::system_error(ETIMEDOUT, std::generic_category(), "connect_tcp timeout");
          }
          const auto rem =
              std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
          auto rem_ms = rem.count();
          if (rem_ms == 0 && now < deadline) {
            rem_ms = 1;
          }
          poll_ms = static_cast<int>(
              std::min<long long>(rem_ms, static_cast<long long>(INT_MAX)));
        }

        pollfd pfd{};
        pfd.fd = sock.fd();
        pfd.events = POLLOUT;
        pfd.revents = 0;

        const int prc = ::poll(&pfd, 1, poll_ms);
        if (prc == 0) {
          throw std::system_error(ETIMEDOUT, std::generic_category(), "connect_tcp timeout");
        }
        if (prc > 0) {
          break;
        }
        if (errno == EINTR) {
          if (clamped_timeout.count() == 0) {
            throw std::system_error(ETIMEDOUT, std::generic_category(), "connect_tcp timeout");
          }
          continue;
        }
        throw std::system_error(errno, std::generic_category(), "poll");
      }

      int so_err = 0;
      socklen_t len = sizeof(so_err);
      if (::getsockopt(sock.fd(), SOL_SOCKET, SO_ERROR, &so_err, &len) != 0) {
        throw std::system_error(errno, std::generic_category(), "getsockopt(SO_ERROR)");
      }
      if (so_err != 0) {
        throw std::system_error(so_err, std::generic_category(), "connect");
      }
    } else {
      throw std::system_error(err, std::generic_category(), "connect");
    }
  }

  const int fl = ::fcntl(sock.fd(), F_GETFL, 0);
  if (fl < 0) {
    throw std::system_error(errno, std::generic_category(), "fcntl(F_GETFL)");
  }
  if (::fcntl(sock.fd(), F_SETFL, fl & ~O_NONBLOCK) != 0) {
    throw std::system_error(errno, std::generic_category(), "fcntl(F_SETFL)");
  }

  const int one = 1;
  (void)::setsockopt(sock.fd(), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  return sock;
}

}  // namespace hs::net
