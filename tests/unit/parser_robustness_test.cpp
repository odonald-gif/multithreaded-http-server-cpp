#include "hs/http/parser.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool requests_equal(const hs::http::HttpRequest& a, const hs::http::HttpRequest& b) {
  if (a.method != b.method || a.method_text != b.method_text || a.target != b.target ||
      a.path != b.path || a.query != b.query || !(a.version == b.version) || a.body != b.body ||
      a.headers.size() != b.headers.size()) {
    return false;
  }
  auto ita = a.headers.begin();
  auto itb = b.headers.begin();
  for (; ita != a.headers.end(); ++ita, ++itb) {
    if (*ita != *itb) {
      return false;
    }
  }
  return true;
}

std::vector<hs::http::HttpRequest> parse_with_chunks(const std::vector<std::string_view>& chunks,
                                                     bool interleave_empty = false) {
  hs::http::RequestParser parser;
  std::vector<hs::http::HttpRequest> out;

  for (std::string_view chunk : chunks) {
    if (interleave_empty) {
      std::size_t empty_consumed = 999;
      const auto empty_st = parser.feed("", empty_consumed);
      CHECK_EQ(empty_consumed, 0u);
      CHECK(empty_st != hs::http::ParseState::Error);
    }

    std::size_t offset = 0;
    while (offset < chunk.size()) {
      std::size_t consumed = 0;
      const auto st = parser.feed(chunk.substr(offset), consumed);
      REQUIRE(st != hs::http::ParseState::Error);
      if (st == hs::http::ParseState::Incomplete) {
        REQUIRE(consumed > 0u);
      }
      offset += consumed;
      if (st == hs::http::ParseState::Complete) {
        out.push_back(parser.take_request());
        parser.reset();
      }
    }
  }

  CHECK(!parser.has_partial_data());
  return out;
}

std::vector<std::string> build_valid_fixtures() {
  std::vector<std::string> fixtures;
  // 1. Minimal GET HTTP/1.1
  fixtures.emplace_back("GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  // 2. Leading CRLFs + percent-encoded path + query + multi-value OWS headers
  fixtures.emplace_back(
      "\r\n\r\nGET /users/john%20doe?k=1&v=2 HTTP/1.1\r\n"
      "Host: example.com:8080\r\n"
      "X-Multi: \t first \t \r\n"
      "x-multi: second\r\n"
      "\r\n");
  // 3. Bare LF
  fixtures.emplace_back("GET /bare HTTP/1.1\nHost: example.com\n\n");
  // 4. HTTP/1.0 without Host
  fixtures.emplace_back("GET /v10 HTTP/1.0\r\nUser-Agent: test\r\n\r\n");
  // 5. POST fixed binary body containing NUL and CRLF
  {
    std::string body("bin\0\r\nend", 9);
    fixtures.emplace_back(
        "POST /bin HTTP/1.1\r\nHost: localhost\r\nContent-Length: 9\r\n\r\n" + body);
  }
  // 6. POST with Expect: 100-continue + fixed body
  fixtures.emplace_back(
      "POST /exp HTTP/1.1\r\nHost: localhost\r\nExpect: 100-continue\r\n"
      "Content-Length: 5\r\n\r\nhello");
  // 7. POST chunked with extensions, binary CRLF/NUL payload, and trailers
  {
    std::string cbody("x\0\r\ny", 5);
    fixtures.emplace_back(
        "POST /chk HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5 ;ext=1\r\n" +
        cbody +
        "\r\n"
        "3\r\nabc\r\n"
        "0;end=1\r\n"
        "X-Trailer: ignored\r\n"
        "\r\n");
  }
  // 8. Valid unknown method PROPFIND
  fixtures.emplace_back("PROPFIND /dav HTTP/1.1\r\nHost: localhost\r\n\r\n");
  // 9. 3-request pipelined stream (fixed POST + chunked POST w/ trailer + GET)
  fixtures.emplace_back(
      "POST /p1 HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\nbody"
      "POST /p2 HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
      "2\r\nok\r\n0\r\nX-T: 1\r\n\r\n"
      "GET /p3 HTTP/1.1\r\nHost: a\r\n\r\n");
  return fixtures;
}

bool is_valid_error_status(int s) {
  return s == 400 || s == 413 || s == 414 || s == 431 || s == 501 || s == 505;
}

}  // namespace

