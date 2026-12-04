#include "slipstream/codec.hpp"
#include "slipstream/messages.hpp"
#include "support/codec_fixtures.hpp"
#include "support/codec_assertions.hpp"

#include <cassert>
#include <array>
#include <variant>
#include <algorithm>

namespace {
    void testValidMarketDataEncoding() {
        MarketData marketData {
            .symbol = "somesymbol",
            .ts_ns = fixtures::timestamp,
            .ask_qty = 100,
            .ask_px = 100000
        };

        std::array<std::byte, kMarketDataWireSize> output{};

        EncodeResult result = encode(marketData, output);

        assert(result.error == CodecError::NONE);
        assert(result.bytes_written == fixtures::marketDataBytes.size());

        assert(output == fixtures::marketDataBytes);
    }

    void testValidMarketDataDecoding() {
        DecodeResult result = decodeOne(fixtures::marketDataBytes);
        assert(result.status == DecodeStatus::COMPLETE);
        assert(result.error == CodecError::NONE);
        assert(result.bytes_consumed == kMarketDataWireSize);
        
        assert(result.message.has_value());

        const Message& message = *result.message;

        const MarketData* marketData = std::get_if<MarketData>(&message);

        assert(marketData != nullptr);
        assert(marketData->ts_ns == fixtures::timestamp);
        assert(std::ranges::equal(marketData->symbol, fixtures::expectedSymbol));
        assert(marketData->ask_px == 100000);
        assert(marketData->ask_qty == 100);
        assert(marketData->bid_px == 0);
        assert(marketData->bid_qty == 0);
    }

    void testMarketDataRoundTrips() {
        const MarketData basic{
            .symbol = "somenewsymb",
            .ts_ns = fixtures::timestamp,
            .bid_qty = 25,
            .bid_px = 263000,
            .ask_qty = 100,
            .ask_px = 264000
        };

        assertRoundTrip<kMarketDataWireSize>(basic);

        MarketData negativePrices = basic;
        negativePrices.bid_px = -263000;
        negativePrices.ask_px = -262000;

        assertRoundTrip<kMarketDataWireSize>(negativePrices);

        MarketData fullSymbol = basic;
        std::copy_n("ABCDEFGHIJKL", kSymbolSize, fullSymbol.symbol);

        assertRoundTrip<kMarketDataWireSize>(fullSymbol);
    }
} // namespace

void runMarketDataTests() {
    testValidMarketDataEncoding();
    testValidMarketDataDecoding();
    testMarketDataRoundTrips();
}