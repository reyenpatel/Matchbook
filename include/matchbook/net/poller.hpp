#pragma once

// Poller: a portable readiness event loop built on poll(2).
//
// poll() is O(number of fds) per call, which is fine for tens of connections.
// epoll (Linux) or kqueue (macOS) would scale to thousands; they could sit
// behind this same interface.

#include <cstddef>
#include <vector>

#include <poll.h>

namespace matchbook::net {

class Poller {
 public:
  struct Ready {
    int fd;
    short revents;
  };

  static constexpr short kRead = POLLIN;
  static constexpr short kWrite = POLLOUT;

  void add(int fd, short events);
  void set_events(int fd, short events);
  void remove(int fd);

  /// Waits up to timeout_ms (0 = don't wait, -1 = forever) and returns the
  /// ready descriptors. The returned list stays valid until the next wait().
  const std::vector<Ready>& wait(int timeout_ms);

  [[nodiscard]] std::size_t size() const noexcept { return fds_.size(); }

 private:
  std::vector<pollfd> fds_;
  std::vector<Ready> ready_;
};

}  // namespace matchbook::net
