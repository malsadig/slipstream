#pragma once

#include "trading/l1_book.hpp"
#include "trading/quote_contribution.hpp"
#include "trading/rolling_vwap.hpp"
#include "trading/warmup_gate.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace slipstream::server {
    class QuoteState {
    public:
        QuoteState(std::uint64_t window_ns, std::size_t capacity)
            : window_(window_ns, capacity), warmup_(window_ns) {}

        QuoteContribution onQuote(const Quote& quote) {
            const auto contribution = quoteContribution(quote);
            window_.onQuote(quote.ts_ns, contribution.price);
            cached_vwap_ = window_.value();

            book_ = {
                quote.ts_ns,
                makeLevel(quote.bid_px, quote.bid_qty),
                makeLevel(quote.ask_px, quote.ask_qty)
            };
            warmup_.onQuote(quote.ts_ns);
            return contribution;
        }

        [[nodiscard]] const L1Book& book() const noexcept {
            return book_;
        }

        [[nodiscard]] std::optional<std::int64_t> vwap() const noexcept {
            return cached_vwap_;
        }

        [[nodiscard]] std::uint64_t windowQuotes() const noexcept {
            return window_.count();
        }

        [[nodiscard]] bool warmedUp() const noexcept {
            return warmup_.ready();
        }

    private:
        static std::optional<BookLevel> makeLevel(std::int64_t px, std::uint32_t qty) {
            if (qty == 0) {
                return std::nullopt;
            }
            return BookLevel{px, qty};
        }

        RollingVwap window_;
        std::optional<std::int64_t> cached_vwap_;
        L1Book book_{};
        WarmupGate warmup_;
    };
}
