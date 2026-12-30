#include "hs/server/server.hpp"
#include "hs/http/response.hpp"
#include "hs/net/socket.hpp"
#include "hs/server/connection.hpp"
#include "hs/util/logger.hpp"

#include <cerrno>
#include <chrono>
#include <exception>
#include <memory>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <utility>

namespace hs::server {

namespace {

void send_503_and_close(net::Socket& sock) noexcept {
  try {
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 500000;  // 500 ms send timeout so slow peer cannot wedge acceptor.
    (void)::setsockopt(sock.fd(), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    auto resp = http::HttpResponse::error(503);
    resp.headers.set("Connection", "close");
    resp.headers.set("Retry-After", "1");
    sock.write_all(resp.serialize(true));
  } catch (...) {
    // Best-effort 503 response.
  }
  sock.close();
}

}  // namespace

HttpServer::HttpServer(ServerConfig cfg, http::Router router)
    : cfg_(std::move(cfg)), router_(std::move(router)) {}

HttpServer::~HttpServer() {
  stop();
  if (listener_.has_value()) {
    listener_->close();
  }
  {
    std::lock_guard<std::mutex> lock(registry_mutex_);
    for (int fd : active_fds_) {
      (void)::shutdown(fd, SHUT_RDWR);
    }
  }
  if (pool_) {
    try {
      pool_->shutdown(core::ThreadPool::ShutdownMode::Drain);
    } catch (...) {
    }
  }
}

void HttpServer::start() {
  if (started_) {
    throw std::logic_error("HttpServer::start: server already started");
  }

  auto listener = net::TcpListener::bind(cfg_.host, cfg_.port);
  auto pool = std::make_unique<core::ThreadPool>(cfg_.threads, cfg_.max_queue);

  bound_port_.store(listener.port(), std::memory_order_release);
  listener_.emplace(std::move(listener));
  pool_ = std::move(pool);
  started_ = true;
}

std::uint16_t HttpServer::port() const noexcept {
  return bound_port_.load(std::memory_order_acquire);
}

void HttpServer::stop() noexcept {
  stopping_.store(true, std::memory_order_release);
  wakeup_.notify();
}

std::size_t HttpServer::active_connections() const noexcept {
  return active_count_.load(std::memory_order_acquire);
}

void HttpServer::run() {
  if (!started_ || !listener_.has_value() || !pool_) {
    throw std::logic_error("HttpServer::run: server not started");
  }

  while (!stopping_.load(std::memory_order_acquire)) {
    pollfd pfds[2]{};
    pfds[0].fd = listener_->fd();
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;
    pfds[1].fd = wakeup_.fd();
    pfds[1].events = POLLIN;
    pfds[1].revents = 0;

    const int rc = ::poll(pfds, 2, 250);
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      util::log_error("HttpServer::run poll failed");
      break;
    }
    if (rc == 0) {
      continue;
    }

    if ((pfds[1].revents & POLLIN) != 0) {
      wakeup_.drain();
      if (stopping_.load(std::memory_order_acquire)) {
        break;
      }
    }

    if ((pfds[0].revents & POLLIN) != 0 && !stopping_.load(std::memory_order_acquire)) {
      std::optional<net::Socket> accepted;
      try {
        accepted = listener_->accept(std::chrono::milliseconds{0});
      } catch (const std::exception& ex) {
        util::log_error(std::string("HttpServer::run accept error: ") + ex.what());
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
        continue;
      }

      if (!accepted.has_value()) {
        if (!stopping_.load(std::memory_order_acquire)) {
          std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
        continue;
      }

      auto sock = std::make_shared<net::Socket>(std::move(*accepted));
      const int fd = sock->fd();

      bool submitted = false;
      {
        {
          std::lock_guard<std::mutex> lock(registry_mutex_);
          active_fds_.insert(fd);
          active_count_.fetch_add(1, std::memory_order_acq_rel);
        }

        struct RollbackGuard {
          HttpServer* self;
          int raw_fd;
          bool* ok;
          ~RollbackGuard() {
            if (!*ok) {
              bool now_empty = false;
              {
                std::lock_guard<std::mutex> lock(self->registry_mutex_);
                if (self->active_fds_.erase(raw_fd) > 0) {
                  self->active_count_.fetch_sub(1, std::memory_order_acq_rel);
                }
                now_empty = self->active_fds_.empty();
              }
              if (now_empty) {
                self->active_cv_.notify_all();
              }
            }
          }
        } rollback{this, fd, &submitted};

        try {
          submitted = pool_->try_submit([this, sock, fd]() {
            struct UnregisterAndCloseGuard {
              HttpServer* self;
              std::shared_ptr<net::Socket> conn_sock;
              int raw_fd;
              ~UnregisterAndCloseGuard() {
                bool now_empty = false;
                {
                  std::lock_guard<std::mutex> lock(self->registry_mutex_);
                  if (self->active_fds_.erase(raw_fd) > 0) {
                    self->active_count_.fetch_sub(1, std::memory_order_acq_rel);
                  }
                  now_empty = self->active_fds_.empty();
                }
                // CRITICAL INVARIANT: fd erased under registry_mutex_ BEFORE close().
                conn_sock->close();
                if (now_empty) {
                  self->active_cv_.notify_all();
                }
              }
            } guard{this, sock, fd};

            (void)serve_connection(*sock, router_, cfg_, stopping_);
          });
        } catch (const std::exception& ex) {
          util::log_error(std::string("HttpServer::run try_submit threw: ") + ex.what());
          submitted = false;
        } catch (...) {
          util::log_error("HttpServer::run try_submit threw unknown exception");
          submitted = false;
        }
      }

      if (!submitted) {
        send_503_and_close(*sock);
      }
    }
  }

  // Graceful drain sequence.
  listener_->close();

  {
    std::unique_lock<std::mutex> lock(registry_mutex_);
    const auto deadline = std::chrono::steady_clock::now() + cfg_.shutdown_grace;
    active_cv_.wait_until(lock, deadline, [this]() { return active_fds_.empty(); });
    for (int fd : active_fds_) {
      (void)::shutdown(fd, SHUT_RDWR);
    }
  }

  pool_->shutdown(core::ThreadPool::ShutdownMode::Drain);
}

}  // namespace hs::server
