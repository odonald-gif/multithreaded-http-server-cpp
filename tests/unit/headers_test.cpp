#include "hs/http/headers.hpp"
#include "test_harness.hpp"

#include <string>
#include <string_view>
#include <vector>

TEST_CASE("headers_iequals") {
  CHECK(hs::http::iequals("", ""));
  CHECK(hs::http::iequals("Content-Type", "content-type"));
  CHECK(hs::http::iequals("HOST", "host"));
  CHECK(!hs::http::iequals("Host", "Hosts"));
  CHECK(!hs::http::iequals("a", ""));

  // Non-ASCII bytes (>= 0x80) must never be case-folded.
  const std::string s1(1, static_cast<char>(0xC0));
  const std::string s2(1, static_cast<char>(0xE0));
  CHECK(!hs::http::iequals(s1, s2));
  CHECK(hs::http::iequals(s1, s1));

  // Embedded NUL bytes handled via explicit string_view length.
  const std::string_view n1("a\0B", 3);
  const std::string_view n2("A\0b", 3);
  const std::string_view n3("a\0c", 3);
  CHECK(hs::http::iequals(n1, n2));
  CHECK(!hs::http::iequals(n1, n3));
}

TEST_CASE("headers_add_get_set_erase_order") {
  hs::http::Headers h;
  CHECK(h.empty());
  CHECK_EQ(h.size(), 0u);
  CHECK(!h.contains("Host"));
  CHECK(!h.get("Host").has_value());
  CHECK_EQ(h.erase("Host"), 0u);

  h.add("Host", "example.com");
  h.add("X-Multi", "one");
  h.add("x-multi", "two");
  h.add("Accept", "*/*");

  CHECK(!h.empty());
  CHECK_EQ(h.size(), 4u);
  CHECK(h.contains("host"));
  CHECK_EQ(h.get("HOST").value_or(""), std::string_view{"example.com"});
  CHECK_EQ(h.get("X-MULTI").value_or(""), std::string_view{"one"});

  const auto all = h.get_all("x-MULTI");
  REQUIRE(all.size() == 2u);
  CHECK_EQ(all[0], std::string_view{"one"});
  CHECK_EQ(all[1], std::string_view{"two"});

  // set() replaces at first matching slot and collapses duplicates.
  h.set("X-Multi-New", "added");
  CHECK_EQ(h.size(), 5u);

  h.set("X-MULTI", "collapsed");
  CHECK_EQ(h.size(), 4u);
  const auto all2 = h.get_all("x-multi");
  REQUIRE(all2.size() == 1u);
  CHECK_EQ(all2[0], std::string_view{"collapsed"});

  // Verify insertion order preserved.
  std::vector<std::string> names;
  for (const auto& [k, v] : h) {
    (void)v;
    names.push_back(k);
  }
  REQUIRE(names.size() == 4u);
  CHECK_EQ(names[0], std::string{"Host"});
  CHECK_EQ(names[1], std::string{"X-MULTI"});
  CHECK_EQ(names[2], std::string{"Accept"});
  CHECK_EQ(names[3], std::string{"X-Multi-New"});

  // erase() removes all matching entries and preserves remaining order.
  h.add("accept", "text/plain");
  CHECK_EQ(h.erase("ACCEPT"), 2u);
  CHECK(!h.contains("Accept"));
  CHECK_EQ(h.size(), 3u);
  CHECK_EQ(h.erase("Nonexistent"), 0u);
}

TEST_CASE("headers_has_token") {
  hs::http::Headers h;
  CHECK(!h.has_token("Connection", "close"));

  h.add("Connection", ", \t , Keep-Alive , \t ");
  h.add("connection", "x-close, close-now, Upgrade");

  CHECK(h.has_token("Connection", "keep-alive"));
  CHECK(h.has_token("CONNECTION", "UPGRADE"));
  CHECK(!h.has_token("Connection", "close"));
  CHECK(!h.has_token("Connection", ""));

  // Only SP and HTAB are trimmed, never VT/FF/CR/LF.
  h.add("X-Tok", "\vclose");
  CHECK(!h.has_token("X-Tok", "close"));

  h.add("Connection", "CLOSE");
  CHECK(h.has_token("connection", "close"));
}
