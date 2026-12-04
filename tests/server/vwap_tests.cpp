#include "trading/market_data_state.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>

using slipstream::server::MarketDataState;
using slipstream::server::RollingVwap;

static MarketData makeMarketData(std::uint64_t ts, std::int64_t bid_px, std::uint32_t bid_qty,
    std::int64_t ask_px, std::uint32_t ask_qty) {
    return MarketData{
        .ts_ns = ts,
        .bid_qty = bid_qty,
        .bid_px = bid_px,
        .ask_qty = ask_qty,
        .ask_px = ask_px
    };
}

int main() {
    {
        MarketDataState state{10, 4};
        assert(!state.vwap());

        state.onMarketData(makeMarketData(100, 200000, 200, 210000, 300));
        assert(state.vwap() == 206000);

        state.onMarketData(makeMarketData(101, 220000, 250, 250000, 400));
        assert(state.vwap() == 222230);
        assert(state.windowUpdates() == 2);
        assert(state.topOfBook().ts_ns == 101);
        assert(state.topOfBook().bid && state.topOfBook().ask);
        assert(state.topOfBook().bid->px == 220000 && state.topOfBook().bid->qty == 250);
        assert(state.topOfBook().ask->px == 250000 && state.topOfBook().ask->qty == 400);

        state.onMarketData(makeMarketData(111, 0, 0, 40, 1));
        assert(!state.topOfBook().bid && state.topOfBook().ask);
        state.onMarketData(makeMarketData(122, 0, 0, 0, 0));
        assert(!state.topOfBook().bid && !state.topOfBook().ask);
        assert(state.topOfBook().ts_ns == 122);
        assert(!state.vwap() && state.windowUpdates() == 0);
    }

    {
        MarketDataState countFirst{10, 1};
        for (std::uint64_t t = 0; t < 10; ++t) {
            countFirst.onMarketData(MarketData{.ts_ns = t});
        }
        assert(!countFirst.warmedUp()); // Ten market-data updates in nine nanoseconds.
        countFirst.onMarketData(MarketData{.ts_ns = 10});
        assert(countFirst.warmedUp());

        MarketDataState timeFirst{10, 1};
        for (std::uint64_t t = 0; t <= 16; t += 2) {
            timeFirst.onMarketData(MarketData{.ts_ns = t});
        }
        assert(!timeFirst.warmedUp()); // A full window, but only nine market-data updates.
        timeFirst.onMarketData(MarketData{.ts_ns = 18});
        assert(timeFirst.warmedUp());
    }

    {
        RollingVwap window{10, 2};
        assert(!window.value());
        assert(window.count() == 0);

        // Timestamp below the window length must not underflow the cutoff.
        window.onMarketData(0, 10);

        // Timestamp 0 is exactly at the cutoff, so both observations remain.
        window.onMarketData(10, 20);
        assert(window.value() == 15);
        assert(window.count() == 2);

        // A cancellation contributes nothing and must work even when full.
        window.onMarketData(10, std::nullopt);
        assert(window.value() == 15);
        assert(window.count() == 2);

        bool rejected = false;
        try {
            window.onMarketData(10, 30);
        } catch (const std::runtime_error&) {
            rejected = true;
        }

        assert(rejected);
        assert(window.value() == 15);
        assert(window.count() == 2);

        // Evict timestamp 0, then reuse its slot through wraparound.
        window.onMarketData(11, 30);
        assert(window.value() == 25);
        assert(window.count() == 2);

        // Cancellation advances time; timestamp 11 remains at the cutoff.
        window.onMarketData(21, std::nullopt);
        assert(window.value() == 30);
        assert(window.count() == 1);

        window.onMarketData(22, std::nullopt);
        assert(!window.value());
        assert(window.count() == 0);

        // Reuse the emptied ring. A contributing zero price is available.
        window.onMarketData(22, 0);
        assert(window.value() == 0);
        assert(window.count() == 1);

        window.onMarketData(22, 40);
        assert(window.value() == 20);
        assert(window.count() == 2);

        // One update must remove every expired observation.
        window.onMarketData(33, std::nullopt);
        assert(!window.value());
        assert(window.count() == 0);
    }

    {
        constexpr auto minPrice = std::numeric_limits<std::int64_t>::min();
        constexpr auto maxPrice = std::numeric_limits<std::int64_t>::max();
        constexpr auto maxQty = std::numeric_limits<std::uint32_t>::max();

        // The quantity exceeds 32 bits. The price products and rolling sums need 128 bits.
        for (const auto price : std::array{minPrice, maxPrice}) {
            MarketDataState state{10, 2};
            const MarketData market_data = makeMarketData(100, price, maxQty, price, maxQty);
            const auto contribution = state.onMarketData(market_data);
            assert(contribution.total_qty == std::uint64_t{maxQty} * 2);
            assert(contribution.price == price);
            assert(state.vwap() == price && state.windowUpdates() == 1);
            state.onMarketData(market_data);
            assert(state.vwap() == price && state.windowUpdates() == 2);
        }

        // Per-update division: (INT64_MIN + INT64_MAX) / 2 truncates to 0.
        MarketDataState perUpdate{10, 2};
        perUpdate.onMarketData(makeMarketData(100, minPrice, maxQty, maxPrice, maxQty));
        assert(perUpdate.vwap() == 0);
        assert(perUpdate.windowUpdates() == 1);

        // Final mean: two separate observations also truncate -1 / 2 to 0.
        MarketDataState mean{10, 2};
        mean.onMarketData(makeMarketData(100, minPrice, 1, 0, 0));
        mean.onMarketData(makeMarketData(100, maxPrice, 1, 0, 0));
        assert(mean.vwap() == 0);
        assert(mean.windowUpdates() == 2);
    }
}
