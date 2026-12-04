# TCP and UDP multicast benchmark

[Back to the README](../README.md)

This benchmark measures internal order-request-to-response latency in `slipstream`: how long it takes to turn a received `OrderRequest` into a sent `OrderResponse`. The server and both replay clients run on the same machine against a generated, paced workload, comparing TCP and UDP multicast on the market-data leg while order entry stays on TCP. The [benchmark harness](../bench/benchmark_tcp.py) uses only the Python standard library.

## Build and run.

Run from the repo root:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target slipstream md_client oe_client --parallel
python3 bench/benchmark_tcp.py --transport tcp

python3 bench/benchmark_tcp.py --transport udp-multicast \
    --md-group 239.255.0.1 --md-interface 127.0.0.1 \
    --md-port 15200 --oe-port 15300
```

The harness checks that `--build-dir` (default `build-release`) was configured with `CMAKE_BUILD_TYPE=Release`. It launches `slipstream`, waits for its readiness log on `stderr` (TCP listeners bound, or UDP multicast group joined and OE listener bound), and starts both clients with a shared future `--start-at-ns` timestamp. Each run takes about 12 seconds including startup.

Defaults are TCP on ports `14200` (MD) and `14300` (OE), and multicast group `239.255.0.1` on interface `127.0.0.1` (`--md-interface` expects an IPv4 address rather than an interface name). Using distinct ports on back-to-back runs avoids `TIME_WAIT` port reuse collisions. Optional `--feed-cpu`, `--reporter-cpu`, `--md-cpu`, `--oe-cpu`, and `--harness-cpu` flags pin individual threads/processes via `sched_setaffinity`.

Each run writes its generated `input.csv`, process stdout/stderr logs, `CMakeCache.txt`, and `summary.json` under `--output-root` (default `tmp/bench-<transport>-*`). Before writing `summary.json`, the harness verifies zero exit codes across all three processes, 113 selected `MarketData` reports, 2,500 accepted orders, 2,500 rejected orders, and 5,000 latency samples. The summary identifies the metric as `order-request-to-response` and records its server-side timing scope; workload counts use `order_requests`, `scheduled_order_requests_per_second`, and `selected_market_data_reports`.

## Workload

The harness generates a deterministic CSV rather than using `QandT.csv`:

- **Market data:** `SYNTH1` with bid and ask both at `100.0000` and `100,000` quantity per side. Eleven updates run from 0 to 200 ms (every 20 ms) to clear warm-up, followed by one update every 100 ms.
- **Order requests:** 5,000 simulated `SYNTH1` requests starting at 500 ms and spaced 2 ms apart (500 requests/s), with limit price `100.0000`, cycling `BUY 100`, `BUY 101`, `SELL 100`, `SELL 101`. The harness writes source `T` rows, which `oe_client` converts into requests.
- **Trailing market data:** One `OTHER` update 500 ms after the final request so in-flight responses finish before the first-EOF shutdown.

| Setting | Value |
| --- | --- |
| VWAP window | 100 ms |
| Maximum order quantity | 100 |
| Band | 0 bps |
| Participation cap | 1 (100%) |
| Latency capacity | 5,000 samples |

Every 100-unit request is accepted and every 101-unit request fails `--max-quantity`; initial displayed size is large enough that participation never binds, and constant bid/ask prices keep order outcomes independent of minor MD arrival jitter. Checking all 113 selected market-data snapshots ensures the MD feed stayed live past warm-up.

## Transport behavior

In TCP mode, MD and OE use separate stream connections carrying raw 4-byte-header frames. A clean frame-aligned EOF on either socket ends the server loop and closes the remaining socket.

In UDP multicast mode, only the MD leg changes. Each datagram is 56 bytes: an 8-byte little-endian sequence number (starting at 1 across all symbols) followed by the 48-byte `MarketData` frame. `runFeeds` validates the datagram length and strict sequence continuity before calling `OrderGateway::onMarketData`, the same entry point used by TCP. Any gap, duplicate, or out-of-order sequence aborts the run before touching top-of-book or VWAP state. Normal UDP runs end on OE EOF or console `CLOSE`; there is no end-of-stream datagram or MD silence timer, so a dropped final packet or silent publisher is caught externally via the market-data count check rather than in-band.

## What the timer measures

`order-request-to-response` uses `std::chrono::steady_clock` inside `slipstream`:

- **Start:** Immediately after `recv()` supplies the final bytes of an `OrderRequest` frame, before stream decoding.
- **Stop:** Immediately after the synchronous `OrderResponse` `send()` finishes writing the response frame to the local TCP socket.

The interval covers stream decoding, symbol filtering, decision checks, `OrderResponse` construction/encoding, and the non-blocking `send()` syscall. It excludes client transmit time, kernel ingress wait in `poll()`, the `recv()` syscall itself, and client receipt of the response. If one `recv()` completes multiple `OrderRequest` frames, they share that read's timestamp, so later requests in the batch include earlier dispatch work. Both accepted and rejected `OrderResponse` messages are recorded; pre-warmup requests, halted requests, other symbols, heartbeats, and session-control messages are not.

Durations are stored as `uint64_t` nanoseconds in a startup-allocated buffer and sorted at exit to compute nearest-rank percentiles (`ceil(N * p)`).

## Baseline and transport comparison

| Environment | Value |
| --- | --- |
| CPU | Intel Core Ultra X9 388H |
| OS | Linux 7.2.15-1-omarchy, x86_64, glibc 2.44 |
| Compiler | GCC 16.2.1 (`-O3 -DNDEBUG`) |
| Transport | Loopback (`127.0.0.1`; multicast group `239.255.0.1`) |
| Logging | Server and client logs enabled, redirected to files |

The historical results below use the same timing boundaries as the current `order-request-to-response` metric; the terminology update does not change their values.

Initial TCP baseline (2026-11-28, 5,000 samples): **p50 48.127 µs**, **p99 114.690 µs**, **p99.9 139.023 µs**.

Back-to-back transport comparison (2026-11-29, identical binaries and generated input, 5,000 samples per run):

| Percentile | TCP MD | UDP multicast MD |
| --- | ---: | ---: |
| p50 | 44.763 µs | 41.021 µs |
| p99 | 103.481 µs | 102.127 µs |
| p99.9 | 153.515 µs | 132.981 µs |

Medians sit around 41-45 µs, well inside the 2 ms spacing between requests. Similar numbers across TCP and UDP multicast are expected here because the timed `OrderRequest` -> `OrderResponse` path stays on TCP in both runs while market data arrives once every 100 ms. File-redirected logging stays enabled throughout, and over 5,000 samples p99.9 is the 4,995th sample, so ~10-20 µs tail differences fall within single-run OS scheduling variance on a shared machine.

## Profiling and flame graph

To capture user-space call stacks with `perf` on the 5,000-request TCP workload without stripping symbols:

```bash
cmake -S . -B build-profile -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS_RELEASE='-O3 -DNDEBUG -g'
cmake --build build-profile --target slipstream md_client oe_client --parallel
python3 bench/benchmark_tcp.py --transport tcp --build-dir build-profile \
    --profile --md-port 16200 --oe-port 16300
