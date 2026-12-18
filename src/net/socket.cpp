#include "matchbook/net/socket.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <string>
#include <system_error>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

namespace matchbook::net {
namespace {

[[noreturn]] void throw_errno(const char* what) {
  throw std::system_error(errno, std::generic_category(), what);
}

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;  // Linux: suppress SIGPIPE per call
#else
constexpr int kSendFlags = 0;  // macOS: SO_NOSIGPIPE is set on the socket instead
#endif

void set_nosigpipe([[maybe_unused]] int fd) {
#ifdef SO_NOSIGPIPE
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

sockaddr_in make_addr(const std::string& host, std::uint16_t port) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) {
      throw std::system_error(EINVAL, std::generic_category(), "cannot resolve " + host);
    }
    addr.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;  // NOLINT
    ::freeaddrinfo(res);
  }
  return addr;
}

bool is_multicast(const sockaddr_in& a) {
  return (ntohl(a.sin_addr.s_addr) & 0xF0000000U) == 0xE0000000U;  // 224.0.0.0/4
}

sockaddr* as_sockaddr(sockaddr_in* a) {
  return reinterpret_cast<sockaddr*>(a);
}  // NOLINT

}  // namespace

void Fd::reset(int fd) noexcept {
  if (fd_ >= 0) {
    ::close(fd_);
  }
  fd_ = fd;
}

void set_nonblocking(int fd) {
  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {  // NOLINT(hicpp-signed-bitwise)
    throw_errno("fcntl(O_NONBLOCK)");
  }
}

void set_nodelay(int fd) {
  int one = 1;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

Fd listen_tcp(std::uint16_t port, bool loopback_only) {
  Fd fd(::socket(AF_INET, SOCK_STREAM, 0));
  if (!fd.valid()) {
    throw_errno("socket");
  }
  int one = 1;
  ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
  if (::bind(fd.get(), as_sockaddr(&addr), sizeof(addr)) < 0) {
    throw_errno("bind");
  }
  if (::listen(fd.get(), 128) < 0) {
    throw_errno("listen");
  }
  set_nonblocking(fd.get());
  return fd;
}

Fd accept_tcp(int listen_fd) {
  Fd fd(::accept(listen_fd, nullptr, nullptr));
  if (!fd.valid()) {
    return fd;
  }
  set_nonblocking(fd.get());
  set_nodelay(fd.get());
  set_nosigpipe(fd.get());
  return fd;
}

Fd connect_tcp(const std::string& host, std::uint16_t port) {
  sockaddr_in addr = make_addr(host, port);
  Fd fd(::socket(AF_INET, SOCK_STREAM, 0));
  if (!fd.valid()) {
    throw_errno("socket");
  }
  if (::connect(fd.get(), as_sockaddr(&addr), sizeof(addr)) < 0) {
    throw_errno("connect");
  }
  set_nonblocking(fd.get());
  set_nodelay(fd.get());
  set_nosigpipe(fd.get());
  return fd;
}

std::uint16_t local_port(int fd) {
  sockaddr_in addr{};
  socklen_t len = sizeof(addr);
  if (::getsockname(fd, as_sockaddr(&addr), &len) < 0) {
    throw_errno("getsockname");
  }
  return ntohs(addr.sin_port);
}

IoResult read_some(int fd, std::span<std::uint8_t> buf) noexcept {
  IoResult r;
  const ssize_t n = ::recv(fd, buf.data(), buf.size(), 0);
  if (n > 0) {
    r.bytes = static_cast<std::size_t>(n);
  } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
    r.would_block = true;
  } else {
    r.closed = true;  // orderly shutdown (n == 0) or a fatal error
  }
  return r;
}

IoResult write_some(int fd, std::span<const std::uint8_t> buf) noexcept {
  IoResult r;
  const ssize_t n = ::send(fd, buf.data(), buf.size(), kSendFlags);
  if (n >= 0) {
    r.bytes = static_cast<std::size_t>(n);
    r.would_block = r.bytes < buf.size();
  } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
    r.would_block = true;
  } else {
    r.closed = true;
  }
  return r;
}

Fd udp_sender(const std::string& group, std::uint16_t port) {
  sockaddr_in addr = make_addr(group, port);
  Fd fd(::socket(AF_INET, SOCK_DGRAM, 0));
  if (!fd.valid()) {
    throw_errno("socket(udp)");
  }
  if (is_multicast(addr)) {
    in_addr iface{};
    iface.s_addr = htonl(INADDR_LOOPBACK);
    ::setsockopt(fd.get(), IPPROTO_IP, IP_MULTICAST_IF, &iface, sizeof(iface));
    unsigned char loop = 1;
    ::setsockopt(fd.get(), IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
    unsigned char ttl = 0;  // never leave this host
    ::setsockopt(fd.get(), IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
  }
  int sndbuf = 4 << 20;
  ::setsockopt(fd.get(), SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
  if (::connect(fd.get(), as_sockaddr(&addr), sizeof(addr)) < 0) {
    throw_errno("connect(udp)");
  }
  set_nonblocking(fd.get());
  return fd;
}

Fd udp_receiver(const std::string& group, std::uint16_t port) {
  const sockaddr_in group_addr = make_addr(group, port);
  Fd fd(::socket(AF_INET, SOCK_DGRAM, 0));
  if (!fd.valid()) {
    throw_errno("socket(udp)");
  }
  int one = 1;
  ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
  ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
  int rcvbuf = 8 << 20;
  ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
  sockaddr_in bind_addr{};
  bind_addr.sin_family = AF_INET;
  bind_addr.sin_port = htons(port);
  bind_addr.sin_addr.s_addr =
      is_multicast(group_addr) ? htonl(INADDR_ANY) : group_addr.sin_addr.s_addr;
  if (::bind(fd.get(), as_sockaddr(&bind_addr), sizeof(bind_addr)) < 0) {
    throw_errno("bind(udp)");
  }
  if (is_multicast(group_addr)) {
    ip_mreq mreq{};
    mreq.imr_multiaddr = group_addr.sin_addr;
    mreq.imr_interface.s_addr = htonl(INADDR_LOOPBACK);
    if (::setsockopt(fd.get(), IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
      throw_errno("IP_ADD_MEMBERSHIP");
    }
  }
  set_nonblocking(fd.get());
  return fd;
}

bool send_datagram(int fd, std::span<const std::uint8_t> data) noexcept {
  return ::send(fd, data.data(), data.size(), 0) == static_cast<ssize_t>(data.size());
}

Pipe make_pipe() {
  std::array<int, 2> fds{};
  if (::pipe(fds.data()) < 0) {
    throw_errno("pipe");
  }
  Pipe p{Fd(fds[0]), Fd(fds[1])};
  set_nonblocking(p.read_end.get());
  set_nonblocking(p.write_end.get());
  return p;
}

void notify(int write_fd) noexcept {
  const std::uint8_t byte = 1;
  [[maybe_unused]] const ssize_t n = ::write(write_fd, &byte, 1);
}

void ignore_sigpipe() {
  std::signal(SIGPIPE, SIG_IGN);
}

}  // namespace matchbook::net