TEST_CASE("every_byte_boundary_splits") {
  const auto fixtures = build_valid_fixtures();
  for (const std::string& fix : fixtures) {
    const auto ref = parse_with_chunks({std::string_view{fix}});
    REQUIRE(!ref.empty());

    // Split at every single byte index [0, fix.size()].
    for (std::size_t pos = 0; pos <= fix.size(); ++pos) {
      const std::string_view left{fix.data(), pos};
      const std::string_view right{fix.data() + pos, fix.size() - pos};
      const auto got = parse_with_chunks({left, right});
      REQUIRE(got.size() == ref.size());
      for (std::size_t i = 0; i < ref.size(); ++i) {
        CHECK(requests_equal(got[i], ref[i]));
      }
    }

    // 1-byte-at-a-time with interleaved empty feed("").
    std::vector<std::string_view> ones;
    ones.reserve(fix.size());
    for (std::size_t i = 0; i < fix.size(); ++i) {
      ones.emplace_back(fix.data() + i, 1);
    }
    const auto got1 = parse_with_chunks(ones, true);
    REQUIRE(got1.size() == ref.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
      CHECK(requests_equal(got1[i], ref[i]));
    }

    // Prime chunk sizes: 2, 3, 5, 7, 13.
    for (std::size_t step : {std::size_t{2}, std::size_t{3}, std::size_t{5}, std::size_t{7},
                             std::size_t{13}}) {
      std::vector<std::string_view> parts;
      for (std::size_t i = 0; i < fix.size(); i += step) {
        parts.emplace_back(fix.data() + i, std::min(step, fix.size() - i));
      }
      const auto got_step = parse_with_chunks(parts);
      REQUIRE(got_step.size() == ref.size());
      for (std::size_t i = 0; i < ref.size(); ++i) {
        CHECK(requests_equal(got_step[i], ref[i]));
      }
    }
  }
}

