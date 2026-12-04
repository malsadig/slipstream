#include "slipstream/codec.hpp"
#include "slipstream/messages.hpp"
#include "support/codec_fixtures.hpp"
#include "support/codec_assertions.hpp"

#include <cassert>
#include <array>
#include <variant>
#include <algorithm>

namespace {
    void testValidOrderRequestEncoding() {
        const OrderRequest request {
            .symbol = "somesymbol",
            .ts_ns = fixtures::timestamp,
            .qty = 100,
            .limit_px = 100000,
            .side = OrderSide::BUY,
            .client_order_id = 42
        };

        std::array<std::byte, kOrderRequestWireSize> output{};

        EncodeResult result = encode(request, output);

        assert(result.error == CodecError::NONE);
        assert(result.bytes_written == fixtures::orderRequestBytes.size());

        assert(output == fixtures::orderRequestBytes);
    }

    void testValidOrderRequestDecoding() {
        DecodeResult result = decodeOne(fixtures::orderRequestBytes);
        assert(result.status == DecodeStatus::COMPLETE);
        assert(result.error == CodecError::NONE);
        assert(result.bytes_consumed == kOrderRequestWireSize);
        
        assert(result.message.has_value());

        const Message& message = *result.message;

        const OrderRequest* request = std::get_if<OrderRequest>(&message);

        assert(request != nullptr);
        assert(request->ts_ns == fixtures::timestamp);
        assert(std::ranges::equal(request->symbol, fixtures::expectedSymbol));
        assert(request->limit_px == 100000);
        assert(request->qty == 100);
        assert(request->side == OrderSide::BUY);
        assert(request->client_order_id == 42);
    }

    void testOrderRequestRoundTrips() {
        const OrderRequest basic{
            .symbol = "somesymb2",
            .ts_ns = fixtures::timestamp,
            .qty = 1825,
            .limit_px = 762000,
            .side = OrderSide::BUY,
            .client_order_id = 918291
        };

        assertRoundTrip<kOrderRequestWireSize>(basic);
        
        OrderRequest negativePrices = basic;
        negativePrices.limit_px = -263000;

        assertRoundTrip<kOrderRequestWireSize>(negativePrices);

        OrderRequest fullSymbol = basic;
        std::copy_n("ABCDEFGHIJKL", kSymbolSize, fullSymbol.symbol);

        assertRoundTrip<kOrderRequestWireSize>(fullSymbol);

        OrderRequest sellSymbol = basic;
        sellSymbol.side = OrderSide::SELL;

        assertRoundTrip<kOrderRequestWireSize>(sellSymbol);

        OrderRequest unknownSymbol = basic;
        unknownSymbol.side = OrderSide::UNKNOWN;

        assertRoundTrip<kOrderRequestWireSize>(unknownSymbol);
    }
} // namespace

void runOrderRequestTests() {
    testValidOrderRequestEncoding();
    testValidOrderRequestDecoding();
    testOrderRequestRoundTrips();
}