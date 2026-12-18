# 0008: Threading model

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

The spec proposed gateway → matching → publisher threads connected by SPSC rings, with the
publisher sending both market data and the acks/fills back to clients.

## Options

1. **As proposed:** the publisher writes acks and fills to client TCP sockets.
2. **Replies return to the gateway:** the matcher has two output rings, one back to the gateway
   (order entry replies) and one to the publisher (market data only).

## Decision

Option 2. The gateway thread is the only thread that touches TCP sockets. The matcher wakes a
sleeping gateway through a pipe, guarded by a `seq_cst` fence handshake to avoid lost wake-ups.

## Consequences

- No two threads ever use the same socket, so there is no race on writes or on a socket being
  closed (and its descriptor reused) while another thread writes to it.
- Each client's replies are written by one thread in request order. Gateway-made rejects also
  travel through the matcher so they stay in order.
- The gateway does both reading and writing, so it can become the bottleneck before the matcher.
- Threaded mode reached 3.38M requests/s vs 2.02M single-threaded on a 4-vCPU VM.
