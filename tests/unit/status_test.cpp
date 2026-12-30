#include "hs/http/status.hpp"
#include "test_harness.hpp"

#include <string_view>

TEST_CASE("status_reason_phrases_all_31_and_fallback") {
  CHECK_EQ(hs::http::reason_phrase(100), std::string_view{"Continue"});
  CHECK_EQ(hs::http::reason_phrase(101), std::string_view{"Switching Protocols"});
  CHECK_EQ(hs::http::reason_phrase(200), std::string_view{"OK"});
  CHECK_EQ(hs::http::reason_phrase(201), std::string_view{"Created"});
  CHECK_EQ(hs::http::reason_phrase(202), std::string_view{"Accepted"});
  CHECK_EQ(hs::http::reason_phrase(204), std::string_view{"No Content"});
  CHECK_EQ(hs::http::reason_phrase(206), std::string_view{"Partial Content"});
  CHECK_EQ(hs::http::reason_phrase(301), std::string_view{"Moved Permanently"});
  CHECK_EQ(hs::http::reason_phrase(302), std::string_view{"Found"});
  CHECK_EQ(hs::http::reason_phrase(303), std::string_view{"See Other"});
  CHECK_EQ(hs::http::reason_phrase(304), std::string_view{"Not Modified"});
  CHECK_EQ(hs::http::reason_phrase(307), std::string_view{"Temporary Redirect"});
  CHECK_EQ(hs::http::reason_phrase(308), std::string_view{"Permanent Redirect"});
  CHECK_EQ(hs::http::reason_phrase(400), std::string_view{"Bad Request"});
  CHECK_EQ(hs::http::reason_phrase(401), std::string_view{"Unauthorized"});
  CHECK_EQ(hs::http::reason_phrase(403), std::string_view{"Forbidden"});
  CHECK_EQ(hs::http::reason_phrase(404), std::string_view{"Not Found"});
  CHECK_EQ(hs::http::reason_phrase(405), std::string_view{"Method Not Allowed"});
  CHECK_EQ(hs::http::reason_phrase(408), std::string_view{"Request Timeout"});
  CHECK_EQ(hs::http::reason_phrase(411), std::string_view{"Length Required"});
  CHECK_EQ(hs::http::reason_phrase(413), std::string_view{"Payload Too Large"});
  CHECK_EQ(hs::http::reason_phrase(414), std::string_view{"URI Too Long"});
  CHECK_EQ(hs::http::reason_phrase(415), std::string_view{"Unsupported Media Type"});
  CHECK_EQ(hs::http::reason_phrase(417), std::string_view{"Expectation Failed"});
  CHECK_EQ(hs::http::reason_phrase(426), std::string_view{"Upgrade Required"});
  CHECK_EQ(hs::http::reason_phrase(429), std::string_view{"Too Many Requests"});
  CHECK_EQ(hs::http::reason_phrase(431), std::string_view{"Request Header Fields Too Large"});
  CHECK_EQ(hs::http::reason_phrase(500), std::string_view{"Internal Server Error"});
  CHECK_EQ(hs::http::reason_phrase(501), std::string_view{"Not Implemented"});
  CHECK_EQ(hs::http::reason_phrase(503), std::string_view{"Service Unavailable"});
  CHECK_EQ(hs::http::reason_phrase(505), std::string_view{"HTTP Version Not Supported"});

  for (int unmapped : {-1, 0, 99, 102, 299, 418, 599, 1000}) {
    CHECK_EQ(hs::http::reason_phrase(unmapped), std::string_view{"Unknown"});
  }
}

TEST_CASE("status_allows_body_rules") {
  for (int code : {100, 101, 102, 199, 204, 304}) {
    CHECK(!hs::http::status_allows_body(code));
  }
  for (int code : {99, 200, 201, 202, 206, 301, 302, 303, 307, 308, 400, 404, 500, 503}) {
    CHECK(hs::http::status_allows_body(code));
  }
}
