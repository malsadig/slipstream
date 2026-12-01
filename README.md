# Slipstream

I'm building Slipstream in C++23 to evaluate historical trades for one symbol against a rolling volume-weighted average price (VWAP), with limits on trade size and participation. In this exercise, the quotes come from the market and the trades belong to a single firm. VWAP is calculated from quotes.

The server checks quotes against VWAP and trades against those quotes, then returns an accepted or rejected `NewOrder` response after warm-up. An execution report shows how the accepted trades compared with VWAP.

## Where it stands

The codec supports `Quote`, `Trade`, `Heartbeat`, `SessionControl`, and `NewOrder`, including frames arriving in chunks. Both clients support file and paced network replay. Market data can use TCP or UDP multicast; order entry stays on TCP. The server maintains the selected symbol's L1 book and rolling VWAP, checks price, size and participation, and supports console session controls and OE staleness heartbeats.

One thread owns the sockets and processes ready inputs through `poll()`. Transport decoding feeds `L1Handler`, which maintains the book and window and invokes the decision engine. Responses go through the TCP order sink. A separate reporting thread prints owning snapshots from a preallocated queue.

Future work could include A/B multicast feed arbitration, snapshot and incremental recovery after a detected gap, and backpressure handling in the OE client.

## Build and run the tests

You'll need a compiler and standard library that support C++23, along with CMake 3.20 or newer. There are no third-party libraries to install. Tested on x86_64 Linux with GCC.

The tests use `assert`, so build in Debug with assertions enabled. Run these from the repo root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Run the clients

These commands replay the supplied `QandT.csv` in file mode without waiting between rows:

```bash
./build/md_client QandT.csv build/quotes.bin --no-wait
./build/oe_client QandT.csv build/trades.bin /dev/null --no-wait
```

The full file produces 6,905 quotes and 3,095 trades across all symbols. Each client writes binary frames to its output file and prints the source rows and final count to stderr. Remove `--no-wait` to preserve the timing between CSV rows.

`/dev/null` supplies no order responses. You can replace it with a binary `NewOrder` file, which the order-entry client reads and validates before replaying trades. File mode doesn't display or act on those responses; network mode prints live responses.

