#include "hs/server/connection.hpp"
#include "hs/http/parser.hpp"
#include "hs/http/response.hpp"
#include "hs/server/keep_alive.hpp"
#include "hs/util/logger.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace hs::server {

namespace {

constexpr std::size_t kReadChunkBytes = 4096;
constexpr long long kWaitSliceMs = 100;

void send_error_and_close(net::Socket& socket, int status) noexcept {
  try {
    auto resp = http::HttpResponse::error(status);
    resp.headers.set("Connection", "close");
    socket.write_all(resp.serialize(true));
  } catch (...) {
    // Best effort on error paths.
  }
}

}  // namespace

ConnectionStats serve_connection(net::Socket& socket, const http::Router& router,
                                 const ServerConfig& cfg,
                                 const std::atomic<bool>& stopping) noexcept {
  ConnectionStats stats{};

  try {
    using Clock = std::chrono::steady_clock;

    http::RequestParser parser(cfg.limits);
    std::string pending;
    std::size_t offset = 0;
    bool sent_continue = false;
    std::optional<Clock::time_point> request_deadline;
    std::array<char, kReadChunkBytes> read_buf{};

    while (true) {
      // Feed buffered bytes first so pipelined requests never block on poll().
      while (offset < pending.size()) {
        std::size_t consumed = 0;
        const std::string_view slice{pending.data() + offset, pending.size() - offset};
        const auto state = parser.feed(slice, consumed);
        offset += consumed;

        if (offset == pending.size()) {
          pending.clear();
          offset = 0;
        } else if (offset >= kReadChunkBytes) {
          pending.erase(0, offset);
          offset = 0;
        }

        if (state == http::ParseState::Error) {
          send_error_and_close(socket, parser.error_status());
          stats.parse_error = true;
          return stats;
        }

        if (state == http::ParseState::Complete) {
          auto req = parser.take_request();
          ++stats.requests;

          auto resp = router.dispatch(req);
          const bool is_stopping = stopping.load(std::memory_order_acquire);
          const bool keep_alive =
              should_keep_alive(req, resp, stats.requests, cfg, is_stopping);
          apply_connection_headers(resp, req, keep_alive, cfg);

          const bool include_body = (req.method != http::Method::Head);
          socket.write_all(resp.serialize(include_body));

          if (!keep_alive) {
            return stats;
          }

          parser.reset();
          sent_continue = false;
          request_deadline.reset();

          if (stopping.load(std::memory_order_acquire)) {
            return stats;
          }
          if (offset < pending.size()) {
            request_deadline = Clock::now() + cfg.header_timeout;
          }
          continue;
        }

        // ParseState::Incomplete
        if (!sent_continue && parser.expects_continue()) {
          socket.write_all("HTTP/1.1 100 Continue\r\n\r\n");
          sent_continue = true;
        }
        break;
      }

      // Compute deadline for waiting on the next socket read.
      Clock::time_point deadline;
      if (parser.has_partial_data()) {
        if (!request_deadline.has_value()) {
          request_deadline = Clock::now() + cfg.header_timeout;
        }
        deadline = *request_deadline;
      } else {
        if (stopping.load(std::memory_order_acquire)) {
          return stats;
        }
        const auto wait_dur =
            (stats.requests == 0) ? cfg.header_timeout : cfg.keep_alive_timeout;
        deadline = Clock::now() + wait_dur;
      }

      // Sliced poll wait so stopping_ is observed within <= 100 ms.
      while (true) {
        if (!parser.has_partial_data() && stopping.load(std::memory_order_acquire)) {
          return stats;
        }

        const auto now = Clock::now();
        if (now >= deadline) {
          stats.timed_out = true;
          if (parser.has_partial_data()) {
            send_error_and_close(socket, 408);
          }
          return stats;
        }

        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        const auto slice_ms = std::chrono::milliseconds{
            std::min<long long>(kWaitSliceMs, std::max<long long>(1, remaining.count()))};
        if (socket.wait_readable(slice_ms)) {
          break;
        }
      }

      const std::size_t n =
          socket.read_some(std::span<char>(read_buf.data(), read_buf.size()));
      if (n == 0) {
        stats.peer_closed = true;
        return stats;
      }
      pending.append(read_buf.data(), n);
      if (!request_deadline.has_value()) {
        request_deadline = Clock::now() + cfg.header_timeout;
      }
    }
  } catch (const std::system_error& err) {
    const int code = err.code().value();
    if (code == EPIPE || code == ECONNRESET || code == ENOTCONN) {
      stats.peer_closed = true;
      util::log_debug(std::string("serve_connection peer disconnected: ") + err.what());
    } else {
      util::log_warn(std::string("serve_connection system error: ") + err.what());
    }
  } catch (const std::exception& ex) {
    util::log_error(std::string("serve_connection unexpected exception: ") + ex.what());
  } catch (...) {
    util::log_error("serve_connection unexpected unknown exception");
  }

  return stats;
}

}  // namespace hs::server
