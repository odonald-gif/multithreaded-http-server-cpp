#include "hs/core/thread_pool.hpp"
#include "hs/util/logger.hpp"
#include "test_harness.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct LoggerGuard {
  LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
  ~LoggerGuard() {
    auto& logger = hs::util::Logger::instance();
    logger.set_level(hs::util::LogLevel::Info);
    logger.set_sink(nullptr);
  }
};

}  // namespace

TEST_CASE("multi_producer_drain_accounting") {
  hs::core::ThreadPool pool(4, 32);
  std::atomic<std::size_t> accepted{0};
  std::atomic<std::size_t> executed{0};

  constexpr int kProducers = 8;
  constexpr int kAttempts = 2000;
  std::vector<std::thread> producers;
  producers.reserve(kProducers);

  for (int p = 0; p < kProducers; ++p) {
    producers.emplace_back([&]() {
      for (int i = 0; i < kAttempts; ++i) {
        if (pool.try_submit([&]() { executed.fetch_add(1, std::memory_order_relaxed); })) {
          accepted.fetch_add(1, std::memory_order_relaxed);
        } else {
          std::this_thread::yield();
        }
      }
    });
  }

  for (auto& t : producers) {
    t.join();
  }
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  CHECK(accepted.load() > 0u);
  CHECK_EQ(executed.load(), accepted.load());
  CHECK_EQ(pool.queued(), 0u);
  CHECK_EQ(pool.active(), 0u);
}

TEST_CASE("submit_racing_with_drain_shutdown") {
  for (int iter = 0; iter < 30; ++iter) {
    hs::core::ThreadPool pool(4, 64);
    std::atomic<std::size_t> accepted{0};
    std::atomic<std::size_t> executed{0};
    std::atomic<bool> stop_producers{false};

    std::vector<std::thread> producers;
    producers.reserve(4);
    for (int p = 0; p < 4; ++p) {
      producers.emplace_back([&]() {
        int rejected_streak = 0;
        while (!stop_producers.load(std::memory_order_acquire) && rejected_streak < 64) {
          if (pool.try_submit([&]() { executed.fetch_add(1, std::memory_order_relaxed); })) {
            accepted.fetch_add(1, std::memory_order_relaxed);
            rejected_streak = 0;
          } else {
            ++rejected_streak;
            std::this_thread::yield();
          }
        }
      });
    }

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds{2};
    while (accepted.load(std::memory_order_relaxed) < 16u &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::yield();
    }

    pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);
    stop_producers.store(true, std::memory_order_release);

    for (auto& t : producers) {
      t.join();
    }

    CHECK_EQ(executed.load(), accepted.load());
    CHECK_EQ(pool.queued(), 0u);
    CHECK_EQ(pool.active(), 0u);
    CHECK(!pool.try_submit([]() {}));
  }
}

TEST_CASE("concurrent_discard_shutdown_and_double_shutdown") {
  for (int iter = 0; iter < 30; ++iter) {
    hs::core::ThreadPool pool(4, 64);
    std::atomic<std::size_t> accepted{0};
    std::atomic<std::size_t> executed{0};
    std::atomic<bool> stop_producers{false};

    std::vector<std::thread> producers;
    producers.reserve(4);
    for (int p = 0; p < 4; ++p) {
      producers.emplace_back([&]() {
        int rejected_streak = 0;
        while (!stop_producers.load(std::memory_order_acquire) && rejected_streak < 64) {
          if (pool.try_submit([&]() { executed.fetch_add(1, std::memory_order_relaxed); })) {
            accepted.fetch_add(1, std::memory_order_relaxed);
            rejected_streak = 0;
          } else {
            ++rejected_streak;
            std::this_thread::yield();
          }
        }
      });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds{1});

    std::thread s1([&]() { pool.shutdown(hs::core::ThreadPool::ShutdownMode::DiscardPending); });
    std::thread s2([&]() { pool.shutdown(hs::core::ThreadPool::ShutdownMode::DiscardPending); });
    std::this_thread::yield();
    pool.shutdown(hs::core::ThreadPool::ShutdownMode::DiscardPending);

    s1.join();
    s2.join();
    stop_producers.store(true, std::memory_order_release);
    for (auto& t : producers) {
      t.join();
    }

    CHECK(executed.load() <= accepted.load());
    CHECK_EQ(pool.queued(), 0u);
    CHECK_EQ(pool.active(), 0u);
  }
}

TEST_CASE("exceptions_and_observers_under_contention") {
  LoggerGuard log_guard;
  std::atomic<std::size_t> logged_errors{0};
  hs::util::Logger::instance().set_sink([&](std::string_view line) {
    if (line.find("[ERROR]") != std::string_view::npos) {
      logged_errors.fetch_add(1, std::memory_order_relaxed);
    }
  });

  hs::core::ThreadPool pool(4, 48);
  std::atomic<std::size_t> accepted{0};
  std::atomic<std::size_t> ok_count{0};
  std::atomic<std::size_t> threw_count{0};
  std::atomic<bool> done{false};

  std::thread observer([&]() {
    while (!done.load(std::memory_order_acquire)) {
      const auto tc = pool.thread_count();
      const auto q = pool.queued();
      const auto a = pool.active();
      CHECK_EQ(tc, 4u);
      CHECK(q <= 48u);
      CHECK(a <= 4u);
      std::this_thread::yield();
    }
  });

  std::vector<std::thread> producers;
  producers.reserve(4);
  for (int p = 0; p < 4; ++p) {
    producers.emplace_back([&]() {
      for (int i = 0; i < 500; ++i) {
        const bool should_throw = ((i % 5) == 0);
        if (pool.try_submit([&, should_throw]() {
              if (should_throw) {
                threw_count.fetch_add(1, std::memory_order_relaxed);
                throw std::runtime_error("stress exception");
              }
              ok_count.fetch_add(1, std::memory_order_relaxed);
            })) {
          accepted.fetch_add(1, std::memory_order_relaxed);
        } else {
          std::this_thread::yield();
        }
      }
    });
  }

  for (auto& t : producers) {
    t.join();
  }
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);
  done.store(true, std::memory_order_release);
  observer.join();

  CHECK(accepted.load() > 0u);
  CHECK_EQ(ok_count.load() + threw_count.load(), accepted.load());
  CHECK(logged_errors.load() >= threw_count.load());
  CHECK_EQ(pool.queued(), 0u);
  CHECK_EQ(pool.active(), 0u);
}
