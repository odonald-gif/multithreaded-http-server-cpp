#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace hs::core {

class ThreadPool {
 public:
  enum class ShutdownMode { Drain, DiscardPending };

  ThreadPool(std::size_t num_threads, std::size_t max_queue);
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;
  ThreadPool(ThreadPool&&) = delete;
  ThreadPool& operator=(ThreadPool&&) = delete;

  bool try_submit(std::function<void()> task);
  void shutdown(ShutdownMode mode = ShutdownMode::Drain);

  std::size_t thread_count() const noexcept;
  std::size_t queued() const;
  std::size_t active() const noexcept;

 private:
  void worker_loop();

  std::size_t thread_count_;
  std::size_t max_queue_;
  mutable std::mutex mutex_;
  std::mutex join_mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> queue_;
  std::vector<std::thread> workers_;
  bool stopping_ = false;
  bool discard_pending_ = false;
  std::atomic<std::size_t> active_{0};
};

}  // namespace hs::core
