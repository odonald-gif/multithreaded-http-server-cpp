#include "hs/server/keep_alive.hpp"

#include <algorithm>
#include <string>

namespace hs::server {

bool client_wants_keep_alive(const http::HttpRequest& req) noexcept {
  if (req.headers.has_token("Connection", "close")) {
    return false;
  }
  if (req.version == http::Version{1, 1}) {
    return true;
  }
  if (req.version == http::Version{1, 0}) {
    return req.headers.has_token("Connection", "keep-alive");
  }
  return false;
}

bool should_keep_alive(const http::HttpRequest& req, const http::HttpResponse& resp,
                       std::size_t requests_served, const ServerConfig& cfg,
                       bool server_stopping) noexcept {
  if (server_stopping) {
    return false;
  }
  if (requests_served >= cfg.max_requests_per_connection) {
    return false;
  }
  if (resp.headers.has_token("Connection", "close")) {
    return false;
  }
  return client_wants_keep_alive(req);
}

void apply_connection_headers(http::HttpResponse& resp, const http::HttpRequest& req,
                              bool keep_alive, const ServerConfig& cfg) {
  if (!keep_alive) {
    resp.headers.set("Connection", "close");
    resp.headers.erase("Keep-Alive");
    return;
  }

  const long long ms = cfg.keep_alive_timeout.count();
  const long long timeout_sec = std::max<long long>(1, (ms + 999) / 1000);
  const std::string ka_value =
      "timeout=" + std::to_string(timeout_sec) + ", max=" +
      std::to_string(cfg.max_requests_per_connection);

  if (req.version == http::Version{1, 0}) {
    resp.headers.set("Connection", "keep-alive");
    resp.headers.set("Keep-Alive", ka_value);
  } else {
    resp.headers.erase("Connection");
    resp.headers.set("Keep-Alive", ka_value);
  }
}

}  // namespace hs::server
