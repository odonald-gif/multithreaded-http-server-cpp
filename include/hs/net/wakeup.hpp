#pragma once

namespace hs::net {

class WakeupFd {
 public:
  WakeupFd();
  ~WakeupFd();

  WakeupFd(const WakeupFd&) = delete;
  WakeupFd& operator=(const WakeupFd&) = delete;
  WakeupFd(WakeupFd&&) = delete;
  WakeupFd& operator=(WakeupFd&&) = delete;

  int fd() const noexcept;
  void notify() noexcept;
  void drain() noexcept;

 private:
  int fd_ = -1;
};

}  // namespace hs::net
