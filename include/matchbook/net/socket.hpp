#pragma once

// Thin RAII wrappers over POSIX sockets. Everything OS-specific about sockets
// (SIGPIPE handling, socket options) lives in socket.cpp.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace matchbook::net {

/// Owns a file descriptor and closes it on destruction. Move-only.
class Fd {
 public:
  Fd() = default;
  explicit Fd(int fd) noexcept : fd_(fd) {}
  Fd(const Fd&) = delete;
  Fd& operator=(const Fd&) = delete;
  Fd(Fd&& other) noexcept : fd_(other.release()) {}
  Fd& operator=(Fd&& other) noexcept {
    if (this != &other) {
      reset(other.release());
    }
    return *this;
  }
  ~Fd() { reset(); }

  [[nodiscard]] int get() const noexcept { return fd_; }
  [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }
  int release() noexcept {
    const int f = fd_;
    fd_ = -1;
    return f;
  }
  void reset(int fd = -1) noexcept;

 private:
  int fd_ = -1;
};

/// Creates a non-blocking TCP listening socket. Port 0 picks a free port.
/// Throws std::system_error on failure.
Fd listen_tcp(std::uint16_t port, bool loopback_only);

/// Accepts one pending connection as a non-blocking socket with TCP_NODELAY.
/// Returns an invalid Fd if none is pending.
Fd accept_tcp(int listen_fd);

/// Connects (blocking) to host:port, then makes the socket non-blocking with
/// TCP_NODELAY. Throws std::system_error on failure.
Fd connect_tcp(const std::string& host, std::uint16_t port);

/// The local port a socket is bound to.
std::uint16_t local_port(int fd);

void set_nonblocking(int fd);
void set_nodelay(int fd);

/// Result of a non-blocking read or write.
struct IoResult {
  std::size_t bytes = 0;
  bool would_block = false;  ///< Nothing more can be done right now.
  bool closed = false;       ///< Peer closed the connection, or a fatal error occurred.
};

/// Reads into buf without blocking.
IoResult read_some(int fd, std::span<std::uint8_t> buf) noexcept;
/// Writes from buf without blocking and without raising SIGPIPE.
IoResult write_some(int fd, std::span<const std::uint8_t> buf) noexcept;

/// Creates a UDP socket for sending to group:port. If `group` is a multicast
/// address, multicast is configured on the loopback interface with loopback on,
/// so subscribers on this machine receive it. Otherwise it is plain unicast.
Fd udp_sender(const std::string& group, std::uint16_t port);

/// Creates a non-blocking UDP socket that receives datagrams sent to group:port,
/// joining the multicast group if `group` is a multicast address.
Fd udp_receiver(const std::string& group, std::uint16_t port);

/// Sends one datagram on a connected UDP socket. Returns false on error.
bool send_datagram(int fd, std::span<const std::uint8_t> data) noexcept;

/// A non-blocking pipe: {read end, write end}. Used to wake a thread blocked in poll().
struct Pipe {
  Fd read_end;
  Fd write_end;
};
Pipe make_pipe();

/// Writes one byte to a pipe without blocking (a full pipe already means "wake up").
void notify(int write_fd) noexcept;

/// Ignores SIGPIPE process-wide (writes to closed sockets return EPIPE instead).
void ignore_sigpipe();

}  // namespace matchbook::net
