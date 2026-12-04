#pragma once

#include "trading/top_of_book.hpp"
#include "trading/market_data_contribution.hpp"
#include "trading/rolling_vwap.hpp"
#include "trading/warmup_gate.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace slipstream::server {
    class MarketDataState {
    public:
        MarketDataState(std::uint64_t window_ns, std::size_t capacity)
            : window_(window_ns, capacity), warmup_(window_ns) {}

        MarketDataContribution onMarketData(const MarketData& market_data) {
            const auto contribution = marketDataContribution(market_data);
            window_.onMarketData(market_data.ts_ns, contribution.price);
            cached_vwap_ = window_.value();

            top_of_book_ = {
                market_data.ts_ns,
                makeLevel(market_data.bid_px, market_data.bid_qty),
                makeLevel(market_data.ask_px, market_data.ask_qty)
            };
            warmup_.onMarketData(market_data.ts_ns);
            return contribution;
        }

        [[nodiscard]] const TopOfBook& topOfBook() const noexcept {
            return top_of_book_;
        }

        [[nodiscard]] std::optional<std::int64_t> vwap() const noexcept {
            return cached_vwap_;
        }

        [[nodiscard]] std::uint64_t windowUpdates() const noexcept {
            return window_.count();
        }

        [[nodiscard]] bool warmedUp() const noexcept {
            return warmup_.ready();
        }

    private:
        static std::optional<PriceLevel> makeLevel(std::int64_t px, std::uint32_t qty) {
            if (qty == 0) {
                return std::nullopt;
            }
            return PriceLevel{px, qty};
        }

        RollingVwap window_;
        std::optional<std::int64_t> cached_vwap_;
        TopOfBook top_of_book_{};
        WarmupGate warmup_;
    };
}
