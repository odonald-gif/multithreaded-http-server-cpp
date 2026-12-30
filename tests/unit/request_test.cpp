#include "hs/http/request.hpp"
#include "test_harness.hpp"

#include <string>
#include <string_view>

TEST_CASE("request_method_and_version") {
  CHECK_EQ(hs::http::to_string(hs::http::Method::Get), std::string_view{"GET"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Head), std::string_view{"HEAD"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Post), std::string_view{"POST"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Put), std::string_view{"PUT"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Delete), std::string_view{"DELETE"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Patch), std::string_view{"PATCH"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Options), std::string_view{"OPTIONS"});
  CHECK_EQ(hs::http::to_string(hs::http::Method::Unknown), std::string_view{"UNKNOWN"});

  CHECK_EQ(hs::http::method_from_string("GET"), hs::http::Method::Get);
  CHECK_EQ(hs::http::method_from_string("HEAD"), hs::http::Method::Head);
  CHECK_EQ(hs::http::method_from_string("POST"), hs::http::Method::Post);
  CHECK_EQ(hs::http::method_from_string("PUT"), hs::http::Method::Put);
  CHECK_EQ(hs::http::method_from_string("DELETE"), hs::http::Method::Delete);
  CHECK_EQ(hs::http::method_from_string("PATCH"), hs::http::Method::Patch);
  CHECK_EQ(hs::http::method_from_string("OPTIONS"), hs::http::Method::Options);

  CHECK_EQ(hs::http::method_from_string("get"), hs::http::Method::Unknown);
  CHECK_EQ(hs::http::method_from_string("Post"), hs::http::Method::Unknown);
  CHECK_EQ(hs::http::method_from_string("GET "), hs::http::Method::Unknown);
  CHECK_EQ(hs::http::method_from_string("PROPFIND"), hs::http::Method::Unknown);
  CHECK_EQ(hs::http::method_from_string(""), hs::http::Method::Unknown);

  hs::http::Version v;
  CHECK_EQ(v.major, 1);
  CHECK_EQ(v.minor, 1);
  CHECK(v == (hs::http::Version{1, 1}));
  CHECK(v != (hs::http::Version{1, 0}));
}

TEST_CASE("request_percent_decode") {
  auto d1 = hs::http::percent_decode("/plain/ascii+plus");
  REQUIRE(d1.has_value());
  CHECK_EQ(*d1, std::string{"/plain/ascii+plus"});

  auto d2 = hs::http::percent_decode("hello%20world%2F%2f");
  REQUIRE(d2.has_value());
  CHECK_EQ(*d2, std::string{"hello world//"});

  auto d3 = hs::http::percent_decode("caf%C3%A9");
  REQUIRE(d3.has_value());
  CHECK_EQ(*d3, std::string{"caf\xC3\xA9"});

  // Single-pass decode: %2520 decodes to %20, never to space.
  auto d4 = hs::http::percent_decode("%2520%252F");
  REQUIRE(d4.has_value());
  CHECK_EQ(*d4, std::string{"%20%2F"});

  // Invalid / dangerous encodings rejected.
  CHECK(!hs::http::percent_decode("%").has_value());
  CHECK(!hs::http::percent_decode("%2").has_value());
  CHECK(!hs::http::percent_decode("/foo%").has_value());
  CHECK(!hs::http::percent_decode("/foo%2").has_value());
  CHECK(!hs::http::percent_decode("%GG").has_value());
  CHECK(!hs::http::percent_decode("%2Z").has_value());
  CHECK(!hs::http::percent_decode("%00").has_value());
  CHECK(!hs::http::percent_decode("/a%00b").has_value());
  CHECK(!hs::http::percent_decode(std::string_view{"/a\0b", 4}).has_value());
}

TEST_CASE("request_split_target") {
  std::string path;
  std::string query;

  CHECK(hs::http::split_target("/", path, query));
  CHECK_EQ(path, std::string{"/"});
  CHECK_EQ(query, std::string{""});

  CHECK(hs::http::split_target("/users/42", path, query));
  CHECK_EQ(path, std::string{"/users/42"});
  CHECK_EQ(query, std::string{""});

  CHECK(hs::http::split_target("/search?q=a+b&p=1", path, query));
  CHECK_EQ(path, std::string{"/search"});
  CHECK_EQ(query, std::string{"q=a+b&p=1"});

  CHECK(hs::http::split_target("/a?b?c", path, query));
  CHECK_EQ(path, std::string{"/a"});
  CHECK_EQ(query, std::string{"b?c"});

  CHECK(hs::http::split_target("/a?", path, query));
  CHECK_EQ(path, std::string{"/a"});
  CHECK_EQ(query, std::string{""});

  // Path percent-decoded; query kept raw without decoding.
  CHECK(hs::http::split_target("/users/john%20doe?raw=%ZZ", path, query));
  CHECK_EQ(path, std::string{"/users/john doe"});
  CHECK_EQ(query, std::string{"raw=%ZZ"});

  // On failure, path and query remain unmodified.
  path = "/sentinel";
  query = "keep=1";
  const std::string_view bad_targets[] = {
      "",
      "*",
      "http://example.com/x",
      "example.com:80",
      "rel/path",
      "/bad%2G",
      "/bad%00",
      "/a b",
      "/a#frag",
      "/a\x01" "b",
      "/a\x7F" "b",
  };
  for (auto bad : bad_targets) {
    CHECK(!hs::http::split_target(bad, path, query));
    CHECK_EQ(path, std::string{"/sentinel"});
    CHECK_EQ(query, std::string{"keep=1"});
  }
}
