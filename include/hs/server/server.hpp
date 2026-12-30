#pragma once

#include "hs/core/thread_pool.hpp"
#include "hs/http/router.hpp"
#include "hs/net/tcp_listener.hpp"
#include "hs/net/wakeup.hpp"
#include "hs/server/config.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace hs::server {

class HttpServer {
 public:
  HttpServer(ServerConfig cfg, http::Router router);
  ~HttpServer();

  HttpServer(const HttpServer&) = delete;
  HttpServer& operator=(const HttpServer&) = delete;
  HttpServer(HttpServer&&) = delete;
  HttpServer& operator=(HttpServer&&) = delete;

  void start();
  std::uint16_t port() const noexcept;
  void run();
  void stop() noexcept;
  std::size_t active_connections() const noexcept;

 private:
  ServerConfig cfg_;
  http::Router router_;
  std::optional<net::TcpListener> listener_;
  net::WakeupFd wakeup_;
  std::unique_ptr<core::ThreadPool> pool_;
  std::atomic<bool> stopping_{false};
  std::atomic<std::uint16_t> bound_port_{0};
  std::atomic<std::size_t> active_count_{0};
  std::mutex registry_mutex_;
  std::condition_variable active_cv_;
  std::unordered_set<int> active_fds_;
  bool started_{false};
};

}  // namespace hs::server
