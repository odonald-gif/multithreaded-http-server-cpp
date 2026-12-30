#include "hs/core/thread_pool.hpp"
#include "hs/util/logger.hpp"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

namespace hs::core {

namespace {

thread_local const ThreadPool* g_current_worker_pool = nullptr;

struct CurrentPoolGuard {
  const ThreadPool* prev;
  explicit CurrentPoolGuard(const ThreadPool* pool) noexcept : prev(g_current_worker_pool) {
    g_current_worker_pool = pool;
  }
  ~CurrentPoolGuard() {
    g_current_worker_pool = prev;
  }
};

}  // namespace

ThreadPool::ThreadPool(std::size_t num_threads, std::size_t max_queue)
    : thread_count_(num_threads == 0
                        ? std::max<std::size_t>(1, std::thread::hardware_concurrency())
                        : num_threads),
      max_queue_(max_queue) {
  if (max_queue == 0) {
    throw std::invalid_argument("ThreadPool max_queue must be >= 1");
  }

  workers_.reserve(thread_count_);
  try {
    for (std::size_t i = 0; i < thread_count_; ++i) {
      workers_.emplace_back(&ThreadPool::worker_loop, this);
    }
  } catch (...) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
      discard_pending_ = true;
    }
    cv_.notify_all();
    for (auto& w : workers_) {
      if (w.joinable()) {
        w.join();
      }
    }
    throw;
  }
}

ThreadPool::~ThreadPool() {
  try {
    shutdown(ShutdownMode::Drain);
  } catch (...) {
    // Destructor must never throw.
  }
}

bool ThreadPool::try_submit(std::function<void()> task) {
  if (!task) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || queue_.size() >= max_queue_) {
      return false;
    }
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
  return true;
}

void ThreadPool::shutdown(ShutdownMode mode) {
  if (g_current_worker_pool == this) {
    throw std::logic_error("ThreadPool::shutdown cannot be called from a worker thread");
  }

  std::deque<std::function<void()>> discarded;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    if (mode == ShutdownMode::DiscardPending) {
      discard_pending_ = true;
      discarded.swap(queue_);
    }
  }
  discarded.clear();
  cv_.notify_all();

  std::lock_guard<std::mutex> join_lock(join_mutex_);
  for (auto& w : workers_) {
    if (w.joinable()) {
      w.join();
    }
  }
}

std::size_t ThreadPool::thread_count() const noexcept {
  return thread_count_;
}

std::size_t ThreadPool::queued() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return queue_.size();
}

std::size_t ThreadPool::active() const noexcept {
  return active_.load(std::memory_order_acquire);
}

void ThreadPool::worker_loop() {
  CurrentPoolGuard guard(this);
  while (true) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_ && (discard_pending_ || queue_.empty())) {
        return;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
      active_.fetch_add(1, std::memory_order_acq_rel);
    }

    try {
      task();
    } catch (const std::exception& ex) {
      hs::util::log_error(std::string("ThreadPool task threw: ") + ex.what());
    } catch (...) {
      hs::util::log_error("ThreadPool task threw unknown exception");
    }

    // Destroy captured task state before decrementing active_.
    task = nullptr;
    active_.fetch_sub(1, std::memory_order_release);
  }
}

}  // namespace hs::core
