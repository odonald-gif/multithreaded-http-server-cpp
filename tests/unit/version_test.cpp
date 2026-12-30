#include "hs/version.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

TEST_CASE("version_matches_project_version") {
  const std::string_view ver = hs::version();
  CHECK(!ver.empty());
  CHECK_EQ(ver, std::string_view{"0.1.0"});
  CHECK_EQ(ver, std::string_view{HS_VERSION});
}

TEST_CASE("version_has_semver_format") {
  const std::string_view ver = hs::version();
  const auto dot_count = std::count(ver.begin(), ver.end(), '.');
  CHECK_EQ(dot_count, 2);

  const auto first_dot = ver.find('.');
  const auto second_dot = ver.find('.', first_dot + 1);
  REQUIRE(first_dot != std::string_view::npos);
  REQUIRE(second_dot != std::string_view::npos);

  const auto is_digits = [](std::string_view s) {
    if (s.empty()) {
      return false;
    }
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
  };

  CHECK(is_digits(ver.substr(0, first_dot)));
  CHECK(is_digits(ver.substr(first_dot + 1, second_dot - first_dot - 1)));
  CHECK(is_digits(ver.substr(second_dot + 1)));
}
