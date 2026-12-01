# Wire format and codec

[Back to the README](../README.md)

## Wire format.

`MAMD/1` (Market Data, v1) and `MAOE/1` (Order Entry, v1) use an explicit byte-by-byte serializer rather than casting raw buffers to structs. All multi-byte integers are little-endian with no padding between fields.

- **Prices:** Signed 64-bit fixed-point integers scaled by `10,000` (`100000` represents `10.0000`).
- **Timestamps (`ts_ns`):** Unsigned 64-bit nanoseconds since the Unix epoch.
- **Symbols (`symbol[12]`):** Fixed 12-byte field, null-padded when shorter than 12 bytes and without a trailing null when all 12 bytes are used. The codec copies the 12 bytes verbatim without inspecting character values.
- **Frame header (4 bytes):** `body_len: u16` (bytes 0-1, payload length excluding the header), `msg_type: u8` (byte 2), and `version: u8` (byte 3, always `1`). Total frame size is `4 + body_len` bytes.

| Protocol | Message | `msg_type` | Body | Frame | Fields in wire order |
| --- | --- | ---: | ---: | ---: | --- |
| `MAMD/1` | `Quote` | `1` | 44 B | 48 B | `symbol[12]`, `ts_ns: u64`, `bid_qty: u32`, `bid_px: i64`, `ask_qty: u32`, `ask_px: i64` |
| `MAMD/1` | `Trade` | `2` | 41 B | 45 B | `symbol[12]`, `ts_ns: u64`, `qty: u32`, `px: i64`, `aggressor: char`, `id: i64` |
| `MAMD/1` | `Heartbeat` | `3` | 8 B | 12 B | `ts_ns: u64` |
| `MAMD/1` | `SessionControl` | `4` | 9 B | 13 B | `ts_ns: u64`, `state: u8` |
| `MAOE/1` | `NewOrder` | `10` | 50 B | 54 B | `client_order_id: u64`, `symbol[12]`, `status: char`, `ts_ns: u64`, `trade_id: i64`, `side: char`, `qty: u32`, `limit_px: i64` |

Valid enum values on the wire:

- `Trade.aggressor`: `'B'` (buy), `'S'` (sell), or `'?'` (unknown).
- `SessionControl.state`: `0` (`OPEN`), `1` (`HALT`), or `2` (`CLOSE`).
- `NewOrder.status`: `'A'` (accepted) or `'R'` (rejected); `NewOrder.side`: `'B'` (buy) or `'S'` (sell).

Over UDP multicast, each market-data datagram prepends an 8-byte little-endian sequence number to the 48-byte `Quote` frame (56 bytes total). TCP streams and offline binary files carry unprefixed frames.

## Codec API

### `encode(message, output)`

Writes a complete header + body frame into `output` and returns `{CodecError::NONE, bytes_written}` on success. If `output` is smaller than the target frame, it returns `BUFFER_TOO_SMALL` (checked before field validation). With sufficient space, invalid `Trade.aggressor`, `SessionControl.state`, `NewOrder.status`, or `NewOrder.side` values return `INVALID_FIELD`. On any error, `output` is left unchanged and `bytes_written` is `0`.

### `decodeOne(input)`

Inspects the leading frame in `input`:

- `DecodeStatus::COMPLETE`: returns an owning `Message` and sets `bytes_consumed` to that frame's wire size, leaving any trailing bytes for the caller.
- `DecodeStatus::NEED_MORE`: fewer than 4 bytes or fewer than `4 + body_len` bytes are available (`bytes_consumed == 0`).
- `DecodeStatus::ERROR`: unsupported `version` or `msg_type`, mismatched `body_len`, or invalid enum value (`bytes_consumed == 0`).

### `StreamDecoder`

Reassembles frames across arbitrary read boundaries:

- `StreamDecodeResult feed(input)` returns a fresh batch of decoded messages.
- `void feed(input, result)` clears `result.messages` while keeping its allocated capacity, avoiding repeated vector allocations in the server feed loop.

Partial trailing bytes stay buffered for the next call. If a chunk contains valid frames followed by a malformed frame, `feed` returns the valid messages decoded up to that point together with the error, and latches that error so every subsequent `feed` returns it immediately with no messages.

`finish()` marks end-of-stream: it returns any previously latched error, `CodecError::NONE` when no partial bytes remain, or latches `CodecError::TRUNCATED_INPUT` if an incomplete header or body is still buffered. A clean `finish()` on an empty buffer leaves the decoder reusable.
