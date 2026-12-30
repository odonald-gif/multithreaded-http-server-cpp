#pragma once

#include "hs/net/socket.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace hs::net {

class TcpListener {
 public:
  TcpListener() noexcept = default;
  TcpListener(TcpListener&& other) noexcept;
  TcpListener& operator=(TcpListener&& other) noexcept;
  TcpListener(const TcpListener&) = delete;
  TcpListener& operator=(const TcpListener&) = delete;
  ~TcpListener() = default;

  static TcpListener bind(const std::string& host, std::uint16_t port, int backlog = 128);

  std::uint16_t port() const noexcept;
  int fd() const noexcept;
  std::optional<Socket> accept(std::chrono::milliseconds timeout);
  void close() noexcept;

 private:
  TcpListener(Socket sock, std::uint16_t port) noexcept;

  Socket sock_;
  std::uint16_t port_ = 0;
};

Socket connect_tcp(const std::string& host, std::uint16_t port,
                   std::chrono::milliseconds timeout = std::chrono::milliseconds{2000});

}  // namespace hs::net
