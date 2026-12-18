#include "matchbook/net/gateway.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <variant>

#include "matchbook/protocol.hpp"

namespace matchbook::net {
namespace {

constexpr std::uint32_t kMaxSessions = 0xFFFF;  // session ids must fit in 16 bits
constexpr std::size_t kReadChunk = std::size_t{64} * 1024;

}  // namespace

Gateway::Gateway(std::uint16_t port, bool loopback_only, CommandSink& sink)
    : sink_(sink),
      listen_fd_(listen_tcp(port, loopback_only)),
      port_(local_port(listen_fd_.get())) {
  poller_.add(listen_fd_.get(), Poller::kRead);
}

void Gateway::add_wakeup_fd(int fd) {
  wakeup_fd_ = fd;
  poller_.add(fd, Poller::kRead);
}

void Gateway::poll_once(int timeout_ms) {
  const auto& ready = poller_.wait(timeout_ms);
  for (const Poller::Ready& r : ready) {
    if (r.fd == listen_fd_.get()) {
      accept_all();
      continue;
    }
    if (r.fd == wakeup_fd_) {
      std::array<std::uint8_t, 256> drain{};
      while (read_some(wakeup_fd_, drain).bytes > 0) {
      }
      continue;
    }
    auto it = session_by_fd_.find(r.fd);
    if (it == session_by_fd_.end()) {
      continue;
    }
    Session* s = find_session(it->second);
    if (s == nullptr) {
      continue;
    }
    if ((r.revents & (POLLERR | POLLNVAL)) != 0) {  // NOLINT(hicpp-signed-bitwise)
      to_close_.push_back(s->id);
      continue;
    }
    if ((r.revents & (POLLIN | POLLHUP)) != 0) {  // NOLINT(hicpp-signed-bitwise)
      on_readable(*s);
    }
    if ((r.revents & POLLOUT) != 0) {  // NOLINT(hicpp-signed-bitwise)
      dirty_.push_back(s->id);
    }
  }
  flush();
  for (const std::uint32_t id : to_close_) {
    close_session(id);
  }
  to_close_.clear();
}

void Gateway::accept_all() {
  while (true) {
    Fd fd = accept_tcp(listen_fd_.get());
    if (!fd.valid()) {
      return;
    }
    if (next_session_ > kMaxSessions) {
      continue;  // out of session ids: refuse (fd closes here)
    }
    const std::uint32_t id = next_session_++;
    const int raw = fd.get();
    Session& s = sessions_[id];
    s.fd = std::move(fd);
    s.id = id;
    session_by_fd_[raw] = id;
    poller_.add(raw, Poller::kRead);
    ++stats_.connections_accepted;
  }
}

void Gateway::on_readable(Session& s) {
  std::array<std::uint8_t, kReadChunk> buf{};
  while (true) {
    const IoResult r = read_some(s.fd.get(), buf);
    if (r.bytes > 0) {
      s.in.insert(s.in.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(r.bytes));
    }
    if (r.closed) {
      to_close_.push_back(s.id);
      break;
    }
    if (r.would_block || r.bytes < buf.size()) {
      break;
    }
  }
  std::span<const std::uint8_t> rest(s.in);
  while (!rest.empty()) {
    const auto d = proto::decode_client(rest);
    if (d.status == proto::DecodeStatus::kNeedMore) {
      break;
    }
    if (d.status != proto::DecodeStatus::kOk || d.seq != s.next_in_seq) {
      std::fprintf(stderr, "gateway: session %u protocol error (status %d, seq %u, expected %u)\n",
                   s.id, static_cast<int>(d.status), d.seq, s.next_in_seq);
      ++stats_.protocol_errors;
      to_close_.push_back(s.id);
      s.in.clear();
      return;
    }
    ++s.next_in_seq;
    ++stats_.messages_in;
    rest = rest.subspan(d.consumed);
    if (!handle_message(s, d.message)) {
      break;
    }
  }
  s.in.erase(s.in.begin(), s.in.end() - static_cast<std::ptrdiff_t>(rest.size()));
}

bool Gateway::handle_message(Session& s, const proto::ClientMessage& msg) {
  const auto coid = std::visit([](const auto& m) { return m.client_order_id; }, msg);
  const auto symbol = std::visit([](const auto& m) { return m.symbol; }, msg);
  Command c{};
  c.symbol = symbol;
  c.order_id = make_engine_id(s.id, coid & proto::kMaxClientOrderId);
  if (coid == 0 || coid > proto::kMaxClientOrderId) {
    c.type = kGatewayReject;
    sink_.on_command(c);
    return true;
  }
  if (const auto* n = std::get_if<proto::NewOrderMsg>(&msg)) {
    c.type = CommandType::kNew;
    c.side = n->side;
    c.order_type = n->order_type;
    c.tif = n->tif;
    c.price = n->price;
    c.quantity = n->quantity;
  } else if (std::holds_alternative<proto::CancelMsg>(msg)) {
    c.type = CommandType::kCancel;
  } else {
    const auto& m = std::get<proto::ModifyMsg>(msg);
    c.type = CommandType::kModify;
    c.price = m.price;
    c.quantity = m.quantity;
  }
  sink_.on_command(c);
  return true;
}

Gateway::Session* Gateway::find_session(std::uint32_t id) {
  auto it = sessions_.find(id);
  return it == sessions_.end() ? nullptr : &it->second;
}

void Gateway::deliver(const Event& e) {
  auto to = [&](OrderId id, const proto::ServerMessage& m) {
    if (Session* s = find_session(session_of(id)); s != nullptr) {
      send(*s, m);
    }
  };
  switch (e.type) {
    case EventType::kAccepted:
      to(e.order_id, proto::AcceptedMsg{client_id_of(e.order_id), e.price, e.symbol,
                                        static_cast<Quantity>(e.quantity), e.side});
      break;
    case EventType::kRejected:
      to(e.order_id, proto::RejectedMsg{client_id_of(e.order_id), e.symbol, e.reject_reason});
      break;
    case EventType::kTrade:
      to(e.order_id, proto::FillMsg{client_id_of(e.order_id), e.price, e.symbol,
                                    static_cast<Quantity>(e.quantity), e.taker_remaining, e.side,
                                    proto::Liquidity::kTaker});
      to(e.maker_order_id, proto::FillMsg{client_id_of(e.maker_order_id), e.price, e.symbol,
                                          static_cast<Quantity>(e.quantity), e.maker_remaining,
                                          opposite(e.side), proto::Liquidity::kMaker});
      break;
    case EventType::kCancelled:
      to(e.order_id, proto::CancelledMsg{client_id_of(e.order_id), e.symbol,
                                         static_cast<Quantity>(e.quantity), e.cancel_reason});
      break;
    case EventType::kModified:
      to(e.order_id, proto::ModifiedMsg{client_id_of(e.order_id), e.price, e.symbol,
                                        static_cast<Quantity>(e.quantity)});
      break;
    default:
      break;  // market data events are not sent on order-entry sessions
  }
}

void Gateway::send(Session& s, const proto::ServerMessage& msg) {
  std::array<std::uint8_t, proto::kMaxMessageSize> buf{};
  const std::size_t n = proto::encode(msg, s.next_out_seq++, buf);
  if (s.out.size() - s.out_offset + n > kMaxOutputBytes) {
    std::fprintf(stderr, "gateway: session %u too slow, disconnecting\n", s.id);
    to_close_.push_back(s.id);
    return;
  }
  if (s.out.size() == s.out_offset) {
    dirty_.push_back(s.id);
  }
  s.out.insert(s.out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
  ++stats_.messages_out;
}

void Gateway::flush() {
  for (const std::uint32_t id : dirty_) {
    if (Session* s = find_session(id); s != nullptr && !flush_session(*s)) {
      to_close_.push_back(id);
    }
  }
  dirty_.clear();
}

bool Gateway::flush_session(Session& s) {
  while (s.out_offset < s.out.size()) {
    const IoResult r =
        write_some(s.fd.get(), std::span<const std::uint8_t>(s.out).subspan(s.out_offset));
    s.out_offset += r.bytes;
    if (r.closed) {
      return false;
    }
    if (r.would_block) {
      break;
    }
  }
  if (s.out_offset == s.out.size()) {
    s.out.clear();
    s.out_offset = 0;
  }
  const bool want_write = !s.out.empty();
  if (want_write != s.want_write) {
    s.want_write = want_write;
    poller_.set_events(s.fd.get(), want_write ? short{POLLIN | POLLOUT} : Poller::kRead);
  }
  return true;
}

void Gateway::close_session(std::uint32_t id) {
  auto it = sessions_.find(id);
  if (it == sessions_.end()) {
    return;
  }
  const int fd = it->second.fd.get();
  poller_.remove(fd);
  session_by_fd_.erase(fd);
  sessions_.erase(it);
  ++stats_.disconnects;
}

}  // namespace matchbook::net
