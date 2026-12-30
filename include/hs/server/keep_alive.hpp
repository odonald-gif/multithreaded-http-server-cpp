#pragma once

#include "hs/http/request.hpp"
#include "hs/http/response.hpp"
#include "hs/server/config.hpp"

#include <cstddef>

namespace hs::server {

bool client_wants_keep_alive(const http::HttpRequest& req) noexcept;

bool should_keep_alive(const http::HttpRequest& req, const http::HttpResponse& resp,
                       std::size_t requests_served, const ServerConfig& cfg,
                       bool server_stopping) noexcept;

void apply_connection_headers(http::HttpResponse& resp, const http::HttpRequest& req,
                              bool keep_alive, const ServerConfig& cfg);

}  // namespace hs::server
