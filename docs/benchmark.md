# TCP and UDP multicast benchmark

[Back to the README](../README.md)

I'm measuring how long Slipstream takes to turn a received trade into an accepted or rejected `NewOrder` response. The server and both clients run on the same machine with a generated, paced workload. I compare TCP and UDP multicast on the market-data leg; order entry stays on TCP in both runs, using the same decision code. The [benchmark harness](../bench/benchmark_tcp.py) uses only the Python standard library.

## Build and run

Run these from the repo root:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target slipstream md_client oe_client --parallel
python3 bench/benchmark_tcp.py --transport tcp

python3 bench/benchmark_tcp.py --transport udp-multicast \
    --md-group 239.255.0.1 --md-interface 127.0.0.1 \
    --md-port 15200 --oe-port 15300
```

The harness requires a Release build. Build once and run both modes against those binaries. It starts the server, waits for its readiness message, then starts both clients with the same future replay timestamp. Each run takes about 12 seconds, including the one-second startup allowance. In UDP mode, readiness means the server has joined the multicast group and opened the OE listener.

TCP is the default transport. UDP defaults to multicast group `239.255.0.1` and local interface address `127.0.0.1`; the command above spells those out for the loopback comparison. `--md-interface` takes an IPv4 address, not an interface name.

The default ports are 14200 for MD and 14300 for OE. The UDP command uses a different pair so it can follow the TCP run without immediately reusing its OE port. If a repeat run reports `bind: Address already in use`, wait for the previous connection state to expire or choose unused ports:

```bash
python3 bench/benchmark_tcp.py --transport tcp --md-port 16200 --oe-port 16300
```

`--build-dir` selects another build directory, and `--output-root` changes where run artifacts are saved. Each run gets its own directory, prefixed with `bench-tcp-` or `bench-udp-multicast-`. The harness requires all three programs to exit successfully, 113 selected Quote reports, 2,500 accepted responses, 2,500 rejected responses, and 5,000 latency samples before writing `summary.json`.

## Workload

This is synthetic benchmark data. The supplied `QandT.csv` and its historical replay timing are unchanged.

Every selected quote is for `SYNTH1`, with a bid and ask of 100.0000 and 100,000 units on each side. Eleven quotes are scheduled at offsets 0–200 ms, spaced 20 ms apart, followed by identical quotes every 100 ms.

The first trade is scheduled at 500 ms. There are 5,000 trades, spaced 2 ms apart: a scheduled rate of 500 trades per second. Every trade has price 100.0000, repeating BUY 100, BUY 101, SELL 100, SELL 101.

| Setting | Value |
| --- | --- |
| VWAP window | 100 ms |
| Maximum trade quantity | 100 |
| Band | 0 bps |
| Participation cap | 1, or 100% |
| Latency capacity | 5,000 samples |

The 100-unit trades pass and the 101-unit trades fail the size check. The initial quoted volume is enough that participation does not change this mix. Identical quote prices keep the decisions independent of ordinary differences in quote arrival timing after warm-up.

An ignored `OTHER` quote is scheduled 500 ms after the last trade. This gives the measured responses time to finish before replay completion. It is not an acknowledgement that every packet on both feeds was processed; the harness checks the selected Quote count, response counts and exit statuses. Checking all 113 selected Quotes matters here: the fixed prices and ample initial quoted volume could otherwise hide a feed that stopped after warm-up.

## Transport behavior

TCP carries the existing frames on two separate connections. A frame-aligned EOF on either connection ends the server run and closes the other connection.

UDP multicast replaces only the MD connection. Each datagram contains an eight-byte little-endian sequence number followed by the existing 48-byte Quote frame, for 56 bytes in total. Sequence numbers start at 1 and cover every Quote, including other symbols. The server checks the sequence before passing the decoded Quote to the same business handler. A gap, duplicate or out-of-order sequence stops the run before that Quote is applied.

Normal UDP runs end when OE completes or the server receives console `CLOSE`. There is no MD end-of-replay datagram or independent MD timeout. A gap is detected when a later sequence arrives; a silently stopped publisher or a lost final datagram cannot be detected this way. This version uses one feed and stops on a mismatch. Dual-feed arbitration is the later M6 task.

## What the timer measures

The timer uses `std::chrono::steady_clock`. It starts after the successful `recv()` that supplies the final bytes of a Trade, before decoding. It ends immediately after the synchronous NewOrder send returns, before the duration is stored.

That interval includes decoding, dispatch, decision checks, response construction, encoding and sending. Send completion means the local socket accepted the complete frame; it does not mean OE received it. Input network transit, socket queueing, the wait in `poll()`, and the receive syscall itself are outside the interval. This is elapsed server processing time, not a round-trip measurement or CPU time alone.

Frames completed by the same receive share a start timestamp, so later responses in that batch include earlier dispatch work. Waiting for earlier fragments is excluded. Both accepted and rejected responses are sampled; suppressed trades, other symbols, heartbeats and session-control messages are excluded.

Samples are stored as integer nanoseconds in a buffer allocated at startup. Exhausting the buffer fails the run. After shutdown, the samples are sorted and nearest-rank percentiles are calculated using `ceil(sample_count * percentile)`. The report displays microseconds to three decimal places.

## Original TCP baseline

Recorded on 2026-11-28 from `tmp/bench-tcp-lkt4b18y/`:

| Percentile | Latency |
| --- | ---: |
| p50 | 48.127 µs |
| p99 | 114.690 µs |
| p99.9 | 139.023 µs |

There were 5,000 samples, 2,500 accepted responses and 2,500 rejected responses. The server, MD client and OE client all exited with code 0.

| Environment | Value |
| --- | --- |
| CPU | Intel Core Ultra X9 388H |
| OS | Linux 7.2.15-1-omarchy, x86_64, glibc 2.44 |
| Compiler | GCC 16.2.1, build 20260810 |
| Build | Release, `-O3 -DNDEBUG` |
| Transport | TCP over localhost |
| Logging | Existing server and client logging enabled, redirected to files |

The recorded Git base was `2e44dc1ed375b977030d23d0e8d4c2446b9a6455`, with uncommitted instrumentation and benchmark changes. That commit alone does not identify the measured source. The saved summary includes the working-tree status and SHA-256 hashes of all three executables.

Each run directory contains the generated `input.csv`, six stdout/stderr logs, a copy of `CMakeCache.txt`, and `summary.json`. The summary records the commands, build and host details, executable hashes, response counts and percentiles. The current harness also records the MD and OE transports and selected Quote count. These local artifacts are under the Git-ignored `tmp/` directory; the results are retained in this document.

## TCP and UDP multicast comparison

Recorded on 2026-11-29 using the same host, compiler and Release build settings as above:

| Percentile | TCP MD | UDP multicast MD |
| --- | ---: | ---: |
| p50 | 44.763 µs | 41.021 µs |
| p99 | 103.481 µs | 102.127 µs |
| p99.9 | 153.515 µs | 132.981 µs |

The TCP run is saved in `tmp/bench-tcp-w8xgnyjy/`, and the UDP run in `tmp/bench-udp-multicast-upi7wayp/`. Each received all 113 selected Quotes and produced 5,000 latency samples, 2,500 accepted responses and 2,500 rejected responses. All three programs exited with code 0 in each run.

The generated inputs are byte-identical, and the hashes of all three executables match between the two runs. Both used the Git base shown above, with uncommitted UDP and benchmark changes recorded in their summaries. MD used TCP over loopback in the first run and multicast group `239.255.0.1` through interface `127.0.0.1` in the second. OE remained TCP, and existing server/client logging stayed enabled in both.

## Reading the numbers

The comparison medians are about 41–45 µs, below the 2 ms scheduled spacing between trades. This establishes timings for this workload; it does not measure maximum throughput or behavior under saturation.

The similar results make sense given the timer's boundaries. Only the Quote transport changes, while the measured Trade input and NewOrder response stay on TCP. After warm-up, Quotes arrive every 100 ms with fixed prices, while Trades arrive every 2 ms. The benchmark gives the MD transport limited opportunity to affect the measured interval, and does not directly measure Quote transmission or receive latency.

UDP's recorded percentiles are lower, but one run per mode cannot establish that the transport caused the difference. I treat this as evidence that the same decision code produces the expected outcomes with comparable internal tick-to-order timings on this workload. It does not establish a general TCP-versus-UDP latency ranking.

The percentiles combine accepted trades with trades rejected early by the size check. They should not be read as accepted-order-only latency. Logging remains enabled, and the measurement does not separate decoding, decision work and send cost, so it cannot identify which part accounts for the time.

Each transport result above is a single run. With 5,000 samples, p99.9 selects rank 4,995, leaving only five sample positions above it. The maximum is not reported, and these tails should not be treated as stable estimates.

The [CPU profile and flame graph](../README.md#profiling) show sampled user-space work separately from these latency measurements.

## Latency experiment 1: decoder storage reuse

The profile showed allocations while decoding messages. I changed the server to reserve a result batch for each TCP leg before processing starts, then clear and reuse those batches on subsequent receives. This removes repeated output-batch allocations; the existing owning decoder API remains available to the clients.

Recorded on 2026-11-29 with the same host and Release flags (`-O3 -DNDEBUG`). I preserved both server binaries and ran three pairs in original/reuse, reuse/original, original/reuse order. Every run used the same replay-client binaries, input, logging and 5,000-trade TCP workload, with fresh ports and no profiler. The timer boundaries stayed the same.

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Original | 47.288 µs | 79.019 µs | 117.169 µs |
| 2 | Decoder reuse | 46.397 µs | 112.686 µs | 149.181 µs |
| 3 | Decoder reuse | 49.067 µs | 113.309 µs | 166.556 µs |
| 4 | Original | 46.705 µs | 115.471 µs | 131.601 µs |
| 5 | Original | 49.200 µs | 117.278 µs | 142.734 µs |
| 6 | Decoder reuse | 48.010 µs | 108.942 µs | 139.966 µs |

Comparing the medians of the three run percentiles, p50 increased 1.5%, p99 decreased 2.4%, and p99.9 increased 13.4%. These summarize separate runs, not pooled samples. The result is mixed, with p99.9 worse in two of three pairs, so I haven't demonstrated a latency improvement from removing these allocations.

Both builds and the existing Debug codec tests passed. All six runs produced 113 selected Quote reports, 5,000 latency samples and 2,500 A/2,500 R responses, with all processes exiting successfully. Input and replay-client hashes matched across runs.

The local record is `tmp/latency-opt-kb4a40nr/decoder-comparison.json`, with individual runs under `decoder-runs/`. Preserved binaries, build settings, source diffs and hashes are alongside them. The source base was `9f95cfe`, with the candidate's uncommitted decoder changes recorded in its saved diff. Decoder reuse remains the control for the next experiment; these results do not establish it as a latency win.

## Latency experiment 2: symbol matching

I replaced the per-message search for a symbol's terminating NUL with a comparison using the selected symbol's known length. A startup check records whether that selected string can match. The comparison still checks the terminator for shorter names and preserves full-width names, prefixes and the handling of bytes after a NUL.

Recorded on 2026-11-29 using the same three-pair method, host, Release flags, replay-client binaries, workload and logging, without a profiler. Both variants include decoder reuse. The control is the preserved decoder-reuse server; the candidate adds only the symbol-matching change. These are fresh control runs, rather than a comparison with the earlier experiment's timings.

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Decoder reuse | 47.782 µs | 118.153 µs | 147.108 µs |
| 2 | + Symbol matching | 46.221 µs | 82.408 µs | 113.980 µs |
| 3 | + Symbol matching | 47.466 µs | 107.011 µs | 147.369 µs |
| 4 | Decoder reuse | 50.146 µs | 114.149 µs | 140.023 µs |
| 5 | Decoder reuse | 46.054 µs | 110.484 µs | 137.738 µs |
| 6 | + Symbol matching | 46.517 µs | 83.513 µs | 122.054 µs |

Comparing the medians of the three run percentiles, p50 decreased 2.6%, p99 decreased 26.8%, and p99.9 decreased 12.8%. p99 improved in all three pairs; p50 and p99.9 improved in two pairs each. This is a promising observed improvement for this workload, but three pairs do not establish a guaranteed speedup or explain the latency tail. These are per-run summaries, not pooled percentiles or a measurement of the combined gain over the original server.

Both builds and the existing Debug VWAP/handler tests passed. All six runs passed the same Quote, response and latency-sample counts as the first experiment, with successful process exits and matching input/client hashes.

The local record is `tmp/latency-opt-kb4a40nr/symbol-comparison.json`, with runs under `symbol-runs/`. The candidate is preserved under `symbol-match/`, with its source diff, build settings and hashes alongside. It becomes the control for the VWAP-cache experiment.

## Latency experiment 3: cached VWAP

I cached the current VWAP immediately after each selected Quote update and reused it for reporting and Trade decisions. This avoids repeating the division for every Trade. Both-zero Quotes still refresh the cache after eviction, including an unavailable result when the window becomes empty.

Recorded on 2026-11-29 using the same three-pair method, host, Release flags, replay-client binaries, workload and logging, without a profiler. Both variants include decoder reuse and the symbol-matching change. The control is the preserved symbol-matching server; the candidate adds only the VWAP cache. These are fresh control runs with unchanged timer boundaries.

| Run | Server | p50 | p99 | p99.9 |
| --- | --- | ---: | ---: | ---: |
| 1 | Symbol matching | 46.472 µs | 108.615 µs | 152.550 µs |
| 2 | + VWAP cache | 45.004 µs | 103.651 µs | 145.146 µs |
| 3 | + VWAP cache | 45.853 µs | 102.654 µs | 153.492 µs |
| 4 | Symbol matching | 45.737 µs | 102.381 µs | 150.719 µs |
| 5 | Symbol matching | 47.369 µs | 103.028 µs | 128.612 µs |
| 6 | + VWAP cache | 45.493 µs | 101.312 µs | 154.241 µs |

Comparing the medians of the three run percentiles, p50 decreased 2.1%, p99 decreased 0.4%, and p99.9 increased 1.8%. p50 and p99 improved in two pairs each; p99.9 worsened in two pairs. This shows a modest lower median p50 but no clear tail-latency benefit. These are per-run summaries, not pooled percentiles or a measurement of the combined gain from all three changes.

Both builds and the existing Debug VWAP/handler tests passed. Source review confirmed that every successful selected Quote refreshes the cache, including cancellation and eviction; the fixed-price benchmark alone cannot establish refresh across changing prices. All six runs passed the same Quote, response and latency-sample counts, with successful process exits and matching input/client hashes.

The local record is `tmp/latency-opt-kb4a40nr/vwap-comparison.json`, with runs under `vwap-runs/`. The candidate is preserved under `vwap-cache/`, with its source diff, build settings and hashes alongside. This completes the three comparisons; symbol matching showed the strongest observed improvement, while decoder reuse and VWAP caching did not demonstrate a consistent gain across all three percentiles.