TEST_CASE("malformed_and_smuggling_matrix") {
  struct BadCase {
    std::string input;
    int status;
  };
  const std::vector<BadCase> cases = {
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n",
       400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\nContent-Length: 4\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3, 4\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: +3\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 999999999999999999999999\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\n folded\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\r\n\tfolded\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost : a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nMissingColon\r\n\r\n", 400},
      {"GET / HTTP/1.1\rHost: a\r\n\r\n", 400},
      {"GET / HTTP/1.1\r\nHost: a\rX: 1\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n5\rX", 400},
      {std::string("GET /\0 HTTP/1.1\r\nHost: a\r\n\r\n", 28), 400},
      {std::string("GET / HTTP/1.1\r\nHost: a\r\nX: \0\r\n\r\n", 33), 400},
      {"GET /a%00b HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET /a%2G HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET http://a/ HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"G@T / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET  / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET / HTTP/2.0\r\nHost: a\r\n\r\n", 505},
      {"GET / HTTP/0.9\r\nHost: a\r\n\r\n", 505},
      {"GET / HTTP/1.2\r\nHost: a\r\n\r\n", 505},
      {"GET / http/1.1\r\nHost: a\r\n\r\n", 400},
      {"GET / HTTP/1.10\r\nHost: a\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip\r\n\r\n", 501},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", 501},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked, chunked\r\n\r\n", 400},
      {"POST / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n10000000000000000\r\n",
       400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc0\r\n\r\n", 400},
      {"POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nBadTrail\r\n\r\n",
       400},
      {"\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\nGET / HTTP/1.1\r\nHost: a\r\n\r\n", 400},
  };

  for (const auto& tc : cases) {
    // Whole-buffer pass
    hs::http::RequestParser p;
    std::size_t c = 0;
    CHECK_EQ(p.feed(tc.input, c), hs::http::ParseState::Error);
    CHECK_EQ(p.error_status(), tc.status);
    CHECK(!p.error_message().empty());

    // Sticky Error with consumed == 0
    std::size_t sticky_c = 77;
    CHECK_EQ(p.feed("GET / HTTP/1.1\r\nHost: a\r\n\r\n", sticky_c), hs::http::ParseState::Error);
    CHECK_EQ(sticky_c, 0u);

    // Clean recovery after reset()
    p.reset();
    CHECK_EQ(p.feed("GET /ok HTTP/1.1\r\nHost: a\r\n\r\n", c), hs::http::ParseState::Complete);
    CHECK_EQ(p.request().path, std::string{"/ok"});

    // 1-byte-at-a-time pass
    hs::http::RequestParser p1;
    hs::http::ParseState st = hs::http::ParseState::Incomplete;
    for (std::size_t i = 0; i < tc.input.size() && st == hs::http::ParseState::Incomplete; ++i) {
      std::size_t c1 = 0;
      st = p1.feed(std::string_view{tc.input}.substr(i, 1), c1);
      if (st == hs::http::ParseState::Incomplete) {
        CHECK_EQ(c1, 1u);
      }
    }
    CHECK_EQ(st, hs::http::ParseState::Error);
    CHECK_EQ(p1.error_status(), tc.status);
    CHECK(!p1.error_message().empty());
  }
}

TEST_CASE("limit_exact_boundaries") {
  auto run_both = [](std::string_view raw, hs::http::ParserLimits lim,
                     hs::http::ParseState expect_state, int expect_err) {
    // Whole buffer
    {
      hs::http::RequestParser p(lim);
      std::size_t c = 0;
      const auto st = p.feed(raw, c);
      CHECK_EQ(st, expect_state);
      if (expect_state == hs::http::ParseState::Error) {
        CHECK_EQ(p.error_status(), expect_err);
      }
    }
    // 1-byte-at-a-time
    {
      hs::http::RequestParser p(lim);
      hs::http::ParseState st = hs::http::ParseState::Incomplete;
      for (std::size_t i = 0; i < raw.size() && st == hs::http::ParseState::Incomplete; ++i) {
        std::size_t c = 0;
        st = p.feed(raw.substr(i, 1), c);
      }
      CHECK_EQ(st, expect_state);
      if (expect_state == hs::http::ParseState::Error) {
        CHECK_EQ(p.error_status(), expect_err);
      }
    }
  };

  // max_request_line: "GET /abcd HTTP/1.1" is 18 bytes.
  {
    const std::string ok = "GET /abcd HTTP/1.1\r\nHost: a\r\n\r\n";
    const std::string bad = "GET /abcde HTTP/1.1\r\nHost: a\r\n\r\n";
    hs::http::ParserLimits lim;
    lim.max_request_line = 18;
    run_both(ok, lim, hs::http::ParseState::Complete, 0);
    run_both(bad, lim, hs::http::ParseState::Error, 414);
  }

  // max_header_bytes: "Host: a\r\n\r\n" is 11 bytes.
  {
    const std::string ok = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
    const std::string bad = "GET / HTTP/1.1\r\nHost: ab\r\n\r\n";
    hs::http::ParserLimits lim;
    lim.max_header_bytes = 11;
    run_both(ok, lim, hs::http::ParseState::Complete, 0);
    run_both(bad, lim, hs::http::ParseState::Error, 431);
  }

  // max_headers: 2 headers OK, 3 fails 431.
  {
    const std::string ok = "GET / HTTP/1.1\r\nHost: a\r\nX-1: 1\r\n\r\n";
    const std::string bad = "GET / HTTP/1.1\r\nHost: a\r\nX-1: 1\r\nX-2: 2\r\n\r\n";
    hs::http::ParserLimits lim;
    lim.max_headers = 2;
    run_both(ok, lim, hs::http::ParseState::Complete, 0);
    run_both(bad, lim, hs::http::ParseState::Error, 431);
  }

  // max_body fixed: 5 bytes OK, 6 fails 413.
  {
    const std::string ok = "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\n12345";
    const std::string bad = "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 6\r\n\r\n123456";
    hs::http::ParserLimits lim;
    lim.max_body = 5;
    run_both(ok, lim, hs::http::ParseState::Complete, 0);
    run_both(bad, lim, hs::http::ParseState::Error, 413);
  }

  // max_body chunked: 5 decoded bytes OK, 6 fails 413.
  {
    const std::string ok =
        "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nab\r\n3\r\ncde\r\n0\r\n\r\n";
    const std::string bad =
        "POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nab\r\n4\r\ncdef\r\n0\r\n\r\n";
    hs::http::ParserLimits lim;
    lim.max_body = 5;
    run_both(ok, lim, hs::http::ParseState::Complete, 0);
    run_both(bad, lim, hs::http::ParseState::Error, 413);
  }
}

TEST_CASE("deterministic_random_and_mutated_garbage") {
  std::mt19937_64 rng(0x5EED1234ULL);
  hs::http::ParserLimits lim;
  lim.max_request_line = 256;
  lim.max_header_bytes = 512;
  lim.max_headers = 16;
  lim.max_body = 1024;

  auto exercise_input = [&](const std::string& input) {
    hs::http::RequestParser parser(lim);
    std::size_t pos = 0;
    while (pos < input.size()) {
      const std::size_t chunk_len =
          std::min<std::size_t>(1 + (rng() % 32), input.size() - pos);
      std::string_view chunk{input.data() + pos, chunk_len};
      std::size_t sub = 0;
      bool errored = false;
      while (sub < chunk.size()) {
        std::size_t consumed = 0;
        const auto st = parser.feed(chunk.substr(sub), consumed);
        if (st == hs::http::ParseState::Incomplete) {
          REQUIRE(consumed > 0u);
          sub += consumed;
        } else if (st == hs::http::ParseState::Complete) {
          const auto& r = parser.request();
          CHECK(r.headers.size() <= lim.max_headers);
          CHECK(r.body.size() <= lim.max_body);
          sub += consumed;
          parser.reset();
        } else {
          CHECK(is_valid_error_status(parser.error_status()));
          CHECK(!parser.error_message().empty());
          errored = true;
          break;
        }
      }
      if (errored) {
        break;
      }
      pos += chunk_len;
    }

    // After arbitrary garbage or Error, reset() must restore clean parsing.
    parser.reset();
    std::size_t ok_c = 0;
    const std::string_view canonical = "GET / HTTP/1.1\r\nHost: ok\r\n\r\n";
    CHECK_EQ(parser.feed(canonical, ok_c), hs::http::ParseState::Complete);
    CHECK_EQ(ok_c, canonical.size());
    CHECK_EQ(parser.request().path, std::string{"/"});
  };

  // 2,000 pure random byte sequences (lengths 1..512 over 0x00..0xFF).
  for (int i = 0; i < 2000; ++i) {
    const std::size_t len = 1 + (rng() % 512);
    std::string data(len, '\0');
    for (std::size_t j = 0; j < len; ++j) {
      data[j] = static_cast<char>(rng() & 0xFFu);
    }
    exercise_input(data);
  }

  // 1,000 mutation-fuzzed variants of valid fixtures.
  const auto fixtures = build_valid_fixtures();
  const char specials[] = {'\0', '\r', '\n', ' ', '\t', ':', ';', '%', '?'};
  for (int i = 0; i < 1000; ++i) {
    std::string data = fixtures[rng() % fixtures.size()];
    const int num_muts = 1 + static_cast<int>(rng() % 5);
    for (int m = 0; m < num_muts; ++m) {
      const auto op = rng() % 4;
      if (op == 0 && !data.empty()) {
        // Flip byte
        data[rng() % data.size()] = static_cast<char>(rng() & 0xFFu);
      } else if (op == 1) {
        // Insert special byte (NUL/CR/LF/etc.)
        const std::size_t idx = data.empty() ? 0 : (rng() % (data.size() + 1));
        data.insert(idx, 1, specials[rng() % sizeof(specials)]);
      } else if (op == 2 && !data.empty()) {
        // Delete byte
        data.erase(rng() % data.size(), 1);
      } else if (!data.empty()) {
        // Truncate
        data.resize(rng() % data.size());
      }
    }
    exercise_input(data);
  }
}
