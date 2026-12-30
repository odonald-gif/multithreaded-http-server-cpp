#include "hs/net/wakeup.hpp"

#include <cerrno>
#include <cstdint>
#include <sys/eventfd.h>
#include <system_error>
#include <unistd.h>

namespace hs::net {

WakeupFd::WakeupFd() : fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {
  if (fd_ < 0) {
    throw std::system_error(errno, std::generic_category(), "eventfd");
  }
}

WakeupFd::~WakeupFd() {
  if (fd_ >= 0) {
    (void)::close(fd_);
    fd_ = -1;
  }
}

int WakeupFd::fd() const noexcept {
  return fd_;
}

void WakeupFd::notify() noexcept {
  const std::uint64_t one = 1;
  while (true) {
    const ssize_t n = ::write(fd_, &one, sizeof(one));
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
}

void WakeupFd::drain() noexcept {
  std::uint64_t val = 0;
  while (true) {
    const ssize_t n = ::read(fd_, &val, sizeof(val));
    if (n > 0) {
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
}

}  // namespace hs::net
