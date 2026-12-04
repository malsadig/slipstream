#include "slipstream/codec.hpp"
#include "slipstream/messages.hpp"
#include "support/codec_fixtures.hpp"
#include "support/codec_assertions.hpp"

#include <cassert>
#include <array>
#include <variant>
#include <algorithm>
#include <limits>

namespace {
    const OrderResponse expected {
        .order_id = 0x1112131415161718ULL,
        .symbol = "somesymbol",
        .status = OrderStatus::ACCEPTED,
        .ts_ns = fixtures::timestamp,
        .client_order_id = 42,
        .side = OrderSide::SELL,
        .qty = 100,
        .limit_px = 100000,
    };

    void testValidOrderResponseEncoding() {

        std::array<std::byte, kOrderResponseWireSize> output{};

        EncodeResult result = encode(expected, output);

        assert(result.error == CodecError::NONE);
        assert(result.bytes_written == fixtures::orderResponseBytes.size());

        assert(output == fixtures::orderResponseBytes);
    }
    
    void testOrderResponseEncodingFailures() {
        assertShortOutputBuffers<kOrderResponseWireSize>(expected);

        OrderResponse invalidStatus = expected;
        invalidStatus.status = static_cast<OrderStatus>('X');

        assertEncodeError<kOrderResponseWireSize>(invalidStatus, CodecError::INVALID_FIELD);

        OrderResponse invalidSide = expected;
        invalidSide.side = static_cast<OrderSide>('?');

        assertEncodeError<kOrderResponseWireSize>(invalidSide, CodecError::INVALID_FIELD);

        assertShortOutputBuffers<kOrderResponseWireSize>(invalidStatus);
        assertShortOutputBuffers<kOrderResponseWireSize>(invalidSide);
    }

    void testValidOrderResponseDecoding() {
        DecodeResult result = decodeOne(fixtures::orderResponseBytes);
        assert(result.status == DecodeStatus::COMPLETE);
        assert(result.error == CodecError::NONE);
        assert(result.bytes_consumed == kOrderResponseWireSize);
        
        assert(result.message.has_value());

        const Message& message = *result.message;

        const OrderResponse* orderResponse = std::get_if<OrderResponse>(&message);

        assert(orderResponse != nullptr);
        assert(*orderResponse == expected);
    }

    void testOrderResponseDecodingFailures() {
        auto invalidVersion = fixtures::orderResponseBytes;
        invalidVersion[3] = std::byte{0xFF};
        assertDecodeError(
            std::span<const std::byte>{invalidVersion}.first<kHeaderSize>(),
            CodecError::UNSUPPORTED_VERSION
        );

        auto invalidBodyLength = fixtures::orderResponseBytes;
        invalidBodyLength[0] = std::byte{0x31};
        assertDecodeError(
            std::span<const std::byte>{invalidBodyLength}.first<kHeaderSize>(),
            CodecError::INVALID_BODY_LENGTH
        );

        invalidBodyLength[0] = std::byte{0x33};
        assertDecodeError(
            std::span<const std::byte>{invalidBodyLength}.first<kHeaderSize>(),
            CodecError::INVALID_BODY_LENGTH
        );

        auto invalidStatus = fixtures::orderResponseBytes;
        invalidStatus[24] = std::byte{0x58};
        assertDecodeError(
            std::span<const std::byte>{invalidStatus},
            CodecError::INVALID_FIELD
        );

        auto invalidSide = fixtures::orderResponseBytes;
        invalidSide[41] = std::byte{0x3F};
        assertDecodeError(
            std::span<const std::byte>{invalidSide},
            CodecError::INVALID_FIELD
        );
    }

    void testOrderResponseRoundTrips() {
        OrderResponse acceptedSell = expected;
        assertRoundTrip<kOrderResponseWireSize>(acceptedSell);

        OrderResponse acceptedBuy = expected;
        acceptedBuy.side = OrderSide::BUY;
        assertRoundTrip<kOrderResponseWireSize>(acceptedBuy);

        OrderResponse rejectedSell = expected;
        rejectedSell.status = OrderStatus::REJECTED;
        assertRoundTrip<kOrderResponseWireSize>(rejectedSell);

        OrderResponse rejectedBuy = rejectedSell;
        rejectedBuy.side = OrderSide::BUY;
        assertRoundTrip<kOrderResponseWireSize>(rejectedBuy);

        OrderResponse fullSymbol = expected;
        std::copy_n("ABCDEFGHIJKL", kSymbolSize, fullSymbol.symbol);
        assertRoundTrip<kOrderResponseWireSize>(fullSymbol);

        OrderResponse negativeInts = expected;
        negativeInts.client_order_id = -42;
        negativeInts.limit_px = -263000;
        assertRoundTrip<kOrderResponseWireSize>(negativeInts);

        OrderResponse zerod = expected;
        zerod.order_id = 0;
        zerod.client_order_id = 0;
        zerod.ts_ns = 0;
        zerod.qty = 0;
        zerod.limit_px = 0;
        assertRoundTrip<kOrderResponseWireSize>(zerod);

        OrderResponse minimumSigned = expected;
        minimumSigned.client_order_id = std::numeric_limits<std::int64_t>::min();
        minimumSigned.limit_px = std::numeric_limits<std::int64_t>::min();
        assertRoundTrip<kOrderResponseWireSize>(minimumSigned);

        OrderResponse maximumSigned = expected;
        maximumSigned.client_order_id = std::numeric_limits<std::int64_t>::max();
        maximumSigned.limit_px = std::numeric_limits<std::int64_t>::max();
        assertRoundTrip<kOrderResponseWireSize>(maximumSigned);

        OrderResponse maximumUnsigned = expected;
        maximumUnsigned.order_id = std::numeric_limits<std::uint64_t>::max();
        maximumUnsigned.ts_ns = std::numeric_limits<std::uint64_t>::max();
        maximumUnsigned.qty = std::numeric_limits<std::uint32_t>::max();
        assertRoundTrip<kOrderResponseWireSize>(maximumUnsigned);
    }
} // namespace

void runOrderResponseTests() {
    testValidOrderResponseEncoding();
    testOrderResponseEncodingFailures();
    testValidOrderResponseDecoding();
    testOrderResponseDecodingFailures();
    testOrderResponseRoundTrips();
}