```

`--profile` attaches `perf record` (`cpu-clock:u` at 9,999 Hz, `--call-graph dwarf,8192 --user-callchains`) to `slipstream` after readiness and writes `perf.data` into the printed `tmp/profile-tcp-*` directory. To render the SVG with [Brendan Gregg's FlameGraph scripts](https://github.com/brendangregg/FlameGraph):

```bash
git clone https://github.com/brendangregg/FlameGraph.git tmp/FlameGraph
profile_run=tmp/profile-tcp-REPLACE_WITH_YOUR_RUN

perf script -i "$profile_run/perf.data" \
    -F comm,pid,tid,time,event,ip,sym,dso > "$profile_run/perf.script"
perl tmp/FlameGraph/stackcollapse-perf.pl --tid \
    "$profile_run/perf.script" > "$profile_run/stacks.folded"
perl tmp/FlameGraph/flamegraph.pl \
    --title "Slipstream user-space CPU: TCP replay" --countname samples \
    "$profile_run/stacks.folded" > docs/assets/slipstream-cpu.svg
```

## Optimization experiments

After inspecting the flame graph, I tested three server changes sequentially on 2026-11-29. Each experiment ran three interleaved pairs (`control/candidate`, `candidate/control`, `control/candidate`) on the same 5,000-request TCP workload with `-O3 -DNDEBUG`, identical client binaries, fresh ports, and no profiler attached. Each candidate builds on the previous one, and all three changes (along with bulk `pending_.insert` appends in `StreamDecoder`) are kept on `main`.

### 1. Reusing decoder output batches

The profile showed `std::vector` allocations while building `StreamDecodeResult` batches. I added `StreamDecoder::feed(input, result)` and pre-reserved one `StreamDecodeResult` per TCP leg in `runFeeds` so message storage is cleared and reused across `recv()` calls.

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Original | 47.288 µs | 79.019 µs | 117.169 µs |
| 2 | Batch reuse | 46.397 µs | 112.686 µs | 149.181 µs |
| 3 | Batch reuse | 49.067 µs | 113.309 µs | 166.556 µs |
| 4 | Original | 46.705 µs | 115.471 µs | 131.601 µs |
| 5 | Original | 49.200 µs | 117.278 µs | 142.734 µs |
| 6 | Batch reuse | 48.010 µs | 108.942 µs | 139.966 µs |

Across the three run medians, p50 shifted +1.5%, p99 -2.4%, and p99.9 +13.4%. Removing the per-read vector allocation is cleaner structurally, though its latency impact here stayed buried inside scheduling noise.

### 2. Known-length symbol matching

I replaced the per-message `std::find` scan for a terminating `'\0'` in the 12-byte symbol field with a startup validity check and a direct known-length comparison (`(len == 12 || raw[len] == '\0') && string_view{raw, len} == symbol_`).

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Batch reuse | 47.782 µs | 118.153 µs | 147.108 µs |
| 2 | + Symbol match | 46.221 µs | 82.408 µs | 113.980 µs |
| 3 | + Symbol match | 47.466 µs | 107.011 µs | 147.369 µs |
| 4 | Batch reuse | 50.146 µs | 114.149 µs | 140.023 µs |
| 5 | Batch reuse | 46.054 µs | 110.484 µs | 137.738 µs |
| 6 | + Symbol match | 46.517 µs | 83.513 µs | 122.054 µs |

Across run medians, p50 dropped 2.6%, p99 dropped 26.8% (improving in all three pairs), and p99.9 dropped 12.8%.

### 3. Caching VWAP on market-data updates

`OrderGateway` previously recomputed the 128-bit `sum_ / size_` division on every `OrderRequest` decision as well as on every `MarketData` report. Caching `vwap_.value()` on each selected `MarketData` (including empty-window updates after eviction) avoids repeating the division per request.

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Symbol match | 46.472 µs | 108.615 µs | 152.550 µs |
| 2 | + VWAP cache | 45.004 µs | 103.651 µs | 145.146 µs |
| 3 | + VWAP cache | 45.853 µs | 102.654 µs | 153.492 µs |
| 4 | Symbol match | 45.737 µs | 102.381 µs | 150.719 µs |
| 5 | Symbol match | 47.369 µs | 103.028 µs | 128.612 µs |
| 6 | + VWAP cache | 45.493 µs | 101.312 µs | 154.241 µs |

Across run medians, p50 edged down 2.1%, p99 down 0.4%, and p99.9 up 1.8% - a slight median nudge without moving the tail.
