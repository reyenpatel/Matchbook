#include "matchbook/net/client.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace matchbook::net {

OrderEntryClient::OrderEntryClient(const std::string& host, std::uint16_t port)
    : fd_(connect_tcp(host, port)) {}

void OrderEntryClient::send(const proto::ClientMessage& msg) {
  std::array<std::uint8_t, proto::kMaxMessageSize> buf{};
  const std::size_t n = proto::encode(msg, next_out_seq_++, buf);
  out_.insert(out_.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
}

bool OrderEntryClient::flush() {
  while (out_offset_ < out_.size()) {
    const IoResult r =
        write_some(fd_.get(), std::span<const std::uint8_t>(out_).subspan(out_offset_));
    out_offset_ += r.bytes;
    if (r.closed) {
      return false;
    }
    if (r.would_block) {
      break;
    }
  }
  if (out_offset_ == out_.size()) {
    out_.clear();
    out_offset_ = 0;
  }
  return true;
}

bool OrderEntryClient::receive(std::vector<proto::ServerMessage>& out) {
  std::array<std::uint8_t, std::size_t{64} * 1024> buf{};
  bool open = true;
  while (true) {
    const IoResult r = read_some(fd_.get(), buf);
    in_.insert(in_.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(r.bytes));
    if (r.closed) {
      open = false;
      break;
    }
    if (r.would_block || r.bytes < buf.size()) {
      break;
    }
  }
  std::span<const std::uint8_t> rest(in_);
  while (!rest.empty()) {
    const auto d = proto::decode_server(rest);
    if (d.status == proto::DecodeStatus::kNeedMore) {
      break;
    }
    if (d.status != proto::DecodeStatus::kOk || d.seq != next_in_seq_) {
      return false;
    }
    ++next_in_seq_;
    out.push_back(d.message);
    rest = rest.subspan(d.consumed);
  }
  in_.erase(in_.begin(), in_.end() - static_cast<std::ptrdiff_t>(rest.size()));
  return open;
}

}  // namespace matchbook::net
