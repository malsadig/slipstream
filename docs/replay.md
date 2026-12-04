# CSV replay and session controls

[Back to the README](../README.md)

`md_client` emits `MarketData` frames for every top-of-book (`Q`) row in the input CSV. `oe_client` converts each historical trade row into a simulated `OrderRequest`: the trade price becomes the limit price, the trade quantity becomes the requested quantity, and the source aggressor becomes the order side. The original CSV schema and its `Q`/`T` row types remain unchanged. Both clients replay all symbols in the file; `slipstream` filters for `--symbol`.

## Live network replay.

Start `slipstream` first in one terminal:

```bash
./build-release/slipstream \
    --symbol SYNTH1 --vwap-window-ms 30000 --max-quantity 500 \
    --band-bps 25.5 --participation-cap 0.15 \
    --md-host 127.0.0.1 --md-port 14200 \
    --oe-host 127.0.0.1 --oe-port 14300 \
    --transport tcp
```

Then launch both clients in a second terminal with a shared future Unix-epoch nanosecond start time:

```bash
start_ns=$(($(date +%s%N) + 2000000000))
./build-release/md_client QandT.csv --tcp 127.0.0.1 14200 --start-at-ns "$start_ns" &
./build-release/oe_client QandT.csv --tcp 127.0.0.1 14300 --start-at-ns "$start_ns"
```

For UDP multicast market data, pass `--transport udp-multicast --md-host 239.255.0.1 --md-interface 127.0.0.1` to `slipstream` and run `md_client QandT.csv --udp-multicast 239.255.0.1 14200 --interface 127.0.0.1 --start-at-ns "$start_ns"`, keeping `oe_client` on TCP. For an automated ~12-second end-to-end run over either transport, use the [benchmark commands](benchmark.md#build-and-run).

During network replay, `oe_client` pumps incoming `OrderResponse`, `SessionControl`, and `Heartbeat` frames while waiting between scheduled sends and prints them to `stdout`. Order response logs use `[ORDER_RESPONSE]` with the server-generated `order_id` and echoed `client_order_id`. Source-row logs and final frame counts go to `stderr`.

## Offline file mode

Both clients can also write raw frames directly to disk without a running server:

```bash
./build/md_client QandT.csv build/market_data.bin --no-wait
./build/oe_client QandT.csv build/order_requests.bin /dev/null --no-wait
```

`QandT.csv` contains 6,905 top-of-book (`Q`) rows and 3,095 historical trade (`T`) rows across five symbols (`SYNTH1`-`SYNTH5`). Removing `--no-wait` preserves wall-clock pacing between rows without changing encoded `ts_ns` values. In file mode, `oe_client` reads and validates its third argument as a stream of `OrderResponse` frames before replaying order requests (`/dev/null` supplies an empty stream).

## CSV format, timing, and IDs

- **Input rules:** Plain, unquoted CSV matching the 10-column header in `QandT.csv` (`Timestamp,Type,Symbol,BidPrice,BidQty,AskPrice,AskQty,Price,Qty,Aggressor`). Blank lines and `#` comment lines are skipped, and the full file is loaded into memory before replay starts.
- **Field parsing:** Decimal prices with up to four fractional digits are parsed directly into `int64_t` values scaled by `10,000`. Symbols must be 1-12 bytes (null-padded to 12). Timestamps use `HH:MM:SS.mmm` and must be nondecreasing within a single day (no midnight rollover).
- **Offsets and IDs:** Row offsets are measured relative to the first data row in the file before splitting market-data and historical trade rows. Encoded `ts_ns` equals the run's start timestamp plus that offset, and `OrderRequest.client_order_id` is the 1-based data-row index across the combined CSV (excluding comments and header). Both clients pace against a steady clock through the full CSV timeline.

## Session controls and shutdown

Typing commands into `slipstream`'s `stdin` sends a `SessionControl` frame to `oe_client`:

- `HALT`: suppresses order decisions while market data continues updating the top of book and rolling VWAP.
- `OPEN`: resumes order decisions after a halt.
- `CLOSE`: sends `CLOSE` to `oe_client`, drains queued reports, prints the order summary, and exits cleanly.

If 5 seconds pass without a complete valid message on the OE socket, `slipstream` logs a staleness warning to `stderr` and sends a `Heartbeat` frame to `oe_client`, repeating every 5 seconds while idle (any valid OE frame, including non-selected symbols, resets the timer).

With TCP market data, a frame-aligned EOF on either client socket ends the session and closes the other connection. With UDP multicast market data, normal completion waits for OE EOF or console `CLOSE`; see [transport behavior](benchmark.md#transport-behavior) for sequence checking and delivery details.
