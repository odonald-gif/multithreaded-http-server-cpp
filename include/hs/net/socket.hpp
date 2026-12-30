#pragma once

#include <chrono>
#include <cstddef>
#include <span>
#include <string_view>
#include <utility>

namespace hs::net {

class Socket {
 public:
  Socket() noexcept = default;
  explicit Socket(int fd) noexcept;
  ~Socket();

  Socket(Socket&& other) noexcept;
  Socket& operator=(Socket&& other) noexcept;
  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;

  int fd() const noexcept;
  bool valid() const noexcept;
  int release() noexcept;
  void close() noexcept;

  bool wait_readable(std::chrono::milliseconds timeout) const;
  std::size_t read_some(std::span<char> buf);
  void write_all(std::string_view data);

  void shutdown_write() noexcept;
  void shutdown_both() noexcept;

  static std::pair<Socket, Socket> make_pair();

 private:
  int fd_ = -1;
};

}  // namespace hs::net
