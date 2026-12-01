#include "trading/quote_state.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>

using slipstream::server::QuoteState;
using slipstream::server::RollingVwap;

static Quote makeQuote(std::uint64_t ts, std::int64_t bid_px, std::uint32_t bid_qty,
    std::int64_t ask_px, std::uint32_t ask_qty) {
    return Quote{
        .ts_ns = ts,
        .bid_qty = bid_qty,
        .bid_px = bid_px,
        .ask_qty = ask_qty,
        .ask_px = ask_px
    };
}

int main() {
    {
        QuoteState state{10, 4};
        assert(!state.vwap());

        state.onQuote(makeQuote(100, 200000, 200, 210000, 300));
        assert(state.vwap() == 206000);

        state.onQuote(makeQuote(101, 220000, 250, 250000, 400));
        assert(state.vwap() == 222230);
        assert(state.windowQuotes() == 2);
        assert(state.book().ts_ns == 101);
        assert(state.book().bid && state.book().ask);
        assert(state.book().bid->px == 220000 && state.book().bid->qty == 250);
        assert(state.book().ask->px == 250000 && state.book().ask->qty == 400);

        state.onQuote(makeQuote(111, 0, 0, 40, 1));
        assert(!state.book().bid && state.book().ask);
        state.onQuote(makeQuote(122, 0, 0, 0, 0));
        assert(!state.book().bid && !state.book().ask);
        assert(state.book().ts_ns == 122);
        assert(!state.vwap() && state.windowQuotes() == 0);
    }

    {
        QuoteState countFirst{10, 1};
        for (std::uint64_t t = 0; t < 10; ++t) {
            countFirst.onQuote(Quote{.ts_ns = t});
        }
        assert(!countFirst.warmedUp()); // Ten quotes in nine nanoseconds.
        countFirst.onQuote(Quote{.ts_ns = 10});
        assert(countFirst.warmedUp());

        QuoteState timeFirst{10, 1};
        for (std::uint64_t t = 0; t <= 16; t += 2) {
            timeFirst.onQuote(Quote{.ts_ns = t});
        }
        assert(!timeFirst.warmedUp()); // A full window, but only nine quotes.
        timeFirst.onQuote(Quote{.ts_ns = 18});
        assert(timeFirst.warmedUp());
    }

    {
        RollingVwap window{10, 2};
        assert(!window.value());
        assert(window.count() == 0);

        // Timestamp below the window length must not underflow the cutoff.
        window.onQuote(0, 10);

        // Timestamp 0 is exactly at the cutoff, so both observations remain.
        window.onQuote(10, 20);
        assert(window.value() == 15);
        assert(window.count() == 2);

        // A cancellation contributes nothing and must work even when full.
        window.onQuote(10, std::nullopt);
        assert(window.value() == 15);
        assert(window.count() == 2);

        bool rejected = false;
        try {
            window.onQuote(10, 30);
        } catch (const std::runtime_error&) {
            rejected = true;
        }

        assert(rejected);
        assert(window.value() == 15);
        assert(window.count() == 2);

        // Evict timestamp 0, then reuse its slot through wraparound.
        window.onQuote(11, 30);
        assert(window.value() == 25);
        assert(window.count() == 2);

        // Cancellation advances time; timestamp 11 remains at the cutoff.
        window.onQuote(21, std::nullopt);
        assert(window.value() == 30);
        assert(window.count() == 1);

        window.onQuote(22, std::nullopt);
        assert(!window.value());
        assert(window.count() == 0);

        // Reuse the emptied ring. A contributing zero price is available.
        window.onQuote(22, 0);
        assert(window.value() == 0);
        assert(window.count() == 1);

        window.onQuote(22, 40);
        assert(window.value() == 20);
        assert(window.count() == 2);

        // One update must remove every expired observation.
        window.onQuote(33, std::nullopt);
        assert(!window.value());
        assert(window.count() == 0);
    }

    {
        constexpr auto minPrice = std::numeric_limits<std::int64_t>::min();
        constexpr auto maxPrice = std::numeric_limits<std::int64_t>::max();
        constexpr auto maxQty = std::numeric_limits<std::uint32_t>::max();

        // The quantity exceeds 32 bits. The price products and rolling sums need 128 bits.
        for (const auto price : std::array{minPrice, maxPrice}) {
            QuoteState state{10, 2};
            const Quote quote = makeQuote(100, price, maxQty, price, maxQty);
            const auto contribution = state.onQuote(quote);
            assert(contribution.total_qty == std::uint64_t{maxQty} * 2);
            assert(contribution.price == price);
            assert(state.vwap() == price && state.windowQuotes() == 1);
            state.onQuote(quote);
            assert(state.vwap() == price && state.windowQuotes() == 2);
        }

        // Per-quote division: (INT64_MIN + INT64_MAX) / 2 truncates to 0.
        QuoteState perQuote{10, 2};
        perQuote.onQuote(makeQuote(100, minPrice, maxQty, maxPrice, maxQty));
        assert(perQuote.vwap() == 0);
        assert(perQuote.windowQuotes() == 1);

        // Final mean: two separate observations also truncate -1 / 2 to 0.
        QuoteState mean{10, 2};
        mean.onQuote(makeQuote(100, minPrice, 1, 0, 0));
        mean.onQuote(makeQuote(100, maxPrice, 1, 0, 0));
        assert(mean.vwap() == 0);
        assert(mean.windowQuotes() == 2);
    }
}
