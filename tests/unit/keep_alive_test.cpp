#include "hs/server/keep_alive.hpp"
#include "test_harness.hpp"

#include <chrono>
#include <string_view>

TEST_CASE("keep_alive_client_intent_http11_and_http10") {
  // HTTP/1.1 persists by default.
  hs::http::HttpRequest r11;
  r11.version = {1, 1};
  CHECK(hs::server::client_wants_keep_alive(r11));

  // HTTP/1.1 Connection: close (case-insensitive, comma-separated, repeated).
  r11.headers.add("Connection", "Upgrade, CLOSE");
  CHECK(!hs::server::client_wants_keep_alive(r11));

  hs::http::HttpRequest r11_rep;
  r11_rep.version = {1, 1};
  r11_rep.headers.add("Connection", "keep-alive");
  r11_rep.headers.add("connection", "close");
  CHECK(!hs::server::client_wants_keep_alive(r11_rep));

  // HTTP/1.0 closes by default.
  hs::http::HttpRequest r10;
  r10.version = {1, 0};
  CHECK(!hs::server::client_wants_keep_alive(r10));

  // HTTP/1.0 explicit keep-alive.
  r10.headers.add("Connection", "Keep-Alive");
  CHECK(hs::server::client_wants_keep_alive(r10));

  // HTTP/1.0 keep-alive + close => close wins.
  r10.headers.add("Connection", "close");
  CHECK(!hs::server::client_wants_keep_alive(r10));

  // Unknown versions return false.
  hs::http::HttpRequest r09;
  r09.version = {0, 9};
  CHECK(!hs::server::client_wants_keep_alive(r09));
  hs::http::HttpRequest r20;
  r20.version = {2, 0};
  CHECK(!hs::server::client_wants_keep_alive(r20));
}

TEST_CASE("keep_alive_server_policy_and_response_headers") {
  hs::server::ServerConfig cfg;
  cfg.keep_alive_timeout = std::chrono::milliseconds{5000};
  cfg.max_requests_per_connection = 3;

  hs::http::HttpRequest r11;
  r11.version = {1, 1};
  hs::http::HttpResponse resp = hs::http::HttpResponse::text(200, "ok");

  CHECK(hs::server::should_keep_alive(r11, resp, 1, cfg, false));
  CHECK(hs::server::should_keep_alive(r11, resp, 2, cfg, false));
  CHECK(!hs::server::should_keep_alive(r11, resp, 3, cfg, false));
  CHECK(!hs::server::should_keep_alive(r11, resp, 1, cfg, true));

  // max_requests_per_connection == 1 closes immediately on request #1.
  hs::server::ServerConfig cfg1 = cfg;
  cfg1.max_requests_per_connection = 1;
  CHECK(!hs::server::should_keep_alive(r11, resp, 1, cfg1, false));

  // Handler setting Connection: close overrides client keep-alive.
  hs::http::HttpResponse closing_resp = hs::http::HttpResponse::text(200, "bye");
  closing_resp.headers.set("Connection", "close");
  CHECK(!hs::server::should_keep_alive(r11, closing_resp, 1, cfg, false));

  // apply_connection_headers for close clears stale Keep-Alive.
  hs::http::HttpResponse h_close = hs::http::HttpResponse::text(200, "x");
  h_close.headers.set("Keep-Alive", "timeout=99");
  hs::server::apply_connection_headers(h_close, r11, false, cfg);
  CHECK_EQ(h_close.headers.get("Connection").value_or(""), std::string_view{"close"});
  CHECK(!h_close.headers.contains("Keep-Alive"));

  // apply_connection_headers for HTTP/1.1 keep-alive removes stale Connection and sets Keep-Alive.
  hs::http::HttpResponse h11 = hs::http::HttpResponse::text(200, "x");
  h11.headers.set("Connection", "close");
  hs::server::apply_connection_headers(h11, r11, true, cfg);
  CHECK(!h11.headers.contains("Connection"));
  CHECK_EQ(h11.headers.get("Keep-Alive").value_or(""), std::string_view{"timeout=5, max=3"});

  // apply_connection_headers for HTTP/1.0 keep-alive sets both Connection and Keep-Alive,
  // and sub-second timeout rounds up to 1.
  hs::server::ServerConfig short_cfg = cfg;
  short_cfg.keep_alive_timeout = std::chrono::milliseconds{150};
  hs::http::HttpRequest r10;
  r10.version = {1, 0};
  r10.headers.set("Connection", "keep-alive");
  hs::http::HttpResponse h10 = hs::http::HttpResponse::text(200, "x");
  hs::server::apply_connection_headers(h10, r10, true, short_cfg);
  CHECK_EQ(h10.headers.get("Connection").value_or(""), std::string_view{"keep-alive"});
  CHECK_EQ(h10.headers.get("Keep-Alive").value_or(""), std::string_view{"timeout=1, max=3"});
}
