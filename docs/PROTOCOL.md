# matchbook wire protocols

There are two protocols:

1. **Order entry** (TCP, client ↔ server): clients send orders, the server answers with
   acknowledgments, rejects, fills and cancel confirmations.
2. **Market data** (UDP, server → subscribers): level-2 book updates and trades, with
   sequence numbers so subscribers can detect lost packets. See [Market data](#market-data).

All integers are **little-endian**. Messages are **fixed size** per type, so a reader always
knows how many bytes to wait for after reading the header. Unused and padding bytes are zero.
Codec: [`include/matchbook/protocol.hpp`](../include/matchbook/protocol.hpp),
[`src/net/protocol.cpp`](../src/net/protocol.cpp).

## Order entry

### Header (8 bytes, every message)

| Offset | Size | Field | Notes |
|-------:|-----:|-------|-------|
| 0 | 2 | length | Total message length including the header. Must match the type. |
| 2 | 1 | type | See message types below. |
| 3 | 1 | version | Currently `1`. |
| 4 | 4 | seq | Per-connection, per-direction sequence number. Starts at 1, +1 per message. |

The server checks that each client message has exactly the next `seq`. TCP never loses or
reorders bytes, so a wrong `seq` means a client bug, and the server disconnects.

### Session rules

- One TCP connection is one **session**. There is no login message.
- Clients choose their own **client order ids** (`u64`, 1 to 2^48 − 1), unique among that
  session's live orders on a symbol. Id 0 and ids ≥ 2^48 are rejected with `InvalidOrderId`
  (the reject echoes the id's low 48 bits).
- **Replies arrive in request order** for each session, including rejects the gateway makes
  itself: those travel through the matching thread like any other command.
- The gateway builds the engine's order id as `(session << 48) | client_order_id`, so two
  clients can use the same ids, and replies are routed back with no lookup table.
- A malformed message (bad version, unknown type, wrong length, wrong `seq`) closes that
  connection only. Other clients are not affected.
- When a client disconnects, its resting orders **stay on the book**. Cancel-on-disconnect is
  listed as future work.

### Client → server

**NewOrder** (type 1, 36 bytes)

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id (u64) |
| 16 | 8 | price (i64, ticks; ignored for market orders) |
| 24 | 4 | symbol (u32) |
| 28 | 4 | quantity (u32) |
| 32 | 1 | side: 0 buy, 1 sell |
| 33 | 1 | order_type: 0 limit, 1 market |
| 34 | 1 | time_in_force: 0 GTC, 1 IOC, 2 FOK |
| 35 | 1 | padding |

**Cancel** (type 2, 24 bytes)

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 4 | symbol |
| 20 | 4 | padding |

**Modify** (type 3, 32 bytes). Cancel-replace: `quantity` is the new open quantity.
Same price with a lower quantity keeps time priority. A new price or a higher quantity
loses priority (and may trade if the new price crosses).

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 8 | new price |
| 24 | 4 | symbol |
| 28 | 4 | new quantity |

### Server → client

**Accepted** (type 101, 36 bytes): the order passed validation. Always the first reply to a
valid NewOrder, before any fills.

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 8 | price |
| 24 | 4 | symbol |
| 28 | 4 | quantity |
| 32 | 1 | side |
| 33 | 3 | padding |

**Rejected** (type 102, 24 bytes): the command changed nothing.

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 4 | symbol |
| 20 | 1 | reason |
| 21 | 3 | padding |

Reasons: 1 UnknownSymbol, 2 UnknownOrder, 3 ZeroQuantity, 4 PriceOutOfRange,
5 DuplicateOrderId, 6 InvalidOrderId, 7 InvalidCommand (bad enum value).

**Fill** (type 103, 40 bytes): one execution of this client's order. A trade produces a fill
for both the taker and the maker.

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 8 | price (always the resting order's price) |
| 24 | 4 | symbol |
| 28 | 4 | quantity filled |
| 32 | 4 | leaves (quantity still open on this order) |
| 36 | 1 | side of this client's order |
| 37 | 1 | liquidity: 0 taker (removed liquidity), 1 maker (resting order) |
| 38 | 2 | padding |

**Cancelled** (type 104, 28 bytes): the order, or its unfilled remainder, left the book.

| Offset | Size | Field |
|-------:|-----:|-------|
| 8 | 8 | client_order_id |
| 16 | 4 | symbol |
| 20 | 4 | quantity cancelled |
| 24 | 1 | reason: 1 user cancel, 2 no liquidity (market/IOC remainder), 3 fill-or-kill not fillable |
| 25 | 3 | padding |

**Modified** (type 105, 32 bytes): same layout as Modify.

### Example: a buy that partly fills and rests

Client sends `NewOrder{id=7, buy, limit 101, qty 10, GTC}` while one order to sell 4 at 100 rests.
The client receives, in order:

1. `Accepted{id=7, price=101, qty=10, buy}`
2. `Fill{id=7, price=100, qty=4, leaves=6, buy, taker}`

The seller receives `Fill{price=100, qty=4, leaves=0, sell, maker}`. The remaining 6 rest at 101.

## Market data

A one-way UDP feed of **level-2 incremental updates** and **trades** for every symbol.
Default destination: multicast group `239.255.0.1`, port `30001`, sent on the loopback
interface with TTL 0 (it never leaves the machine). Any non-multicast address (for example
`127.0.0.1`) is sent as plain unicast, which is useful where multicast is unavailable.
Code: [`market_data.hpp`](../include/matchbook/market_data.hpp),
[`md_publisher.cpp`](../src/net/md_publisher.cpp), [`book_builder.cpp`](../src/net/book_builder.cpp).

### Packet (one UDP datagram)

| Offset | Size | Field |
|-------:|-----:|-------|
| 0 | 2 | length (whole datagram) |
| 2 | 1 | message count (1 to 40) |
| 3 | 1 | version (`1`) |
| 4 | 4 | padding |
| 8 | 8 | sequence number of the first message |

followed by `count` messages of 32 bytes. Message *i* has sequence number `first_seq + i`.
At most 40 messages per packet keeps a datagram at 1,296 bytes, under a typical 1,500-byte
Ethernet MTU, so it is never fragmented.

### Message (32 bytes)

| Offset | Size | Field |
|-------:|-----:|-------|
| 0 | 1 | type |
| 1 | 1 | side (0 buy, 1 sell; for trades, the aggressor's side) |
| 2 | 2 | padding |
| 4 | 4 | symbol |
| 8 | 8 | price |
| 16 | 8 | quantity |
| 24 | 8 | padding |

| Type | Name | Meaning |
|-----:|------|---------|
| 1 | LevelUpdate | The aggregate quantity at (symbol, side, price) is now `quantity`. 0 means the level is gone. |
| 2 | Trade | `quantity` traded at `price`. Anonymous: no order ids. |
| 3 | SnapshotBegin | A full snapshot of `symbol` follows. `quantity` = number of levels. |
| 4 | SnapshotLevel | One level of the snapshot. |
| 5 | SnapshotEnd | The snapshot is complete. |
| 6 | Heartbeat | No data. Sent when idle so gaps are noticed even without traffic. |

### Sequencing, gaps and recovery

- Every message gets the next sequence number, so the stream is totally ordered.
- UDP can drop or reorder packets. A subscriber tracks the next expected sequence number:
  - `first_seq` equal to expected: apply.
  - `first_seq` lower: a duplicate or late packet; ignore it.
  - `first_seq` higher: **gap**. Some updates were lost, so every book's state is unknown.
    The subscriber marks all books stale and ignores incremental updates for them.
- The publisher keeps its own level-2 view of every book (built from the same updates it
  sends) and sends a full snapshot per symbol **in the same sequenced stream** every second
  by default (`--snapshot-ms`). Because the snapshot sits at a precise point in the sequence,
  applying it and then the updates after it rebuilds the exact book, with no race between a
  separate snapshot channel and the live feed.
- A subscriber that starts late does the same: it ignores updates until the first snapshot.

### Batching

The publisher packs messages into the current packet and sends it when it is full (40
messages) or when the publisher's input queue runs dry (the end of a burst). Under load
this sends up to 40 updates per `send()` system call instead of one.
