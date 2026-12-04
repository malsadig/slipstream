#pragma once

#include "slipstream/messages.hpp"
#include "trading/top_of_book.hpp"
#include "trading/market_data_contribution.hpp"

#include <limits>
#include <optional>
#include <stdexcept>
#include <cstdint>

namespace slipstream::server {
    class DecisionEngine {
        __extension__ using Wide = __int128;
    public:
        DecisionEngine(
            std::uint32_t max_quantity,
            std::uint32_t band_bps_x10000,
            std::uint32_t participation_cap_x10000
        ) : max_quantity_(max_quantity), band_(band_bps_x10000), cap_(participation_cap_x10000) {
            if (max_quantity == 0 || band_ > 100'000'000 || cap_ > 10'000) {
                throw std::invalid_argument("Invalid decision settings.");
            }
        }

        void onMarketData(const MarketDataContribution& contribution) {
            if (contribution.total_qty > std::numeric_limits<std::uint64_t>::max() - displayed_qty_) {
                throw std::overflow_error("Cumulative displayed quantity overflow");
            }

            displayed_qty_ += contribution.total_qty;
            if (contribution.price) {
                session_sum_ += *contribution.price;
                ++session_count_;
            }
        }

        [[nodiscard]] OrderStatus decide(
            const OrderRequest& request,
            const TopOfBook& top_of_book,
            std::optional<std::int64_t> vwap
        ) {
            if (request.side != OrderSide::BUY && request.side != OrderSide::SELL) {
                throw std::runtime_error("Cannot decide an order request without a BUY or SELL side");
            }

            if (request.qty == 0 || request.qty > max_quantity_ || !vwap) {
                return OrderStatus::REJECTED;
            }

            const bool buy = request.side == OrderSide::BUY;
            const auto& level = buy ? top_of_book.ask : top_of_book.bid;

            if (!level || level->qty == 0) {
                return OrderStatus::REJECTED;
            }

            constexpr Wide band_denominator = 100'000'000;

            const Wide factor = buy ? band_denominator - band_ : band_denominator + band_;

            const Wide threshold = static_cast<Wide>(*vwap) * factor;
            const Wide displayed_price = static_cast<Wide>(level->px) * band_denominator;

            const bool band_ok = buy ? displayed_price <= threshold : displayed_price >= threshold;
            const bool crosses = buy ? request.limit_px >= level->px : request.limit_px <= level->px;

            if (!band_ok || !crosses) {
                return OrderStatus::REJECTED;
            }

            const Wide candidate = static_cast<Wide>(accepted_qty_) + request.qty;

            if (candidate * 10'000 > static_cast<Wide>(displayed_qty_) * cap_) {
                return OrderStatus::REJECTED;
            }

            accepted_qty_ = static_cast<std::uint64_t>(candidate);

            const Wide notional = static_cast<Wide>(request.limit_px) * request.qty;

            accepted_notional_ += notional;
            signed_accepted_notional_ += buy ? notional : -notional;

            if (buy) {
                accepted_buy_qty_ += request.qty;
            }
            return OrderStatus::ACCEPTED;
        }

        [[nodiscard]] std::uint64_t displayedQty() const noexcept {
            return displayed_qty_;
        }

        [[nodiscard]] std::uint64_t acceptedQty() const noexcept {
            return accepted_qty_;
        }

        [[nodiscard]] std::optional<std::int64_t> averageAcceptedLimitPrice() const noexcept {
            if (accepted_qty_ == 0) {
                return std::nullopt;
            }

            return static_cast<std::int64_t>(
                accepted_notional_ / static_cast<Wide>(accepted_qty_)
            );
        }

        [[nodiscard]] std::optional<std::int64_t> sessionVwap() const noexcept {
            if (session_count_ == 0) {
                return std::nullopt;
            }

            return static_cast<std::int64_t>(
                session_sum_ / static_cast<Wide>(session_count_)
            );
        }

        [[nodiscard]] Wide signedAcceptedNotional() const noexcept {
            return signed_accepted_notional_;
        }

        [[nodiscard]] std::uint64_t acceptedBuyQty() const noexcept {
            return accepted_buy_qty_;
        }
    private:
        std::uint32_t max_quantity_;
        std::uint32_t band_;
        std::uint32_t cap_;
        std::uint64_t displayed_qty_{};
        std::uint64_t accepted_qty_{};

        Wide session_sum_{};
        std::uint64_t session_count_{};
        Wide accepted_notional_{};
        Wide signed_accepted_notional_{}; // Accepted BUY limit notional minus SELL limit notional.
        std::uint64_t accepted_buy_qty_{};
    };
}
