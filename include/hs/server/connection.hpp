#pragma once

#include "hs/http/router.hpp"
#include "hs/net/socket.hpp"
#include "hs/server/config.hpp"

#include <atomic>
#include <cstddef>

namespace hs::server {

struct ConnectionStats {
  std::size_t requests = 0;
  bool timed_out = false;
  bool parse_error = false;
  bool peer_closed = false;
};

ConnectionStats serve_connection(net::Socket& socket, const http::Router& router,
                                 const ServerConfig& cfg,
                                 const std::atomic<bool>& stopping) noexcept;

}  // namespace hs::server
