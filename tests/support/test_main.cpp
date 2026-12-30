#include "test_harness.hpp"

#include <cstddef>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace hs::test {

namespace {
std::mutex g_failure_mutex;
std::size_t g_current_failures = 0;
}  // namespace

std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}

void record_failure(const char* file, int line, std::string_view message) {
  std::lock_guard<std::mutex> lock(g_failure_mutex);
  ++g_current_failures;
  std::cerr << file << ':' << line << ": " << message << '\n';
  std::cerr.flush();
}

}  // namespace hs::test

int main(int argc, char* argv[]) {
  const std::string_view filter =
      (argc > 1 && argv[1] != nullptr) ? std::string_view{argv[1]} : std::string_view{};

  std::size_t passed = 0;
  std::size_t failed = 0;

  for (const auto& tc : hs::test::registry()) {
    if (!filter.empty() && tc.name.find(filter) == std::string::npos) {
      continue;
    }

    {
      std::lock_guard<std::mutex> lock(hs::test::g_failure_mutex);
      hs::test::g_current_failures = 0;
    }

    try {
      tc.fn();
    } catch (const hs::test::AbortTestException&) {
      // Expected on REQUIRE failure.
    } catch (const std::exception& ex) {
      hs::test::record_failure("<test_main>", 0,
                               std::string("Uncaught std::exception: ") + ex.what());
    } catch (...) {
      hs::test::record_failure("<test_main>", 0, "Uncaught unknown exception");
    }

    std::size_t failures = 0;
    {
      std::lock_guard<std::mutex> lock(hs::test::g_failure_mutex);
      failures = hs::test::g_current_failures;
    }

    if (failures == 0) {
      ++passed;
      std::cout << "[PASS] " << tc.name << '\n';
    } else {
      ++failed;
      std::cout << "[FAIL] " << tc.name << '\n';
    }
    std::cout.flush();
  }

  std::cout << passed << " passed, " << failed << " failed\n";
  std::cout.flush();
  return (failed == 0 && passed > 0) ? 0 : 1;
}
