#include "hs/http/parser.hpp"
#include "test_harness.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace {

void expect_chunked_error(std::string_view raw, int expected_status,
                          hs::http::ParserLimits limits = {}) {
  hs::http::RequestParser parser(limits);
  std::size_t consumed = 0;
  const auto st = parser.feed(raw, consumed);
  CHECK_EQ(st, hs::http::ParseState::Error);
  CHECK_EQ(parser.error_status(), expected_status);
  CHECK(!parser.error_message().empty());
}

}  // namespace

TEST_CASE("chunked_single_multi_binary_zero_and_case_insensitive") {
  hs::http::RequestParser parser;
  std::size_t consumed = 0;

  // Single chunk + uppercase CHUNKED.
  const std::string_view single =
      "POST /upload HTTP/1.1\r\n"
      "Host: a\r\n"
      "Transfer-Encoding: CHUNKED\r\n"
      "\r\n"
      "5\r\nhello\r\n"
      "0\r\n\r\n";
  CHECK_EQ(parser.feed(single, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, single.size());
  CHECK_EQ(parser.request().body, std::string{"hello"});

  // Multi-chunk with upper/lower hex and binary NUL + CRLF payload.
  parser.reset();
  std::string bin_payload("ab\0\r\ncdef0123456", 16);  // 0x10 bytes
  std::string multi =
      "POST /bin HTTP/1.1\r\n"
      "Host: a\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "a\r\n0123456789\r\n"
      "10\r\n" +
      bin_payload + "\r\n" +
      "B\r\nABCDEFGHIJK\r\n"
      "0\r\n\r\n";
  CHECK_EQ(parser.feed(multi, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, multi.size());
  CHECK_EQ(parser.request().body, std::string("0123456789") + bin_payload + "ABCDEFGHIJK");

  // Zero-length chunked body ("0" and "0000").
  for (std::string_view z : {"0\r\n\r\n", "0000\r\n\r\n"}) {
    parser.reset();
    const std::string raw =
        "POST /z HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n" + std::string(z);
    CHECK_EQ(parser.feed(raw, consumed), hs::http::ParseState::Complete);
    CHECK_EQ(consumed, raw.size());
    CHECK(parser.request().body.empty());
  }
}

TEST_CASE("chunked_extensions_trailers_expect_continue_and_pipelining") {
  hs::http::RequestParser parser;
  std::size_t consumed = 0;

  // Chunk extensions + BWS before ';' + trailers discarded.
  const std::string_view raw =
      "POST /ext HTTP/1.1\r\n"
      "Host: a\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "5 ;ext=1;foo=\"bar\"\r\nhello\r\n"
      "0;done=1\r\n"
      "X-Checksum: deadbeef\r\n"
      "X-Another: value\r\n"
      "\r\n";
  CHECK_EQ(parser.feed(raw, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, raw.size());
  CHECK_EQ(parser.request().body, std::string{"hello"});
  CHECK(!parser.request().headers.contains("X-Checksum"));
  CHECK(!parser.request().headers.contains("X-Another"));

  // Expect: 100-continue with chunked body.
  parser.reset();
  const std::string_view hdrs =
      "POST /up HTTP/1.1\r\nHost: a\r\nExpect: 100-continue\r\nTransfer-Encoding: chunked\r\n\r\n";
  CHECK_EQ(parser.feed(hdrs, consumed), hs::http::ParseState::Incomplete);
  CHECK(parser.headers_complete());
  CHECK(parser.expects_continue());
  CHECK_EQ(parser.feed("3\r\nabc\r\n0\r\n\r\n", consumed), hs::http::ParseState::Complete);
  CHECK(!parser.expects_continue());
  CHECK_EQ(parser.request().body, std::string{"abc"});

  // Pipelined request after 0\r\n\r\n and after trailers.
  parser.reset();
  const std::string c1 =
      "POST /p1 HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nhi\r\n0\r\n"
      "X-Trail: 1\r\n\r\n";
  const std::string c2 = "GET /p2 HTTP/1.1\r\nHost: a\r\n\r\n";
  const std::string pipe = c1 + c2;
  CHECK_EQ(parser.feed(pipe, consumed), hs::http::ParseState::Complete);
  CHECK_EQ(consumed, c1.size());
  CHECK_EQ(parser.request().body, std::string{"hi"});
  parser.reset();
  std::size_t consumed2 = 0;
  CHECK_EQ(parser.feed(std::string_view{pipe}.substr(consumed), consumed2),
           hs::http::ParseState::Complete);
  CHECK_EQ(consumed2, c2.size());
  CHECK_EQ(parser.request().path, std::string{"/p2"});

  // 1-byte-at-a-time streaming across all chunked boundaries.
  parser.reset();
  hs::http::ParseState st = hs::http::ParseState::Incomplete;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    st = parser.feed(raw.substr(i, 1), consumed);
    CHECK_EQ(consumed, 1u);
    if (i + 1 < raw.size()) {
      CHECK_EQ(st, hs::http::ParseState::Incomplete);
    }
  }
  CHECK_EQ(st, hs::http::ParseState::Complete);
  CHECK_EQ(parser.request().body, std::string{"hello"});
}

TEST_CASE("chunked_errors_limits_and_smuggling") {
  const std::string hdr = "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";

  // Hex overflow (17+ hex digits) -> 400.
  expect_chunked_error(hdr + "10000000000000000\r\n", 400);

  // Invalid chunk sizes -> 400.
  expect_chunked_error(hdr + "\r\n", 400);
  expect_chunked_error(hdr + "ZZ\r\n", 400);
  expect_chunked_error(hdr + "-5\r\n", 400);
  expect_chunked_error(hdr + "+5\r\n", 400);
  expect_chunked_error(hdr + "0x5\r\n", 400);
  expect_chunked_error(hdr + " 5\r\n", 400);
  expect_chunked_error(hdr + "5 \r\nhello\r\n0\r\n\r\n", 400);

  // Missing or corrupt CRLF after chunk data -> 400.
  expect_chunked_error(hdr + "5\r\nhello0\r\n\r\n", 400);
  expect_chunked_error(hdr + "5\r\nhelloXX", 400);
  expect_chunked_error(hdr + "5\r\nhello\rX", 400);
  expect_chunked_error(hdr + "5\r\nhello\n0\r\n\r\n", 400);

  // Malformed trailers -> 400.
  expect_chunked_error(hdr + "0\r\nBadTrailer\r\n\r\n", 400);
  expect_chunked_error(hdr + "0\r\n folded: 1\r\n\r\n", 400);
  expect_chunked_error(hdr + "0\r\nX-T: 1\rX\r\n\r\n", 400);

  // Oversized trailers -> 431.
  hs::http::ParserLimits small_lim;
  small_lim.max_header_bytes = 64;
  small_lim.max_headers = 3;
  expect_chunked_error(
      hdr + "0\r\nX-Long-Trailer: 012345678901234567890123456789012345678901234567890\r\n\r\n",
      431, small_lim);

  // max_body applied to decoded size, not wire bytes.
  hs::http::ParserLimits body_lim;
  body_lim.max_body = 10;
  std::string ten_chunks = hdr;
  for (int i = 0; i < 10; ++i) {
    ten_chunks += "1\r\na\r\n";
  }
  ten_chunks += "0\r\n\r\n";
  {
    hs::http::RequestParser p(body_lim);
    std::size_t c = 0;
    CHECK_EQ(p.feed(ten_chunks, c), hs::http::ParseState::Complete);
    CHECK_EQ(p.request().body, std::string(10, 'a'));
  }
  // Decoded total 11 -> 413.
  std::string eleven_chunks = hdr;
  for (int i = 0; i < 11; ++i) {
    eleven_chunks += "1\r\na\r\n";
  }
  eleven_chunks += "0\r\n\r\n";
  expect_chunked_error(eleven_chunks, 413, body_lim);
  // Single chunk declaring > max_body -> 413 immediately.
  expect_chunked_error(hdr + "b\r\n", 413, body_lim);

  // Unsupported TE -> 501; duplicate chunked -> 400; empty TE -> 400; CL+TE -> 400; HTTP/1.0+TE -> 400.
  expect_chunked_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501);
  expect_chunked_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip, chunked\r\n\r\n",
                       501);
  expect_chunked_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked, gzip\r\n\r\n",
                       501);
  expect_chunked_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked, chunked\r\n\r\n",
                       400);
  expect_chunked_error("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: \r\n\r\n", 400);
  expect_chunked_error(
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n", 400);
  expect_chunked_error("POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", 400);

  // Oversized chunk-extension line -> 400.
  hs::http::ParserLimits line_lim;
  line_lim.max_request_line = 32;
  expect_chunked_error(hdr + "5;" + std::string(40, 'x') + "\r\n", 400, line_lim);
}
