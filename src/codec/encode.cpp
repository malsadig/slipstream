#include "slipstream/messages.hpp"
#include "slipstream/codec.hpp"
#include "byte_writer.hpp"

#include <stdexcept>
#include <utility>

EncodeResult encode(const Heartbeat& message, std::span<std::byte> output) {
    if (output.size() < kHeartbeatWireSize) {
        return {CodecError::BUFFER_TOO_SMALL, 0};
    }

    slipstream::detail::ByteWriter writer{output, MessageType::HEARTBEAT};

    writer.header();
    writer.u64(message.ts_ns);

    return {CodecError::NONE, writer.bytesWritten()};
}

EncodeResult encode(const MarketData& message, std::span<std::byte> output) {
    if (output.size() < kMarketDataWireSize) {
        return {CodecError::BUFFER_TOO_SMALL, 0};
    }

    slipstream::detail::ByteWriter writer{output, MessageType::MARKET_DATA};

    writer.header();
    writer.symbol(message.symbol);
    writer.u64(message.ts_ns);
    writer.u32(message.bid_qty);
    writer.i64(message.bid_px);
    writer.u32(message.ask_qty);
    writer.i64(message.ask_px);

    return {CodecError::NONE, writer.bytesWritten()};
}

EncodeResult encode(const OrderRequest& message, std::span<std::byte> output) {
    if (output.size() < kOrderRequestWireSize) {
        return {CodecError::BUFFER_TOO_SMALL, 0};
    }

    if (message.side != OrderSide::BUY &&
        message.side != OrderSide::SELL &&
        message.side != OrderSide::UNKNOWN) {
        return {CodecError::INVALID_FIELD, 0};
    }

    slipstream::detail::ByteWriter writer{output, MessageType::ORDER_REQUEST};

    writer.header();
    writer.symbol(message.symbol);
    writer.u64(message.ts_ns);
    writer.u32(message.qty);
    writer.i64(message.limit_px);
    writer.character(std::to_underlying(message.side));
    writer.i64(message.client_order_id);

    return {CodecError::NONE, writer.bytesWritten()};
}

EncodeResult encode(const SessionControl& message, std::span<std::byte> output) {
    if (output.size() < kSessionControlWireSize) {
        return {CodecError::BUFFER_TOO_SMALL, 0};
    }

    if (message.state != SessionState::OPEN &&
        message.state != SessionState::HALT &&
        message.state != SessionState::CLOSE) {
        return {CodecError::INVALID_FIELD, 0};
    }

    slipstream::detail::ByteWriter writer{output, MessageType::SESSION_CONTROL};

    writer.header();
    writer.u64(message.ts_ns);
    writer.u8(std::to_underlying(message.state));

    return {CodecError::NONE, writer.bytesWritten()};
}

EncodeResult encode(const OrderResponse& message, std::span<std::byte> output) {
    if (output.size() < kOrderResponseWireSize) {
        return {CodecError::BUFFER_TOO_SMALL, 0};
    }

    if (message.status != OrderStatus::ACCEPTED &&
        message.status != OrderStatus::REJECTED) {
        return {CodecError::INVALID_FIELD, 0};
    }

    if (message.side != OrderSide::BUY &&
        message.side != OrderSide::SELL) {
        return {CodecError::INVALID_FIELD, 0};
    }

    slipstream::detail::ByteWriter writer{output, MessageType::ORDER_RESPONSE};

    writer.header();
    writer.u64(message.order_id);
    writer.symbol(message.symbol);
    writer.character(std::to_underlying(message.status));
    writer.u64(message.ts_ns);
    writer.i64(message.client_order_id);
    writer.character(std::to_underlying(message.side));
    writer.u32(message.qty);
    writer.i64(message.limit_px);

    return {CodecError::NONE, writer.bytesWritten()};
}