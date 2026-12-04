# Slipstream

Slipstream is a single-symbol C++23 order gateway and decision engine. It consumes market data and order requests, tracks the top of book and a rolling market-data-based VWAP proxy, and accepts or rejects each eligible request against a price edge, quantity ceiling, and participation proxy. The replay client converts historical trade rows into simulated order requests. After warm-up, each evaluated request receives an `OrderResponse` over TCP, and shutdown prints an order and internal order-request-to-response latency summary. Acceptance does not model an exchange fill.

```txt
md_client (TCP or UDP mcast) ──┐
oe_client (TCP, bidirectional)─┼─► poll() loop ─► OrderGateway ─► DecisionEngine ─► TcpResponseSink
stdin (HALT / OPEN / CLOSE)  ──┘                      │
                                                     └─► ReportQueue (SPSC) ─► AsyncReporter
```

One thread owns the sockets and runs `poll()` across market data, order entry, console input, and a failure pipe from the reporting thread. `poll()` keeps readiness handling simple for this small, fixed set of descriptors. Keeping market data and order entry on one thread avoids locks around the top-of-book, rolling window, and decision state, while `OrderGateway` and `DecisionEngine` stay independent of whether market data arrives over TCP or sequenced UDP multicast. Per-update VWAP snapshots pass through a preallocated SPSC queue so `stdout` formatting stays off the feed loop.

## Build, test, and run.

Building requires a C++23 compiler and CMake 3.20+ with no third-party libraries (Python 3 standard library for the benchmark script). Tested on x86_64 Linux with GCC.

The unit tests rely on `assert`, so build and run them in `Debug`:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

