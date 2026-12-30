#include "hs/http/parser.hpp"
#include "test_harness.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace {

hs::http::ParseState feed_expect_error(std::string_view raw, int expected_status,
                                       hs::http::ParserLimits limits = {}) {
  hs::http::RequestParser parser(limits);
  std::size_t consumed = 0;
  const auto st = parser.feed(raw, consumed);
  CHECK_EQ(st, hs::http::ParseState::Error);
  CHECK_EQ(parser.error_status(), expected_status);
  CHECK(!parser.error_message().empty());

  // Error must be sticky until reset().
  std::size_t again_consumed = 999;
  CHECK_EQ(parser.feed("GET / HTTP/1.1\r\nHost: a\r\n\r\n", again_consumed),
           hs::http::ParseState::Error);
  CHECK_EQ(again_consumed, 0u);
  return st;
}

}  // namespace

TEST_CASE("parser_valid_get_post_http10_and_target") {
  hs::http::RequestParser parser;
  CHECK(!parser.has_partial_data());
  CHECK(!parser.headers_complete());
  CHECK_EQ(parser.error_status(), 0);

  std::size_t consumed = 0;
  const std::string_view req1 =
      "GET /users/john%20doe?a=1&b=2 HTTP/1.1\r\n"
      "Host: example.com:8080\r\n"
      "X-Test:   trimmed \t \r\n"
      "\r\n";
  CHECK_EQ(parser.feed(req1, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, req1.size());
  CHECK(parser.headers_complete());
  CHECK(parser.has_partial_data());

  const auto r1 = parser.take_request();
  CHECK_EQ(r1.method, hs::http::Method::Get);
  CHECK_EQ(r1.method_text, std::string{"GET"});
  CHECK_EQ(r1.target, std::string{"/users/john%20doe?a=1&b=2"});
  CHECK_EQ(r1.path, std::string{"/users/john doe"});
  CHECK_EQ(r1.query, std::string{"a=1&b=2"});
  CHECK(r1.version == (hs::http::Version{1, 1}));
  CHECK_EQ(r1.headers.get("host").value_or(""), std::string_view{"example.com:8080"});
  CHECK_EQ(r1.headers.get("x-test").value_or(""), std::string_view{"trimmed"});
  CHECK(r1.body.empty());

  // HTTP/1.0 without Host is allowed.
  parser.reset();
  CHECK(!parser.has_partial_data());
  const std::string_view req2 = "GET /legacy HTTP/1.0\r\n\r\n";
  CHECK_EQ(parser.feed(req2, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, req2.size());
  CHECK(parser.request().version == (hs::http::Version{1, 0}));

  // POST with binary body including NUL and CRLF, plus duplicate identical Content-Length.
  parser.reset();
  std::string body("ab\0\r\nc", 6);
  std::string req3 =
      "POST /bin HTTP/1.1\r\n"
      "Host: localhost\r\n"
      "Content-Length: 6\r\n"
      "Content-Length: 6, 6\r\n"
      "\r\n" +
      body;
  CHECK_EQ(parser.feed(req3, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, req3.size());
  CHECK_EQ(parser.request().method, hs::http::Method::Post);
  CHECK_EQ(parser.request().body.size(), 6u);
  CHECK(parser.request().body == body);

  // Content-Length: 0 completes immediately.
  parser.reset();
  const std::string_view req4 =
      "POST /empty HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n";
  CHECK_EQ(parser.feed(req4, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, req4.size());
  CHECK(parser.request().body.empty());
}

TEST_CASE("parser_leading_crlf_bare_lf_unknown_method_and_pipelining") {
  hs::http::RequestParser parser;
  std::size_t consumed = 0;

  // Leading CRLFs ignored.
  const std::string_view leading = "\r\n\r\nGET /lead HTTP/1.1\r\nHost: a\r\n\r\n";
  CHECK_EQ(parser.feed(leading, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, leading.size());
  CHECK_EQ(parser.request().path, std::string{"/lead"});

  // Bare LF accepted.
  parser.reset();
  const std::string_view bare = "GET /bare HTTP/1.1\nHost: a\n\n";
  CHECK_EQ(parser.feed(bare, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, bare.size());
  CHECK_EQ(parser.request().path, std::string{"/bare"});

  // Unknown valid tchar methods accepted as Method::Unknown.
  for (std::string_view m : {"PROPFIND", "get"}) {
    parser.reset();
    const std::string raw = std::string(m) + " /x HTTP/1.1\r\nHost: a\r\n\r\n";
    CHECK_EQ(parser.feed(raw, consumed), hs::http::ParseState::Complete);
    CHECK_EQ(parser.request().method, hs::http::Method::Unknown);
    CHECK_EQ(parser.request().method_text, std::string(m));
  }

  // Pipelining: two requests in one buffer; exact consumed stops at boundary.
  parser.reset();
  const std::string p1 = "POST /one HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nabc";
  const std::string p2 = "GET /two HTTP/1.1\r\nHost: a\r\n\r\n";
  const std::string combined = p1 + p2;
  CHECK_EQ(parser.feed(combined, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, p1.size());
  CHECK_EQ(parser.request().path, std::string{"/one"});
  CHECK_EQ(parser.request().body, std::string{"abc"});

  parser.reset();
  std::size_t consumed2 = 0;
  CHECK_EQ(parser.feed(std::string_view{combined}.substr(consumed), consumed2),
           hs::http::ParseState::Complete);
  CHECK_EQ(consumed2, p2.size());
  CHECK_EQ(parser.request().path, std::string{"/two"});
}

TEST_CASE("parser_expect_100_continue_and_incremental_splits") {
  hs::http::RequestParser parser;
  std::size_t consumed = 0;

  const std::string_view hdrs =
      "POST /upload HTTP/1.1\r\n"
      "Host: a\r\n"
      "Expect: 100-continue\r\n"
      "Content-Length: 5\r\n"
      "\r\n";
  CHECK_EQ(parser.feed(hdrs, consumed), hs::http::ParseState::Incomplete);
  CHECK_EQ(consumed, hdrs.size());
  CHECK(parser.headers_complete());
  CHECK(parser.expects_continue());

  CHECK_EQ(parser.feed("he", consumed), hs::http::ParseState::Incomplete);
  CHECK_EQ(consumed, 2u);
  CHECK(parser.expects_continue());

  CHECK_EQ(parser.feed("llo", consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, 3u);
  CHECK(!parser.expects_continue());
  CHECK_EQ(parser.request().body, std::string{"hello"});

  // HTTP/1.0 does not expect 100-continue.
  parser.reset();
  const std::string_view h10 =
      "POST /u HTTP/1.0\r\nExpect: 100-continue\r\nContent-Length: 5\r\n\r\n";
  CHECK_EQ(parser.feed(h10, consumed), hs::http::ParseState::Incomplete);
  CHECK(!parser.expects_continue());

  // Content-Length: 0 completes immediately so expects_continue is false.
  parser.reset();
  const std::string_view h0 =
      "POST /u HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\nContent-Length: 0\r\n\r\n";
  CHECK_EQ(parser.feed(h0, consumed), hs::http::ParseState::Complete);
  CHECK(!parser.expects_continue());

  // 1-byte-at-a-time split across leading CRLF, request-line, headers, and body.
  parser.reset();
  const std::string full =
      "\r\nPOST /split HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\ndata";
  hs::http::ParseState st = hs::http::ParseState::Incomplete;
  for (std::size_t i = 0; i < full.size(); ++i) {
    st = parser.feed(std::string_view{full}.substr(i, 1), consumed);
    CHECK_EQ(consumed, 1u);
    if (i + 1 < full.size()) {
      CHECK_EQ(st, hs::http::ParseState::Incomplete);
    }
  }
  CHECK_EQ(st, hs::http::ParseState::Complete);
  CHECK_EQ(parser.request().body, std::string{"data"});
}

TEST_CASE("parser_malformed_smuggling_and_version_errors") {
  // Excessive leading CRLFs (> 8).
  feed_expect_error("\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  // Bare CR in leading / request-line / header.
  feed_expect_error("\rGET / HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\rHost: a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\rX: 1\r\n\r\n", 400);
  // obs-fold (SP and HTAB).
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\r\n folded\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\r\n\tfolded\r\n\r\n", 400);
  // Whitespace before colon, missing colon, bad header name, CTL/NUL in value.
  feed_expect_error("GET / HTTP/1.1\r\nHost : a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nNoColon\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nBad@Name: 1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\r\nX: bad\x01val\r\n\r\n", 400);
  feed_expect_error(std::string_view{"GET / HTTP/1.1\r\nHost: a\r\nX: a\0b\r\n\r\n", 35}, 400);
  // Host errors.
  feed_expect_error("GET / HTTP/1.1\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.0\r\nHost: a\r\nHost: b\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: bad host\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.1\r\nHost: a:abc\r\n\r\n", 400);
  // Smuggling: CL + TE -> 400 (must precede TE 501).
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nTransfer-Encoding: gzip\r\n\r\n",
                    400);
  // Unsupported Transfer-Encoding (non-chunked).
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: compress\r\n\r\n", 501);
  // Conflicting, invalid, or overflowing Content-Length -> 400.
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n", 400);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5, 6\r\n\r\n", 400);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: +5\r\n\r\n", 400);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: -1\r\n\r\n", 400);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: abc\r\n\r\n", 400);
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: \r\n\r\n", 400);
  feed_expect_error(
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 99999999999999999999999999\r\n\r\n", 400);
  // Request-line errors.
  feed_expect_error("G@T / HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET  / HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET http://a/ HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  // Version errors.
  feed_expect_error("GET / HTTP/2.0\r\nHost: a\r\n\r\n", 505);
  feed_expect_error("GET / HTTP/0.9\r\nHost: a\r\n\r\n", 505);
  feed_expect_error("GET / HTTP/1.2\r\nHost: a\r\n\r\n", 505);
  feed_expect_error("GET / http/1.1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1\r\nHost: a\r\n\r\n", 400);
  feed_expect_error("GET / HTTP/1.10\r\nHost: a\r\n\r\n", 400);
}

TEST_CASE("parser_streaming_limits") {
  hs::http::ParserLimits lim;
  lim.max_request_line = 20;
  lim.max_header_bytes = 32;
  lim.max_headers = 2;
  lim.max_body = 8;

  // Streaming 414 before CRLF, even for unknown method.
  feed_expect_error("PROPFIND /very-long-target-without-newline", 414, lim);

  // Streaming 431 before CRLF on header bytes.
  feed_expect_error("GET / HTTP/1.1\r\nX-Long-Header: 012345678901234567890123456789", 431, lim);

  // Header count limit -> 431.
  hs::http::ParserLimits lim_cnt;
  lim_cnt.max_headers = 2;
  feed_expect_error("GET / HTTP/1.1\r\nHost: a\r\nX-1: 1\r\nX-2: 2\r\n\r\n", 431, lim_cnt);

  // Body limit -> 413.
  feed_expect_error("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 9\r\n\r\n", 413, lim);

  // Copy/move preservation of RequestParser.
  hs::http::RequestParser p(lim);
  hs::http::RequestParser p_copy(p);
  std::size_t c = 0;
  CHECK_EQ(p_copy.feed("GET / HTTP/1.1\r\nHost: a\r\n\r\n", c), hs::http::ParseState::Complete);
}