For a short end-to-end run through the server and both clients, use the [benchmark commands](docs/benchmark.md#build-and-run). They cover TCP and UDP multicast MD with the same workload and decision code.

## A few design choices

- The codec reads and writes each field individually, making byte order explicit. Integers are little-endian, and prices use integers scaled by 10,000 so decimal prices can be represented exactly to four places.
- The stream decoder keeps incomplete frames between calls and returns messages that own their data. Callers can reuse their input buffers, but decoded-message batches allocate and the pending-byte buffer can grow. I retained this simple owning decoder, so the whole processing path is not allocation-free. Replay clients also allocate while building per-row log messages.
- A malformed frame stops the decoder for the rest of its lifetime. It returns any valid messages decoded before the error, but makes no attempt to find the next frame boundary and recover the stream.
- VWAP follows the brief's worked example: calculate each Quote's `(bid_px * bid_qty + ask_px * ask_qty) / (bid_qty + ask_qty)`, then take the equally weighted mean of retained Quote values. Both divisions truncate toward zero, with signed 128-bit intermediate arithmetic.
- Only selected-symbol Quotes advance the window, retaining `[t-W, t]` and assuming nondecreasing timestamps. A zero-quantity side disappears; a both-zero Quote advances and evicts without contributing. Warm-up requires ten selected Quote updates observed since startup and one full window of Quote event time. Trades before warm-up or during HALT are suppressed.
- Participation uses cumulative selected quoted size, including warm-up and HALT updates. Accepted BUY and SELL quantities share the same cap, including the candidate trade. This is a quoted-size proxy for market volume.
- The VWAP ring, report queue and latency storage are allocated at startup and fail on exhaustion without overwriting. Their capacities are configurable through `--vwap-capacity`, `--report-capacity` and `--latency-capacity` (defaults 4,096, 4,096 and 65,536). VWAP updates are O(1) amortized: one update can evict several expired entries.

The clients accept plain, unquoted CSV. File mode uses separate start times; network replay uses a shared future timestamp. The [replay notes](docs/replay.md) explain timing, responses and session controls. The [wire format and codec reference](docs/protocol.md) covers message layouts and API behavior.

## Latency

Recorded on 2026-11-29 with the same Release binaries and input, using 5,000 samples per run:

| Percentile | TCP MD | UDP multicast MD |
| --- | ---: | ---: |
| p50 | 44.763 µs | 41.021 µs |
| p99 | 103.481 µs | 102.127 µs |
| p99.9 | 153.515 µs | 132.981 µs |

The timer runs from just after Trade receive to completion of the NewOrder send inside the server. That OE path stays on TCP in both runs. Similar timings are expected for this paced workload; one run per mode doesn't establish that transport caused the differences. Receive batching and scheduling may contribute to the tail, but I haven't profiled their contribution. The [benchmark notes](docs/benchmark.md) give the host details, exact interval, results and reproduction commands.

## Profiling

I profiled the server during the same 5,000-trade TCP workload, using a Release build with debug symbols. The capture used perf 7.2.11-1, `cpu-clock:u` at a requested 9,999 Hz, and DWARF user-space call stacks.

![Slipstream user-space CPU profile](docs/assets/slipstream-cpu.svg)

Of the 535 CPU samples, 95% came from the feed thread and 5% from the reporting thread. The feed stacks show receive/poll wrappers, clock reads, decoding and message dispatch. Decoder allocation and cleanup are also visible.

Width represents sample count; height shows call depth. This short capture does not measure blocked time or kernel networking work, and does not establish the cause of tail latency. The unprofiled latency results above remain the baseline.

With `perf` installed, build and capture from the repo root:

```bash
cmake -S . -B build-profile -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS_RELEASE='-O3 -DNDEBUG -g'
cmake --build build-profile --target slipstream md_client oe_client --parallel
python3 bench/benchmark_tcp.py --transport tcp --build-dir build-profile \
    --profile --md-port 16200 --oe-port 16300
```

`--profile` attaches `perf` to the server after readiness, including its reporting thread. It uses `--call-graph dwarf,8192 --user-callchains` and saves the capture, logs and metadata under the printed `tmp/profile-tcp-...` directory. Keep the profiling binaries available when decoding the stacks.

Clone the [FlameGraph scripts](https://github.com/brendangregg/FlameGraph) once. This is the revision used for the graph above:

```bash
git clone https://github.com/brendangregg/FlameGraph.git tmp/FlameGraph
git -C tmp/FlameGraph checkout 41fee1f99f9276008b7cd112fca19dc3ea84ac32
```

Set `profile_run` to the directory printed by your capture, then generate the SVG:

```bash
profile_run=tmp/profile-tcp-REPLACE_WITH_YOUR_RUN

perf script -i "$profile_run/perf.data" \
    -F comm,pid,tid,time,event,ip,sym,dso > "$profile_run/perf.script"
perl tmp/FlameGraph/stackcollapse-perf.pl --tid \
    "$profile_run/perf.script" > "$profile_run/stacks.folded"
mkdir -p docs/assets
perl tmp/FlameGraph/flamegraph.pl \
    --title "Slipstream user-space CPU: TCP replay" --countname samples \
    "$profile_run/stacks.folded" > docs/assets/slipstream-cpu.svg
git -C tmp/FlameGraph rev-parse HEAD > "$profile_run/flamegraph-revision.txt"
```

## Known limitations

- The server tracks one symbol and uses the latest processed state, without merging MD and OE by event timestamp.
- Execution statistics describe accepted historical trades. The optional ExecReport, fill simulation and order-timeout lifecycle are omitted.
- UDP gaps, duplicates and out-of-order sequences stop the run. Publisher silence or a lost final datagram can go undetected; there is no recovery yet. See the [transport notes](docs/benchmark.md#transport-behavior) for shutdown behavior.
- OE output backpressure stops the run. Blocked stdout can delay the reporting thread's shutdown.
- Validation of the supplied long replay covers a bounded prefix, not full-file completion. Short functional replays and both benchmark runs completed.

## Tests

`codec_tests` checks fixed expected-byte fixtures, round trips, malformed input, and truncated frames. For all five message types, I test every possible two-chunk split, along with one-byte feeds and multiple frames in a single chunk.

`csv_tests` checks field splitting. `vwap_tests` covers the worked example, window boundaries, cancellation, arithmetic limits and symbol filtering. `report_queue_tests` and `async_reporter_tests` cover queue ordering/capacity and reporting shutdown/failure. All five existing test targets pass; network behavior was also checked with short functional replays.

## Where things are

- [Public headers](include/slipstream/) and [codec implementation](src/codec/)
- [CSV parsing and replay](src/replay/) and [client entry points](src/clients/)
- [Server startup and feed loop](src/server/), [trading](src/server/trading/) and [reporting](src/server/reporting/)
- [Shared TCP and UDP transport](src/transport/) and [transport headers](include/slipstream/transport/)
- [Codec tests](tests/codec/), [CSV tests](tests/replay/) and [server tests](tests/server/)