To run the full system end-to-end, build `Release` binaries and run the benchmark harness (which launches `slipstream`, `md_client`, and `oe_client` against a paced 5,000-request workload):

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target slipstream md_client oe_client --parallel
python3 bench/benchmark_tcp.py --transport tcp
```

At exit, `slipstream` prints an order summary to `stdout`:

```txt
=== SLIPSTREAM ORDER REPORT ===
symbol              SYNTH1
basis               accepted order requests; displayed qty is summed displayed size
displayed qty       22600000
accepted qty        250000 (1.11%)
avg limit price     100.0000 (accepted orders)
session VWAP        100.0000
limit vs VWAP       0.00 bps (flat; side-adjusted)
participation proxy 1.11% (cap 100.00%)
order-request-to-response samples 5000
order-request-to-response p50   44.763 us
order-request-to-response p99   103.481 us
order-request-to-response p99.9 153.515 us
```

See [docs/replay.md](docs/replay.md) for manual server/client commands, replaying `QandT.csv` in network or offline file mode, and console controls (`HALT`, `OPEN`, `CLOSE`). See [docs/protocol.md](docs/protocol.md) for the binary wire format and codec API.

## Design choices and tradeoffs

- **Explicit fixed-point codec:** Fields are serialized byte-by-byte in little-endian order rather than casting socket buffers to packed structs. Prices use `int64_t` scaled by 10,000 (four exact decimal places), and VWAP/notional accumulators use signed 128-bit intermediates so long sessions cannot overflow 64 bits.
- **Startup allocation and steady-state memory:** The VWAP ring buffer, SPSC report queue, and latency sample buffer allocate once at startup (`--vwap-capacity`, `--report-capacity`, `--latency-capacity`; defaults 4,096, 4,096, and 65,536) and fail fast if exhausted instead of resizing or overwriting. On TCP, the feed loop pre-reserves `StreamDecodeResult` batches and reuses their storage across `recv()` calls; `StreamDecoder`'s pending-byte vector only grows up to the largest buffered read, and UDP multicast bypasses `StreamDecoder` altogether.
- **O(1) amortized rolling VWAP proxy:** For each selected-symbol `MarketData` with nonzero total size, the rolling and session averages share one weighted price, `(bid_px * bid_qty + ask_px * ask_qty) / (bid_qty + ask_qty)`, truncated toward zero. `RollingVwap` maintains the mean over `[t - W, t]` by evicting expired entries from the head of the ring. Zero quantity on one side clears that side of the top of book; if both sides are zero, old entries still age out without adding a sample. Decisions wait until 10 selected market-data updates and one full window `W` of market-data timestamps have been observed, and pause during `HALT`.
- **Trigger rules and participation proxy:** A buy passes when `ask_px <= VWAP * (1 - band)` and `request.limit_px >= ask_px` (mirrored against `bid_px` for sells), within `--max-quantity` and `--participation-cap`. Because the feed carries top-of-book market data without market trade prints, the participation proxy divides accepted order quantity by cumulative selected `bid_qty + ask_qty` since startup. This denominator is summed displayed size, not traded market volume: resting size repeated across market-data updates is counted more than once.
- **Fail-fast stream decoding:** When `StreamDecoder` hits a malformed header or invalid field, it returns any complete messages decoded earlier in that chunk and latches the error for the rest of the stream rather than scanning for a new frame boundary.

## Latency and profiling

Recorded on 2026-11-29 with `Release` (`-O3 -DNDEBUG`) binaries over 5,000 order requests paced at 2 ms intervals:

| Percentile | TCP MD | UDP multicast MD |
| --- | ---: | ---: |
| p50 | 44.763 µs | 41.021 µs |
| p99 | 103.481 µs | 102.127 µs |
| p99.9 | 153.515 µs | 132.981 µs |

`order-request-to-response` is timed inside `slipstream` with `std::chrono::steady_clock` from right after `recv()` returns the final bytes of an `OrderRequest` frame to right after the synchronous `OrderResponse` `send()` returns. It excludes waiting in `poll()`, the `recv()` call, and delivery back to the client. Because order entry stays on TCP in both runs and market data arrives every 100 ms against requests every 2 ms, both market-data transports land in a similar range on this workload. The historical measurements above retain the same timing boundaries under the updated metric name.

![Slipstream user-space CPU profile](docs/assets/slipstream-cpu.svg)

This historical profile predates the terminology changes; its symbol labels retain the names used at capture time.

Profiling the 5,000-request TCP workload with `perf` (`cpu-clock:u`, 9,999 Hz, DWARF stacks; 535 samples) put 95% of user-space samples on the feed thread (`poll`/`recv`, clock reads, decoding, dispatch) and 5% on the reporting thread. Following that profile, I ran paired A/B tests on reusing decoder output batches, matching symbols by known length instead of scanning for `'\0'`, and caching VWAP on market-data updates (all kept on `main`). Length-based symbol matching cut p99 by ~27% across pairs, while the other two were inconclusive within run-to-run noise, pointing to localhost wakeup/scheduling jitter across the four processes and active file logging as the main tail contributors. Host specs, experiment tables, and `perf`/FlameGraph commands are in [docs/benchmark.md](docs/benchmark.md).

## Known limitations

- Single-symbol processing uses whichever socket input arrives first in `poll()`, without merging MD and OE streams by event timestamp.
- Order handling stops at `OrderResponse` (`ACCEPTED` / `REJECTED`) for simulated order requests; exchange fills, partial fills, and order-timeout reconciliation are not modeled.
- UDP multicast uses a single feed and stops on any sequence gap, duplicate, or out-of-order datagram rather than arbitrating A/B feeds or recovering from a snapshot. A dropped final datagram or silent publisher goes undetected until OE finishes.
- Non-blocking OE sends fail the run on socket backpressure rather than queueing outbound bytes, and a blocked `stdout` can delay `AsyncReporter` shutdown.

## Tests and layout

The seven CTest suites are `codec_tests` (expected-byte fixtures, round trips, invalid fields, every two-chunk split across all five message types, 1-byte feeds, and multi-frame chunks), `csv_tests` (row parsing and fixed-point scaling), `replay_tests` (frame writes, pacing, client order IDs, and offline response validation), `vwap_tests` (window eviction, zero-qty cancels, warm-up, and 128-bit bounds), `order_gateway_tests` (symbol filtering, session controls, order decisions, and rolling versus session VWAP), `report_queue_tests`, and `async_reporter_tests`.

- [include/slipstream/](include/slipstream/) and [src/codec/](src/codec/): wire types, frame codec, and chunked stream decoder
- [src/replay/](src/replay/) and [src/clients/](src/clients/): CSV parser, paced file/network replay, `md_client`, and `oe_client`
- [src/server/](src/server/): server startup and `poll()` loop, [trading/](src/server/trading/) (top of book, rolling VWAP, warm-up, decision engine), and [reporting/](src/server/reporting/) (SPSC queue, async reporter, latency stats)
- [include/slipstream/transport/](include/slipstream/transport/) and [src/transport/](src/transport/): TCP socket and UDP multicast wrappers
- [bench/](bench/) and [tests/](tests/): benchmark/profiling harness and unit tests
