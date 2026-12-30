#include "hs/core/thread_pool.hpp"
#include "hs/util/logger.hpp"
#include "test_harness.hpp"

#include <atomic>
#include <future>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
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

TEST_CASE("thread_pool_construction_and_empty_task") {
  CHECK_THROWS_AS(hs::core::ThreadPool(2, 0), std::invalid_argument);

  hs::core::ThreadPool auto_pool(0, 8);
  CHECK(auto_pool.thread_count() >= 1u);
  CHECK(!auto_pool.try_submit(std::function<void()>{}));
  CHECK_EQ(auto_pool.queued(), 0u);
  CHECK_EQ(auto_pool.active(), 0u);
  auto_pool.shutdown();
}

TEST_CASE("thread_pool_fifo_and_backpressure") {
  hs::core::ThreadPool pool(1, 2);
  CHECK_EQ(pool.thread_count(), 1u);

  std::promise<void> started;
  std::promise<void> release;
  auto release_fut = release.get_future().share();

  REQUIRE(pool.try_submit([&]() {
    started.set_value();
    release_fut.wait();
  }));
  started.get_future().wait();

  CHECK_EQ(pool.active(), 1u);

  std::vector<int> order;
  std::mutex order_mu;
  CHECK(pool.try_submit([&]() {
    std::lock_guard<std::mutex> lock(order_mu);
    order.push_back(1);
  }));
  CHECK(pool.try_submit([&]() {
    std::lock_guard<std::mutex> lock(order_mu);
    order.push_back(2);
  }));
  CHECK_EQ(pool.queued(), 2u);

  // Queue is now full (max_queue == 2); 3rd task must be rejected immediately.
  CHECK(!pool.try_submit([&]() {
    std::lock_guard<std::mutex> lock(order_mu);
    order.push_back(3);
  }));

  release.set_value();
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  CHECK_EQ(pool.queued(), 0u);
  CHECK_EQ(pool.active(), 0u);
  REQUIRE(order.size() == 2u);
  CHECK_EQ(order[0], 1);
  CHECK_EQ(order[1], 2);

  // Subsequent try_submit after shutdown must fail.
  CHECK(!pool.try_submit([]() {}));
}

TEST_CASE("thread_pool_exception_containment_and_logging") {
  LoggerGuard log_guard;
  std::vector<std::string> errors;
  hs::util::Logger::instance().set_sink(
      [&](std::string_view line) { errors.emplace_back(line); });

  hs::core::ThreadPool pool(1, 8);
  std::atomic<int> after_count{0};

  CHECK(pool.try_submit([]() { throw std::runtime_error("boom std"); }));
  CHECK(pool.try_submit([]() { throw 42; }));
  CHECK(pool.try_submit([&]() { after_count.fetch_add(1, std::memory_order_relaxed); }));

  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);

  CHECK_EQ(after_count.load(), 1);
  CHECK_EQ(pool.active(), 0u);
  REQUIRE(errors.size() >= 2u);
  CHECK(errors[0].find("boom std") != std::string::npos);
  CHECK(errors[1].find("unknown exception") != std::string::npos);
}

TEST_CASE("thread_pool_discard_pending_and_idempotent_shutdown") {
  hs::core::ThreadPool pool(1, 8);

  std::promise<void> started;
  std::promise<void> release;
  auto release_fut = release.get_future().share();
  std::atomic<int> running_done{0};
  std::atomic<int> pending_ran{0};

  REQUIRE(pool.try_submit([&]() {
    started.set_value();
    release_fut.wait();
    running_done.fetch_add(1, std::memory_order_relaxed);
  }));
  started.get_future().wait();

  for (int i = 0; i < 5; ++i) {
    CHECK(pool.try_submit([&]() { pending_ran.fetch_add(1, std::memory_order_relaxed); }));
  }
  CHECK_EQ(pool.queued(), 5u);

  std::thread releaser([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    release.set_value();
  });

  pool.shutdown(hs::core::ThreadPool::ShutdownMode::DiscardPending);
  releaser.join();

  CHECK_EQ(running_done.load(), 1);
  CHECK_EQ(pending_ran.load(), 0);
  CHECK_EQ(pool.queued(), 0u);
  CHECK_EQ(pool.active(), 0u);

  // Repeated shutdown calls are idempotent.
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::Drain);
  pool.shutdown(hs::core::ThreadPool::ShutdownMode::DiscardPending);
}

TEST_CASE("thread_pool_self_shutdown_throws") {
  hs::core::ThreadPool pool(1, 4);
  std::promise<bool> threw_logic_error;

  REQUIRE(pool.try_submit([&]() {
    bool ok = false;
    try {
      pool.shutdown();
    } catch (const std::logic_error&) {
      ok = true;
    }
    threw_logic_error.set_value(ok);
  }));

  CHECK(threw_logic_error.get_future().get());
  pool.shutdown();
}
