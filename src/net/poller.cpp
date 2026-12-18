#include "matchbook/net/poller.hpp"

#include <algorithm>
#include <cerrno>
#include <system_error>
#include <vector>

#include <poll.h>

namespace matchbook::net {

void Poller::add(int fd, short events) {
  fds_.push_back(pollfd{fd, events, 0});
}

void Poller::set_events(int fd, short events) {
  for (pollfd& p : fds_) {
    if (p.fd == fd) {
      p.events = events;
      return;
    }
  }
}

void Poller::remove(int fd) {
  std::erase_if(fds_, [fd](const pollfd& p) { return p.fd == fd; });
}

const std::vector<Poller::Ready>& Poller::wait(int timeout_ms) {
  ready_.clear();
  const int n = ::poll(fds_.data(), static_cast<nfds_t>(fds_.size()), timeout_ms);
  if (n < 0) {
    if (errno == EINTR) {
      return ready_;
    }
    throw std::system_error(errno, std::generic_category(), "poll");
  }
  for (const pollfd& p : fds_) {
    if (p.revents != 0) {
      ready_.push_back({p.fd, p.revents});
    }
  }
  return ready_;
}

}  // namespace matchbook::net
