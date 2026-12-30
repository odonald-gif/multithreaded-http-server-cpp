#include "hs/http/response.hpp"
#include "hs/version.hpp"
#include "test_harness.hpp"

#include <chrono>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_CASE("response_http_date_imf_fixdate_and_thread_safety") {
  using Clock = std::chrono::system_clock;
  using Sec = std::chrono::seconds;

  const auto epoch = Clock::time_point{Sec{0}};
  const auto rfc_example = Clock::time_point{Sec{784111777}};  // 1994-11-06T08:49:37Z
  const auto leap_day = Clock::time_point{Sec{1709251199}};    // 2024-02-29T23:59:59Z
  const auto single_digit = Clock::time_point{Sec{946778704}}; // 2000-01-02T02:05:04Z

  CHECK_EQ(hs::http::http_date(epoch), std::string{"Thu, 01 Jan 1970 00:00:00 GMT"});
  CHECK_EQ(hs::http::http_date(rfc_example), std::string{"Sun, 06 Nov 1994 08:49:37 GMT"});
  CHECK_EQ(hs::http::http_date(leap_day), std::string{"Thu, 29 Feb 2024 23:59:59 GMT"});
  CHECK_EQ(hs::http::http_date(single_digit), std::string{"Sun, 02 Jan 2000 02:05:04 GMT"});
  CHECK_EQ(hs::http::http_date(epoch).size(), 29u);

  // Concurrent calls must be race-free (gmtime_r).
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([rfc_example, leap_day]() {
      for (int i = 0; i < 200; ++i) {
        CHECK_EQ(hs::http::http_date(rfc_example), std::string{"Sun, 06 Nov 1994 08:49:37 GMT"});
        CHECK_EQ(hs::http::http_date(leap_day), std::string{"Thu, 29 Feb 2024 23:59:59 GMT"});
      }
    });
  }
  for (auto& th : threads) {
    th.join();
  }
}

TEST_CASE("response_text_error_and_serialize") {
  auto r = hs::http::HttpResponse::text(200, "hello");
  CHECK_EQ(r.status, 200);
  CHECK_EQ(r.body, std::string{"hello"});
  CHECK_EQ(r.headers.get("Content-Type").value_or(""),
           std::string_view{"text/plain; charset=utf-8"});

  r.headers.add("X-First", "1");
  r.headers.add("X-Second", "2");
  const std::size_t orig_hdr_count = r.headers.size();

  const std::string wire = r.serialize(true);
  // serialize() must not mutate *this.
  CHECK_EQ(r.headers.size(), orig_hdr_count);
  CHECK(!r.headers.contains("Date"));
  CHECK(!r.headers.contains("Server"));

  CHECK(wire.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(wire.find("Date: ") != std::string::npos);
  CHECK(wire.find("Server: hs/" + std::string(hs::version()) + "\r\n") != std::string::npos);
  CHECK(wire.find("Content-Length: 5\r\n") != std::string::npos);
  CHECK(wire.find("X-First: 1\r\nX-Second: 2\r\n") != std::string::npos);
  CHECK(wire.ends_with("\r\n\r\nhello"));

  // Explicit case-insensitive Date and Server are preserved, not duplicated.
  hs::http::HttpResponse custom = hs::http::HttpResponse::text(201, "{}", "application/json");
  custom.headers.add("date", "Thu, 01 Jan 1970 00:00:00 GMT");
  custom.headers.add("server", "custom/1");
  const std::string cwire = custom.serialize(true);
  CHECK(cwire.find("date: Thu, 01 Jan 1970 00:00:00 GMT\r\n") != std::string::npos);
  CHECK(cwire.find("Date: ") == std::string::npos);
  CHECK(cwire.find("server: custom/1\r\n") != std::string::npos);
  CHECK(cwire.find("Server: ") == std::string::npos);
  CHECK(cwire.find("Content-Type: application/json\r\n") != std::string::npos);

  // Error factory tests.
  auto e400 = hs::http::HttpResponse::error(400);
  CHECK_EQ(e400.status, 400);
  CHECK_EQ(e400.body, std::string{"400 Bad Request\n"});
  CHECK_EQ(e400.headers.get("Content-Type").value_or(""),
           std::string_view{"text/plain; charset=utf-8"});

  auto e404 = hs::http::HttpResponse::error(404);
  CHECK_EQ(e404.body, std::string{"404 Not Found\n"});
  auto e500 = hs::http::HttpResponse::error(500);
  CHECK_EQ(e500.body, std::string{"500 Internal Server Error\n"});

  // Binary body with embedded NUL bytes.
  hs::http::HttpResponse bin;
  bin.status = 200;
  bin.body = std::string("a\0b\0c", 5);
  const std::string bwire = bin.serialize(true);
  CHECK(bwire.find("Content-Length: 5\r\n") != std::string::npos);
  const auto sep = bwire.find("\r\n\r\n");
  REQUIRE(sep != std::string::npos);
  CHECK_EQ(bwire.substr(sep + 4), bin.body);
}

TEST_CASE("response_head_and_no_body_statuses") {
  // HEAD on 200 with body keeps Content-Length and omits body bytes.
  auto r = hs::http::HttpResponse::text(200, "abcdef");
  const std::string head_wire = r.serialize(false);
  CHECK(head_wire.find("Content-Length: 6\r\n") != std::string::npos);
  const auto sep = head_wire.find("\r\n\r\n");
  REQUIRE(sep != std::string::npos);
  CHECK_EQ(sep + 4, head_wire.size());

  // Custom HEAD handler with explicit Content-Length and empty body preserves Content-Length.
  hs::http::HttpResponse custom_head;
  custom_head.status = 200;
  custom_head.headers.set("Content-Length", "1234");
  const std::string ch_wire = custom_head.serialize(false);
  CHECK(ch_wire.find("Content-Length: 1234\r\n") != std::string::npos);
  CHECK(ch_wire.ends_with("\r\n\r\n"));

  // 100, 101, 204, 304 omit both Content-Length and body even if populated.
  for (int code : {100, 101, 204, 304}) {
    hs::http::HttpResponse nb;
    nb.status = code;
    nb.headers.set("Content-Length", "99");
    nb.body = "should not appear";
    const std::string w = nb.serialize(true);
    CHECK(w.find("Content-Length") == std::string::npos);
    CHECK(w.find("should not appear") == std::string::npos);
    CHECK(w.ends_with("\r\n\r\n"));
  }
}
