#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace hs::test {

struct TestCase {
  std::string name;
  void (*fn)();
};

struct AbortTestException {};

std::vector<TestCase>& registry();

struct TestRegistrar {
  TestRegistrar(const char* name, void (*fn)()) {
    registry().push_back(TestCase{std::string(name), fn});
  }
};

void record_failure(const char* file, int line, std::string_view message);

template <typename T>
inline constexpr bool is_cmp_integer_v =
    std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char> &&
    !std::is_same_v<T, wchar_t> && !std::is_same_v<T, char8_t> && !std::is_same_v<T, char16_t> &&
    !std::is_same_v<T, char32_t>;

template <typename T>
struct is_optional : std::false_type {};

template <typename T>
struct is_optional<std::optional<T>> : std::true_type {};

template <typename T>
inline constexpr bool is_optional_v = is_optional<T>::value;

template <typename T>
std::string format_value(const T& value) {
  using U = std::decay_t<T>;
  if constexpr (std::is_same_v<U, bool>) {
    return value ? "true" : "false";
  } else if constexpr (std::is_same_v<U, std::nullptr_t>) {
    return "nullptr";
  } else if constexpr (std::is_same_v<U, std::nullopt_t>) {
    return "nullopt";
  } else if constexpr (is_optional_v<U>) {
    if (!value.has_value()) {
      return "nullopt";
    }
    return "optional(" + format_value(*value) + ")";
  } else if constexpr (requires(std::ostream& os, const T& x) { os << x; }) {
    std::ostringstream oss;
    oss << value;
    return oss.str();
  } else if constexpr (std::is_enum_v<U>) {
    return std::to_string(static_cast<std::underlying_type_t<U>>(value));
  } else {
    return "<unprintable>";
  }
}

template <typename L, typename R>
bool values_equal(const L& lhs, const R& rhs) {
  using UL = std::decay_t<L>;
  using UR = std::decay_t<R>;
  if constexpr (is_cmp_integer_v<UL> && is_cmp_integer_v<UR>) {
    return std::cmp_equal(lhs, rhs);
  } else {
    return lhs == rhs;
  }
}

}  // namespace hs::test

#define HS_TEST_CONCAT_IMPL(a, b) a##b
#define HS_TEST_CONCAT(a, b) HS_TEST_CONCAT_IMPL(a, b)

#define TEST_CASE(name)                                                                           \
  static void HS_TEST_CONCAT(hs_test_fn_, __LINE__)();                                            \
  [[maybe_unused]] static const ::hs::test::TestRegistrar HS_TEST_CONCAT(hs_test_reg_, __LINE__)( \
      (name), &HS_TEST_CONCAT(hs_test_fn_, __LINE__));                                            \
  static void HS_TEST_CONCAT(hs_test_fn_, __LINE__)()

#define CHECK(expr)                                                                               \
  do {                                                                                            \
    if (!(expr)) {                                                                                \
      ::hs::test::record_failure(__FILE__, __LINE__, std::string("CHECK failed: ") + #expr);      \
    }                                                                                             \
  } while (false)

#define REQUIRE(expr)                                                                             \
  do {                                                                                            \
    if (!(expr)) {                                                                                \
      ::hs::test::record_failure(__FILE__, __LINE__, std::string("REQUIRE failed: ") + #expr);    \
      throw ::hs::test::AbortTestException{};                                                     \
    }                                                                                             \
  } while (false)

#define CHECK_EQ(a, b)                                                                            \
  do {                                                                                            \
    const auto& hs_test_lhs_ = (a);                                                               \
    const auto& hs_test_rhs_ = (b);                                                               \
    if (!::hs::test::values_equal(hs_test_lhs_, hs_test_rhs_)) {                                  \
      ::hs::test::record_failure(__FILE__, __LINE__,                                              \
                                 std::string("CHECK_EQ failed: ") + #a + " == " + #b + " (" +     \
                                     ::hs::test::format_value(hs_test_lhs_) + " != " +            \
                                     ::hs::test::format_value(hs_test_rhs_) + ")");               \
    }                                                                                             \
  } while (false)

#define CHECK_THROWS_AS(expr, Type)                                                               \
  do {                                                                                            \
    bool hs_test_threw_expected_ = false;                                                         \
    bool hs_test_threw_other_ = false;                                                            \
    std::string hs_test_other_what_;                                                              \
    try {                                                                                         \
      try {                                                                                       \
        (void)(expr);                                                                             \
      } catch (const Type&) {                                                                     \
        hs_test_threw_expected_ = true;                                                           \
      }                                                                                           \
    } catch (const std::exception& hs_test_ex_) {                                                 \
      hs_test_threw_other_ = true;                                                                \
      hs_test_other_what_ = hs_test_ex_.what();                                                   \
    } catch (...) {                                                                               \
      hs_test_threw_other_ = true;                                                                \
      hs_test_other_what_ = "<non-std::exception>";                                               \
    }                                                                                             \
    if (!hs_test_threw_expected_) {                                                               \
      if (hs_test_threw_other_) {                                                                 \
        ::hs::test::record_failure(__FILE__, __LINE__,                                            \
                                   std::string("CHECK_THROWS_AS failed: ") + #expr +              \
                                       " threw unexpected exception instead of " + #Type + ": " + \
                                       hs_test_other_what_);                                      \
      } else {                                                                                    \
        ::hs::test::record_failure(__FILE__, __LINE__,                                            \
                                   std::string("CHECK_THROWS_AS failed: ") + #expr +              \
                                       " did not throw " + #Type);                                \
      }                                                                                           \
    }                                                                                             \
  } while (false)
